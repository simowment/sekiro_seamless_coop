#include "coop/interpolation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace coop {
namespace {

float linear(float first, float second, float amount) {
    return first + (second - first) * amount;
}

Vec3 linear(const Vec3& first, const Vec3& second, float amount) {
    return {
        linear(first.x, second.x, amount),
        linear(first.y, second.y, amount),
        linear(first.z, second.z, amount),
    };
}

float distance(const Vec3& first, const Vec3& second) {
    const float x = second.x - first.x;
    const float y = second.y - first.y;
    const float z = second.z - first.z;
    return std::sqrt(x * x + y * y + z * z);
}

float interpolate_angle(float first, float second, float amount) {
    constexpr float full_turn = 6.2831853071795864769F;
    const float shortest_delta = std::remainder(second - first, full_turn);
    return first + shortest_delta * amount;
}

PlayerState interpolate(const PlayerState& first, const PlayerState& second, float amount) {
    PlayerState result = first;
    result.sample_time_ms = first.sample_time_ms + static_cast<std::uint64_t>(
                                                       static_cast<double>(second.sample_time_ms -
                                                                           first.sample_time_ms) *
                                                       static_cast<double>(amount));
    result.position = linear(first.position, second.position, amount);
    result.yaw = interpolate_angle(first.yaw, second.yaw, amount);
    result.velocity = linear(first.velocity, second.velocity, amount);
    return result;
}

}  // namespace

PlayerInterpolator::PlayerInterpolator(InterpolationConfig config) : config_(config) {
    if (config_.max_samples < 2) {
        throw std::invalid_argument("interpolator requires at least two buffered samples");
    }
    if (!std::isfinite(config_.teleport_distance) || config_.teleport_distance <= 0.0F) {
        throw std::invalid_argument("teleport distance must be finite and positive");
    }
}

bool PlayerInterpolator::push(PlayerState state) {
    const auto position = std::lower_bound(
        samples_.begin(), samples_.end(), state.sample_time_ms,
        [](const PlayerState& sample, std::uint64_t timestamp) {
            return sample.sample_time_ms < timestamp;
        });
    if (position != samples_.end() && position->sample_time_ms == state.sample_time_ms) {
        *position = std::move(state);
        return true;
    }

    samples_.insert(position, std::move(state));
    if (samples_.size() > config_.max_samples) {
        samples_.erase(samples_.begin(),
                       samples_.begin() + static_cast<std::ptrdiff_t>(samples_.size() - config_.max_samples));
    }
    return true;
}

std::optional<PlayerState> PlayerInterpolator::sample(std::uint64_t remote_now_ms) const {
    if (samples_.empty()) return std::nullopt;
    const std::uint64_t target =
        remote_now_ms > config_.delay_ms ? remote_now_ms - config_.delay_ms : 0;
    if (target <= samples_.front().sample_time_ms) return samples_.front();

    const auto upper = std::upper_bound(
        samples_.begin(), samples_.end(), target,
        [](std::uint64_t timestamp, const PlayerState& state) {
            return timestamp < state.sample_time_ms;
        });
    if (upper != samples_.end()) {
        const auto& second = *upper;
        const auto& first = *(upper - 1);
        if (distance(first.position, second.position) > config_.teleport_distance) return first;
        const auto duration = second.sample_time_ms - first.sample_time_ms;
        if (duration == 0) return second;
        const float amount = static_cast<float>(target - first.sample_time_ms) /
                             static_cast<float>(duration);
        return interpolate(first, second, amount);
    }

    PlayerState result = samples_.back();
    const auto elapsed = std::min(target - result.sample_time_ms, config_.max_extrapolation_ms);
    const float seconds = static_cast<float>(elapsed) / 1000.0F;
    result.position.x += result.velocity.x * seconds;
    result.position.y += result.velocity.y * seconds;
    result.position.z += result.velocity.z * seconds;
    result.sample_time_ms += elapsed;
    return result;
}

void PlayerInterpolator::reset() noexcept { samples_.clear(); }

}  // namespace coop
