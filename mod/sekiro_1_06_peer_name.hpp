#pragma once

// Player names: each game sends its player's name (Steam persona name by default, editable in the
// menu) and shows the peer's name over the avatar.
//
// The avatar's name tag asks MsgRepository for MenuText 331101 (FUN_1410ccdd0), which Sekiro does
// not ship, so the engine printed "FDP_MenuText(331101)". The lookup (FUN_140c7ce90) tries the
// categories 200, 0xE8 and 0x110 of MsgRepository version 0 in order; 0xE8 and 0x110 are empty
// (live). The peer's name is published as a one-entry FMG in category 0xE8.
//
// In-memory FMG (read by FUN_142604030): +0x0C i32 group count, +0x18 pointer to the string offset
// table (u64 offsets relative to the FMG), groups from +0x28 of 16 bytes {i32 first offset index,
// i32 first id, i32 last id, pad}; strings are UTF-16.

#include <cstddef>
#include <cstdint>
#include <string>

namespace sekiro106::peer_name {

inline constexpr std::uint8_t kMessageType = 0x86;

// Any thread. UTF-8.
std::string local_name();
void set_local_name(const std::string& name);
std::string peer_name();
void reset_session() noexcept;

// Game thread, every frame: resolve the Steam name once, send ours, publish the peer's.
void tick() noexcept;

// Any thread: a name message from the peer.
void receive(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace sekiro106::peer_name
