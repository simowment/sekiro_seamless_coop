# Working Plan & Todo

Updated: 2026-10-19. Single source of truth for status and next steps. Engine evidence lives in
`analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`; long-term goals in `docs/MASTER_PLAN.md`.

Legend: ✅ verified live · 🟡 built, not verified live · ⚠️ broken/experimental · ⬜ not started.

## Status

**Players (milestone B)**
- ✅ Avatar spawn (NPC player via `WorldChrMan::CreatePlayer`), render, exact position,
  animations (native messages 1 + 0x18 relayed), auto-spawn on connect.
- ✅ PvP lock-on and hits (team 6 + collision listener); damage lands on the victim's machine.
- ✅ Name over the avatar: Steam persona name (from `loginusers.vdf`), editable in the menu
  (session only), sent as 0x86, published as MenuText 331101 via a one-entry FMG.
- 🟡 Avatar HP bar: HP rescaled inside the incoming type-1 message (offsets 0x38/0x3A) to the
  avatar's own max; tag kept visible by a 0-damage report every 2 s. Last build not verified.
- 🟡 Posture mirror (avatar max posture is 0, so nothing shows). 🟡 Appearance sync (0x82):
  record applied + slab equipment-changed flag; model refresh unverified.
- 🟡 Hide avatar on disconnect / show on reconnect; recreate after area reload.
- ⬜ Deflect / posture break / deathblow / death / respawn (type-1 HP 0 kills the avatar natively).
- ⬜ Prosthetics and projectiles on the victim side.

**Enemies (milestone C, host-authoritative)**
- 🟡 C1 HP/posture sync by entity id (0x83 host→client, 0x84 client damage→host); ids verified
  equal on both games. Live gameplay check pending.
- ⚠️ C2 AI relay (0x85, menu toggle "Enemy AI from host", off by default): client enemies switched
  to their `NetAIManipulator` fed with the host's net-store records. **Froze the client's world**
  (all threads waiting) on first enable; root cause open.
- ⬜ C3 aggro on either player. ⬜ C4 bosses (fog gate, phases, death credit).

**World (milestone D)**: ⬜ event flags, item pickups, idols/rest/fast travel, cutscenes, saves.

**Session and UI**
- ✅ ImGui overlay: Insert menu, F9 status line; mouse works in the menu (cursor hooks).
- ✅ Runtime mode switch (co-op/PvP) and enemy-sync toggles; host settings sent every 2 s (0x81).
- ✅ Diagnostics: menu button or write a new value into `sekiro_coop_diag.trigger` → every game
  writes `sekiro_coop_diag_<pid>.json` (relay counters, players, nearest 10 characters).
- ⬜ Steam lobbies + password; persistent display name; native join items (Seamless-style).

## Todo (priority order)

1. Verify the HP bar build (ratio, damage chunk fades, tag stays visible); then drop the
   `hp_scale_stage` diagnostics if not needed.
2. C2 freeze: sample thread stacks with C2 on; check NetAI's store lock (`WCM+0x630`, lock at
   `+0x69b0`) and whether the host's queue flag (0x08) / missing net session state blocks.
3. PvP: deflect, posture break, deathblow (needs an event message), death + respawn.
4. Appearance live test (change prosthetic/outfit on one side).
5. Enemy C1 live test with both players fighting the same enemy (double damage? death sync?).
6. Avatar posture bar (avatar max posture 0: needs its own posture source).
7. Save the display name to `sekiro_coop.ini`; Steam lobby + password join flow.
8. Prevent host crash from unknown network events while the client connects.
9. Per-client save separation for two instances on one PC.
10. World state (event flags, pickups, idols), bosses.

### Tech debt
- Delete dead modules still built: `sekiro_1_06_character_spawner`, `sekiro_1_06_dispatch_canary`,
  `sekiro_1_06_remote_player_writer` (+ its test), and F5 debug scanning in the lifecycle hook.
- `mod_runtime.cpp` > 1000 lines; `sekiro_1_06_player_factory.cpp` ~900 lines.
- `peer_name` publishes into a static FMG the engine might free on shutdown/reload: verify.
- Log rotation (single hardcoded file).

## Mod message types (native-state channel, 1-byte type prefix)

| Type | Direction | Content |
| --- | --- | --- |
| 1, 0x18 | both | engine state / behaviour messages (relayed raw) |
| 0x80 | both | vitals (HP, posture) |
| 0x81 | host→client | settings: mode, enemy sync, enemy AI |
| 0x82 | both | equipment record (0xA0) |
| 0x83 / 0x84 | host→client / client→host | enemy HP+posture / client damage |
| 0x85 | host→client | enemy net-store records (C2) |
| 0x86 | both | player name (UTF-8, ≤64 B) |

## Live test workflow

- Build: `cmake --build build/msvc-x64-e1 --config Debug --target sekiro_coop` (UDP build).
  Full: `cmake --build --preset msvc-x64-debug` + `ctest --preset msvc-x64-debug` (32 tests).
- Deploy: copy `sekiro_coop_prototype.dll` to `C:\Program Files\Sekiro`. Steam must be running.
  Launch `sekiro.exe` twice (game dir as working dir, never `steam://`); the second instance
  falls back to client on 127.0.0.1.
- Crash reports: `sekiro_coop_crash.log` / `.dmp` beside the DLL.
