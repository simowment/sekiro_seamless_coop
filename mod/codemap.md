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
| `coop_partner.*` | partner HUD snapshot, 8-way relative compass, `0x88` callout pings, event toast feed, SEH-guarded regroup warp |
| `enemy_sync_model.hpp`, `sekiro_1_06_enemy_sync.*` | host-authoritative enemy HP/posture/death ledger (idempotent `0x83`/`0x84`), drift-gated smooth pose sync (`0x87`), experimental AI relay (`0x85`) |
| `sekiro_1_06_enemy_handover.*` | guarded native remote-AI initialization and controller binding (experimental C2) |
| `mod_messages.*` | dispatch of mod messages ≥ 0x80 and type `0x14`; host settings broadcast (`0x81`) |
| `game_overlay.*` | ImGui DX11 (`Present`/`ResizeBuffers` vtable), WndProc, Insert toggle, cursor hooks |
| `sekiro_1_06_ui_overlay.*` | Co-op HUD (partner HP/posture/distance/direction, event toasts) and `[Insert]` menu |
| `sekiro_1_06_lifecycle_hook.*` | `PeekMessageW` IAT hook, game-thread tick, F6/F7/F9 keybinds |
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
