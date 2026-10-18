#pragma once

// Host-authoritative enemy HP / posture (milestone C1).
//
// Enemies come from map data, so the same enemy has the same entity id (ChrIns+0x8) on both
// machines. The host sends HP and posture of every non-player character near either player
// (0x83); the client writes them onto its copies. Damage the client deals between two host
// updates is measured as the drop since the last written value and sent to the host (0x84), which
// applies it, so both players' hits count and the next host update carries the result.
//
// Movement and actions (C2) use the engine's own remote-enemy machinery, left over from DS3:
// every EnemyIns with a net id (u16 at +0x78) owns a ComManipulator (+0x2000, local AI, active at
// +0x58) and a standby NetAIManipulator (+0x2008) that replays records from the per-enemy net store
// at WorldChrMan+0x630. Offline, the host's AI still publishes its records into that store
// (FUN_1407e54f0): position/facing (0x1C bytes, flag 0x01), action/animation state (0x158, flag
// 0x04) and movement (0x30, flag 0x40). The host sends the three records of every enemy near either
// player (0x85); the client writes them into its own store, raises the flags and switches the
// enemy to its NetAIManipulator. Net ids match on both machines (live).
//
// Characters are enumerated from the WorldChrMan ChrSets: WorldChrMan+0x518 + category*8 holds a
// ChrSet* (i32 count at +0, entry array at +8, stride 0x38, entry+0 = ChrIns*); FUN_140a49f90.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sekiro106::enemy_sync {

inline constexpr std::uint8_t kStatesMessageType = 0x83;   // host -> client
inline constexpr std::uint8_t kDamageMessageType = 0x84;   // client -> host
inline constexpr std::uint8_t kRecordsMessageType = 0x85;  // host -> client: net store records

// Any thread. Both off by default; the host's values are sent to the client with the session
// settings. `ai_enabled` (C2, experimental) froze the client's world in its first live test.
bool enabled() noexcept;
void set_enabled(bool enabled) noexcept;
bool ai_enabled() noexcept;
void set_ai_enabled(bool enabled) noexcept;

// Game thread, every frame (throttled internally).
void tick(bool is_host) noexcept;

// Any thread: a 0x83 / 0x84 / 0x85 message from the peer.
void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept;

// Game thread: every loaded character (players included) of the current world.
std::vector<std::uintptr_t> list_characters() noexcept;

}  // namespace sekiro106::enemy_sync
