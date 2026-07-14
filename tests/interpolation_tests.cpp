#include "coop/clock_offset_estimator.hpp"
#include "coop/interpolation.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

bool close(float first, float second, float tolerance = 0.0001F) {
    return std::abs(first - second) <= tolerance;
}

coop::PlayerState state(std::uint64_t timestamp, float x) {
    coop::PlayerState value;
    value.sample_time_ms = timestamp;
    value.position.x = x;
    return value;
}

void test_interpolation_and_discrete_state() {
    coop::PlayerInterpolator interpolator({.delay_ms = 100});
    auto first = state(1000, 0.0F);
    first.yaw = 3.0F;
    auto second = state(1100, 10.0F);
    second.yaw = -3.0F;
    CHECK(interpolator.push(second));
    CHECK(interpolator.push(first));

    const auto before = interpolator.sample(1000);
    CHECK(before.has_value());
    if (before) CHECK(close(before->position.x, 0.0F));

    const auto midpoint = interpolator.sample(1150);
    CHECK(midpoint.has_value());
    if (midpoint) {
        CHECK(close(midpoint->position.x, 5.0F));
        CHECK(std::abs(midpoint->yaw) > 3.0F);
    }
}

void test_extrapolation_is_capped() {
    coop::PlayerInterpolator interpolator(
        {.delay_ms = 0, .max_extrapolation_ms = 100, .max_samples = 8});
    auto value = state(1000, 10.0F);
    value.velocity.x = 20.0F;
    interpolator.push(value);
    const auto extrapolated = interpolator.sample(1500);
    CHECK(extrapolated.has_value());
    if (extrapolated) {
        CHECK(close(extrapolated->position.x, 12.0F));
        CHECK(extrapolated->sample_time_ms == 1100);
    }
}

void test_teleport_snaps_without_sweeping() {
    coop::PlayerInterpolator interpolator(
        {.delay_ms = 0, .max_extrapolation_ms = 0, .max_samples = 8, .teleport_distance = 5.0F});
    interpolator.push(state(1000, 0.0F));
    interpolator.push(state(1100, 100.0F));
    const auto before_teleport = interpolator.sample(1050);
    const auto at_teleport = interpolator.sample(1100);
    CHECK(before_teleport.has_value());
    CHECK(at_teleport.has_value());
    if (before_teleport) CHECK(close(before_teleport->position.x, 0.0F));
    if (at_teleport) CHECK(close(at_teleport->position.x, 100.0F));
}

void test_duplicate_and_buffer_bound() {
    coop::PlayerInterpolator interpolator(
        {.delay_ms = 0, .max_extrapolation_ms = 0, .max_samples = 3});
    interpolator.push(state(100, 1.0F));
    interpolator.push(state(200, 2.0F));
    interpolator.push(state(300, 3.0F));
    interpolator.push(state(200, 20.0F));
    CHECK(interpolator.buffered_samples() == 3);
    const auto replacement = interpolator.sample(200);
    CHECK(replacement.has_value());
    if (replacement) CHECK(close(replacement->position.x, 20.0F));
    interpolator.push(state(400, 4.0F));
    CHECK(interpolator.buffered_samples() == 3);
    const auto oldest = interpolator.sample(0);
    CHECK(oldest.has_value());
    if (oldest) CHECK(oldest->sample_time_ms == 200);
    interpolator.reset();
    CHECK(!interpolator.sample(500).has_value());
}

void test_invalid_configuration() {
    bool threw = false;
    try {
        coop::PlayerInterpolator invalid({.max_samples = 1});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_clock_offset_composition_with_interpolator() {
    // Simulate a scenario where the remote peer's clock is ahead of local by
    // +500ms (i.e., remote time = local time + 500).
    coop::ClockOffsetEstimator estimator;
    // t1=100, t2=600, t3=700, t4=200 → offset = ((600-100)+(700-200))/2 = (500+500)/2 = 500
    CHECK(estimator.apply_measurement(100, 600, 700, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 500);

    // Build an interpolator with states in remote time.
    coop::PlayerInterpolator interpolator({.delay_ms = 0, .max_extrapolation_ms = 0, .max_samples = 8});
    auto first = state(900, 0.0F);
    auto second = state(1100, 10.0F);
    CHECK(interpolator.push(first));
    CHECK(interpolator.push(second));

    // To sample the midpoint (remote time 1000, x=5), estimate the
    // corresponding local render time via the clock estimator:
    //   remote = local + offset ⇒ local = remote - offset = 1000 - 500 = 500.
    const auto midpoint_remote = estimator.estimate_remote_ms(500);
    CHECK(midpoint_remote.has_value());
    CHECK(*midpoint_remote == 1000);

    const auto result = interpolator.sample(*midpoint_remote);
    CHECK(result.has_value());
    if (result) {
        CHECK(close(result->position.x, 5.0F));
        CHECK(result->sample_time_ms == 1000);
    }

    // Test at the exact first sample time (remote 900, x=0).
    const auto early_local = 900 - 500;  // local = remote - offset = 400
    const auto early_remote = estimator.estimate_remote_ms(static_cast<std::uint64_t>(early_local));
    CHECK(early_remote.has_value());
    CHECK(*early_remote == 900);
    const auto at_first = interpolator.sample(*early_remote);
    CHECK(at_first.has_value());
    if (at_first) CHECK(close(at_first->position.x, 0.0F));

    // Test at the exact second sample time (remote 1100, x=10).
    const auto late_local = 1100 - 500;  // local = 600
    const auto late_remote = estimator.estimate_remote_ms(static_cast<std::uint64_t>(late_local));
    CHECK(late_remote.has_value());
    CHECK(*late_remote == 1100);
    const auto at_second = interpolator.sample(*late_remote);
    CHECK(at_second.has_value());
    if (at_second) CHECK(close(at_second->position.x, 10.0F));
}

}  // namespace

int main() {
    test_interpolation_and_discrete_state();
    test_extrapolation_is_capped();
    test_teleport_snaps_without_sweeping();
    test_duplicate_and_buffer_bound();
    test_invalid_configuration();
    test_clock_offset_composition_with_interpolator();
    if (failures != 0) {
        std::cerr << failures << " interpolation test(s) failed\n";
        return 1;
    }
    std::cout << "interpolation tests passed\n";
    return 0;
}
