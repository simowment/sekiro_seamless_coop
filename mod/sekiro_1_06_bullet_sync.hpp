#pragma once

#include "bullet_sync_model.hpp"

#include <cstddef>
#include <cstdint>

namespace sekiro106::bullet_sync {

struct Stats {
    std::uint64_t sent = 0;
    std::uint64_t received = 0;
    std::uint64_t spawned = 0;
    std::uint64_t failed = 0;
    std::uint64_t rejected = 0;
    std::int32_t last_bullet_id = -1;
};

[[nodiscard]] Stats stats() noexcept;

// Game thread: resets tracked emitters & queues on disconnect/area reload.
void reset() noexcept;

// Game thread, every frame while active: detects new local-player bullet emitters (0x8D)
// and spawns inbound peer bullets owned by the remote player avatar.
void tick(bool active, bool enabled) noexcept;

// Game thread: queues a 0x8D BulletSpawnMsg received from the peer.
void receive(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace sekiro106::bullet_sync
