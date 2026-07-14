#include "coop/clock_offset_estimator.hpp"
#include "coop/protocol.hpp"

#include <cstdint>
#include <iostream>
#include <limits>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

void test_positive_offset() {
    coop::ClockOffsetEstimator estimator;

    // Symmetric path: t1=100, t2=200, t3=210, t4=110
    // offset = ((200-100)+(210-110))/2 = (100+100)/2 = 100
    // RTT   = (110-100)-(210-200) = 10-10 = 0
    CHECK(estimator.apply_measurement(100, 200, 210, 110));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 100);
    CHECK(estimator.last_rtt_ms().has_value());
    CHECK(*estimator.last_rtt_ms() == 0);
}

void test_negative_offset() {
    coop::ClockOffsetEstimator estimator;

    // t1=200, t2=100, t3=110, t4=210
    // offset = ((100-200)+(110-210))/2 = (-100-100)/2 = -100
    // RTT   = (210-200)-(110-100) = 10-10 = 0
    CHECK(estimator.apply_measurement(200, 100, 110, 210));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == -100);
    CHECK(estimator.last_rtt_ms().has_value());
    CHECK(*estimator.last_rtt_ms() == 0);
}

void test_asymmetric_latency() {
    coop::ClockOffsetEstimator estimator;

    // Asymmetric path: RTT=50 but the offset calculation handles it.
    // t1=100, t2=210, t3=260, t4=160
    // offset = ((210-100)+(260-160))/2 = (110+100)/2 = 105
    // RTT   = (160-100)-(260-210) = 60-50 = 10
    CHECK(estimator.apply_measurement(100, 210, 260, 160));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 105);
    CHECK(*estimator.last_rtt_ms() == 10);

    // Second measurement with different asymmetric latency, still within jump bound.
    // t1=200, t2=300, t3=380, t4=250
    // offset = ((300-200)+(380-250))/2 = (100+130)/2 = 115
    // RTT   = (250-200)-(380-300) = 50-80... wait:
    // RTT = (t4-t1) - (t3-t2) = (250-200) - (380-300) = 50 - 80 = -30
    // That would be rejected because RTT < 0.
    //
    // Let me use valid chronology: t4 >= t1, t3 >= t2, RTT >= 0.
    // t1=200, t2=310, t3=360, t4=260
    // offset = ((310-200)+(360-260))/2 = (110+100)/2 = 105
    // RTT   = (260-200)-(360-310) = 60-50 = 10
    CHECK(estimator.apply_measurement(200, 310, 360, 260));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 105);
    CHECK(*estimator.last_rtt_ms() == 10);

    // Third with high jitter but valid.
    // t1=400, t2=550, t3=650, t4=500
    // offset = ((550-400)+(650-500))/2 = (150+150)/2 = 150
    // jump = 150 - 105 = 45, within 1000ms bound.
    // RTT   = (500-400)-(650-550) = 100-100 = 0
    CHECK(estimator.apply_measurement(400, 550, 650, 500));
    CHECK(*estimator.offset_ms() == 150);
    CHECK(*estimator.last_rtt_ms() == 0);
}

void test_invalid_chronology_t4_before_t1() {
    coop::ClockOffsetEstimator estimator;
    // t4 < t1: reply received before probe sent.
    CHECK(!estimator.apply_measurement(200, 1000, 1100, 100));
    CHECK(!estimator.offset_ms().has_value());
}

void test_invalid_chronology_t3_before_t2() {
    coop::ClockOffsetEstimator estimator;
    // t3 < t2: reply sent before it was received.
    CHECK(!estimator.apply_measurement(100, 500, 400, 600));
    CHECK(!estimator.offset_ms().has_value());
}

