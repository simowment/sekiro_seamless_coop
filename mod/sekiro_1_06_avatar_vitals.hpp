#pragma once

// HP and posture sync for the peer's avatar.
//
// Damage between players lands on the victim's own machine (the avatar's synced attack animation
// produces real hitboxes there), so only the victim's game knows the true HP. Each game sends its
// local player's HP and posture to the peer. The engine consumes scaled HP in type 1,
// while posture uses the avatar's native capacity when it has one.
//
// Exact-build facts (sekiro.exe 1.6.0.0): SprjChrDataModule = *(ChrIns+0x1FF8)+0x18, with HP and
// max HP at +0x130/+0x134 and posture and max posture at +0x148/+0x14C (live: local player 560/560,
// 210/210).

#include <cstddef>
#include <cstdint>

namespace sekiro106::avatar_vitals {

// Mod-defined message type on the native-state channel (engine types are below 0x4E).
inline constexpr std::uint32_t kMessageType = 0x80;

// Game thread: refresh the snapshot and return the validated identity (0 while unloaded).
std::uintptr_t sample_local() noexcept;
void resend() noexcept;

// Game thread, every frame: send the local player's vitals when they change (at least once a
// second) and apply the peer's latest posture to the avatar.
void tick() noexcept;


struct VitalsSnapshot {
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t posture = 0;
    std::int32_t max_posture = 0;
    bool valid = false;

    [[nodiscard]] bool is_alive() const noexcept { return valid && max_hp > 0 && hp > 0; }
    [[nodiscard]] bool is_downed() const noexcept { return valid && max_hp > 0 && hp <= 0; }
};

// Any thread: latest local and peer vitals for HUD / Co-op partner state.
[[nodiscard]] VitalsSnapshot local_vitals() noexcept;
[[nodiscard]] VitalsSnapshot peer_vitals() noexcept;

// Any thread: clear cached peer vitals on disconnect so stale HUD state is not displayed.
void reset_remote() noexcept;

// Any thread: a vitals message arrived from the peer.
void receive(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace sekiro106::avatar_vitals
