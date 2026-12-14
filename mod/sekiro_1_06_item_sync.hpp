#pragma once

#include "item_sync_model.hpp"

#include <cstddef>
#include <cstdint>

namespace sekiro106::item_sync {

struct Stats {
    std::uint32_t catalog_entries = 0;
    std::uint64_t items_shared = 0;
    std::uint64_t items_received = 0;
    std::uint64_t items_granted = 0;
    std::uint64_t grant_failures = 0;
    std::uint32_t pending_grants = 0;
};

[[nodiscard]] Stats stats() noexcept;

// Game thread: clears session baseline & pending queues on disconnect/session restart.
void reset_session() noexcept;

// Game thread, every frame: detects live 0 -> 1 unique ItemLot pickups, broadcasts 0x8B,
// and applies queued remote ItemLots once in-world and outside cutscenes.
void tick(bool connected, bool enabled, bool in_world, bool cutscene, bool is_host) noexcept;

// Game thread: receives a 0x8B SharedItemLot message (works even across areas / loading).
void receive(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace sekiro106::item_sync