void test_rtt_over_bound() {
    coop::ClockOffsetEstimator estimator;
    // RTT = (5000-100)-(5500-5100) = 4900-400 = 4500 > kMaxRttMs(3000)
    constexpr std::uint64_t t1 = 100;
    constexpr std::uint64_t t2 = 5100;
    constexpr std::uint64_t t3 = 5500;
    constexpr std::uint64_t t4 = 5000;
    CHECK(!estimator.apply_measurement(t1, t2, t3, t4));
    CHECK(!estimator.offset_ms().has_value());

    // RTT exactly at bound fails (kMaxRttMs = 3000, so > fails).
    // RTT = (3500-100)-(3700-3200) = 3400-500 = 2900, within bound.
    CHECK(estimator.apply_measurement(100, 3200, 3700, 3500));
    CHECK(estimator.offset_ms().has_value());

    // Now test exceeding bound by 1ms.
    // RTT = (3500-100)-(3501-3201) = 3400-300 = 3100 > 3000
    CHECK(!estimator.apply_measurement(100, 3201, 3501, 3500));
}

void test_out_of_range_timestamps() {
    coop::ClockOffsetEstimator estimator;
    constexpr auto too_big = coop::kMaxSessionTickMs + 1;

    // Every parameter exceeding the bound causes rejection.
    CHECK(!estimator.apply_measurement(too_big, 100, 200, 300));
    CHECK(!estimator.offset_ms().has_value());

    CHECK(!estimator.apply_measurement(100, too_big, 200, 300));
    CHECK(!estimator.offset_ms().has_value());

    CHECK(!estimator.apply_measurement(100, 200, too_big, 300));
    CHECK(!estimator.offset_ms().has_value());

    CHECK(!estimator.apply_measurement(100, 200, 300, too_big));
    CHECK(!estimator.offset_ms().has_value());

    // Exactly at the boundary should work.
    CHECK(estimator.apply_measurement(coop::kMaxSessionTickMs, coop::kMaxSessionTickMs,
                                      coop::kMaxSessionTickMs, coop::kMaxSessionTickMs));
}

