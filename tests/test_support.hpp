#pragma once

#include "coop/clock.hpp"
#include "coop/random.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace coop::test {

struct ManualClockState {
    IClock::TimePoint now{};
};

class ManualClock final : public IClock {
public:
    ManualClock() : state_(std::make_shared<ManualClockState>()) {}
    explicit ManualClock(std::shared_ptr<ManualClockState> state) : state_(std::move(state)) {}

    [[nodiscard]] TimePoint now() const noexcept override { return state_->now; }
    void advance(std::chrono::milliseconds amount) noexcept { state_->now += amount; }

private:
    std::shared_ptr<ManualClockState> state_;
};

class DeterministicRandomSource final : public IRandomSource {
public:
    explicit DeterministicRandomSource(std::uint8_t seed = 1) : next_(seed == 0 ? 1 : seed) {}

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

inline std::unique_ptr<IRandomSource> deterministic_random(std::uint8_t seed = 1) {
    return std::make_unique<DeterministicRandomSource>(seed);
}

}  // namespace coop::test
