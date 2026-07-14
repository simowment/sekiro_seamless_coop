#pragma once

#include "coop/clock.hpp"
#include "coop/protocol.hpp"
#include "coop/session.hpp"

#include <cstdint>
#include <memory>

namespace coop {

[[nodiscard]] PlayerState sample_mock_player(SessionRole role,
                                             std::chrono::milliseconds elapsed) noexcept;

// Test/lab-only state source. It deliberately models only the minimum player
// snapshot needed to exercise transport and session timing; it is not a model
// of Sekiro traversal, combat, enemies, progression, or save behavior.
class MockGameAdapter {
public:
    explicit MockGameAdapter(SessionRole role);
    MockGameAdapter(SessionRole role, std::shared_ptr<IClock> clock);

    [[nodiscard]] PlayerState read_local_player() const;
    void present_remote_player(const PlayerState& state);
    [[nodiscard]] std::uint64_t presented_samples() const noexcept { return presented_samples_; }

private:
    SessionRole role_;
    std::shared_ptr<IClock> clock_;
    IClock::TimePoint started_;
    std::uint64_t presented_samples_{};
};

}  // namespace coop
