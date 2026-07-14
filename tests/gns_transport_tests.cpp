#include "coop/gns_transport.hpp"
#include "coop/logger.hpp"
#include "coop/protocol.hpp"
#include "coop/session.hpp"
#include "coop/udp_transport.hpp"
#include "test_support.hpp"

#include <steam/steamnetworkingsockets.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

std::uint16_t reserve_port() {
    coop::UdpSocket reservation;
    std::string error;
    if (!reservation.open(0, error)) {
        std::cerr << "cannot reserve a test port: " << error << '\n';
        ++failures;
        return 0;
    }
    return reservation.local_port();
}

std::optional<coop::Datagram> wait_for_message(coop::GnsTransport& sender,
                                               coop::GnsTransport& receiver,
                                               const coop::Endpoint& destination,
                                               coop::DeliveryClass delivery,
                                               std::span<const std::byte> bytes) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    bool accepted = false;
    while (std::chrono::steady_clock::now() < deadline) {
        std::string error;
        if (!accepted) accepted = sender.send_to(destination, delivery, bytes, error);
        auto incoming = receiver.receive(error);
        if (incoming) return incoming;
        static_cast<void>(sender.receive(error));
        std::this_thread::sleep_for(2ms);
    }
    return std::nullopt;
}

coop::SessionConfig session_config(coop::SessionRole role, std::uint16_t port) {
    coop::SessionConfig config;
    config.role = role;
    config.local_port = role == coop::SessionRole::host ? port : 0;
    config.remote_host = "127.0.0.1";
    config.remote_port = port;
    config.display_name = role == coop::SessionRole::host ? "Host" : "Guest";
    config.build_id = "gns-lifecycle-v1";
    config.capabilities = coop::kRequiredCapabilities;
    config.require_reliable_transport = true;
    config.hello_interval = 5ms;
    config.state_interval = 5ms;
    config.heartbeat_interval = 20ms;
    config.peer_timeout = 60s;
    config.reconnect_grace = 0ms;
    return config;
}

coop::SessionConfig reconnect_session_config(coop::SessionRole role,
                                             std::uint16_t port) {
    auto config = session_config(role, port);
    config.capabilities = coop::kDefaultCapabilities;
    config.state_interval = 20ms;
    config.heartbeat_interval = 1s;
    config.peer_timeout = 100ms;
    config.reconnect_grace = 5s;
    return config;
}

