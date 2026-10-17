#include "coop/fault_injecting_transport.hpp"
#include "coop/logger.hpp"
#include "coop/loopback_transport.hpp"
#include "coop/session.hpp"
#include "session_test_support.hpp"
#include "test_support.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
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

class FailingRandomSource final : public coop::IRandomSource {
public:
    bool fill(std::span<std::byte>, std::string& error) noexcept override {
        error = "test entropy failure";
        return false;
    }
};

class UnreliableOnlyTransport final : public coop::ITransport {
public:
    explicit UnreliableOnlyTransport(std::shared_ptr<coop::LoopbackNetwork> network)
        : inner_(std::move(network)) {}

    bool open(std::uint16_t local_port, std::string& error) override {
        return inner_.open(local_port, error);
    }
    void close() noexcept override { inner_.close(); }
    [[nodiscard]] bool supports(coop::DeliveryClass delivery) const noexcept override {
        return delivery == coop::DeliveryClass::unreliable;
    }
    bool send_to(const coop::Endpoint& endpoint, coop::DeliveryClass delivery,
                 std::span<const std::byte> bytes, std::string& error) override {
        if (!supports(delivery)) {
            error = "reliable ordered delivery is unsupported";
            return false;
        }
        return inner_.send_to(endpoint, delivery, bytes, error);
    }
    std::optional<coop::Datagram> receive(std::string& error) override {
        auto datagram = inner_.receive(error);
        if (datagram) datagram->delivery = coop::DeliveryClass::unknown;
        return datagram;
    }
    bool canonicalize(const coop::Endpoint& endpoint, coop::Endpoint& canonical,
                      std::string& error) override {
        return inner_.canonicalize(endpoint, canonical, error);
    }
    [[nodiscard]] bool is_open() const noexcept override { return inner_.is_open(); }
    [[nodiscard]] std::uint16_t local_port() const noexcept override {
        return inner_.local_port();
    }

private:
    coop::LoopbackTransport inner_;
};

void test_deterministic_exchange_and_leave() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    auto host_recording_transport = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* host_recorder = host_recording_transport.get();
    coop::CoopSession host(std::move(host_recording_transport),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    auto recording_transport = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession client(std::move(recording_transport),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(recorder->delivery_for(coop::PacketType::hello) ==
          coop::DeliveryClass::reliable_ordered);
    CHECK(host_recorder->delivery_for(coop::PacketType::welcome) ==
          coop::DeliveryClass::reliable_ordered);

    clock_state->now += 10ms;
    host.tick(coop::test::player_state(3.0F));
    client.tick(coop::test::player_state(4.0F));
    host.tick(coop::test::player_state(3.0F));
    CHECK(host.latest_remote_state().has_value());
    CHECK(client.latest_remote_state().has_value());
    if (host.latest_remote_state()) CHECK(host.latest_remote_state()->position.x == 4.0F);
    if (client.latest_remote_state()) CHECK(client.latest_remote_state()->position.x == 3.0F);
    CHECK(recorder->delivery_for(coop::PacketType::player_state) ==
          coop::DeliveryClass::unreliable);

    clock_state->now += 20ms;
    client.tick(coop::test::player_state(4.0F));
    host.tick(coop::test::player_state(3.0F));
    CHECK(recorder->delivery_for(coop::PacketType::heartbeat) ==
          coop::DeliveryClass::unreliable);

    const auto stale_before = host.stats().stale_packets;
    CHECK(recorder->replay_last(error));
    host.tick(coop::test::player_state(3.0F));
    CHECK(host.stats().stale_packets == stale_before + 1);

    client.stop();
    CHECK(recorder->delivery_for(coop::PacketType::goodbye) ==
          coop::DeliveryClass::reliable_ordered);
    host.tick(coop::test::player_state(5.0F));
    CHECK(host.state() == coop::SessionState::listening);
    CHECK(host.stats().graceful_disconnects == 1);
    CHECK(!host.latest_remote_state().has_value());
    CHECK(recorder->all_deliveries_match_protocol());
    CHECK(host_recorder->all_deliveries_match_protocol());
    CHECK(client.stats().delivery_downgrades == 0);
    CHECK(host.stats().delivery_downgrades == 0);
}

void test_loopback_port_conflict() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    coop::LoopbackTransport first(network);
    coop::LoopbackTransport second(network);
    std::string error;
    CHECK(first.open(32123, error));
    CHECK(!second.open(32123, error));
    CHECK(!error.empty());
    first.close();
    error.clear();
    CHECK(second.open(32123, error));
}

