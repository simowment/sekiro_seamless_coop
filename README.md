# Sekiro Seamless Co-op

Two-player **Seamless Co-op & PvP** mod for **Sekiro: Shadows Die Twice 1.6.0.0** (Steam, Windows x64),
built with **zero inline code patching** (private vtable copies, IAT hooks, and SEH-guarded native game-thread calls only).

## Features

- **Co-op Mode (default) & Live PvP Switch**: Friendly fire OFF in Co-op, ON with full native lock-on & parry/deflect combat in PvP, switchable at runtime from the `[Insert]` menu (`0x81`).
- **Host-Authoritative Shared Enemies & Bosses**: Idempotent HP/posture/kill reconciliation (`0x83`/`0x84`), drift-gated smooth position & facing sync (`0x87`), Boss Co-op HUD banner (`[BOSS SYNCED]`), and cutscene pause barrier.
- **Native Loot & Quest Item Sharing (`0x8B`)**: Real-time `ItemLotParam` sharing via `MapItemMan::AwardItemLot` (`0x918810`)—works across areas and queues awards during loading screens/cutscenes with zero duplicates.
- **Follow-Host Sculptor's Idol Fast Travel (`0x8C`)**: Automatically follows the host when traveling between Sculptor's Idols (`follow_host_warp=true`), or press **`[F8]`** / menu button to follow on demand.
- **Native Player Projectile Sync (`0x8D`)**: Replicates shurikens & prosthetic projectiles via native `SprjBulletManager` / `CreateBullet` (`0xB1AD20`) with full damage, guard, and deflect support.
- **Hideable FromSoftware-Style Top-Left HUD (`[F9]`)**: Borderless Sekiro-styled top-left partner HP & posture frame (toggleable ON/OFF in `[Insert]` menu and completely hideable with `[F9]` or `show_hud=false`).
- **Live Real Wolf Skin / White Phantom Toggle**: Switch your partner's visual look between **Real Wolf skin** (`chrType=0`) and **White Phantom glow** (`chrType=1`) live in-game without reloading.
- **Built-in GitHub Releases Auto-Updater**: Checks `simowment/sekiro_seamless_coop` Releases asynchronously via Windows WinHTTP, verifies SHA-256 (`SHA256SUMS.txt`) and x64 PE headers, stages `.pending` updates without touching `sekiro_coop.ini`, and swaps them atomically on next launch.

## Quick Install

1. Download the latest `sekiro-seamless-coop-v*-windows-x64.zip` from [GitHub Releases](https://github.com/simowment/sekiro_seamless_coop/releases/latest).
2. Extract the 4 files (`dinput8.dll`, `sekiro_coop_prototype.dll`, `sekiro_coop.ini`, `sekiro_coop_supported_builds.txt`) next to `sekiro.exe`.
3. Launch Sekiro. Press **`Insert`** to open the Co-op menu, **`F9`** to show/hide the top-left HUD, **`F8`** to follow a host Idol warp manually.

Full setup, Tailscale/LAN/Internet guide, and INI reference: [`docs/INSTALL.md`](docs/INSTALL.md).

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
