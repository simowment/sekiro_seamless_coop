#pragma once

// Mod-defined messages carried on the native-state channel next to the relayed engine messages
// (engine types are below 0x4E). GameplayLink owns framing and retransmission.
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
//   0x89  world milestones  co-op, current area only (world_sync)
//   0x8A  session event     both: idol rest, resurrection, true death (coop_session_events)
//   0x8B  shared item lot   both (co-op, cross-area): real-time ItemLotParam award (item_sync)
//   0x8C  host idol warp    host -> client (co-op, cross-area): Sculptor's Idol travel (idol_warp)
//   0x8D  player bullet     both (same-area): native SprjBulletEmitter spawn (bullet_sync)

#include <cstddef>
#include <cstdint>

namespace coop { class CoopSession; }

namespace mod_messages {
class GameplayLink;

inline constexpr char kBuildId[] = "sekiro-1.6.0.0-sync6";
inline constexpr std::uint8_t kSettingsType = 0x81;

// Worker thread: which side of the session this game is (decides whose settings win).
void set_is_host(bool is_host) noexcept;

// Worker: exchange bounded batches with the game thread. nullptr means disconnected.
bool exchange(coop::CoopSession* session);
bool ready() noexcept;
// Game thread only, for the existing diagnostics trigger.
const GameplayLink& gameplay_link() noexcept;

// Game thread, every frame: periodic mod messages (settings, vitals, appearance, enemies).
void tick() noexcept;

}  // namespace mod_messages
