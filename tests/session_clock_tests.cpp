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

void test_clock_estimate_staggered_epochs() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();

    // Host starts first; epoch offset = 0.
    clock_state->now += 100ms;
    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.clock_probe_interval = 5ms;
    CHECK(host.start(host_config, error));

    // Client starts later; now = 300ms → client clock_origin = 300ms.
    clock_state->now += 200ms;
    coop::CoopSession client(std::make_unique<coop::LoopbackTransport>(network),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.clock_probe_interval = 5ms;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    // Connect.
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    // Run enough ticks for clock probes to be exchanged.
    // With clock_probe_interval=5ms and each tick advancing 5ms, every tick
    // triggers a probe on both sides.
    for (int i = 0; i < 30; ++i) {
        clock_state->now += 5ms;
        host.tick(coop::test::player_state(1.0F));
        client.tick(coop::test::player_state(2.0F));
        host.tick(coop::test::player_state(1.0F));
    }

    // Expected offset:
    // host clock_origin = 100ms, client clock_origin = 300ms
    // At absolute time T: host_session = T - 100, client_session = T - 300
    // Host computes: offset = client_session - host_session = -200
    // Client computes: offset = host_session - client_session = +200
    constexpr std::int64_t kExpectedOffset = -200;

    CHECK(host.clock_estimator().offset_ms().has_value());
    if (host.clock_estimator().offset_ms()) {
        const auto measured = *host.clock_estimator().offset_ms();
        // Allow 1ms tolerance for any timing edge effects.
        CHECK(measured >= kExpectedOffset - 1);
        CHECK(measured <= kExpectedOffset + 1);
    }

    CHECK(client.clock_estimator().offset_ms().has_value());
    if (client.clock_estimator().offset_ms()) {
        const auto measured = *client.clock_estimator().offset_ms();
        // Client offset = +200, but the tick-advance cycle introduces a small
        // RTT that can reduce this by up to ~5ms, so use a wider tolerance.
        constexpr std::int64_t kExpectedClientOffset = -kExpectedOffset;
        CHECK(measured >= kExpectedClientOffset - 10);
        CHECK(measured <= kExpectedClientOffset + 10);
    }

    // Both sides should have a non-zero RTT from the loopback delivery.
    CHECK(host.clock_estimator().last_rtt_ms().has_value());
    CHECK(client.clock_estimator().last_rtt_ms().has_value());
}

void test_no_clock_capability_leaves_estimator_empty() {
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
    host_config.capabilities = coop::kCapabilityPlayerState;  // no clock sync
    host_config.clock_probe_interval = 5ms;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.capabilities = coop::kCapabilityPlayerState;
    client_config.clock_probe_interval = 5ms;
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

    // Run many ticks — no clock probes should be sent.
    for (int i = 0; i < 30; ++i) {
        clock_state->now += 5ms;
        host.tick(coop::test::player_state(1.0F));
        client.tick(coop::test::player_state(2.0F));
    }

    CHECK(!host.clock_estimator().offset_ms().has_value());
    CHECK(!client.clock_estimator().offset_ms().has_value());
    CHECK(!host.clock_estimator().last_rtt_ms().has_value());
    CHECK(!client.clock_estimator().last_rtt_ms().has_value());
}

