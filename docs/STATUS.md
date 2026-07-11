# Implementation Status

Updated: 2026-07-11

The project is approximately **50% through the prerequisites for a first safe
no-op in-game test**, and roughly **8-10% through the complete mod roadmap**.
These are engineering estimates, not release claims.

Real-game testing is currently blocked because Sekiro Steam App `814380` is not
installed on this machine. See `docs/GAME_TEST_PREREQUISITES.md`.

## Phase status

| Phase | Status | Evidence | Open gate items |
| --- | --- | --- | --- |
| 0 - reproducibility | Substantially implemented; formal gate open | Initial Git baseline, clean-clone build, dual-toolchain presets/CI, strict builds, private-data policies, inventory tool, save procedure | Authentic reference permission record; first remote CI run |
| 1 - reference analysis | Partial static evidence | Sanitized v2.05 PE/architecture/behavior report with hashes and uncertainty labels | Canonical authorized intake, Ghidra project, complete lifecycle/hook map, dynamic validation |
| 2 - game-independent slice | In progress | Protocol/session/UDP lab, loopback and bounded fault transport, interpolation, mutation tests, 30-minute simulated soak | Reliable ordered control channel, authentication/admission limits, clock synchronization, separate-process fault gate, production transport |
| 3 - bootstrap/version safety | Early offline work | Stable no-op runtime ABI, OS CSPRNG, bounded signature scanner | Legal game install/fingerprint, version manifest, loader decision, no-op load, unsupported-build refusal, 50-cycle lifecycle evidence |
| 4-12 - game integration through release | Not started | None claimed | Requires verified game contracts and every later masterplan gate |

## Implemented safety corrections

- Reconnect attempts cannot rewind the receive sequence baseline or extend a
  fixed retry deadline through replay.
- The configured host is resolved once and pinned; fresh and resumed Welcome
  messages have distinct session/mode checks.
- Session/reconnect secrets use an injected OS cryptographic random source and
  fail closed on entropy errors.
- Reconnect is unavailable unless both peers negotiated that capability.
- Host departure stops the client instead of silently joining a new session.
- Protocol text/ranges/ticks, transport queues, signature patterns, and work per
  session tick are bounded.
- Header flags accept only zero until real reliable delivery exists; the raw UDP
  lab does not pretend to provide production security or ordering.

## Minimal-mock rule

The release runtime contains no mock game behavior. Test-only libraries contain
only a moving transform source plus network/clock/random instruments needed to
exercise infrastructure. They do not model enemies, combat, traversal,
animation IDs, health/posture, events, progression, inventory, or saves.
Gameplay contracts will be added only from reproducible Sekiro evidence.
