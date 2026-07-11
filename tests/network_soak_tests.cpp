#include "coop/clock.hpp"
#include "coop/fault_injecting_transport.hpp"
#include "coop/logger.hpp"
#include "coop/loopback_transport.hpp"
#include "coop/random.hpp"
#include "coop/session.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <string>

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
    explicit DeterministicRandomSource(std::uint8_t seed) : next_(seed == 0 ? 1 : seed) {}

    bool fill(std::span<std::byte> destination, std::string& error) noexcept override {
        error.clear();
        for (auto& value : destination) {
            value = static_cast<std::byte>(next_++);
            if (next_ == 0) next_ = 1;
        }
        return true;
    }

private:
    std::uint8_t next_;
};

struct SoakSummary {
    coop::SessionState host_state{};
    coop::SessionState client_state{};
    std::uint64_t host_samples{};
    std::uint64_t client_samples{};
    std::uint64_t host_malformed{};
    std::uint64_t client_malformed{};
    std::uint64_t host_reconnects{};
    std::uint64_t client_reconnects{};
    coop::FaultInjectionStats host_faults;
    coop::FaultInjectionStats client_faults;
    std::size_t maximum_host_queue{};
    std::size_t maximum_client_queue{};
    std::uint64_t host_snapshot_age_ms{};
    std::uint64_t client_snapshot_age_ms{};
    std::uint64_t loopback_drops{};

    bool operator==(const SoakSummary&) const = default;
};

coop::FaultInjectionConfig fault_config(std::uint64_t seed) {
    coop::FaultInjectionConfig config;
    config.seed = seed;
    config.loss_probability = 0.02;
    config.duplication_probability = 0.005;
    config.reordering_probability = 0.01;
    config.fixed_latency = 50ms;
    config.jitter = 50ms;
    config.reordering_delay = 50ms;
    config.max_queued_datagrams = 512;
    return config;
}

coop::SessionConfig session_config(coop::SessionRole role) {
    coop::SessionConfig config;
    config.role = role;
    config.remote_host = "loopback";
    config.display_name = role == coop::SessionRole::host ? "Host" : "Guest";
    config.hello_interval = 100ms;
    config.state_interval = 33ms;
    config.heartbeat_interval = 500ms;
    config.peer_timeout = 3000ms;
    config.reconnect_grace = 5000ms;
    return config;
}