void test_loopback_queue_is_bounded() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    coop::LoopbackTransport sender(network);
    coop::LoopbackTransport receiver(network);
    std::string error;
    CHECK(sender.open(32124, error));
    CHECK(receiver.open(32125, error));
    CHECK(sender.supports(coop::DeliveryClass::unreliable));
    CHECK(sender.supports(coop::DeliveryClass::reliable_ordered));
    CHECK(!sender.supports(coop::DeliveryClass::unknown));
    const std::array<std::byte, 1> payload{std::byte{1}};
    CHECK(sender.send_to({"loopback", 32'126}, coop::DeliveryClass::unreliable,
                         payload, error));
    CHECK(!sender.send_to({"loopback", 32'126},
                          coop::DeliveryClass::reliable_ordered, payload, error));
    CHECK(!error.empty());
    for (std::size_t index = 0; index < coop::kMaxLoopbackQueuedDatagrams + 1; ++index) {
        CHECK(sender.send_to({"loopback", receiver.local_port()},
                             coop::DeliveryClass::unreliable, payload, error));
    }
    CHECK(receiver.dropped_datagrams() == 1);
    std::size_t received = 0;
    while (const auto datagram = receiver.receive(error)) {
        CHECK(datagram->delivery == coop::DeliveryClass::unreliable);
        ++received;
    }
    CHECK(received == coop::kMaxLoopbackQueuedDatagrams);

    for (std::size_t index = 0; index < coop::kMaxLoopbackQueuedDatagrams; ++index) {
        CHECK(sender.send_to({"loopback", receiver.local_port()},
                             coop::DeliveryClass::reliable_ordered, payload, error));
    }
    error.clear();
    CHECK(!sender.send_to({"loopback", receiver.local_port()},
                          coop::DeliveryClass::reliable_ordered, payload, error));
    CHECK(!error.empty());
    CHECK(receiver.dropped_datagrams() == 1);
    received = 0;
    while (const auto datagram = receiver.receive(error)) {
        CHECK(datagram->delivery == coop::DeliveryClass::reliable_ordered);
        ++received;
    }
    CHECK(received == coop::kMaxLoopbackQueuedDatagrams);
}

void test_reconnect_preserves_session() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    auto recording_transport = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession client(std::move(recording_transport),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.reconnect_grace = 2s;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.reconnect_grace = 2s;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connected);
    const auto original_session = client.session_id();
    CHECK(original_session != 0);

    // Drain current traffic, then let only the client observe an outage. The
    // host remains alive and can authenticate the reconnect token.
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    clock_state->now += 150ms;
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connecting);
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));

    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(client.session_id() == original_session);
    CHECK(host.session_id() == original_session);
    CHECK(host.stats().reconnects == 1);
    CHECK(client.stats().reconnects == 1);
    CHECK(recorder->delivery_for(coop::PacketType::reconnect) ==
          coop::DeliveryClass::reliable_ordered);

    const auto stale_before = host.stats().stale_packets;
    CHECK(recorder->replay_last_of_type(coop::PacketType::reconnect, error));
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.stats().stale_packets == stale_before + 1);
    CHECK(host.stats().reconnects == 1);
    CHECK(host.state() == coop::SessionState::connected);
}

void test_incompatible_build_is_rejected() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    auto recording_transport = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession host(std::move(recording_transport),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.build_id = "different-build";
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::listening);
    CHECK(client.state() == coop::SessionState::failed);
    CHECK(client.last_error() == "peer build is incompatible");
    CHECK(recorder->delivery_for(coop::PacketType::reject) ==
          coop::DeliveryClass::reliable_ordered);
}

void test_cross_channel_sequences_are_independent() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    auto recording_transport = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession client(std::move(recording_transport),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    CHECK(host.start(coop::test::configuration(coop::SessionRole::host), error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);

    const auto malformed_before = host.stats().malformed_packets;
    CHECK(recorder->inject_from_last(coop::test::player_state(88.0F), 900, error,
                                     coop::DeliveryClass::reliable_ordered));
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.stats().malformed_packets == malformed_before + 1);

    auto newer_realtime = coop::test::player_state(77.0F);
    CHECK(recorder->inject_from_last(newer_realtime, 1'000, error));
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.latest_remote_state().has_value());
    if (host.latest_remote_state()) CHECK(host.latest_remote_state()->position.x == 77.0F);

    const auto stale_before = host.stats().stale_packets;
    CHECK(recorder->inject_from_last(coop::Goodbye{0}, 999, error));
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.state() == coop::SessionState::listening);
    CHECK(host.stats().stale_packets == stale_before);
}

