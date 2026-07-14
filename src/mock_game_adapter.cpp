#include "coop/mock_game_adapter.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace coop {

PlayerState sample_mock_player(SessionRole role, std::chrono::milliseconds elapsed) noexcept {
    const float seconds = static_cast<float>(elapsed.count()) / 1000.0F;
    const float phase = role == SessionRole::host ? 0.0F : 3.14159265F;
    const float angle = seconds * 0.8F + phase;
    constexpr float radius = 3.0F;

    PlayerState state;
    state.sample_time_ms = static_cast<std::uint64_t>(elapsed.count());
    state.position = {radius * std::cos(angle), 0.0F, radius * std::sin(angle)};
    state.yaw = angle + 1.57079633F;
    state.velocity = {-radius * 0.8F * std::sin(angle), 0.0F, radius * 0.8F * std::cos(angle)};
    return state;
}

MockGameAdapter::MockGameAdapter(SessionRole role)
    : MockGameAdapter(role, std::make_shared<SteadyClock>()) {}

MockGameAdapter::MockGameAdapter(SessionRole role, std::shared_ptr<IClock> clock)
    : role_(role), clock_(std::move(clock)) {
    if (!clock_) throw std::invalid_argument("mock game clock cannot be null");
    started_ = clock_->now();
}

PlayerState MockGameAdapter::read_local_player() const {
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(clock_->now() - started_);
    return sample_mock_player(role_, elapsed);
}

void MockGameAdapter::present_remote_player(const PlayerState&) { ++presented_samples_; }

}  // namespace coop
