#pragma once

#include <cstdint>
#include <optional>

namespace coop {

inline constexpr std::uint64_t kMaxRttMs = 3000;
inline constexpr std::int64_t kMaxEstimateJumpMs = 1000;

class ClockOffsetEstimator {
public:
    [[nodiscard]] bool apply_measurement(std::uint64_t t1, std::uint64_t t2,
                                         std::uint64_t t3,
                                         std::uint64_t t4) noexcept;

    [[nodiscard]] std::optional<std::int64_t> offset_ms() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> last_rtt_ms() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> estimate_remote_ms(
        std::uint64_t local_ms) const noexcept;
    void reset() noexcept;

private:
    std::optional<std::int64_t> offset_ms_;
    std::optional<std::uint64_t> last_rtt_ms_;
};

}  // namespace coop