void test_reliable_transport_policy_and_downgrade_accounting() {
    {
        auto network = std::make_shared<coop::LoopbackNetwork>();
        auto clock_state = std::make_shared<coop::test::ManualClockState>();
        coop::CoopSession session(std::make_unique<UnreliableOnlyTransport>(network),
                                  std::make_unique<coop::test::ManualClock>(clock_state),
                                  std::make_unique<coop::NullLogger>(),
                                  coop::test::deterministic_random());
        std::string error;
        auto config = coop::test::configuration(coop::SessionRole::host);
        CHECK(!session.start(config, error));
        CHECK(!error.empty());
        CHECK(session.stats().delivery_downgrades == 0);
    }

    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<UnreliableOnlyTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::make_unique<UnreliableOnlyTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.require_reliable_transport = false;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.require_reliable_transport = false;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(host.stats().delivery_downgrades > 0);
    CHECK(client.stats().delivery_downgrades > 0);
    CHECK(host.stats().malformed_packets == 0);
    CHECK(client.stats().malformed_packets == 0);
}

void test_player_state_only_capability() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.capabilities = coop::kCapabilityPlayerState;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.capabilities = coop::kCapabilityPlayerState;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(host.negotiated_capabilities() == coop::kCapabilityPlayerState);
    CHECK(client.negotiated_capabilities() == coop::kCapabilityPlayerState);
}

void test_host_goodbye_stops_client() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    std::string error;
    CHECK(host.start(coop::test::configuration(coop::SessionRole::host), error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connected);

    host.stop();
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::stopped);
    CHECK(client.last_error() == "host ended the session");
    const auto sent_after_stop = client.stats().sent_packets;
    clock_state->now += 1s;
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.stats().sent_packets == sent_after_stop);
}

void test_invalid_local_configuration() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession session(std::make_unique<coop::LoopbackTransport>(network),
                              std::make_unique<coop::test::ManualClock>(clock_state),
                              std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    auto config = coop::test::configuration(coop::SessionRole::host);
    config.capabilities = 0;
    std::string error;
    CHECK(!session.start(config, error));
    CHECK(!error.empty());

    config = coop::test::configuration(coop::SessionRole::client);
    config.display_name = "bad\nname";
    error.clear();
    CHECK(!session.start(config, error));
    config = coop::test::configuration(coop::SessionRole::client);
    config.remote_host.clear();
    error.clear();
    CHECK(!session.start(config, error));

    bool threw = false;
    try {
        coop::CoopSession invalid(nullptr, std::make_unique<coop::test::ManualClock>(clock_state),
                                  std::make_unique<coop::NullLogger>(),
                                  coop::test::deterministic_random());
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    coop::CoopSession entropy_failure(std::make_unique<coop::LoopbackTransport>(network),
                                      std::make_unique<coop::test::ManualClock>(clock_state),
                                      std::make_unique<coop::NullLogger>(),
                                      std::make_unique<FailingRandomSource>());
    error.clear();
    CHECK(!entropy_failure.start(coop::test::configuration(coop::SessionRole::host), error));
    CHECK(entropy_failure.state() == coop::SessionState::failed);
    CHECK(error == "test entropy failure");
}

void test_native_state_relay() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    std::string error;
    CHECK(host.start(coop::test::configuration(coop::SessionRole::host), error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    const std::vector<std::byte> blob(76, std::byte{0x3C});
    std::vector<std::byte> received;
    host.queue_native_state(blob);
    CHECK(host.stats().native_state_sent == 0);
    CHECK(!client.pop_remote_native_state(received));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK((client.negotiated_capabilities() & coop::kCapabilityNativeState) != 0);
    CHECK(!client.pop_remote_native_state(received));

    host.queue_native_state({});
    host.queue_native_state(std::vector<std::byte>(coop::kMaxNativeStateSize + 1, std::byte{1}));
    CHECK(host.stats().native_state_sent == 0);

    host.queue_native_state(blob);
    CHECK(host.stats().native_state_sent == 1);
    client.tick(std::optional<coop::PlayerState>{});
    CHECK(client.stats().native_state_received == 1);
    CHECK(client.pop_remote_native_state(received));
    CHECK(received == blob);
    CHECK(!client.pop_remote_native_state(received));
    CHECK(client.stats().native_state_drops == 0);
}

}  // namespace

int main() {
    test_deterministic_exchange_and_leave();
    test_loopback_port_conflict();
    test_loopback_queue_is_bounded();
    test_reconnect_preserves_session();
    test_incompatible_build_is_rejected();
    test_cross_channel_sequences_are_independent();
    test_reliable_transport_policy_and_downgrade_accounting();
    test_player_state_only_capability();
    test_host_goodbye_stops_client();
    test_invalid_local_configuration();
    test_native_state_relay();
    if (failures != 0) {
        std::cerr << failures << " session test(s) failed\n";
        return 1;
    }
    std::cout << "session tests passed\n";
    return 0;
}