void test_dropped_unreliable_probe_leaves_estimator_empty() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();

    // Both sides wrap their transport with a FaultInjectingTransport that drops
    // 100% of unreliable traffic. Reliable handshake (Hello/Welcome) still works.
    coop::FaultInjectionConfig fault_config;
    fault_config.loss_probability = 1.0;

    // Host with fault injection.
    auto host_clock = std::make_unique<coop::test::ManualClock>(clock_state);
    auto host_fault = std::make_unique<coop::FaultInjectingTransport>(
        std::make_unique<coop::LoopbackTransport>(network), std::move(host_clock), fault_config);
    coop::CoopSession host(std::move(host_fault),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    // Client with fault injection.
    auto client_clock = std::make_unique<coop::test::ManualClock>(clock_state);
    auto client_fault = std::make_unique<coop::FaultInjectingTransport>(
        std::make_unique<coop::LoopbackTransport>(network), std::move(client_clock), fault_config);
    coop::CoopSession client(std::move(client_fault),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.clock_probe_interval = 5ms;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.clock_probe_interval = 5ms;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    // Connect — reliable handshake passes through unimpaired.
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    // Run many ticks — all unreliable clock probes are dropped.
    for (int i = 0; i < 30; ++i) {
        clock_state->now += 5ms;
        host.tick(coop::test::player_state(1.0F));
        client.tick(coop::test::player_state(2.0F));
    }

    // Estimator must be empty because no probe/reply traversed the fault barrier.
    CHECK(!host.clock_estimator().offset_ms().has_value());
    CHECK(!client.clock_estimator().offset_ms().has_value());
}

void test_stop_resets_estimator() {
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
    host_config.clock_probe_interval = 5ms;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.clock_probe_interval = 5ms;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    // Connect and establish clock estimate.
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    for (int i = 0; i < 30; ++i) {
        clock_state->now += 5ms;
        host.tick(coop::test::player_state(1.0F));
        client.tick(coop::test::player_state(2.0F));
        host.tick(coop::test::player_state(1.0F));
    }

    CHECK(host.clock_estimator().offset_ms().has_value());
    CHECK(client.clock_estimator().offset_ms().has_value());

    // Stop the client — estimator resets immediately.
    client.stop();
    CHECK(!client.clock_estimator().offset_ms().has_value());
    CHECK(client.state() == coop::SessionState::stopped);

    // Host hasn't processed the goodbye yet, so its estimator is still set.
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(host.clock_estimator().offset_ms().has_value());

    // After host processes the goodbye, its estimator resets too.
    clock_state->now += 5ms;
    host.tick(coop::test::player_state(1.0F));
    CHECK(!host.clock_estimator().offset_ms().has_value());
}

void test_reconnect_resets_estimator() {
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
    host_config.clock_probe_interval = 5ms;
    host_config.reconnect_grace = 2s;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.clock_probe_interval = 5ms;
    client_config.reconnect_grace = 2s;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    // Connect and establish clock estimate.
    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    for (int i = 0; i < 30; ++i) {
        clock_state->now += 5ms;
        host.tick(coop::test::player_state(1.0F));
        client.tick(coop::test::player_state(2.0F));
        host.tick(coop::test::player_state(1.0F));
    }
    CHECK(host.clock_estimator().offset_ms().has_value());

    // Drain current traffic.
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));

    // Let the peer timeout fire on BOTH sides so both call
    // transition_after_disconnect which resets the estimator.
    clock_state->now += 150ms;

    // Tick host first so it times out and goes to listening BEFORE the
    // client reconnects.
    host.tick(coop::test::player_state(1.0F));
    // Host timed out (150ms > 100ms peer_timeout) → transition_after_disconnect
    // → estimator reset → state = listening.
    CHECK(!host.clock_estimator().offset_ms().has_value());

    // Now tick client — it also times out and sends a Reconnect.
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::connecting);
    CHECK(!client.clock_estimator().offset_ms().has_value());

    // Reconnect: host processes client's Reconnect.
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));

    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);
    CHECK(host.stats().reconnects == 1);
    CHECK(client.stats().reconnects == 1);

    // After reconnection, clock probes are exchanged and a new estimate is
    // established. The key assertion is that the old estimate was cleared
    // by the disconnect cycle (verified above).
}

