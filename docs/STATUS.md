# Implementation Status

Updated: 2026-07-13

The first guarded game integration is live: the supported build's local player
transform now reaches an independent network observer. The project remains at
an early stage; this is not a playable co-op release.

## Phase status

| Phase | Status | Evidence | Open gate items |
| --- | --- | --- | --- |
| 0 - reproducibility | Substantially implemented; formal gate open | Initial Git baseline, clean-clone build, dual-toolchain presets/CI, strict builds, private-data policies, inventory tool, save procedure | First remote CI run |
| 1 - reference analysis | Static analysis in progress | Hash-keyed Ghidra project, 968-function pseudocode export, 2,490 direct call edges, and vetted bootstrap/transport map | Complete lifecycle/hook map and dynamic validation |
| 2 - game-independent slice | In progress | Protocol/session lab, explicit delivery classes, raw UDP, GNS v1.6 direct IP, loopback and bounded fault transport, clock synchronization, synchronized interpolation, mutation tests, 30 minutes of simulated session time, short real two-process UDP/GNS smoke tests, graceful GNS leave/listener reuse, incompatible-client release, token-based GNS resume | Separate-process impaired 30-minute gate |
| 3 - bootstrap/version safety | Read-only runtime verified; hook gate failed | Fingerprinted game build, strict supported-build manifest, build refusal matrix, live module load, live host UDP bind, guarded read-only transform observation (live-verified). The provisional forwarding detour + MinHook dependency were removed after a one-spawn-into-world crash (full canary evidence in [`SEKIRO_1_06_SPAWN_FUNCTION.md`](../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md) under "Live test — 2026-07-14"). | Classified title/in-world baselines, reader-only active-role stability, and exact ABI evidence before any future hook |
| 4-12 - game integration through release | Initial transform slice active | Independent memory probe and network observer matched real local position/yaw; no writes or remote avatar | Semantic object checks, lifecycle/velocity evidence, then remote character creation |

GNS remains lab-only and is not linked into the injected DLL; runtime wiring is
deferred to the bootstrap/network-integration phases rather than counted as a
completed Phase 2 gate.

## Current local verification matrix

Clean local runs on 2026-07-13 after the architecture reorganization. These
checks do not launch Sekiro; the failed forwarding canary is recorded separately:

| Preset | Result | Extra coverage |
| --- | ---: | --- |
| MinGW x64 debug | 28/28 passed | Strict baseline, split session suites, probes/tool wrapper, manifest rejection matrix, simulated soak, proxy/runtime two-process UDP |
| MSVC x64 debug | 28/28 passed | Loader/runtime integration and full non-GNS regression suite |
| MSVC x64 release | 28/28 passed | Release binaries, loader/runtime integration, and full non-GNS regression suite |
| MSVC x64 debug + GNS | 30/30 passed | Dynamic lab-only GNS dependencies, real GNS delivery/lifecycle, separate-process GNS, and proxy/runtime UDP |

These counts include the Python-registered inventory and two-process tests.
Without a Python 3 interpreter, CMake deliberately registers fewer tests.

The regenerated development package is
`sekiro-seamless-coop-0.1.0-windows-x64.zip`, SHA-256
`5C141B849D845E15BEDC2A56967265C52D7FE9C295C8FA875F7BCDF3DCAD3EA2`.
The archive contains exactly the frozen four-file payload.

## Implemented safety corrections

- Reconnect attempts cannot rewind the receive sequence baseline or extend a
  fixed retry deadline through replay.
- The configured host is resolved once and pinned; fresh and resumed Welcome
  messages have distinct session/mode checks.
- Session/reconnect secrets use an injected OS cryptographic random source and
  fail closed on entropy errors.
- Reconnect is unavailable unless both peers negotiated that capability.
- Graceful host departure stops the client instead of silently joining a new
  session; abrupt transport loss enters the bounded resume flow.
- Protocol text/ranges/ticks, transport queues, signature patterns, and work per
  session tick are bounded.
- Protocol 0.3 control types carry the reliable flag, GNS enforces it, and raw
  UDP downgrades are counted explicitly.
- Correlated four-timestamp probes reject replayed, impossible, excessive-RTT,
  and excessive-jump samples; `coop_lab` presents buffered snapshots on the
  estimated remote clock.
- Graceful GNS shutdown makes a bounded best-effort drain of reliable control
  before close, preserves unread messages across the close callback, and proves
  a fresh second session can reuse the host listener without advancing the
  session timeout clock.
- Remote GNS close is surfaced after queued messages drain, allowing immediate
  resumable transition. A real-GNS regression preserves the original session
  ID and reconnect token across the drop; another proves a rejected incompatible
  client cannot monopolize the one-peer listener.
- Oversized inbound GNS messages are rejected at the adapter boundary and the
  candidate connection is released; a raw-GNS-to-valid-client regression proves
  the same listener remains usable.
- A raw GNS peer that connects but sends no protocol message is released after
  the three-second pre-admission bound, and the same listener then accepts a
  valid client.

## Pet-project security scope

The current target is a private two-player pet project between trusted peers,
normally over loopback or LAN/direct IP. Passwords, certificates, Steam
identity, public matchmaking, hostile-peer rate limiting, ICE, and relay
services are deferred. GNS direct IP still provides encrypted transport, but
without certificates or a separately shared secret it is not authenticated.

Bounds checking, exact protocol/build matching, game-thread memory access,
clean DLL lifecycle, and save backups are not deferred: they protect the game
and saves from ordinary bugs rather than sophisticated attackers.

## Minimal-mock rule

The release runtime contains no mock game behavior. Test-only libraries contain
only a moving transform source plus network/clock/random instruments needed to
exercise infrastructure. They do not model enemies, combat, traversal,
animation IDs, health/posture, events, progression, inventory, or saves.
Gameplay contracts will be added only from reproducible Sekiro evidence.
