#pragma once

#include <algorithm>
#include <cstdint>

namespace sekiro106 {

// Round up: a positive HP must not become a death, and converting to a
// smaller bar and back must not manufacture a hit for the damage ledger.
constexpr std::int32_t scale_vital(std::int32_t value, std::int32_t maximum,
                                   std::int32_t target_maximum) noexcept {
    if (value <= 0 || maximum <= 0 || target_maximum <= 0) return 0;
    const auto product = static_cast<std::int64_t>(std::min(value, maximum)) * target_maximum;
    return static_cast<std::int32_t>((product + maximum - 1) / maximum);
}

}  // namespace sekiro106
