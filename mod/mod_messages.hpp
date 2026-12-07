#pragma once

// Mod-defined messages carried on the native-state channel next to the relayed engine messages
// (engine types are below 0x4E). Wire blob: one byte of type, then the payload.
//
//   0x80  avatar vitals     (sekiro_1_06_avatar_vitals)
//   0x81  session settings  host -> client: mode, enemy sync, enemy AI, enemy pos, partner warp
//   0x82  appearance        equipment record of the sender's player (player_factory)
//   0x83  enemy states      host -> client (enemy_sync)
//   0x84  enemy damage      client -> host (enemy_sync)
//   0x85  enemy AI records  host -> client (enemy_sync)
//   0x86  player name       (peer_name)
//   0x87  enemy poses       host -> client (enemy_sync)
//   0x88  co-op ping        both (coop_partner)

#include <cstddef>
#include <cstdint>

namespace mod_messages {

inline constexpr std::uint8_t kSettingsType = 0x81;

// Worker thread: which side of the session this game is (decides whose settings win).
void set_is_host(bool is_host) noexcept;

// Worker thread: handles a mod message from the peer. Returns false when `type` is not a mod
// message (the caller then treats it as an engine message).
bool dispatch(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept;

// Game thread, every frame: periodic mod messages (settings, vitals, appearance, enemies).
void tick() noexcept;

}  // namespace mod_messages
