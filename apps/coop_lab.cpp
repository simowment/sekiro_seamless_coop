#include "coop/mock_game_adapter.hpp"
#include "coop/session.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace std::chrono_literals;

bool parse_port(std::string_view text, std::uint16_t& port) {
    try {
        const auto value = std::stoul(std::string(text));
        if (value == 0 || value > 65'535) return false;
        port = static_cast<std::uint16_t>(value);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

coop::SessionConfig fast_config(coop::SessionRole role) {
    coop::SessionConfig config;
    config.role = role;
    config.hello_interval = 5ms;
    config.state_interval = 5ms;
    config.heartbeat_interval = 20ms;
    config.peer_timeout = 500ms;
    return config;
}

bool pump_until(coop::CoopSession& host, coop::MockGameAdapter& host_game,
                coop::CoopSession& client, coop::MockGameAdapter& client_game,
                std::chrono::milliseconds timeout, std::uint64_t minimum_samples) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        host.tick(host_game.read_local_player());
        client.tick(client_game.read_local_player());

        if (host.latest_remote_state()) host_game.present_remote_player(*host.latest_remote_state());
        if (client.latest_remote_state()) client_game.present_remote_player(*client.latest_remote_state());

        if (host.state() == coop::SessionState::connected &&
            client.state() == coop::SessionState::connected &&
            host.stats().remote_state_samples >= minimum_samples &&
            client.stats().remote_state_samples >= minimum_samples) {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

int self_test() {
    coop::CoopSession host;
    coop::CoopSession client;
    coop::MockGameAdapter host_game(coop::SessionRole::host);
    coop::MockGameAdapter client_game(coop::SessionRole::client);
    std::string error;

    auto host_config = fast_config(coop::SessionRole::host);
    host_config.local_port = 0;
    host_config.display_name = "Host";
    if (!host.start(host_config, error)) {
        std::cerr << "host start failed: " << error << '\n';
        return 1;
    }

    auto client_config = fast_config(coop::SessionRole::client);
    client_config.local_port = 0;
    client_config.remote_port = host.bound_port();
    client_config.display_name = "Guest";
    if (!client.start(client_config, error)) {
        std::cerr << "client start failed: " << error << '\n';
        return 1;
    }

    if (!pump_until(host, host_game, client, client_game, 2s, 10)) {
        std::cerr << "two-peer exchange timed out (host=" << host.state_text()
                  << ", client=" << client.state_text() << ")\n";
        return 1;
    }

    client.stop();
    const auto disconnect_deadline = std::chrono::steady_clock::now() + 500ms;
    while (std::chrono::steady_clock::now() < disconnect_deadline &&
           host.state() != coop::SessionState::listening) {
        host.tick(host_game.read_local_player());
        std::this_thread::sleep_for(1ms);
    }
    if (host.state() != coop::SessionState::listening) {
        std::cerr << "host did not return to listening after a clean leave\n";
        return 1;
    }

    std::cout << "self-test passed: host_rx=" << host.stats().received_packets
              << " guest_rx=" << client.stats().received_packets
              << " host_samples=" << host.stats().remote_state_samples
              << " guest_samples=" << client.stats().remote_state_samples << '\n';
    return 0;
}

int run_peer(coop::SessionRole role, const std::string& remote_host, std::uint16_t port) {
    coop::CoopSession session;
    coop::MockGameAdapter game(role);
    auto config = coop::SessionConfig{};
    config.role = role;
    config.local_port = role == coop::SessionRole::host ? port : 0;
    config.remote_host = remote_host;
    config.remote_port = port;
    config.display_name = role == coop::SessionRole::host ? "Host" : "Guest";

    std::string error;
    if (!session.start(config, error)) {
        std::cerr << "session start failed: " << error << '\n';
        return 1;
    }

    std::cout << (role == coop::SessionRole::host ? "hosting" : "joining")
              << " on UDP port " << (role == coop::SessionRole::host ? session.bound_port() : port)
              << " for 30 seconds\n";
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    auto previous_state = session.state();
    while (std::chrono::steady_clock::now() < deadline) {
        session.tick(game.read_local_player());
        if (session.latest_remote_state()) game.present_remote_player(*session.latest_remote_state());
        if (session.state() != previous_state) {
            std::cout << "state: " << session.state_text() << '\n';
            previous_state = session.state();
        }
        std::this_thread::sleep_for(1ms);
    }

    const auto& stats = session.stats();
    std::cout << "sent=" << stats.sent_packets << " received=" << stats.received_packets
              << " malformed=" << stats.malformed_packets
              << " remote_samples=" << stats.remote_state_samples << '\n';
    return session.state() == coop::SessionState::failed ? 1 : 0;
}

void usage(const char* executable) {
    std::cerr << "usage:\n  " << executable << " self-test\n  " << executable
              << " host [port]\n  " << executable << " join <host> [port]\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "self-test") return self_test();

    constexpr std::uint16_t default_port = 27050;
    if (argc >= 2 && std::string_view(argv[1]) == "host") {
        std::uint16_t port = default_port;
        if (argc > 3 || (argc == 3 && !parse_port(argv[2], port))) {
            usage(argv[0]);
            return 2;
        }
        return run_peer(coop::SessionRole::host, "127.0.0.1", port);
    }

    if (argc >= 3 && std::string_view(argv[1]) == "join") {
        std::uint16_t port = default_port;
        if (argc > 4 || (argc == 4 && !parse_port(argv[3], port))) {
            usage(argv[0]);
            return 2;
        }
        return run_peer(coop::SessionRole::client, argv[2], port);
    }

    usage(argv[0]);
    return 2;
}
