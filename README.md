# Sekiro Seamless Co-op

An independent, work-in-progress native co-op runtime for Sekiro: Shadows Die
Twice. This repository currently proves game-independent architecture and safe
build/runtime boundaries. It provides an **installable development build**, but
not yet playable co-op.

## Current milestone

The Phase 0 baseline builds with MinGW-w64 and MSVC x64, and the Phase 2
network slice now runs between two independent local processes over raw UDP or
GameNetworkingSockets direct IP. Implemented pieces include:

- A byte-explicit, bounded protocol with build/capability negotiation, session
  and sender binding, sequence rejection, reconnect tokens, and clean leave.
- Explicit reliable-control and unreliable-realtime transport classes. `CoopSession`
  maintains independent control and realtime sequence watermarks. The pinned GNS
  v1.6.0 backend implements reliable-ordered and best-effort-unreliable delivery
  semantics on an active connection; raw UDP records every control downgrade.
- Raw UDP for laboratory use, in-memory loopback, deterministic network fault
  injection, 30 minutes of simulated session time under unreliable-traffic
  impairment, two-process UDP/GNS smoke tests, a real-GNS graceful leave/fresh
  rejoin regression with a reused listener, listener recovery after rejecting
  an incompatible client, token-resume regressions, four-timestamp clock-offset
  estimation, and synchronized snapshot interpolation.
- Injected transport, clock, logger, and random-source interfaces.
- A `dinput8.dll` proxy and narrow C ABI runtime that can establish an opt-in
  host/client UDP session. Active roles read the fingerprinted build's local
  player transform through a guarded, read-only reader; `role=disabled` remains
  memory-inert.
- SHA-256/PE inventory tooling, a redacting packet inspector, and a provisional
  clean-room static report for the locally supplied Sekiro Online v2.05 reference.

The synthetic game adapter remains limited to `coop_lab_support`. The production
runtime instead transmits the verified local Sekiro position, yaw, and derived
velocity. It does not write game memory or model enemies, combat, traversal,
progression, events, or saves.

The injected runtime is also covered by a two-process integration path:
proxy forwarding -> runtime bootstrap -> INI host/client configuration -> UDP
handshake -> bidirectional test-runtime `PlayerState` packets -> explicit clean
shutdown. The production runtime's read-only transform path is separately
verified in the live game. See `docs/INSTALL.md`.

## Build and test

Requirements are CMake 3.20+ and an x64 C++20 compiler. Python 3 enables the
inventory and two-process integration tests; without it CMake registers fewer
tests. The checked-in presets treat warnings as errors.

```powershell
cmake --preset mingw-x64-debug
cmake --build --preset mingw-x64-debug
ctest --preset mingw-x64-debug
```

For Visual Studio 2022 Build Tools:

```powershell
cmake --preset msvc-x64-debug
cmake --build --preset msvc-x64-debug
ctest --preset msvc-x64-debug
```

The optional direct-IP GNS build uses the pinned `vcpkg.json` manifest. Set
`VCPKG_ROOT` to a current vcpkg checkout, then run:

```powershell
$env:VCPKG_ROOT = "C:/vcpkg"
cmake --preset msvc-x64-gns-debug
cmake --build --preset msvc-x64-gns-debug
ctest --preset msvc-x64-gns-debug
```

This preset is a dynamically linked lab/test build and is intentionally
excluded from the four-file production package.

Manual GNS peers use `coop_lab.exe gns-host [port]` and
`coop_lab.exe gns-join <numeric-ip> [port]`. This first backend supports one
peer and numeric direct-IP addresses; ICE, relays, Steam invites, and DNS are
deliberately excluded.

Run the real-UDP local lab with:

```powershell
build\mingw-x64-debug\bin\coop_lab.exe self-test
```

The packet inspector accepts a captured binary datagram or hexadecimal bytes;
it redacts player names and reconnect tokens.

## Safety and current blockers

- Raw UDP is an explicitly downgraded laboratory path. GNS direct IP supplies
  encrypted reliable/unreliable transport, but this pet-project milestone does
  not authenticate peer identity with certificates, passwords, or an
  out-of-band secret.
- One Sekiro 1.6.0.0 executable is fingerprinted; the proxy/runtime module load,
  supported-build allowlist, refusal matrix, and live host bind are verified.
  A validated signature and guarded pointer chain now support read-only local
  transform observation (live-verified). A provisional forwarding detour crashed
  during its first in-world canary and was removed with its MinHook dependency.
  Active roles currently install no game hook. Game-thread commands and memory
  writes remain gated on a verified native lifecycle and call contract.
- Saves, reference binaries, raw analysis data, and diagnostics stay private and
  uncommitted.

See `docs/MASTER_PLAN.md`, `docs/PROTOCOL.md`, and
`analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md` for the roadmap, exact wire
contract, safety gates, and reference-derived architectural evidence.
