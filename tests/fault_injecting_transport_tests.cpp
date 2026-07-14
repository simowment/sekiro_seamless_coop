#include "coop/delivery.hpp"
#include "coop/fault_injecting_transport.hpp"
#include "coop/loopback_transport.hpp"
#include "test_support.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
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

std::vector<std::byte> bytes(std::initializer_list<unsigned int> values) {
    std::vector<std::byte> result;
    result.reserve(values.size());
    for (const auto value : values) result.push_back(static_cast<std::byte>(value));
    return result;
}

class LifecycleProbeTransport final : public coop::ITransport {
public:
    explicit LifecycleProbeTransport(std::shared_ptr<coop::LoopbackNetwork> network)
        : inner_(std::move(network)) {}

    bool open(std::uint16_t local_port, std::string& error) override {
        return inner_.open(local_port, error);
    }
    void close() noexcept override { inner_.close(); }
    bool send_to(const coop::Endpoint& endpoint, coop::DeliveryClass delivery,
                 std::span<const std::byte> payload, std::string& error) override {
        return inner_.send_to(endpoint, delivery, payload, error);
    }
    std::optional<coop::Datagram> receive(std::string& error) override {
        return inner_.receive(error);
    }
    bool canonicalize(const coop::Endpoint& endpoint, coop::Endpoint& canonical,
                      std::string& error) override {
        return inner_.canonicalize(endpoint, canonical, error);
    }
    bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept override {
        flush_timeout_ = timeout;
        error = flush_error_;
        return flush_result_;
    }
    void disconnect_peer() noexcept override { ++disconnects_; }
    bool take_peer_disconnect() noexcept override {
        ++disconnect_checks_;
        return std::exchange(disconnect_pending_, false);
    }
    [[nodiscard]] bool is_open() const noexcept override { return inner_.is_open(); }
    [[nodiscard]] std::uint16_t local_port() const noexcept override {
        return inner_.local_port();
    }
    [[nodiscard]] bool supports(coop::DeliveryClass delivery) const noexcept override {
        return inner_.supports(delivery);
    }
    [[nodiscard]] std::chrono::milliseconds flush_timeout() const noexcept {
        return flush_timeout_;
    }
    [[nodiscard]] std::uint64_t disconnects() const noexcept { return disconnects_; }
    [[nodiscard]] std::uint64_t disconnect_checks() const noexcept {
        return disconnect_checks_;
    }
    void fail_flush(std::string error) {
        flush_result_ = false;
        flush_error_ = std::move(error);
    }
    void signal_peer_disconnect() noexcept { disconnect_pending_ = true; }

private:
    coop::LoopbackTransport inner_;
    std::chrono::milliseconds flush_timeout_{};
    std::string flush_error_;
    std::uint64_t disconnects_{};
    std::uint64_t disconnect_checks_{};
    bool flush_result_{true};
    bool disconnect_pending_{};
};

