#include "coop/interpolation.hpp"
#include "coop/mock_game_adapter.hpp"
#include "coop/session.hpp"
#include "coop/udp_transport.hpp"

#ifdef COOP_HAS_GNS
#include "coop/gns_transport.hpp"
#endif

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

constexpr float kMockPlayerRadius = 3.0F;
constexpr float kMockPlayerSpeed = 2.4F;
constexpr float kMockTransformTolerance = 0.001F;

enum class LabBackend { udp, gns };

const char* backend_name(LabBackend backend) {
    return backend == LabBackend::udp ? "udp" : "gns";
}

// Reusable helper that wires a session's clock-synchronized interpolation
// pipeline into a MockGameAdapter. Used by pump_until, run_peer, and
// run_process_probe (3 call sites → justified extraction).
//
// Tracks last-ingested remote_state_samples, pushes new raw samples to a
// PlayerInterpolator, samples at the session's estimated remote time, and
// only presents interpolated states. Resets on disconnect so stale samples
// cannot cross a reconnect boundary.
struct InterpolatedPresenter {
    coop::PlayerInterpolator interpolator;
    std::uint64_t last_observed_samples = 0;
    std::uint64_t presented_count = 0;

    void present(coop::CoopSession& session, coop::MockGameAdapter& game) {
        const auto& stats = session.stats();

        // When not connected, reset so stale samples never survive a
        // disconnect/reconnect boundary.
        if (session.state() != coop::SessionState::connected) {
            if (interpolator.buffered_samples() > 0) interpolator.reset();
            last_observed_samples = stats.remote_state_samples;
            return;
        }

        // Push incoming raw samples (only when a new one has arrived).
        if (stats.remote_state_samples != last_observed_samples) {
            last_observed_samples = stats.remote_state_samples;
            if (const auto& raw = session.latest_remote_state(); raw) {
                interpolator.push(*raw);
            }
        }

        // Present only the interpolated state at the estimated remote time.
        if (const auto remote_time = session.estimated_remote_time_ms()) {
            if (const auto state = interpolator.sample(*remote_time)) {
                game.present_remote_player(*state);
                ++presented_count;
            }
        }
    }
};

std::unique_ptr<coop::ITransport> make_transport(coop::SessionRole role,
                                                LabBackend backend) {
    if (backend == LabBackend::udp) return std::make_unique<coop::UdpSocket>();
#ifdef COOP_HAS_GNS
    const auto mode = role == coop::SessionRole::host ? coop::GnsMode::listener
                                                       : coop::GnsMode::connector;
    return std::make_unique<coop::GnsTransport>(mode);
#else
    static_cast<void>(role);
    return {};
#endif
}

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
    config.build_id = "sekiro-1.6.0.0";
    config.hello_interval = 5ms;
    config.state_interval = 5ms;
    config.heartbeat_interval = 20ms;
    config.peer_timeout = 500ms;
    config.clock_probe_interval = 50ms;
    return config;
}

bool is_valid_mock_transform(const coop::PlayerState& state) {
    return std::isfinite(state.position.x) && std::isfinite(state.position.y) &&
           std::isfinite(state.position.z) && std::isfinite(state.yaw) &&
           std::isfinite(state.velocity.x) && std::isfinite(state.velocity.y) &&
           std::isfinite(state.velocity.z) &&
           std::abs(std::hypot(state.position.x, state.position.z) - kMockPlayerRadius) <=
               kMockTransformTolerance &&
           std::abs(std::hypot(state.velocity.x, state.velocity.z) - kMockPlayerSpeed) <=
               kMockTransformTolerance &&
           state.position.y == 0.0F && state.velocity.y == 0.0F;
}

bool pump_until(coop::CoopSession& host, coop::MockGameAdapter& host_game,
                coop::CoopSession& client, coop::MockGameAdapter& client_game,
                std::chrono::milliseconds timeout, std::uint64_t minimum_samples,
                InterpolatedPresenter& host_pres, InterpolatedPresenter& client_pres) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        host.tick(host_game.read_local_player());
        client.tick(client_game.read_local_player());

        host_pres.present(host, host_game);
        client_pres.present(client, client_game);

        if (host.state() == coop::SessionState::connected &&
            client.state() == coop::SessionState::connected &&
            host.stats().remote_state_samples >= minimum_samples &&
            client.stats().remote_state_samples >= minimum_samples &&
            host_pres.presented_count > 0 && client_pres.presented_count > 0) {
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

    InterpolatedPresenter host_pres, client_pres;
    if (!pump_until(host, host_game, client, client_game, 2s, 10, host_pres, client_pres)) {
        std::cerr << "two-peer exchange timed out (host=" << host.state_text()
                  << ", client=" << client.state_text() << ")\n";
        return 1;
    }

    const auto host_offset = host.clock_estimator().offset_ms();
    const auto client_offset = client.clock_estimator().offset_ms();
    const auto host_presented = host_pres.presented_count;
    const auto client_presented = client_pres.presented_count;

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
              << " guest_samples=" << client.stats().remote_state_samples
              << " host_presented=" << host_presented
              << " guest_presented=" << client_presented
              << " host_offset=" << host_offset.value_or(0)
              << " guest_offset=" << client_offset.value_or(0) << '\n';
    return 0;
}