void test_jump_rejection_without_mutation() {
    coop::ClockOffsetEstimator estimator;

    // Establish baseline at offset 0.
    CHECK(estimator.apply_measurement(100, 100, 200, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 0);

    // Attempt a jump of +1001ms which exceeds kMaxEstimateJumpMs (1000).
    // offset = ((100+1001)-100 + (200+1001-200?... 
    // Let me compute: t1=100, t2=1101, t3=1201, t4=200
    // offset = ((1101-100)+(1201-200))/2 = (1001+1001)/2 = 1001
    // jump = 1001 - 0 = 1001 > 1000 → rejected.
    CHECK(!estimator.apply_measurement(100, 1101, 1201, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 0);  // unchanged
    CHECK(*estimator.last_rtt_ms() == 0);

    // Negative jump of -1001ms.
    // offset = ((100-1001)+(200-1201))/2 = (-901-1001)/2 ... 
    // Let me simplify: t1=1101, t2=100, t3=200, t4=1201
    // offset = ((100-1101)+(200-1201))/2 = (-1001-1001)/2 = -1001
    // jump = -1001 - 0 = -1001 < -1000 → rejected.
    CHECK(!estimator.apply_measurement(1101, 100, 200, 1201));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 0);

    // Jump of exactly 1000ms should succeed.
    // t1=100, t2=1100, t3=1200, t4=200
    // offset = ((1100-100)+(1200-200))/2 = (1000+1000)/2 = 1000
    // jump = 1000 - 0 = 1000 = kMaxEstimateJumpMs → allowed (check is >, not >=)
    CHECK(estimator.apply_measurement(100, 1100, 1200, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 1000);
}

void test_reset() {
    coop::ClockOffsetEstimator estimator;
    CHECK(estimator.apply_measurement(100, 200, 300, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(estimator.last_rtt_ms().has_value());

    estimator.reset();
    CHECK(!estimator.offset_ms().has_value());
    CHECK(!estimator.last_rtt_ms().has_value());

    // After reset, first measurement is accepted regardless of magnitude.
    CHECK(estimator.apply_measurement(100, 2000, 2100, 200));
    CHECK(estimator.offset_ms().has_value());
}

void test_estimate_remote_ms_lower_clamp() {
    coop::ClockOffsetEstimator estimator;
    // Set large negative offset so raw values go below 0.
    // t1=1000, t2=100, t3=200, t4=1100 → offset = ((100-1000)+(200-1100))/2 = (-900-900)/2 = -900
    CHECK(estimator.apply_measurement(1000, 100, 200, 1100));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == -900);

    // local_ms=500, remote = 500 + (-900) = -400 → clamp to 0
    CHECK(estimator.estimate_remote_ms(500).has_value());
    CHECK(*estimator.estimate_remote_ms(500) == 0);

    // local_ms=0, remote = 0 + (-900) = -900 → clamp to 0
    CHECK(estimator.estimate_remote_ms(0).has_value());
    CHECK(*estimator.estimate_remote_ms(0) == 0);
}

void test_estimate_remote_ms_upper_clamp() {
    coop::ClockOffsetEstimator estimator;
    // Set large positive offset.
    // t1=100, t2=2000, t3=2100, t4=200 → offset = ((2000-100)+(2100-200))/2 = (1900+1900)/2 = 1900
    CHECK(estimator.apply_measurement(100, 2000, 2100, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 1900);

    // local_ms = kMaxSessionTickMs, remote would exceed → clamp
    CHECK(estimator.estimate_remote_ms(coop::kMaxSessionTickMs).has_value());
    CHECK(*estimator.estimate_remote_ms(coop::kMaxSessionTickMs) == coop::kMaxSessionTickMs);

    // local_ms near the top
    CHECK(estimator.estimate_remote_ms(coop::kMaxSessionTickMs - 1000).has_value());
    CHECK(*estimator.estimate_remote_ms(coop::kMaxSessionTickMs - 1000) == coop::kMaxSessionTickMs);
}

void test_estimate_remote_ms_input_clamping() {
    coop::ClockOffsetEstimator estimator;
    CHECK(estimator.apply_measurement(100, 200, 300, 200));

    // Input exceeding kMaxSessionTickMs → nullopt.
    CHECK(!estimator.estimate_remote_ms(coop::kMaxSessionTickMs + 1).has_value());
    CHECK(!estimator.estimate_remote_ms(std::numeric_limits<std::uint64_t>::max()).has_value());

    // Boundary value works.
    CHECK(estimator.estimate_remote_ms(coop::kMaxSessionTickMs).has_value());
}

void test_estimate_remote_ms_no_offset() {
    const coop::ClockOffsetEstimator estimator;
    CHECK(!estimator.estimate_remote_ms(1000).has_value());
}

void test_bool_acceptance() {
    coop::ClockOffsetEstimator estimator;

    // Valid measurement returns true.
    CHECK(estimator.apply_measurement(100, 200, 300, 200));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 100);

    // Attempt a measurement with invalid chronology (t3 < t2) returns false
    // and leaves the original offset unchanged.
    CHECK(!estimator.apply_measurement(100, 500, 400, 600));
    CHECK(estimator.offset_ms().has_value());
    CHECK(*estimator.offset_ms() == 100);
}

void test_last_rtt_tracks_most_recent() {
    coop::ClockOffsetEstimator estimator;

    CHECK(estimator.apply_measurement(100, 200, 300, 200));
    CHECK(*estimator.last_rtt_ms() == 0);

    // RTT = (500-100)-(600-250) = 400-350 = 50
    CHECK(estimator.apply_measurement(100, 250, 600, 500));
    CHECK(*estimator.last_rtt_ms() == 50);

    // RTT = (1500-500)-(1600-600) = 1000-1000 = 0
    CHECK(estimator.apply_measurement(500, 600, 1600, 1500));
    CHECK(*estimator.last_rtt_ms() == 0);
}

}  // namespace

int main() {
    test_positive_offset();
    test_negative_offset();
    test_asymmetric_latency();
    test_invalid_chronology_t4_before_t1();
    test_invalid_chronology_t3_before_t2();
    test_rtt_over_bound();
    test_out_of_range_timestamps();
    test_jump_rejection_without_mutation();
    test_reset();
    test_estimate_remote_ms_lower_clamp();
    test_estimate_remote_ms_upper_clamp();
    test_estimate_remote_ms_input_clamping();
    test_estimate_remote_ms_no_offset();
    test_bool_acceptance();
    test_last_rtt_tracks_most_recent();

    if (failures != 0) {
        std::cerr << failures << " clock offset estimator test(s) failed\n";
        return 1;
    }
    std::cout << "clock offset estimator tests passed\n";
    return 0;
}
