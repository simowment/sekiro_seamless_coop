# Sekiro Seamless Co-op

An independent, work-in-progress native co-op runtime for Sekiro: Shadows Die
Twice. This repository currently proves game-independent architecture and safe
build/runtime boundaries. It is **not yet an installable or playable mod**.

## Current milestone

The Phase 0 baseline builds with MinGW-w64 and MSVC x64, and the first Phase 2
network slice runs between two local peers. Implemented pieces include:

- A byte-explicit, bounded protocol with build/capability negotiation, session
  and sender binding, sequence rejection, reconnect tokens, and clean leave.
- Raw UDP for laboratory use, in-memory loopback, deterministic network fault
  injection, a 30-minute simulated fault soak, and snapshot interpolation.
- Injected transport, clock, logger, random-source, game-adapter, and save-overlay
  interfaces.
- A narrow C ABI placeholder runtime that deliberately touches no game memory.
- SHA-256/PE inventory tooling, a redacting packet inspector, and a provisional
  clean-room static report for the locally supplied Sekiro Online v2.05 reference.

The only synthetic game adapter is a lab-only moving transform used to exercise
session timing. It is linked into `coop_lab_support`, not the runtime DLL, and
does not model enemies, combat, traversal, progression, events, or saves. Those
contracts must come from verified Sekiro observations rather than invented mocks.

## Build and test

Requirements are CMake 3.20+, an x64 C++20 compiler, and Python 3 for the input
inventory tests. The checked-in presets treat warnings as errors.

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

Run the real-UDP local lab with:

```powershell
build\mingw-x64-debug\bin\coop_lab.exe self-test
```

The packet inspector accepts a captured binary datagram or hexadecimal bytes;
it redacts player names and reconnect tokens.

## Safety and current blockers

- Raw UDP is not a production security boundary and reliable ordered control
  delivery is not implemented yet. Production will use an authenticated,
  encrypted maintained transport.
- The runtime refuses to claim any game support: executable fingerprinting,
  version manifests, validated signatures, hooks, and game-thread commands are
  still required before touching Sekiro memory.
- Sekiro is not currently installed in either configured Steam library on this
  development machine, so executable fingerprints and in-game tests are blocked.
- Reference-analysis permission evidence and canonical private intake are still
  required under `reference/authorized/`; the public report remains provisional.
- Saves, reference binaries, completed permission records, raw analysis data,
  and diagnostics stay private and uncommitted.

See `docs/MASTER_PLAN.md`, `docs/PROTOCOL.md`, `docs/THREAT_MODEL.md`, and
`analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md` for the roadmap, exact wire
contract, safety gates, and reference-derived architectural evidence.