void test_clock_reply_accepted_after_probe_interval() {
    // Prove that a ClockReply whose RTT exceeds clock_probe_interval (5ms)
    // but remains <= kMaxRttMs (3000ms) is accepted — the outstanding
    // probe is not overwritten by the next interval.
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<coop::test::ManualClockState>();

    // Client wrapped in RecordingTransport so we can inject a ClockReply.
    auto client_recording = std::make_unique<coop::test::RecordingTransport>(
        std::make_unique<coop::LoopbackTransport>(network));
    auto* client_recorder = client_recording.get();

    coop::CoopSession host(std::make_unique<coop::LoopbackTransport>(network),
                           std::make_unique<coop::test::ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());
    coop::CoopSession client(std::move(client_recording),
                             std::make_unique<coop::test::ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(), coop::test::deterministic_random());

    std::string error;
    auto host_config = coop::test::configuration(coop::SessionRole::host);
    host_config.clock_probe_interval = 5ms;
    CHECK(host.start(host_config, error));
    auto client_config = coop::test::configuration(coop::SessionRole::client);
    client_config.clock_probe_interval = 5ms;
    client_config.remote_port = host.bound_port();
    CHECK(client.start(client_config, error));

    clock_state->now += 10ms;
    client.tick(coop::test::player_state(2.0F));
    host.tick(coop::test::player_state(1.0F));
    client.tick(coop::test::player_state(2.0F));
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    // Tick client first so the recorder captures a packet with session
    // identity (session_id != 0, sender_id != 0).
    clock_state->now += 5ms;
    client.tick(coop::test::player_state(2.0F));
    CHECK(client_recorder->delivery_for(coop::PacketType::player_state) ==
          coop::DeliveryClass::unreliable);

    // Host tick: sends a ClockProbe at session_time_ms = 15ms and sets
    // pending_clock_originate_tick_ = 15.
    host.tick(coop::test::player_state(1.0F));

    // Advance well past clock_probe_interval (5ms), well within kMaxRttMs
    // (3000ms). The pending probe stays active (RTT so far = 50ms < 3000ms),
    // so the host *must not* send a second probe.
    clock_state->now += 50ms;
    host.tick(coop::test::player_state(1.0F));

    // Inject a ClockReply whose originate_tick matches the still-pending
    // probe (15).  The header tick (t3) comes from the recorded player_state
    // packet, which was also stamped at session_time_ms = 15.
    std::string inject_error;
    CHECK(client_recorder->inject_from_last(coop::ClockReply{15, 15}, 1000, inject_error));

    // Host receives the injected reply — the estimator must accept it.
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.clock_estimator().offset_ms().has_value());
    CHECK(host.clock_estimator().last_rtt_ms().has_value());
    // The RTT is (t4 - t1) - (t3 - t2) = (65 - 15) - (15 - 15) = 50ms,
    // which exceeds the 5ms probe interval but stays within kMaxRttMs.
    if (host.clock_estimator().last_rtt_ms()) {
        CHECK(*host.clock_estimator().last_rtt_ms() > 5);
        CHECK(*host.clock_estimator().last_rtt_ms() <= coop::kMaxRttMs);
    }
}

void test_player_state_sample_time_is_session_epoch() {
    // Outbound/received PlayerState.sample_time_ms is stamped from the
    // CoopSession epoch (session_time_ms), not a caller-supplied value.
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
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    // Pass a PlayerState with an arbitrary sample_time_ms — the session
    // overwrites it with the epoch-relative session time.
    clock_state->now += 5ms;
    coop::PlayerState ps;
    ps.sample_time_ms = 999999;
    ps.position.x = 42.0F;
    client.tick(ps);

    // Host receives the timestamped state.
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.latest_remote_state().has_value());
    if (host.latest_remote_state()) {
        // sample_time_ms matches the session epoch (15ms = 10ms connect + 5ms),
        // NOT the caller-supplied 999999.
        CHECK(host.latest_remote_state()->sample_time_ms == 15);
        // Other fields are preserved.
        CHECK(host.latest_remote_state()->position.x == 42.0F);
    }
}

void test_session_tick_limit_is_fail_stop() {
    // Advancing the session clock beyond kMaxSessionTickMs makes tick
    // fail-stop: SessionState::failed and a non-empty precise error,
    // rather than remaining connected with failed sends.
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
    CHECK(host.state() == coop::SessionState::connected);
    CHECK(client.state() == coop::SessionState::connected);

    // Jump past the seven-day session tick limit.
    clock_state->now += std::chrono::milliseconds(coop::kMaxSessionTickMs + 1);

    // Tick the client — must fail-stop immediately.
    client.tick(coop::test::player_state(2.0F));
    CHECK(client.state() == coop::SessionState::failed);
    CHECK(!client.last_error().empty());
    CHECK(client.last_error() == "session exceeded the seven-day protocol tick limit");

    // Tick the host — also fails on its own time check.
    host.tick(coop::test::player_state(1.0F));
    CHECK(host.state() == coop::SessionState::failed);
    CHECK(!host.last_error().empty());
    CHECK(host.last_error() == "session exceeded the seven-day protocol tick limit");
}

}  // namespace

int main() {
    test_clock_estimate_staggered_epochs();
    test_no_clock_capability_leaves_estimator_empty();
    test_dropped_unreliable_probe_leaves_estimator_empty();
    test_stop_resets_estimator();
    test_reconnect_resets_estimator();
    test_clock_reply_accepted_after_probe_interval();
    test_player_state_sample_time_is_session_epoch();
    test_session_tick_limit_is_fail_stop();
    if (failures != 0) {
        std::cerr << failures << " session clock test(s) failed\n";
        return 1;
    }
    std::cout << "session clock tests passed\n";
    return 0;
}
