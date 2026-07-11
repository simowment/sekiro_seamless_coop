#include "coop/clock.hpp"
#include "coop/logger.hpp"
#include "coop/loopback_transport.hpp"
#include "coop/session.hpp"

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

struct ClockState {
    coop::IClock::TimePoint now{};
};

class ManualClock final : public coop::IClock {
public:
    explicit ManualClock(std::shared_ptr<ClockState> state) : state_(std::move(state)) {}
    [[nodiscard]] TimePoint now() const noexcept override { return state_->now; }

private:
    std::shared_ptr<ClockState> state_;
};

class DeterministicRandomSource final : public coop::IRandomSource {
public:
    bool fill(std::span<std::byte> destination, std::string& error) noexcept override {
        error.clear();
        for (auto& value : destination) {
            value = static_cast<std::byte>(next_++);
            if (next_ == 0) next_ = 1;
        }
        return true;
    }

private:
    std::uint8_t next_{1};
};

class FailingRandomSource final : public coop::IRandomSource {
public:
    bool fill(std::span<std::byte>, std::string& error) noexcept override {
        error = "test entropy failure";
        return false;
    }
};

std::unique_ptr<coop::IRandomSource> test_random() {
    return std::make_unique<DeterministicRandomSource>();
}

class RecordingTransport final : public coop::ITransport {
public:
    explicit RecordingTransport(std::unique_ptr<coop::ITransport> inner) : inner_(std::move(inner)) {}

    bool open(std::uint16_t local_port, std::string& error) override {
        sent_.clear();
        return inner_->open(local_port, error);
    }
    void close() noexcept override { inner_->close(); }
    bool send_to(const coop::Endpoint& endpoint, std::span<const std::byte> bytes,
                 std::string& error) override {
        sent_.push_back({endpoint, std::vector<std::byte>(bytes.begin(), bytes.end())});
        return inner_->send_to(endpoint, bytes, error);
    }
    std::optional<coop::Datagram> receive(std::string& error) override {
        return inner_->receive(error);
    }
    bool canonicalize(const coop::Endpoint& endpoint, coop::Endpoint& canonical,
                      std::string& error) override {
        return inner_->canonicalize(endpoint, canonical, error);
    }
    [[nodiscard]] bool is_open() const noexcept override { return inner_->is_open(); }
    [[nodiscard]] std::uint16_t local_port() const noexcept override { return inner_->local_port(); }

    bool replay_last(std::string& error) {
        if (sent_.empty()) {
            error = "no captured datagram";
            return false;
        }
        return inner_->send_to(sent_.back().endpoint, sent_.back().bytes, error);
    }

    bool replay_last_of_type(coop::PacketType type, std::string& error) {
        for (auto entry = sent_.rbegin(); entry != sent_.rend(); ++entry) {
            const auto decoded = coop::decode_packet(entry->bytes);
            if (decoded && coop::packet_type(decoded.packet->payload) == type) {
                return inner_->send_to(entry->endpoint, entry->bytes, error);
            }
        }
        error = "no captured datagram of the requested type";
        return false;
    }

private:
    struct SentDatagram {
        coop::Endpoint endpoint;
        std::vector<std::byte> bytes;
    };

    std::unique_ptr<coop::ITransport> inner_;
    std::vector<SentDatagram> sent_;
};

coop::SessionConfig configuration(coop::SessionRole role) {
    coop::SessionConfig config;
    config.role = role;
    config.local_port = 0;
    config.remote_host = "loopback";
    config.hello_interval = 5ms;
    config.state_interval = 5ms;
    config.heartbeat_interval = 20ms;
    config.peer_timeout = 100ms;
    config.display_name = role == coop::SessionRole::host ? "Host" : "Guest";
    return config;
}

coop::PlayerState player_state(float x) {
    coop::PlayerState state;
    state.sample_time_ms = static_cast<std::uint64_t>(x * 10.0F);
    state.position.x = x;
    return state;
}

void test_deterministic_exchange_and_leave() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), test_random());
    auto recording_transport = std::make_unique<RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession client(std::move(recording_transport),
                             std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), test_random());

    std::string error;
    auto host_config = configuration(coop::SessionRole::host);
    CHECK(host.start(host_config, error));
    auto client_config = configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    clock_state->now += 10ms;
    host.tick(player_state(3.0F));
    client.tick(player_state(4.0F));
    host.tick(player_state(3.0F));
    CHECK(host.latest_remote_state().has_value());
    CHECK(client.latest_remote_state().has_value());
    if (host.latest_remote_state()) CHECK(host.latest_remote_state()->position.x == 4.0F);
    if (client.latest_remote_state()) CHECK(client.latest_remote_state()->position.x == 3.0F);

    const auto stale_before = host.stats().stale_packets;
    CHECK(recorder->replay_last(error));
    host.tick(player_state(3.0F));
    CHECK(host.stats().stale_packets == stale_before + 1);

    client.stop();
    host.tick(player_state(5.0F));
    CHECK(host.state() == coop::SessionState::listening);
    CHECK(!host.latest_remote_state().has_value());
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
    const std::array<std::byte, 1> payload{std::byte{1}};
    for (std::size_t index = 0; index < coop::kMaxLoopbackQueuedDatagrams + 1; ++index) {
        CHECK(sender.send_to({"loopback", receiver.local_port()}, payload, error));
    }
    CHECK(receiver.dropped_datagrams() == 1);
    std::size_t received = 0;
    while (receiver.receive(error)) ++received;
    CHECK(received == coop::kMaxLoopbackQueuedDatagrams);
}