class Harness {
public:
    explicit Harness(coop::FaultInjectionConfig config)
        : network_(std::make_shared<coop::LoopbackNetwork>()),
          clock_state_(std::make_shared<coop::test::ManualClockState>()),
          impaired_(std::make_unique<coop::LoopbackTransport>(network_),
                    std::make_unique<coop::test::ManualClock>(clock_state_), config),
          receiver_(network_) {
        std::string error;
        if (!impaired_.open(42'000, error)) throw std::runtime_error(error);
        if (!receiver_.open(42'001, error)) throw std::runtime_error(error);
    }

    bool send(std::span<const std::byte> payload,
              coop::DeliveryClass delivery = coop::DeliveryClass::unreliable) {
        std::string error;
        const bool result = impaired_.send_to({"loopback", receiver_.local_port()}, delivery,
                                              payload, error);
        CHECK(result);
        CHECK(error.empty());
        return result;
    }

    void advance(std::chrono::milliseconds duration) { clock_state_->now += duration; }
    void set_time(coop::IClock::TimePoint time) { clock_state_->now = time; }

    void reopen() {
        std::string error;
        CHECK(impaired_.open(42'000, error));
        CHECK(error.empty());
    }

    void pump() {
        std::string error;
        const auto inbound = impaired_.receive(error);
        CHECK(!inbound.has_value());
        CHECK(error.empty());
    }

    std::optional<coop::Datagram> receive() {
        std::string error;
        auto datagram = receiver_.receive(error);
        CHECK(error.empty());
        return datagram;
    }

    std::vector<std::vector<std::byte>> drain() {
        std::vector<std::vector<std::byte>> result;
        while (auto datagram = receive()) result.push_back(std::move(datagram->bytes));
        return result;
    }

    [[nodiscard]] coop::FaultInjectingTransport& impaired() noexcept { return impaired_; }

private:
    std::shared_ptr<coop::LoopbackNetwork> network_;
    std::shared_ptr<coop::test::ManualClockState> clock_state_;
    coop::FaultInjectingTransport impaired_;
    coop::LoopbackTransport receiver_;
};

bool rejects(coop::FaultInjectionConfig config) {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto state = std::make_shared<coop::test::ManualClockState>();
    try {
        coop::FaultInjectingTransport transport(
            std::make_unique<coop::LoopbackTransport>(network),
            std::make_unique<coop::test::ManualClock>(state), config);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void test_lifecycle_hooks_are_forwarded() {
    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto clock = std::make_shared<coop::test::ManualClockState>();
    auto probe = std::make_unique<LifecycleProbeTransport>(network);
    auto* observed = probe.get();
    coop::FaultInjectionConfig config;
    config.fixed_latency = 1s;
    coop::FaultInjectingTransport transport(
        std::move(probe), std::make_unique<coop::test::ManualClock>(clock), config);

    std::string error;
    CHECK(transport.open(41'999, error));
    CHECK(transport.send_to({"loopback", 42'000}, coop::DeliveryClass::unreliable,
                            bytes({1, 2, 3}), error));
    CHECK(transport.queued_datagrams() == 1);
    observed->fail_flush("probe flush failed");
    CHECK(!transport.flush(37ms, error));
    CHECK(observed->flush_timeout() == 37ms);
    CHECK(error == "probe flush failed");
    transport.disconnect_peer();
    CHECK(observed->disconnects() == 1);
    CHECK(transport.queued_datagrams() == 0);
    CHECK(transport.is_open());
    CHECK(!transport.take_peer_disconnect());
    observed->signal_peer_disconnect();
    CHECK(transport.take_peer_disconnect());
    CHECK(!transport.take_peer_disconnect());
    CHECK(observed->disconnect_checks() == 3);
}

void test_configuration_validation() {
    using Probability = double coop::FaultInjectionConfig::*;
    constexpr std::array<Probability, 4> probabilities{
        &coop::FaultInjectionConfig::loss_probability,
        &coop::FaultInjectionConfig::duplication_probability,
        &coop::FaultInjectionConfig::corruption_probability,
        &coop::FaultInjectionConfig::reordering_probability,
    };
    for (const auto member : probabilities) {
        coop::FaultInjectionConfig config;
        config.*member = -0.01;
        CHECK(rejects(config));
        config.*member = 1.01;
        CHECK(rejects(config));
        config.*member = std::numeric_limits<double>::quiet_NaN();
        CHECK(rejects(config));
    }

    using Duration = std::chrono::milliseconds coop::FaultInjectionConfig::*;
    constexpr std::array<Duration, 3> durations{
        &coop::FaultInjectionConfig::fixed_latency,
        &coop::FaultInjectionConfig::jitter,
        &coop::FaultInjectionConfig::reordering_delay,
    };
    for (const auto member : durations) {
        coop::FaultInjectionConfig config;
        config.*member = -1ms;
        CHECK(rejects(config));
    }

    coop::FaultInjectionConfig config;
    config.fixed_latency = std::chrono::duration_cast<std::chrono::milliseconds>(
        coop::kMaxFaultInjectionDelay);
    config.jitter = 1ms;
    CHECK(rejects(config));
    config = {};
    config.max_queued_datagrams = 0;
    CHECK(rejects(config));
    config.max_queued_datagrams = coop::kMaxFaultInjectionQueuedDatagrams + 1;
    CHECK(rejects(config));

    auto network = std::make_shared<coop::LoopbackNetwork>();
    auto state = std::make_shared<coop::test::ManualClockState>();
    bool rejected_null_inner = false;
    try {
        coop::FaultInjectingTransport transport(
            nullptr, std::make_unique<coop::test::ManualClock>(state));
    } catch (const std::invalid_argument&) {
        rejected_null_inner = true;
    }
    CHECK(rejected_null_inner);

    bool rejected_null_clock = false;
    try {
        coop::FaultInjectingTransport transport(
            std::make_unique<coop::LoopbackTransport>(network), nullptr);
    } catch (const std::invalid_argument&) {
        rejected_null_clock = true;
    }
    CHECK(rejected_null_clock);
}

void test_fixed_latency_delivery() {
    coop::FaultInjectionConfig config;
    config.fixed_latency = 10ms;
    Harness harness(config);
    const auto payload = bytes({1, 2, 3, 4});

    CHECK(harness.send(payload));
    CHECK(harness.impaired().queued_datagrams() == 1);
    CHECK(!harness.receive().has_value());
    harness.advance(9ms);
    harness.pump();
    CHECK(!harness.receive().has_value());
    harness.advance(1ms);
    harness.pump();
    const auto delivered = harness.receive();
    CHECK(delivered.has_value());
    if (delivered) {
        CHECK(delivered->bytes == payload);
        CHECK(delivered->delivery == coop::DeliveryClass::unreliable);
    }
    CHECK(harness.impaired().queued_datagrams() == 0);
    CHECK(harness.impaired().stats().delivered_datagrams == 1);
}

void test_drop_duplication_and_corruption() {
    coop::FaultInjectionConfig drop_config;
    drop_config.loss_probability = 1.0;
    Harness drop(drop_config);
    CHECK(drop.send(bytes({10})));
    CHECK(!drop.receive().has_value());
    CHECK(drop.impaired().stats().dropped_datagrams == 1);

    coop::FaultInjectionConfig duplicate_config;
    duplicate_config.duplication_probability = 1.0;
    Harness duplicate(duplicate_config);
    const auto duplicated_payload = bytes({20, 21});
    CHECK(duplicate.send(duplicated_payload));
    const auto duplicate_output = duplicate.drain();
    CHECK(duplicate_output.size() == 2);
    if (duplicate_output.size() == 2) {
        CHECK(duplicate_output[0] == duplicated_payload);
        CHECK(duplicate_output[1] == duplicated_payload);
    }
    CHECK(duplicate.impaired().stats().duplicated_datagrams == 1);

    coop::FaultInjectionConfig corrupt_config;
    corrupt_config.seed = 77;
    corrupt_config.corruption_probability = 1.0;
    Harness corrupt(corrupt_config);
    auto original = bytes({30, 31, 32, 33});
    const auto untouched = original;
    CHECK(corrupt.send(original));
    CHECK(original == untouched);
    const auto corrupted = corrupt.receive();
    CHECK(corrupted.has_value());
    if (corrupted) {
        CHECK(corrupted->bytes.size() == original.size());
        std::size_t differing_bytes = 0;
        unsigned int changed_bits = 0;
        for (std::size_t index = 0; index < original.size(); ++index) {
            const auto difference = std::to_integer<unsigned int>(original[index] ^ corrupted->bytes[index]);
            if (difference != 0) {
                ++differing_bytes;
                changed_bits = difference;
            }
        }
        CHECK(differing_bytes == 1);
        CHECK(changed_bits != 0 && (changed_bits & (changed_bits - 1U)) == 0);
    }
    CHECK(corrupt.impaired().stats().corrupted_datagrams == 1);
}

void test_reliable_delivery_bypasses_impairment() {
    coop::FaultInjectionConfig config;
    config.loss_probability = 1.0;
    config.duplication_probability = 1.0;
    config.corruption_probability = 1.0;
    config.reordering_probability = 1.0;
    config.fixed_latency = 100ms;
    config.jitter = 100ms;
    config.reordering_delay = 100ms;
    Harness harness(config);
    const auto payload = bytes({90, 91, 92});

    CHECK(harness.impaired().supports(coop::DeliveryClass::reliable_ordered));
    CHECK(harness.impaired().supports(coop::DeliveryClass::unreliable));
    CHECK(!harness.impaired().supports(coop::DeliveryClass::unknown));
    CHECK(harness.send(payload, coop::DeliveryClass::reliable_ordered));
    CHECK(harness.impaired().queued_datagrams() == 0);
    const auto delivered = harness.receive();
    CHECK(delivered.has_value());
    if (delivered) {
        CHECK(delivered->bytes == payload);
        CHECK(delivered->delivery == coop::DeliveryClass::reliable_ordered);
    }
    CHECK(harness.impaired().stats().dropped_datagrams == 0);
    CHECK(harness.impaired().stats().duplicated_datagrams == 0);
    CHECK(harness.impaired().stats().corrupted_datagrams == 0);
    CHECK(harness.impaired().stats().reordered_datagrams == 0);
}

void test_reordering() {
    coop::FaultInjectionConfig config;
    config.reordering_probability = 1.0;
    config.fixed_latency = 10ms;
    config.reordering_delay = 10ms;
    Harness harness(config);

    CHECK(harness.send(bytes({1})));
    CHECK(harness.send(bytes({2})));
    harness.advance(10ms);
    harness.pump();
    const auto second = harness.receive();
    CHECK(second.has_value());
    if (second) CHECK(second->bytes == bytes({2}));
    CHECK(!harness.receive().has_value());
    harness.advance(10ms);
    harness.pump();
    const auto first = harness.receive();
    CHECK(first.has_value());
    if (first) CHECK(first->bytes == bytes({1}));
    CHECK(harness.impaired().stats().reordered_datagrams == 1);
}

void test_seeded_jitter_is_deterministic() {
    coop::FaultInjectionConfig config;
    config.seed = 0x5EED;
    config.fixed_latency = 10ms;
    config.jitter = 10ms;
    Harness first(config);
    Harness second(config);
    auto different_config = config;
    different_config.seed += 1;
    Harness different(different_config);

    const auto send_sequence = [](Harness& harness) {
        for (unsigned int value = 0; value < 12; ++value) {
            CHECK(harness.send(bytes({value})));
        }
    };
    const auto capture_trace = [](Harness& harness) {
        std::vector<std::vector<std::vector<std::byte>>> trace;
        for (int step = 0; step < 5; ++step) {
            harness.advance(5ms);
            harness.pump();
            trace.push_back(harness.drain());
        }
        return trace;
    };

    send_sequence(first);
    send_sequence(second);
    send_sequence(different);
    const auto first_trace = capture_trace(first);
    const auto second_trace = capture_trace(second);
    const auto different_trace = capture_trace(different);
    CHECK(first_trace == second_trace);
    CHECK(first_trace != different_trace);

    std::size_t delivery_batches = 0;
    std::size_t delivered = 0;
    for (const auto& batch : first_trace) {
        if (!batch.empty()) ++delivery_batches;
        delivered += batch.size();
    }
    CHECK(delivered == 12);
    CHECK(delivery_batches >= 2);
    CHECK(first.impaired().stats() == second.impaired().stats());

    first.set_time({});
    first.reopen();
    send_sequence(first);
    CHECK(capture_trace(first) == first_trace);
    CHECK(first.impaired().stats() == second.impaired().stats());
}

void test_queue_bound_drops_excess() {
    coop::FaultInjectionConfig config;
    config.fixed_latency = 50ms;
    config.max_queued_datagrams = 2;
    Harness harness(config);
    CHECK(harness.send(bytes({1})));
    CHECK(harness.send(bytes({2})));
    CHECK(harness.send(bytes({3})));
    CHECK(harness.impaired().queued_datagrams() == 2);
    CHECK(harness.impaired().stats().queue_overflow_drops == 1);

    harness.advance(50ms);
    harness.pump();
    const auto output = harness.drain();
    CHECK(output.size() == 2);
    if (output.size() == 2) {
        CHECK(output[0] == bytes({1}));
        CHECK(output[1] == bytes({2}));
    }
    CHECK(harness.impaired().queued_datagrams() == 0);

    auto duplicate_config = config;
    duplicate_config.max_queued_datagrams = 1;
    duplicate_config.duplication_probability = 1.0;
    Harness duplicate(duplicate_config);
    CHECK(duplicate.send(bytes({9})));
    CHECK(duplicate.impaired().queued_datagrams() == 1);
    CHECK(duplicate.impaired().stats().duplicated_datagrams == 0);
    CHECK(duplicate.impaired().stats().queue_overflow_drops == 1);
}

void test_clock_saturates_at_time_point_maximum() {
    coop::FaultInjectionConfig config;
    config.fixed_latency = 10ms;
    Harness harness(config);
    harness.set_time(coop::IClock::TimePoint::max() - 5ms);
    CHECK(harness.send(bytes({42})));
    CHECK(harness.impaired().queued_datagrams() == 1);
    harness.set_time(coop::IClock::TimePoint::max() - 1ms);
    harness.pump();
    CHECK(!harness.receive().has_value());
    harness.set_time(coop::IClock::TimePoint::max());
    harness.pump();
    const auto delivered = harness.receive();
    CHECK(delivered.has_value());
    if (delivered) CHECK(delivered->bytes == bytes({42}));
}

void test_mixed_faults_repeat_with_same_seed() {
    coop::FaultInjectionConfig config;
    config.seed = 12'345;
    config.loss_probability = 0.2;
    config.duplication_probability = 0.35;
    config.corruption_probability = 0.4;
    config.reordering_probability = 0.3;
    config.fixed_latency = 15ms;
    config.jitter = 10ms;
    config.reordering_delay = 15ms;
    config.max_queued_datagrams = 64;
    Harness first(config);
    Harness second(config);

    for (unsigned int value = 0; value < 24; ++value) {
        const auto payload = bytes({value, value + 1U, value + 2U});
        CHECK(first.send(payload));
        CHECK(second.send(payload));
    }
    first.advance(50ms);
    second.advance(50ms);
    first.pump();
    second.pump();
    CHECK(first.drain() == second.drain());
    CHECK(first.impaired().stats() == second.impaired().stats());
    CHECK(first.impaired().stats().submitted_datagrams == 24);
    CHECK(first.impaired().stats().dropped_datagrams > 0);
    CHECK(first.impaired().stats().duplicated_datagrams > 0);
    CHECK(first.impaired().stats().corrupted_datagrams > 0);
    CHECK(first.impaired().stats().reordered_datagrams > 0);
}

}  // namespace

int main() {
    test_configuration_validation();
    test_lifecycle_hooks_are_forwarded();
    test_fixed_latency_delivery();
    test_drop_duplication_and_corruption();
    test_reliable_delivery_bypasses_impairment();
    test_reordering();
    test_seeded_jitter_is_deterministic();
    test_queue_bound_drops_excess();
    test_clock_saturates_at_time_point_maximum();
    test_mixed_faults_repeat_with_same_seed();
    if (failures != 0) {
        std::cerr << failures << " fault injection transport test(s) failed\n";
        return 1;
    }
    std::cout << "fault injection transport tests passed\n";
    return 0;
}
