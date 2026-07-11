#pragma once

#include <chrono>
#include <cstdint>

namespace coop {

class IClock {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    virtual ~IClock() = default;
    [[nodiscard]] virtual TimePoint now() const noexcept = 0;

    [[nodiscard]] std::uint64_t monotonic_ms() const noexcept {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now().time_since_epoch()).count());
    }
};

class SteadyClock final : public IClock {
public:
    [[nodiscard]] TimePoint now() const noexcept override { return Clock::now(); }
};

}  // namespace coop
