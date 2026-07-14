#include "coop/clock_offset_estimator.hpp"
#include "coop/protocol.hpp"

#include <cstdint>
#include <optional>

namespace coop {

bool ClockOffsetEstimator::apply_measurement(std::uint64_t t1, std::uint64_t t2,
                                              std::uint64_t t3,
                                              std::uint64_t t4) noexcept {
    // Reject if any timestamp exceeds the session limit.
    if (t1 > kMaxSessionTickMs || t2 > kMaxSessionTickMs ||
        t3 > kMaxSessionTickMs || t4 > kMaxSessionTickMs) {
        return false;
    }

    // Reject impossible chronology: reply received before probe sent.
    if (t4 < t1) return false;
    // Reject impossible chronology: reply sent before it was received.
    if (t3 < t2) return false;

    // RTT = (t4 - t1) - (t3 - t2)  (signed arithmetic for chronology check)
    const auto rtt = (static_cast<std::int64_t>(t4) - static_cast<std::int64_t>(t1)) -
                     (static_cast<std::int64_t>(t3) - static_cast<std::int64_t>(t2));

    // Reject negative RTT.
    if (rtt < 0) return false;

    // Reject if RTT exceeds the bound.
    const auto rtt_u64 = static_cast<std::uint64_t>(rtt);
    if (rtt_u64 > kMaxRttMs) return false;

    // NTP offset: ((t2 - t1) + (t3 - t4)) / 2
    const auto offset =
        ((static_cast<std::int64_t>(t2) - static_cast<std::int64_t>(t1)) +
         (static_cast<std::int64_t>(t3) - static_cast<std::int64_t>(t4))) /
        2;

    // Reject if an established estimate would jump by more than the bound.
    if (offset_ms_.has_value()) {
        const auto jump = offset - *offset_ms_;
        if (jump > kMaxEstimateJumpMs || jump < -kMaxEstimateJumpMs) {
            return false;
        }
    }

    offset_ms_ = offset;
    last_rtt_ms_ = rtt_u64;
    return true;
}

std::optional<std::int64_t> ClockOffsetEstimator::offset_ms() const noexcept {
    return offset_ms_;
}

std::optional<std::uint64_t> ClockOffsetEstimator::last_rtt_ms() const noexcept {
    return last_rtt_ms_;
}

std::optional<std::uint64_t> ClockOffsetEstimator::estimate_remote_ms(
    std::uint64_t local_ms) const noexcept {
    if (!offset_ms_.has_value()) return std::nullopt;

    // Reject a local clock value that exceeds the session tick limit before
    // casting to signed to avoid wrapping overflow.
    if (local_ms > kMaxSessionTickMs) return std::nullopt;

    // remote ≈ local + offset, clamped to [0, kMaxSessionTickMs].
    const auto signed_local = static_cast<std::int64_t>(local_ms);
    const auto raw = signed_local + *offset_ms_;

    if (raw < 0) return std::uint64_t{0};
    const auto uraw = static_cast<std::uint64_t>(raw);
    if (uraw > kMaxSessionTickMs) return kMaxSessionTickMs;
    return uraw;
}

void ClockOffsetEstimator::reset() noexcept {
    offset_ms_.reset();
    last_rtt_ms_.reset();
}

}  // namespace coop