int run_peer(coop::SessionRole role, const std::string& remote_host, std::uint16_t port,
             LabBackend backend = LabBackend::udp) {
    auto transport = make_transport(role, backend);
    if (!transport) {
        std::cerr << "requested transport backend is not available in this build\n";
        return 1;
    }
    coop::CoopSession session(std::move(transport), std::make_unique<coop::SteadyClock>(),
                              std::make_unique<coop::NullLogger>());
    coop::MockGameAdapter game(role);
    auto config = coop::SessionConfig{};
    config.role = role;
    config.local_port = role == coop::SessionRole::host ? port : 0;
    config.remote_host = remote_host;
    config.remote_port = port;
    config.display_name = role == coop::SessionRole::host ? "Host" : "Guest";
    config.build_id = "sekiro-1.6.0.0";
    config.require_reliable_transport = backend == LabBackend::gns;

    std::string error;
    if (!session.start(config, error)) {
        std::cerr << "session start failed: " << error << '\n';
        return 1;
    }

    InterpolatedPresenter presenter;
    std::cout << (role == coop::SessionRole::host ? "hosting" : "joining") << " with "
              << backend_name(backend) << " on port "
              << (role == coop::SessionRole::host ? session.bound_port() : port)
              << " for 30 seconds\n";
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    auto previous_state = session.state();
    while (std::chrono::steady_clock::now() < deadline) {
        session.tick(game.read_local_player());
        presenter.present(session, game);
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

int run_process_probe(coop::SessionRole role, const std::string& remote_host,
                      std::uint16_t port, LabBackend backend = LabBackend::udp) {
    constexpr std::uint64_t minimum_samples = 30;
    constexpr auto timeout = 8s;
    constexpr auto completion_linger = 200ms;

    auto transport = make_transport(role, backend);
    if (!transport) {
        std::cerr << "requested transport backend is not available in this build\n";
        return 1;
    }
    coop::CoopSession session(std::move(transport), std::make_unique<coop::SteadyClock>(),
                              std::make_unique<coop::NullLogger>());
    coop::MockGameAdapter game(role);
    auto config = fast_config(role);
    config.local_port = role == coop::SessionRole::host ? port : 0;
    config.remote_host = remote_host;
    config.remote_port = port;
    config.display_name = role == coop::SessionRole::host ? "HostProbe" : "GuestProbe";
    config.hello_interval = 100ms;
    config.state_interval = 10ms;
    config.heartbeat_interval = 100ms;
    config.peer_timeout = 2s;
    config.reconnect_grace = 1s;
    config.require_reliable_transport = backend == LabBackend::gns;

    std::string error;
    if (!session.start(config, error)) {
        std::cerr << "process probe start failed: " << error << '\n';
        return 1;
    }

    if (role == coop::SessionRole::host) {
        std::cout << "READY " << session.bound_port() << std::endl;
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::optional<std::chrono::steady_clock::time_point> completion_time;
    InterpolatedPresenter presenter;
    std::optional<coop::PlayerState> first_remote;
    std::optional<coop::PlayerState> last_remote;
    std::uint64_t observed_samples = 0;
    std::uint64_t connected_session_id = 0;
    std::uint32_t connected_peer_id = 0;
    std::uint64_t connected_capabilities = 0;
    bool remote_transform_valid = true;
    while (std::chrono::steady_clock::now() < deadline) {
        session.tick(game.read_local_player());
        presenter.present(session, game);
        if (session.latest_remote_state()) {
            if (session.stats().remote_state_samples != observed_samples) {
                observed_samples = session.stats().remote_state_samples;
                if (!first_remote) first_remote = *session.latest_remote_state();
                last_remote = *session.latest_remote_state();
                remote_transform_valid = remote_transform_valid &&
                                         is_valid_mock_transform(*last_remote);
            }
        }

        if (!completion_time && session.state() == coop::SessionState::connected &&
            session.stats().remote_state_samples >= minimum_samples && first_remote && last_remote &&
            last_remote->sample_time_ms > first_remote->sample_time_ms &&
            last_remote->position != first_remote->position && remote_transform_valid &&
            presenter.presented_count > 0 && session.clock_estimator().offset_ms()) {
            completion_time = std::chrono::steady_clock::now();
            connected_session_id = session.session_id();
            connected_peer_id = session.local_peer_id();
            connected_capabilities = session.negotiated_capabilities();
        }
        if (completion_time &&
            std::chrono::steady_clock::now() - *completion_time >= completion_linger) {
            const auto& stats = session.stats();
            if (stats.malformed_packets != 0 || stats.rejected_packets != 0 ||
                stats.stale_packets != 0) {
                std::cerr << "process probe received unexpected traffic: malformed="
                          << stats.malformed_packets << " rejected=" << stats.rejected_packets
                          << " stale=" << stats.stale_packets << '\n';
                return 1;
            }
            const auto clock_offset = session.clock_estimator().offset_ms();
            std::cout << "RESULT role="
                      << (role == coop::SessionRole::host ? "host" : "client")
                      << " backend=" << backend_name(backend)
                      << " session=" << connected_session_id
                      << " peer_id=" << connected_peer_id
                      << " capabilities=" << connected_capabilities
                      << " samples=" << stats.remote_state_samples
                      << " first_time=" << first_remote->sample_time_ms
                      << " last_time=" << last_remote->sample_time_ms
                      << " first_x=" << first_remote->position.x
                      << " last_x=" << last_remote->position.x
                      << " transform_valid=" << (remote_transform_valid ? 1 : 0)
                      << " malformed=" << stats.malformed_packets
                      << " rejected=" << stats.rejected_packets
                      << " stale=" << stats.stale_packets
                      << " downgrades=" << stats.delivery_downgrades
                      << " presented=" << presenter.presented_count
                      << " clock_offset=" << clock_offset.value_or(0) << '\n';
            return 0;
        }
        if (session.state() == coop::SessionState::failed) break;
        std::this_thread::sleep_for(1ms);
    }

    std::cerr << "process probe timed out: state=" << session.state_text()
              << " remote_samples=" << session.stats().remote_state_samples
              << " last_error=" << session.last_error() << '\n';
    return 1;
}

int observe_remote_player(const std::string& remote_host, std::uint16_t port) {
    coop::CoopSession session;
    auto config = fast_config(coop::SessionRole::client);
    config.local_port = 0;
    config.remote_host = remote_host;
    config.remote_port = port;
    config.display_name = "Observer";
    config.hello_interval = 100ms;
    config.state_interval = 100ms;
    config.peer_timeout = 2s;

    std::string error;
    if (!session.start(config, error)) {
        std::cerr << "observer start failed: " << error << '\n';
        return 1;
    }
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (std::chrono::steady_clock::now() < deadline) {
        session.tick(coop::PlayerState{});
        if (session.stats().remote_state_samples >= 5 && session.latest_remote_state()) {
            const auto& state = *session.latest_remote_state();
            std::cout << "REMOTE_STATE samples=" << session.stats().remote_state_samples
                      << " x=" << state.position.x
                      << " y=" << state.position.y
                      << " z=" << state.position.z
                      << " yaw=" << state.yaw
                      << " vx=" << state.velocity.x
                      << " vy=" << state.velocity.y
                      << " vz=" << state.velocity.z << '\n';
            session.stop();
            return 0;
        }
        if (session.state() == coop::SessionState::failed) break;
        std::this_thread::sleep_for(1ms);
    }
    std::cerr << "observer timed out: state=" << session.state_text()
              << " samples=" << session.stats().remote_state_samples
              << " error=" << session.last_error() << '\n';
    return 1;
}

// Joins a running game and sends every engine state message it receives straight back, with
// the world position moved `offset_x` metres along x. The game then shows its own player's
// movement on the remote avatar through the real network path. The position is the f32 triple at
// byte 16 of Sekiro 1.06's type-1 message (analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md 4f).
int echo_native_state(const std::string& remote_host, std::uint16_t port, float offset_x,
                      std::chrono::seconds duration) {
    constexpr std::size_t kPositionOffset = 16;
    coop::CoopSession session;
    auto config = fast_config(coop::SessionRole::client);
    config.local_port = 0;
    config.remote_host = remote_host;
    config.remote_port = port;
    config.display_name = "Echo";
    config.hello_interval = 100ms;
    config.state_interval = 100ms;
    config.heartbeat_interval = 200ms;
    config.peer_timeout = 3s;

    std::string error;
    if (!session.start(config, error)) {
        std::cerr << "echo start failed: " << error << '\n';
        return 1;
    }
    const auto deadline = std::chrono::steady_clock::now() + duration;
    auto next_report = std::chrono::steady_clock::now();
    std::uint64_t echoed = 0;
    std::vector<std::byte> blob;
    while (std::chrono::steady_clock::now() < deadline) {
        session.tick(coop::PlayerState{});
        while (session.pop_remote_native_state(blob)) {
            // Blob: one byte of engine message type, then the message; only type 1 has a position.
            if (blob.size() >= 1 + kPositionOffset + sizeof(float) && blob[0] == std::byte{1}) {
                float x = 0.0F;
                std::memcpy(&x, blob.data() + 1 + kPositionOffset, sizeof(x));
                x += offset_x;
                std::memcpy(blob.data() + 1 + kPositionOffset, &x, sizeof(x));
            }
            session.queue_native_state(blob);
            ++echoed;
        }
        if (std::chrono::steady_clock::now() >= next_report) {
            next_report += 1s;
            std::cout << "ECHO state=" << session.state_text() << " received="
                      << session.stats().native_state_received << " echoed=" << echoed
                      << " sent=" << session.stats().native_state_sent << std::endl;
        }
        std::this_thread::sleep_for(1ms);
    }
    session.stop();
    return echoed > 0 ? 0 : 1;
}

void usage(const char* executable) {
    std::cerr << "usage:\n  " << executable << " self-test\n  " << executable
              << " host [port]\n  " << executable << " join <host> [port]\n";
    std::cerr << "  " << executable << " process-probe-host\n  " << executable
              << " process-probe-join <host> <port>\n  " << executable
              << " observe <host> [port]\n  " << executable
              << " echo <host> <port> <offset_x> <seconds>\n";
#ifdef COOP_HAS_GNS
    std::cerr << "  " << executable << " gns-host [port]\n  " << executable
              << " gns-join <host> [port]\n  " << executable
              << " gns-process-probe-host <port>\n  " << executable
              << " gns-process-probe-join <host> <port>\n";
#endif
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

    if (argc == 6 && std::string_view(argv[1]) == "echo") {
        std::uint16_t port{};
        if (!parse_port(argv[3], port)) {
            usage(argv[0]);
            return 2;
        }
        return echo_native_state(argv[2], port, std::stof(argv[4]),
                                 std::chrono::seconds(std::stoi(argv[5])));
    }
    if (argc >= 3 && std::string_view(argv[1]) == "observe") {
        std::uint16_t port = default_port;
        if (argc > 4 || (argc == 4 && !parse_port(argv[3], port))) {
            usage(argv[0]);
            return 2;
        }
        return observe_remote_player(argv[2], port);
    }

    if (argc == 2 && std::string_view(argv[1]) == "process-probe-host") {
        return run_process_probe(coop::SessionRole::host, "127.0.0.1", 0);
    }

    if (argc == 4 && std::string_view(argv[1]) == "process-probe-join") {
        std::uint16_t port = 0;
        if (!parse_port(argv[3], port)) {
            usage(argv[0]);
            return 2;
        }
        return run_process_probe(coop::SessionRole::client, argv[2], port);
    }

#ifdef COOP_HAS_GNS
    if (argc >= 2 && std::string_view(argv[1]) == "gns-host") {
        std::uint16_t port = default_port;
        if (argc > 3 || (argc == 3 && !parse_port(argv[2], port))) {
            usage(argv[0]);
            return 2;
        }
        return run_peer(coop::SessionRole::host, "127.0.0.1", port, LabBackend::gns);
    }

    if (argc >= 3 && std::string_view(argv[1]) == "gns-join") {
        std::uint16_t port = default_port;
        if (argc > 4 || (argc == 4 && !parse_port(argv[3], port))) {
            usage(argv[0]);
            return 2;
        }
        return run_peer(coop::SessionRole::client, argv[2], port, LabBackend::gns);
    }

    if (argc == 3 && std::string_view(argv[1]) == "gns-process-probe-host") {
        std::uint16_t port = 0;
        if (!parse_port(argv[2], port)) {
            usage(argv[0]);
            return 2;
        }
        return run_process_probe(coop::SessionRole::host, "127.0.0.1", port,
                                 LabBackend::gns);
    }

    if (argc == 4 && std::string_view(argv[1]) == "gns-process-probe-join") {
        std::uint16_t port = 0;
        if (!parse_port(argv[3], port)) {
            usage(argv[0]);
            return 2;
        }
        return run_process_probe(coop::SessionRole::client, argv[2], port,
                                 LabBackend::gns);
    }
#endif

    usage(argv[0]);
    return 2;
}
