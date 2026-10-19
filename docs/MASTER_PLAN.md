# Sekiro Seamless Co-op — Master Plan

Updated: 2026-10-19. Long-term goals and rules. Current status and todo: `docs/PLAN.md`.

## Objective

Persistent two-player co-op (plus optional PvP) for Sekiro 1.06 on Windows, Elden Ring Seamless
Co-op style: host or join from inside the game, stay connected through deaths and area
transitions, fight enemies and bosses together, keep each save safe.

## Definition of done

1. Drop-in files (`dinput8.dll` proxy + runtime DLL + ini); vanilla files untouched.
2. Host/join from the game (Steam lobby + password); clean leave and reconnect.
3. Each player sees the other move, animate, attack, deflect, take damage, die and respawn.
4. Enemies and bosses have one host-authoritative outcome (HP, posture, AI, death, rewards).
5. Idols, doors, cutscenes, warps and deaths behave deterministically for both.
6. Saves cannot be corrupted; each player keeps their own progress.
7. Two-hour campaign soak and boss suite without crash or permanent desync.
8. Unsupported executables fail closed with a clear message.

Later (only after the above): more players, other storefronts, mod compatibility.

## Engineering rules

- Host decides enemy AI, damage, posture breaks, boss phases, world flags, rewards, transitions.
  Each player owns their own character.
- Reuse the engine's own systems first (native netcode messages, NPC player factory,
  `NetAIManipulator`, tag/name UI); emulate only what is missing.
- No code patching: private vtable copies and import-table hooks only; every engine call and
  memory write runs on the game thread (lifecycle hook / `GameThreadMailbox`).
- Every address is tied to the one fingerprinted `sekiro.exe` (1.6.0.0) and documented with
  evidence in `analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`.
- Network data is untrusted: validate type, length and range before touching game memory.
- Save writes need an explicit policy and backups before any co-op session.

## Architecture (as built)

| Layer | Where | Notes |
| --- | --- | --- |
| Proxy | `mod/dinput8_proxy.cpp` | forwards DirectInput, loads the runtime, frozen C ABI |
| Runtime | `mod/mod_runtime.cpp` | session, worker thread, native-state pump |
| Game thread | `mod/sekiro_1_06_lifecycle_hook.cpp` | `PeekMessageW` IAT hook, per-frame ticks |
| Players | `sekiro_1_06_player_factory*`, `state_relay`, `avatar_vitals`, `peer_name` | avatar + relayed engine messages |
| Enemies | `sekiro_1_06_enemy_sync` | C1 HP/posture, C2 AI records |
| Mod messages | `mod/mod_messages.cpp` | dispatch of types ≥ 0x80 |
| UI | `game_overlay` (ImGui DX11), `sekiro_1_06_ui_overlay` | menu, HUD, diagnostics |
| Core | `src/`, `include/coop/` | protocol, session, UDP/GNS/Steam transports |

Protocol: `docs/PROTOCOL.md` (engine blobs travel as `NativeState`, type 13).

## Milestones

| Milestone | Content | Status |
| --- | --- | --- |
| A | Transport, session, build check, read-only player reader | done |
| B | Visible remote player: spawn, render, move, animate, PvP basics, name, HP | mostly done |
| C | Enemies: HP/posture (C1), AI (C2), aggro (C3), bosses (C4) | in progress |
| D | World: event flags, pickups, idols, cutscenes, saves | not started |
| E | Join flow: Steam lobby + password, native items, settings persistence | not started |
| F | Hardening: soak tests, crash-free reconnects, release packaging | not started |

## Key risks

- Boss scripts assume one player: encounter-specific adapters may be needed.
- Save corruption: per-player saves, backups, never write the peer's progress.
- Latency vs deflects: deflect is decided on the victim's machine from the synced animation.
- Game updates: everything is pinned to one executable hash; fail closed otherwise.
