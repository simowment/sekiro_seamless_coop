#pragma once

// HP and posture sync for the peer's avatar.
//
// Damage between players lands on the victim's own machine (the avatar's synced attack animation
// produces real hitboxes there), so only the victim's game knows the true HP. Each game sends its
// local player's HP and posture to the peer, and the peer writes them onto the avatar every frame,
// so the avatar's health bar is right and the avatar never dies from locally simulated damage.
//
// Exact-build facts (sekiro.exe 1.6.0.0): SprjChrDataModule = *(ChrIns+0x1FF8)+0x18, with HP and
// max HP at +0x130/+0x134 and posture and max posture at +0x148/+0x14C (live: local player 560/560,
// 210/210).

#include <cstddef>
#include <cstdint>

namespace sekiro106::avatar_vitals {

// Mod-defined message type on the native-state channel (engine types are below 0x4E).
inline constexpr std::uint32_t kMessageType = 0x80;

// Game thread, every frame: send the local player's vitals when they change (at least once a
// second) and apply the peer's latest vitals to the avatar.
void tick() noexcept;

// Any thread: a vitals message arrived from the peer.
void receive(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace sekiro106::avatar_vitals
