# mod/

Injected code running inside `sekiro.exe` 1.6.0.0. Engine facts behind every offset:
`analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`.

## Threads

| Thread | Entry | Allowed |
| --- | --- | --- |
| Game | `PeekMessageW` IAT hook (`sekiro_1_06_lifecycle_hook`) → `mod_messages::tick`, `player_factory::poll_trigger_files`, `GameThreadMailbox` | engine calls, memory writes |
| Worker (~60 Hz) | `mod_runtime.cpp` | session tick, native-state pump, `ReadProcessMemory` reads only |
| Render | DXGI `Present` vtable hook (`game_overlay`) | ImGui drawing |

## Files

| File | Role |
| --- | --- |
| `dinput8_proxy.cpp`, `runtime_abi.hpp` | proxy DLL and frozen C ABI (version 3) |
| `mod_runtime.cpp` | session start, worker, native-state pump (blob = `[u8 type][payload]`), host-port fallback to client |
| `supported_build_check.*` | executable SHA-256 allowlist |
| `crash_telemetry.*` | crash log + minidump beside the DLL |
| `game_thread_mailbox.*` | queue of work for the game thread |
| `iat_patch.*` | import-table patching of `sekiro.exe` |
| `game_overlay.*` | ImGui DX11 (Present/ResizeBuffers vtable), WndProc, Insert toggle, cursor hooks (`ClipCursor`/`SetCursorPos`/`GetCursorPos`) |
| `sekiro_1_06_ui_overlay.*` | HUD + menu: mode, enemy sync toggles, name, lobbies, diagnostics |
| `game_mode.*` | runtime co-op/PvP mode (ini default) |
| `mod_messages.*` | dispatch of mod messages ≥ 0x80; host settings (0x81) |
| `sekiro_1_06_lifecycle_hook.*` | game-thread tick, F5 debug scan (legacy) |
| `sekiro_1_06_local_player_reader.*` | guarded read-only local transform reader |
| `sekiro_1_06_peer_position.*` | latest peer transform for UI |
| `sekiro_1_06_player_factory*.{hpp,cpp}` | avatar create/place/draw/team/collision; appearance (0x82); trigger-file experiments and diagnostics dump |
| `sekiro_1_06_state_relay.*` | private vtable copies of player sessions; taps/feeds engine messages 1, 0x18, hit 0x14 |
| `sekiro_1_06_avatar_vitals.*` | vitals (0x80), HP rescale inside type-1 messages, avatar tag kept visible |
| `sekiro_1_06_peer_name.*` | names (0x86), MenuText 331101 via a one-entry FMG |
| `sekiro_1_06_enemy_sync.*` | enemy HP/posture (0x83/0x84), AI records (0x85, experimental) |
| `sekiro_1_06_character_spawner.*`, `sekiro_1_06_dispatch_canary.*`, `sekiro_1_06_remote_player_writer.*` | dead experiments, still built (delete; see PLAN tech debt) |

## Rules

- No code patching: vtable copies, import-table hooks, data writes only.
- Engine calls and writes only on the game thread; worker reads go through `ReadProcessMemory`.
- Core (`src/`) never depends on `mod/`; the proxy includes only `runtime_abi.hpp`.
