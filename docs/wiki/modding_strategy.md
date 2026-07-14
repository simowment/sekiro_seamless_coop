# Modding Strategy

What we copy from Sekiro Online, what we replace, and what we
intentionally do not inherit. A clean-room stance in five bullets.

## Coexistence and clean-room stance

We are writing an independent runtime. We do not redistribute, embed,
patch into, or otherwise reuse the reference DLL's binary. We use
it as evidence to constrain our own design and to know what to
deliberately not do.

## What we copy (conceptually)

| Concept | Notes |
|---|---|
| Per-frame broadcast of position/yaw/state | Same wire-level shape (`PlayerState` per peer interval) |
| Bounded decode/dispatch on inbound | Both runtime + reference do bounded validation before mutating state |
| Capability negotiation before applying game state | Both refuse incompatible peers before letting them in |
| Version-string + manifest allowlist against any executable | Reference uses remote WinHTTP; we use a local manifest |
| Live crash context with module identity | Reference has unhandled-exception filter; we use the same idea with structured logs |
| Debug overlay with peer/latency | Reference ships an F1 overlay; we leave ours minimal |

## What we replace

| Reference behavior | Our alternative |
|---|---|
| DirectInput 8 proxy (mandatory Steam-ready) | Our proxy is identical in shape, but the runtime does not require Steam |
| SteamNetworkingSockets transport | Direct IP via [`coop::GnsTransport`](../../include/coop/gns_transport.hpp) |
| WinHTTP `VERSION`/`DATA` remote authority | Local [`config/sekiro_coop_supported_builds.txt`](../../config/sekiro_coop_supported_builds.txt) |
| Steam lobby / matchmaking | Direct-IP endpoint chosen in `sekiro_coop.ini` |
| SteamNetworkingSockets `k_ESteamNetworkingConnectionState_*` callback | Same shape with GNS connection state callbacks |
| Steam auth tickets | Pet-project token (not a production boundary) |
| D3D11 + ImGui overlay (heavy) | HTML or no overlay by default; ship only what is needed |

## What we do **not** inherit

| Reference pattern | Why not |
|---|---|
| Mandatory Steam bootstrap | Out-of-scope for pet-project direct-IP milestone |
| Compiled-in service endpoints | Avoids accidental traffic to legacy services |
| SteamNetworkingSockets 250-slot manager as runtime cache | We have one peer only |
| Opaque mutable remote DATA | Our version policy is local-first |
| Absolute Sekiro addresses outside guarded manifest | All values are fingerprinted and suffix-named |
| Raw unowned worker threads | All workers are owned with cooperative cancellation |
| Death-driven disconnect | We expect seamless rejoin, not session kill |
| Bundled proprietary font | Open-licensed or system fallback only |
| Monolithic service-locator runtime | All boundaries are explicit (`core` / `mod` / `apps`) |

## Architectural independence

Five boundaries matter for our clean-room stance. Each must be
tested independently:

1. **Bootstrap** — proxy loads system DLL, runtime loads from disk.
2. **Game adapter** — fingerprinted, signed, validated per build.
3. **Transport** — independent of any SDK type internals.
4. **Session** — capability negotiation, reconnect, timeouts.
5. **Simulation bridge** — entity IDs, snapshots, interpolation,
   ownership, transitions.

No boundary imports from another boundary that does not depend on it
already. See [`AGENTS.md`](../../AGENTS.md) "Allowed Dependencies".

## When we borrow an implementation detail

Even clean-room implementations sometimes need to call the same
engine function. When that happens:

- We cite the reference DLL's RVA only in `analysis/notes/` (where the
  provenance chain stays private and hash-keyed).
- We **never** reproduce the decompiled code, signature bytes, or
  proprietary text in our source.
- We port the **behavior** (e.g. "patch a vtable at offset `+0x20`")
  and write the algorithm ourselves against our build's own
  fingerprinted prologue.

## Open-source stance

The entire `sekiro_seamless_coop` repo is itself a clean-room
implementation. Our runtime must:

- Stay optional and self-contained.
- Not break for users who set `role = disabled`.
- Never silently change `INI` defaults across upgrades.

We deliberately name neither competing mods nor forges here so this
doc does not drift if URLs change.

## See also

- [`SEKIRO_ONLINE_V205_STATIC_REPORT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md) §8
- [`AGENTS.md`](../../AGENTS.md) — the rules this page distills into a
  strategy
- [`MASTER_PLAN.md`](../MASTER_PLAN.md) §2 — definition of done
- [`STATUS.md`](../STATUS.md) — current scope and limits
