#pragma once

#include "world_state.hpp"
#include "world_sync_apply.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace sekiro106::world_sync {

inline constexpr std::uint8_t kMessageType = 0x89;

// Game thread: the area gates all play modes. Only co-op exchanges campaign milestones.
std::uint32_t current_area() noexcept;
std::optional<bool> in_cutscene() noexcept;
void reset() noexcept;
void tick(std::uint32_t area, std::uint32_t peer_area, bool enabled, bool is_host,
          bool cutscene, bool peer_cutscene, const FlagSyncPolicy& policy) noexcept;
void receive(std::uint32_t area, const std::uint8_t* data, std::size_t size) noexcept;
Snapshot snapshot() noexcept;
Snapshot diagnostic_snapshot() noexcept;
ApplyStats apply_stats() noexcept;

}  // namespace sekiro106::world_sync
