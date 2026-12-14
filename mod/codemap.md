# mod/

Injected code running inside `sekiro.exe` 1.6.0.0. Engine facts behind every offset:
`analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`.

## Threads

| Thread | Entry | Allowed |
| --- | --- | --- |
| Game | `PeekMessageW` IAT hook (`sekiro_1_06_lifecycle_hook`) → `GameThreadMailbox`, `player_factory::poll_trigger_files`, `mod_messages::tick`, `duel_bot::tick` | engine calls, memory writes |
| Worker (~60 Hz) | `mod_runtime.cpp` | session tick, native-state pump, `ReadProcessMemory` reads only |
| Render | DXGI `Present` vtable hook (`game_overlay`) | ImGui drawing |

## Files

| File | Role |
| --- | --- |
| `dinput8_proxy.cpp`, `runtime_abi.hpp` | proxy DLL, multi-instance mutex hook, frozen C ABI (version 3) |
| `mod_runtime.cpp` | session start, worker, native-state pump (blob = `[u8 type][payload]`), host-port fallback to client |
| `supported_build_check.*` | executable SHA-256 allowlist |
| `crash_telemetry.*` | crash log + minidump beside the DLL |
| `game_thread_mailbox.*` | queue of work for the game thread |
| `iat_patch.*` | import-table patching of `sekiro.exe` (by name or ordinal) |
| `coop_rules.*`, `game_mode.*` | canonical Co-op/PvP ruleset, host→client `0x81` settings wire codec, `sekiro_coop.ini` load/save |
| `coop_partner.*`, `coop_session_events.hpp` | partner HUD snapshot, 8-way relative compass, `0x88` callout pings, `0x8A` idol-rest/resurrection/death events, boss HUD banner, SEH-guarded regroup warp |
| `world_state.hpp`, `world_milestones.hpp`, `world_sync_apply.hpp`, `sekiro_1_06_world_sync.*` | area/cutscene/flag sampling (`0x89`) + host→client current-area flag sync via guarded `SetEventFlag` (`0x6C4520`) |
| `item_sync_model.hpp`, `sekiro_1_06_item_sync.*` | real-time Co-op loot & quest item sharing (`0x8B`, cross-area) via `ItemLotParam` (`0x13`) + guarded `MapItemMan::AwardItemLot` (`0x918810`) |
| `idol_warp_model.hpp`, `sekiro_1_06_idol_warp.*` | host→client Sculptor's Idol travel sync (`0x8C`, cross-area) via `GameMan` (`0x3D5C0D0`) + guarded native warp calls; canonical debug warp primitive |
| `bullet_sync_model.hpp`, `sekiro_1_06_bullet_sync.*` | native player projectile replication (`0x8D`) via `SprjBulletManager` (`0x3D84F70`) active emitters + guarded `CreateBullet` (`0xB1AD20`) owned by peer avatar |
| `gameplay_link.*` | reliable NativeState framing, retransmission, area/life/cutscene reload barriers |
| `enemy_sync_model.hpp`, `sekiro_1_06_enemy_sync.*` | host-authoritative enemy HP/posture/death ledger (idempotent `0x83`/`0x84`), drift-gated smooth pose sync (`0x87`), experimental AI relay (`0x85`) |
| `sekiro_1_06_enemy_handover.*` | guarded native remote-AI initialization and controller binding (experimental C2) |
| `mod_messages.*` | dispatch of mod messages ≥ 0x80 and type `0x14`; host settings broadcast (`0x81`) |
| `game_overlay.*` | ImGui DX11 (`Present`/`ResizeBuffers` vtable), WndProc, Insert toggle, cursor hooks |
| `sekiro_1_06_ui_overlay.*`, `ui_prefs.*` | hideable top-left FromSoftware-style partner HP/posture HUD (`F9`), live Real Wolf/Phantom skin toggle, and `[Insert]` menu |
| `auto_update_model.hpp`, `auto_updater.*` | native WinHTTP + BCrypt SHA-256 GitHub Releases auto-updater staging `.pending` files for atomic `dinput8_proxy` swap on next launch |
| `sekiro_1_06_lifecycle_hook.*` | `PeekMessageW` IAT hook, game-thread tick, F6/F7/F8/F9 keybinds |
| `sekiro_1_06_local_player_reader.*` | guarded read-only local transform reader |
| `sekiro_1_06_peer_position.*` | latest peer transform bridge for HUD and partner bearing |
| `sekiro_1_06_player_factory*.{hpp,cpp}` | avatar create/place/draw/team/collision; appearance (`0x82`); trigger-file experiments and diagnostics dump |
| `sekiro_1_06_state_relay.*` | private vtable copies of player sessions; taps/feeds engine messages `1`, `0x18`, hit `0x14` |
| `sekiro_1_06_avatar_vitals.*`, `sekiro_1_06_state_hp.hpp` | vitals (`0x80`), prologue+SEH-guarded floating tag refresh, type-1 HP rescaling, local/peer vitals snapshots |
| `sekiro_1_06_peer_name.*` | names (`0x86`), INI + Steam persona fallback, MenuText 331101 via one-entry FMG |
| `pvp_hits.*` | bounded type-`0x14` hit queue and opt-in native hit application canary |
| `duel_bot.*`, `duel_bot_policy.hpp` | opt-in bounded reactive PvP test driver through XInput ordinal 2 |

## Rules

- No code patching: vtable copies, import-table hooks, data writes only.
- Engine calls and writes only on the game thread; worker reads go through `ReadProcessMemory`.
- Core (`src/`) never depends on `mod/`; the proxy includes only `runtime_abi.hpp`.