coop::PlayerState player_state(std::uint64_t now_ms, bool host) {
    coop::PlayerState state;
    state.sample_time_ms = now_ms;
    const auto cycle = static_cast<float>(now_ms % 10'000U) / 1000.0F;
    state.position = {host ? cycle : -cycle, 0.0F, host ? 1.0F : -1.0F};
    state.yaw = host ? 0.5F : -0.5F;
    state.velocity = {host ? 1.0F : -1.0F, 0.0F, 0.0F};
    return state;
}

SoakSummary run_soak() {
    constexpr std::uint64_t duration_ms = 30ULL * 60ULL * 1000ULL;
    constexpr std::uint64_t step_ms = 10;

    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock_state = std::make_shared<ClockState>();

    auto host_loopback = std::make_unique<coop::LoopbackTransport>(network);
    auto* host_loopback_view = host_loopback.get();
    auto host_fault = std::make_unique<coop::FaultInjectingTransport>(
        std::move(host_loopback), std::make_unique<ManualClock>(clock_state), fault_config(0xA11CE));
    auto* host_fault_view = host_fault.get();
    coop::CoopSession host(std::move(host_fault), std::make_unique<ManualClock>(clock_state),
                           std::make_unique<coop::NullLogger>(),
                           std::make_unique<DeterministicRandomSource>(std::uint8_t{1}));

    auto client_loopback = std::make_unique<coop::LoopbackTransport>(network);
    auto* client_loopback_view = client_loopback.get();
    auto client_fault = std::make_unique<coop::FaultInjectingTransport>(
        std::move(client_loopback), std::make_unique<ManualClock>(clock_state), fault_config(0xB0B));
    auto* client_fault_view = client_fault.get();
    coop::CoopSession client(std::move(client_fault), std::make_unique<ManualClock>(clock_state),
                             std::make_unique<coop::NullLogger>(),
                             std::make_unique<DeterministicRandomSource>(std::uint8_t{33}));

    std::string error;
    auto host_configuration = session_config(coop::SessionRole::host);
    CHECK(host.start(host_configuration, error));
    auto client_configuration = session_config(coop::SessionRole::client);
    client_configuration.remote_port = host.bound_port();
    CHECK(client.start(client_configuration, error));

    std::size_t maximum_host_queue = 0;
    std::size_t maximum_client_queue = 0;
    bool connected_once = false;
    for (std::uint64_t now_ms = step_ms; now_ms <= duration_ms; now_ms += step_ms) {
        clock_state->now += std::chrono::milliseconds(step_ms);
        if (((now_ms / step_ms) & 1U) == 0) {
            host.tick(player_state(now_ms, true));
            client.tick(player_state(now_ms, false));
        } else {
            client.tick(player_state(now_ms, false));
            host.tick(player_state(now_ms, true));
        }
        maximum_host_queue = std::max(maximum_host_queue, host_fault_view->queued_datagrams());
        maximum_client_queue = std::max(maximum_client_queue, client_fault_view->queued_datagrams());
        connected_once = connected_once ||
                         (host.state() == coop::SessionState::connected &&
                          client.state() == coop::SessionState::connected);
        if (host.state() == coop::SessionState::failed ||
            client.state() == coop::SessionState::failed) {
            break;
        }
    }
    CHECK(connected_once);

    SoakSummary summary;
    summary.host_state = host.state();
    summary.client_state = client.state();
    summary.host_samples = host.stats().remote_state_samples;
    summary.client_samples = client.stats().remote_state_samples;
    summary.host_malformed = host.stats().malformed_packets;
    summary.client_malformed = client.stats().malformed_packets;
    summary.host_reconnects = host.stats().reconnects;
    summary.client_reconnects = client.stats().reconnects;
    summary.host_faults = host_fault_view->stats();
    summary.client_faults = client_fault_view->stats();
    summary.maximum_host_queue = maximum_host_queue;
    summary.maximum_client_queue = maximum_client_queue;
    if (host.latest_remote_state()) {
        summary.host_snapshot_age_ms = duration_ms - host.latest_remote_state()->sample_time_ms;
    } else {
        summary.host_snapshot_age_ms = duration_ms;
    }
    if (client.latest_remote_state()) {
        summary.client_snapshot_age_ms = duration_ms - client.latest_remote_state()->sample_time_ms;
    } else {
        summary.client_snapshot_age_ms = duration_ms;
    }
    summary.loopback_drops =
        host_loopback_view->dropped_datagrams() + client_loopback_view->dropped_datagrams();
    return summary;
}

void test_thirty_minute_fault_soak() {
    const auto first = run_soak();
    const auto second = run_soak();
    CHECK(first == second);
    CHECK(first.host_state == coop::SessionState::connected);
    CHECK(first.client_state == coop::SessionState::connected);
    CHECK(first.host_samples > 30'000);
    CHECK(first.client_samples > 30'000);
    CHECK(first.host_malformed == 0);
    CHECK(first.client_malformed == 0);
    CHECK(first.host_snapshot_age_ms < 1000);
    CHECK(first.client_snapshot_age_ms < 1000);
    CHECK(first.maximum_host_queue <= 512);
    CHECK(first.maximum_client_queue <= 512);
    CHECK(first.loopback_drops == 0);
    CHECK(first.host_faults.dropped_datagrams > 0);
    CHECK(first.client_faults.dropped_datagrams > 0);
}

}  // namespace

int main() {
    test_thirty_minute_fault_soak();
    if (failures != 0) {
        std::cerr << failures << " network soak test(s) failed\n";
        return 1;
    }
    std::cout << "30-minute simulated network soak passed\n";
    return 0;
}