bool pump_until_connected(coop::CoopSession& host, coop::CoopSession& client,
                          const std::shared_ptr<coop::test::ManualClockState>& clock) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    const coop::PlayerState host_state{};
    const coop::PlayerState client_state{};
    while (std::chrono::steady_clock::now() < deadline) {
        clock->now += 5ms;
        client.tick(client_state);
        host.tick(host_state);
        client.tick(client_state);
        if (host.state() == coop::SessionState::connected &&
            client.state() == coop::SessionState::connected) {
            return true;
        }
        if (host.state() == coop::SessionState::failed ||
            client.state() == coop::SessionState::failed) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

bool pump_until_listening(coop::CoopSession& host) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    const coop::PlayerState host_state{};
    while (std::chrono::steady_clock::now() < deadline) {
        host.tick(host_state);
        if (host.state() == coop::SessionState::listening) return true;
        if (host.state() == coop::SessionState::failed) return false;
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

bool pump_until_rejected(coop::CoopSession& host, coop::CoopSession& client,
                         const std::shared_ptr<coop::test::ManualClockState>& clock) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    const coop::PlayerState state{};
    while (std::chrono::steady_clock::now() < deadline) {
        clock->now += 5ms;
        client.tick(state);
        host.tick(state);
        client.tick(state);
        if (host.state() == coop::SessionState::listening &&
            client.state() == coop::SessionState::failed) {
            return true;
        }
        if (host.state() == coop::SessionState::failed) return false;
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

bool pump_until_connecting(coop::CoopSession& client) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    const coop::PlayerState state{};
    while (std::chrono::steady_clock::now() < deadline) {
        client.tick(state);
        if (client.state() == coop::SessionState::connecting) return true;
        if (client.state() == coop::SessionState::failed ||
            client.state() == coop::SessionState::stopped) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

bool pump_until_remote_position(
    coop::CoopSession& host, coop::CoopSession& client,
    const std::shared_ptr<coop::test::ManualClockState>& clock, float position) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    coop::PlayerState client_state;
    client_state.position.x = position;
    const coop::PlayerState host_state{};
    while (std::chrono::steady_clock::now() < deadline) {
        clock->now += 25ms;
        client_state.sample_time_ms += 25;
        client.tick(client_state);
        host.tick(host_state);
        client.tick(client_state);
        if (host.latest_remote_state() &&
            host.latest_remote_state()->position.x == position) {
            return true;
        }
        if (host.state() != coop::SessionState::connected ||
            client.state() != coop::SessionState::connected) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

HSteamNetConnection connect_raw_peer(coop::GnsTransport& listener,
                                     std::uint16_t port) {
    auto* sockets = SteamNetworkingSockets();
    CHECK(sockets != nullptr);
    if (sockets == nullptr) return k_HSteamNetConnection_Invalid;

    SteamNetworkingIPAddr address;
    address.Clear();
    CHECK(address.ParseString("127.0.0.1"));
    address.m_port = port;
    const auto connection = sockets->ConnectByIPAddress(address, 0, nullptr);
    CHECK(connection != k_HSteamNetConnection_Invalid);
    if (connection == k_HSteamNetConnection_Invalid) return connection;

    std::string error;
    bool connected = false;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        static_cast<void>(listener.receive(error));
        SteamNetConnectionInfo_t info{};
        if (sockets->GetConnectionInfo(connection, &info) &&
            info.m_eState == k_ESteamNetworkingConnectionState_Connected) {
            connected = true;
            break;
        }
        std::this_thread::sleep_for(2ms);
    }
    CHECK(connected);
    return connected ? connection : k_HSteamNetConnection_Invalid;
}

void check_listener_accepts_valid_peer(coop::GnsTransport& listener,
                                       std::uint16_t port) {
    coop::GnsTransport connector(coop::GnsMode::connector);
    std::string error;
    CHECK(connector.open(0, error));
    const coop::Endpoint server{"127.0.0.1", port};
    const std::array valid{std::byte{'o'}, std::byte{'k'}};
    const auto received = wait_for_message(connector, listener, server,
                                           coop::DeliveryClass::reliable_ordered, valid);
    CHECK(received.has_value());
    if (received) {
        CHECK(received->bytes == std::vector<std::byte>(valid.begin(), valid.end()));
    }
    connector.close();
}

void test_real_direct_ip_delivery_classes() {
    const auto port = reserve_port();
    CHECK(port != 0);
    if (port == 0) return;

    coop::GnsTransport listener(coop::GnsMode::listener);
    coop::GnsTransport connector(coop::GnsMode::connector);
    std::string error;
    CHECK(!connector.open(port, error));
    CHECK(!connector.is_open());
    CHECK(listener.open(port, error));
    CHECK(connector.open(0, error));
    CHECK(listener.supports(coop::DeliveryClass::reliable_ordered));
    CHECK(listener.supports(coop::DeliveryClass::unreliable));
    CHECK(!listener.supports(coop::DeliveryClass::unknown));

    coop::Endpoint server{"127.0.0.1", port};
    coop::Endpoint canonical;
    CHECK(connector.canonicalize(server, canonical, error));

    const std::array reliable{std::byte{'c'}, std::byte{'t'}, std::byte{'l'}};
    auto received = wait_for_message(connector, listener, canonical,
                                     coop::DeliveryClass::reliable_ordered, reliable);
    CHECK(received.has_value());
    if (!received) return;
    CHECK(received->delivery == coop::DeliveryClass::reliable_ordered);
    CHECK(received->bytes == std::vector<std::byte>(reliable.begin(), reliable.end()));
    CHECK(received->sender.port != 0);

    const std::array realtime{std::byte{'r'}, std::byte{'t'}};
    auto response = wait_for_message(listener, connector, received->sender,
                                     coop::DeliveryClass::unreliable, realtime);
    CHECK(response.has_value());
    if (response) {
        CHECK(response->delivery == coop::DeliveryClass::unreliable);
        CHECK(response->bytes == std::vector<std::byte>(realtime.begin(), realtime.end()));
        CHECK(response->sender.port == port);
    }

    std::vector<std::byte> oversized(coop::kMaxDatagramSize + 1U);
    CHECK(!connector.send_to(canonical, coop::DeliveryClass::reliable_ordered, oversized, error));
    CHECK(!connector.send_to(canonical, coop::DeliveryClass::unknown, reliable, error));

    connector.close();
    listener.close();
    CHECK(!connector.is_open());
    CHECK(!listener.is_open());
}

void test_oversized_inbound_releases_listener() {
    const auto port = reserve_port();
    CHECK(port != 0);
    if (port == 0) return;

    coop::GnsTransport listener(coop::GnsMode::listener);
    std::string error;
    CHECK(listener.open(port, error));
    auto* sockets = SteamNetworkingSockets();
    CHECK(sockets != nullptr);
    if (sockets == nullptr) return;
    const auto raw_connection = connect_raw_peer(listener, port);
    if (raw_connection == k_HSteamNetConnection_Invalid) return;

    std::vector<std::byte> oversized(coop::kMaxDatagramSize + 1U, std::byte{0x5a});
    const auto send_result = sockets->SendMessageToConnection(
        raw_connection, oversized.data(), static_cast<std::uint32_t>(oversized.size()),
        k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
    CHECK(send_result == k_EResultOK);

    bool rejected = false;
    const auto reject_deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < reject_deadline) {
        error.clear();
        static_cast<void>(listener.receive(error));
        if (!error.empty()) {
            rejected = error == "GNS message exceeds the protocol limit";
            break;
        }
        std::this_thread::sleep_for(2ms);
    }
    CHECK(rejected);
    CHECK(listener.take_peer_disconnect());
    static_cast<void>(
        sockets->CloseConnection(raw_connection, 0, "oversized test complete", false));
    check_listener_accepts_valid_peer(listener, port);
    listener.close();
}

void test_silent_candidate_times_out_and_releases_listener() {
    const auto port = reserve_port();
    CHECK(port != 0);
    if (port == 0) return;

    coop::GnsTransport listener(coop::GnsMode::listener);
    std::string error;
    CHECK(listener.open(port, error));
    auto* sockets = SteamNetworkingSockets();
    CHECK(sockets != nullptr);
    if (sockets == nullptr) return;
    const auto raw_connection = connect_raw_peer(listener, port);
    if (raw_connection == k_HSteamNetConnection_Invalid) return;

    bool timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        error.clear();
        static_cast<void>(listener.receive(error));
        if (!error.empty()) {
            timed_out = error == "GNS candidate timed out before its first message";
            break;
        }
        std::this_thread::sleep_for(2ms);
    }
    CHECK(timed_out);
    CHECK(listener.take_peer_disconnect());
    static_cast<void>(
        sockets->CloseConnection(raw_connection, 0, "silent test complete", false));
    check_listener_accepts_valid_peer(listener, port);
    listener.close();
}

void test_session_graceful_leave_and_rejoin() {
    const auto port = reserve_port();
    CHECK(port != 0);
    if (port == 0) return;

    auto clock = std::make_shared<coop::test::ManualClockState>();
    clock->now += 1s;
    coop::CoopSession host(
        std::make_unique<coop::GnsTransport>(coop::GnsMode::listener),
        std::make_unique<coop::test::ManualClock>(clock),
        std::make_unique<coop::NullLogger>(), coop::test::deterministic_random(3));

    std::string error;
    CHECK(host.start(session_config(coop::SessionRole::host, port), error));
    coop::CoopSession rejected_client(
        std::make_unique<coop::GnsTransport>(coop::GnsMode::connector),
        std::make_unique<coop::test::ManualClock>(clock),
        std::make_unique<coop::NullLogger>(), coop::test::deterministic_random(11));
    auto rejected_config = session_config(coop::SessionRole::client, port);
    rejected_config.build_id = "incompatible-build";
    CHECK(rejected_client.start(rejected_config, error));
    CHECK(pump_until_rejected(host, rejected_client, clock));
    CHECK(host.bound_port() == port);

    CHECK(rejected_client.start(session_config(coop::SessionRole::client, port), error));
    CHECK(pump_until_connected(host, rejected_client, clock));
    const auto first_session_id = host.session_id();
    CHECK(first_session_id != 0);
    CHECK(first_session_id == rejected_client.session_id());
    CHECK(host.bound_port() == port);

    const auto frozen_time = clock->now;
    const auto graceful_before = host.stats().graceful_disconnects;
    rejected_client.stop();
    CHECK(rejected_client.state() == coop::SessionState::stopped);
    CHECK(pump_until_listening(host));
    CHECK(clock->now == frozen_time);
    CHECK(host.stats().graceful_disconnects == graceful_before + 1);
    CHECK(!host.latest_remote_state().has_value());
    CHECK(host.bound_port() == port);

    coop::CoopSession second_client(
        std::make_unique<coop::GnsTransport>(coop::GnsMode::connector),
        std::make_unique<coop::test::ManualClock>(clock),
        std::make_unique<coop::NullLogger>(), coop::test::deterministic_random(31));
    CHECK(second_client.start(session_config(coop::SessionRole::client, port), error));
    CHECK(pump_until_connected(host, second_client, clock));
    CHECK(host.session_id() != 0);
    CHECK(host.session_id() == second_client.session_id());
    CHECK(host.session_id() != first_session_id);
    CHECK(host.bound_port() == port);

    const auto second_frozen_time = clock->now;
    const auto second_graceful_before = host.stats().graceful_disconnects;
    second_client.stop();
    CHECK(pump_until_listening(host));
    CHECK(clock->now == second_frozen_time);
    CHECK(host.stats().graceful_disconnects == second_graceful_before + 1);
    host.stop();
}

void test_session_transport_drop_resumes_token_session() {
    const auto port = reserve_port();
    CHECK(port != 0);
    if (port == 0) return;

    auto clock = std::make_shared<coop::test::ManualClockState>();
    clock->now += 1s;
    auto host_transport =
        std::make_unique<coop::GnsTransport>(coop::GnsMode::listener);
    auto* host_link = host_transport.get();
    coop::CoopSession host(
        std::move(host_transport),
        std::make_unique<coop::test::ManualClock>(clock),
        std::make_unique<coop::NullLogger>(), coop::test::deterministic_random(43));
    auto client_transport =
        std::make_unique<coop::GnsTransport>(coop::GnsMode::connector);
    auto* client_link = client_transport.get();
    coop::CoopSession client(
        std::move(client_transport),
        std::make_unique<coop::test::ManualClock>(clock),
        std::make_unique<coop::NullLogger>(), coop::test::deterministic_random(59));

    std::string error;
    CHECK(host.start(reconnect_session_config(coop::SessionRole::host, port), error));
    CHECK(client.start(reconnect_session_config(coop::SessionRole::client, port), error));
    CHECK(pump_until_connected(host, client, clock));
    const auto session_id = host.session_id();
    CHECK(session_id != 0);
    CHECK(session_id == client.session_id());

    const auto frozen_time = clock->now;
    client_link->disconnect_peer();
    CHECK(pump_until_listening(host));
    CHECK(clock->now == frozen_time);
    CHECK(host.session_id() == session_id);

    clock->now += 150ms;
    client.tick(coop::PlayerState{});
    CHECK(client.state() == coop::SessionState::connecting);
    CHECK(pump_until_connected(host, client, clock));
    CHECK(host.session_id() == session_id);
    CHECK(client.session_id() == session_id);
    CHECK(host.stats().reconnects == 1);
    CHECK(client.stats().reconnects == 1);

    const auto samples_before = host.stats().remote_state_samples;
    CHECK(pump_until_remote_position(host, client, clock, 42.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(host.stats().remote_state_samples > samples_before);

    const auto second_frozen_time = clock->now;
    host_link->disconnect_peer();
    CHECK(pump_until_connecting(client));
    CHECK(clock->now == second_frozen_time);
    CHECK(client.session_id() == session_id);
    CHECK(pump_until_connected(host, client, clock));
    CHECK(host.session_id() == session_id);
    CHECK(client.session_id() == session_id);
    CHECK(host.stats().reconnects == 2);
    CHECK(client.stats().reconnects == 2);

    client.stop();
    CHECK(pump_until_listening(host));
    host.stop();
}

}  // namespace

int main() {
    test_real_direct_ip_delivery_classes();
    test_oversized_inbound_releases_listener();
    test_silent_candidate_times_out_and_releases_listener();
    test_session_graceful_leave_and_rejoin();
    test_session_transport_drop_resumes_token_session();
    if (failures != 0) {
        std::cerr << failures << " GNS transport test(s) failed\n";
        return 1;
    }
    std::cout << "GNS direct-IP transport tests passed\n";
    return 0;
}
