# Sekiro Seamless Co-op

Work-in-progress two-player co-op / PvP mod for Sekiro: Shadows Die Twice 1.6.0.0 (Steam,
Windows x64), in the spirit of Elden Ring Seamless Co-op.

**Works today:** two-player **Co-op mode** (default: friendly fire off, shared host-authoritative
enemies with idempotent damage reconciliation and smooth pose sync, live Partner HUD with
HP/posture/distance/compass, safe **Warp to Partner** regrouping, quick callout pings, INI
settings persistence) plus runtime **PvP mode** switch, real in-game partner avatar with exact
position/animations/name/HP bar, and ImGui overlay (`Insert` menu, `F9` HUD). **In progress:**
live verification of the updated enemy sync & partner warp, boss/world state sync, and Steam
password lobbies. Status and todo: [`docs/PLAN.md`](docs/PLAN.md).

## How it works

A `dinput8.dll` proxy loads the runtime into the game. The runtime reuses the engine's own
leftover netcode: it creates the peer as an engine player (`WorldChrMan::CreatePlayer`) and relays
the engine's native per-player messages between the two games over its own UDP/Steam session.
No game code is patched (private vtable copies and import-table hooks only); all engine calls run
on the game thread. Engine facts with evidence: `analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`.

## Build and test

CMake 3.20+, Visual Studio 2022 Build Tools (x64), Python 3 for the integration tests.

```powershell
cmake --preset msvc-x64-debug
cmake --build --preset msvc-x64-debug
ctest --preset msvc-x64-debug
```

Install and settings: [`docs/INSTALL.md`](docs/INSTALL.md). Wire protocol:
[`docs/PROTOCOL.md`](docs/PROTOCOL.md). Goals and rules: [`docs/MASTER_PLAN.md`](docs/MASTER_PLAN.md).

## Animation preview tool

The [offline animation viewer](tools/animation_preview/README.md) browses extracted Sekiro clips
with a 3D viewport, playback and scrubbing. It runs independently of the mod.

## Repository map

| Path | Content |
| --- | --- |
| `mod/` | proxy, runtime, game adapter (see `mod/codemap.md`) |
| `src/`, `include/coop/` | protocol, session, transports |
| `apps/`, `tests/` | lab tool, unit and two-process tests |
| `tools/` | Ghidra export wrapper and scripts, probes |
| `analysis/notes/` | reverse-engineering facts |

Saves, game binaries, reference-mod binaries and Ghidra projects stay out of the repository.
