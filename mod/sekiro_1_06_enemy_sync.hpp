#pragma once

// Host-authoritative enemy HP / posture (milestone C1).
//
// Enemies come from map data, so the same enemy has the same entity id (ChrIns+0x8) on both
// machines. The host sends HP and posture of every non-player character near either player
// (0x83); the client writes them onto its copies. Damage the client deals between two host
// updates is measured as the drop since the last written value and sent to the host (0x84), which
// applies it, so both players' hits count and the next host update carries the result.
//
// Characters are enumerated from the WorldChrMan ChrSets: WorldChrMan+0x518 + category*8 holds a
// ChrSet* (i32 count at +0, entry array at +8, stride 0x38, entry+0 = ChrIns*); FUN_140a49f90.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sekiro106::enemy_sync {

inline constexpr std::uint8_t kStatesMessageType = 0x83;   // host -> client
inline constexpr std::uint8_t kDamageMessageType = 0x84;   // client -> host

// Any thread. Off by default; the host's value is sent to the client with the session settings.
bool enabled() noexcept;
void set_enabled(bool enabled) noexcept;

// Game thread, every frame (throttled internally).
void tick(bool is_host) noexcept;

// Any thread: a 0x83 / 0x84 message from the peer.
void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept;

// Game thread: every loaded character (players included) of the current world.
std::vector<std::uintptr_t> list_characters() noexcept;

}  // namespace sekiro106::enemy_sync
