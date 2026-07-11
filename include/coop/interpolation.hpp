#pragma once

#include "coop/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace coop {

struct InterpolationConfig {
    std::uint64_t delay_ms{100};
    std::uint64_t max_extrapolation_ms{100};
    std::size_t max_samples{64};
    float teleport_distance{12.0F};
};

class PlayerInterpolator {
public:
    explicit PlayerInterpolator(InterpolationConfig config = {});

    // Samples may arrive out of order. A duplicate timestamp replaces the
    // previous sample, and the oldest entries are discarded at the bound.
    bool push(PlayerState state);
    [[nodiscard]] std::optional<PlayerState> sample(std::uint64_t remote_now_ms) const;
    void reset() noexcept;

    [[nodiscard]] std::size_t buffered_samples() const noexcept { return samples_.size(); }

private:
    InterpolationConfig config_;
    std::vector<PlayerState> samples_;
};

}  // namespace coop
