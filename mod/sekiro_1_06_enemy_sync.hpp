#pragma once

// Host-authoritative enemy synchronization for Sekiro 1.06 Co-op.
//
// Enemies come from map data, so the same enemy shares an entity id (ChrIns+0x8) on both games.
//   - 0x83 (host -> client): authoritative enemy HP, posture, generation, and acked client damage.
//   - 0x84 (client -> host): idempotent cumulative client HP/posture damage per generation;
//     retried until host ack catches up, so UDP loss never drops hits and duplicates never double-hit.
//   - 0x87 (host -> client): drift-gated smooth enemy position + yaw sync (dead enemies skipped).
//   - 0x85 (host -> client, experimental): native NetAIManipulator records (off by default).

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sekiro106::world_sync { struct Snapshot; }

namespace sekiro106::enemy_sync {

inline constexpr std::uint8_t kStatesMessageType = 0x83;     // host -> client: HostEnemyState[]
inline constexpr std::uint8_t kDamageMessageType = 0x84;     // client -> host: ClientEnemyDamage[]
inline constexpr std::uint8_t kRecordsMessageType = 0x85;    // host -> client: net store records (experimental)
inline constexpr std::uint8_t kPositionsMessageType = 0x87;  // host -> client: EnemyPose[]

struct Stats {
    std::uint32_t synced_enemies = 0;
    std::uint64_t client_damage_applied = 0;
    std::uint64_t deaths_synced = 0;
    std::uint64_t poses_blended = 0;
    std::uint64_t poses_snapped = 0;
};

// Convenience accessors delegating to coop_rules::current() (single source of truth).
bool enabled() noexcept;
void set_enabled(bool enabled) noexcept;
bool position_sync_enabled() noexcept;
void set_position_sync_enabled(bool enabled) noexcept;
bool ai_enabled() noexcept;
void set_ai_enabled(bool enabled) noexcept;

// Any thread: live synchronization counters for HUD and diagnostics.
[[nodiscard]] Stats stats() noexcept;

// Game thread, every frame (throttled internally).
void tick(bool is_host, const world_sync::Snapshot& campaign) noexcept;

// Game thread (host): returns true once when a multi-enemy Sculptor's Idol respawn wave is detected.
[[nodiscard]] bool consume_idol_rest_detected() noexcept;

// Game thread (client): clears stale death latches and releases remote AI after host Idol rest.
void notify_idol_rest() noexcept;

// Any thread: a 0x83 / 0x84 / 0x85 / 0x87 message from the peer.
void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept;

// Game thread: every loaded character (players included) of the current world.
std::vector<std::uintptr_t> list_characters() noexcept;

}  // namespace sekiro106::enemy_sync