void test_reconnect_preserves_session() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), test_random());
    auto recording_transport = std::make_unique<RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* recorder = recording_transport.get();
    coop::CoopSession client(std::move(recording_transport),
                             std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), test_random());

    std::string error;
    auto host_config = configuration(coop::SessionRole::host);
    host_config.reconnect_grace = 2s;
    CHECK(host.start(host_config, error));
    auto client_config = configuration(coop::SessionRole::client);
    client_config.reconnect_grace = 2s;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connected);
    const auto original_session = client.session_id();
    CHECK(original_session != 0);

    // Drain current traffic, then let only the client observe an outage. The
    // host remains alive and can authenticate the reconnect token.
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    clock_state->now += 150ms;
    client.tick(player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connecting);
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));

    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(client.session_id() == original_session);
    CHECK(host.session_id() == original_session);
    CHECK(host.stats().reconnects == 1);
    CHECK(client.stats().reconnects == 1);

    const auto stale_before = host.stats().stale_packets;
    CHECK(recorder->replay_last_of_type(coop::PacketType::reconnect, error));
    host.tick(player_state(1.0F));
    CHECK(host.stats().stale_packets == stale_before + 1);
    CHECK(host.stats().reconnects == 1);
    CHECK(host.state() == coop::SessionState::connected);
}

void test_incompatible_build_is_rejected() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), test_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), test_random());

    std::string error;
    auto host_config = configuration(coop::SessionRole::host);
    CHECK(host.start(host_config, error));
    auto client_config = configuration(coop::SessionRole::client);
    client_config.build_id = "different-build";
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    CHECK(host.state() == coop::SessionState::listening);
    CHECK(client.state() == coop::SessionState::failed);
    CHECK(client.last_error() == "peer build is incompatible");
}

void test_player_state_only_capability() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), test_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), test_random());
    std::string error;
    auto host_config = configuration(coop::SessionRole::host);
    host_config.capabilities = coop::kCapabilityPlayerState;
    CHECK(host.start(host_config, error));
    auto client_config = configuration(coop::SessionRole::client);
    client_config.capabilities = coop::kCapabilityPlayerState;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));
    clock_state->now += 10ms;
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(host.negotiated_capabilities() == coop::kCapabilityPlayerState);
    CHECK(client.negotiated_capabilities() == coop::kCapabilityPlayerState);
}

void test_host_goodbye_stops_client() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), test_random());
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), test_random());
    std::string error;
    CHECK(host.start(configuration(coop::SessionRole::host), error));
    auto client_config = configuration(coop::SessionRole::client);
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));
    clock_state->now += 10ms;
    client.tick(player_state(2.0F));
    host.tick(player_state(1.0F));
    client.tick(player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connected);

    host.stop();
    client.tick(player_state(2.0F));
    CHECK(client.state() == coop::SessionState::stopped);
    CHECK(client.last_error() == "host ended the session");
    const auto sent_after_stop = client.stats().sent_packets;
    clock_state->now += 1s;
    client.tick(player_state(2.0F));
    CHECK(client.stats().sent_packets == sent_after_stop);
}

void test_invalid_local_configuration() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();
    coop::CoopSession session(std::make_unique<coop::LoopbackTransport>(network),
                              std::make_unique<ManualClock>(clock_state),
                              std::make_unique<coop::NullLogger>(), test_random());
    auto config = configuration(coop::SessionRole::host);
    config.capabilities = 0;
    std::string error;
    CHECK(!session.start(config, error));
    CHECK(!error.empty());

    config = configuration(coop::SessionRole::client);
    config.display_name = "bad\nname";
    error.clear();
    CHECK(!session.start(config, error));
    config = configuration(coop::SessionRole::client);
    config.remote_host.clear();
    error.clear();
    CHECK(!session.start(config, error));

    bool threw = false;
    try {
        coop::CoopSession invalid(nullptr, std::make_unique<ManualClock>(clock_state),
                                  std::make_unique<coop::NullLogger>(), test_random());
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    coop::CoopSession entropy_failure(std::make_unique<coop::LoopbackTransport>(network),
                                      std::make_unique<ManualClock>(clock_state),
                                      std::make_unique<coop::NullLogger>(),
                                      std::make_unique<FailingRandomSource>());
    error.clear();
    CHECK(!entropy_failure.start(configuration(coop::SessionRole::host), error));
    CHECK(entropy_failure.state() == coop::SessionState::failed);
    CHECK(error == "test entropy failure");
}

}  // namespace

int main() {
    test_deterministic_exchange_and_leave();
    test_loopback_port_conflict();
    test_loopback_queue_is_bounded();
    test_reconnect_preserves_session();
    test_incompatible_build_is_rejected();
    test_player_state_only_capability();
    test_host_goodbye_stops_client();
    test_invalid_local_configuration();
    if (failures != 0) {
        std::cerr << failures << " session test(s) failed\n";
        return 1;
    }
    std::cout << "session tests passed\n";
    return 0;
}
