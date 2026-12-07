# sekiro_seamless_coop/ — Root Map

## Responsibility

Produces a seamless co-op / PvP mod for Sekiro 1.6.0.0 via `dinput8.dll` proxy injection.
**Current stage**: playable two-player Co-op and PvP prototype. Both peers render as real
in-game `PlayerIns` avatars driven by relayed native engine state (`1`, `0x18`), with explicit
host-synced Co-op/PvP rules (`0x81`), idempotent host-authoritative enemy HP/posture/kill sync
(`0x83`/`0x84`) and drift-gated pose sync (`0x87`), partner HUD with vitals/compass/pings (`0x88`)
and safe regroup warp, and an ImGui DX11 overlay (`Insert` menu, `F9` HUD). All engine calls run
on the game thread via the `PeekMessageW` IAT hook and `GameThreadMailbox` with no code patching.

## System Entry Points & Artifact Names

| Artifact | Shipped as | Role |
|----------|-----------|------|
| `dinput8.dll` | `dinput8.dll` | Proxy DLL: forwards `DirectInput8Create`, lazy-loads runtime |
| `sekiro_coop_prototype.dll` | `sekiro_coop_prototype.dll` | Runtime DLL: session, guarded reader, worker thread |
| `sekiro_coop.ini` | `sekiro_coop.ini` | User config: role, ports, host, display name |
| `sekiro_coop_supported_builds.txt` | `sekiro_coop_supported_builds.txt` | Build-allowlist manifest |

All four are resolved relative to the proxy DLL directory. The lab executable
`coop_lab.exe` is a dev-only harness, never shipped.

## Directory Map

| Directory | Responsibility | Submap |
|-----------|---------------|--------|
| `include/coop/` | Game-independent public contracts: protocol, session, transport, clock, interpolation, random, logger, signature scanner, mocks | [`include/coop/codemap.md`](include/coop/codemap.md) |
| `src/` | Core static-library implementation. No knowledge of Sekiro or the proxy | [`src/codemap.md`](src/codemap.md) |
| `mod/` | Injected DLLs: `dinput8_proxy.cpp`, `mod_runtime.cpp`, build-specific read-only reader | [`mod/codemap.md`](mod/codemap.md) |
| `apps/` | `coop_lab.cpp` — developer test harness, never shipped | [`apps/codemap.md`](apps/codemap.md) |
| `tools/` | Offline scripts/probes/inventory (Python, PowerShell). Not linked into runtime | [`tools/codemap.md`](tools/codemap.md) |
| `tests/` | C++ + Python + PowerShell suites; link core/mod artifacts and execute app/tool subprocesses | [`tests/codemap.md`](tests/codemap.md) |
| `config/` | `sekiro_coop.ini` + `sekiro_coop_supported_builds.txt` — shipped alongside DLLs | [`config/codemap.md`](config/codemap.md) |
| `docs/` | Maintained contracts: install, protocol, master plan, status, research, test prerequisites, save backup | [`docs/codemap.md`](docs/codemap.md) |
| `analysis/` | Reverse-engineering evidence. `notes/` committed; `ghidra/`, `captures/`, `x64dbg/` private/gitignored | [`analysis/codemap.md`](analysis/codemap.md) |

## CMake Target & Dependency Graph

### Static libraries
```
coop_core (STATIC) ─── session, protocol, udp_transport, clock_offset_estimator,
│                      interpolation, random, signature_scanner
│                      Links: Threads::Threads, ws2_32, bcrypt (PUBLIC), PIC ON
│
├── coop_gns_transport (STATIC, if COOP_ENABLE_GNS)
│   └── gns_transport.cpp, links GameNetworkingSockets::shared, MSVC x64 only
│
├── coop_net_test_support (STATIC, test-only)
│   └── loopback_transport, fault_injecting_transport — never in production DLL
│
└── coop_lab_support (STATIC, lab-only)
    └── mock_game_adapter — never shipped
```

### Shared DLLs (production)
```
sekiro_coop (SHARED) ─── mod_runtime.cpp + local_player_reader
│   └── PRIVATE coop_core
│   Output: sekiro_coop_prototype.dll
│
sekiro_coop_dinput8_proxy (SHARED, WIN32) ─── mod/dinput8_proxy.cpp only
│   No project dependency beyond mod/runtime_abi.hpp
│   Output: dinput8.dll
│
sekiro_coop_test_runtime (SHARED) ─── mod_runtime.cpp (SEKIRO_COOP_TEST_BUILD)
│   Output: sekiro_coop_test_runtime.dll
```

### Executables
```
coop_lab ─── PRIVATE coop_lab_support, [coop_gns_transport (if GNS)]
packet_inspect ─── PRIVATE coop_core
C++ test executables ─── link the relevant production/test-support targets
Python/PowerShell tests ─── execute built apps, DLL harnesses, and tools
```

### Presets

| Preset | Compiler | Vcpkg triplet | GNS |
|--------|----------|----------------|-----|
| `mingw-x64-debug` | MinGW-w64 | None | No |
| `msvc-x64-debug` | MSVC 2022 | `x64-windows-static-md` | No |
| `msvc-x64-gns-debug` | MSVC 2022 | `x64-windows` | Yes |
| `msvc-x64-release` | MSVC 2022 | `x64-windows-static-md` | No |

Build: `cmake --preset <name> && cmake --build --preset <name>`  
Test: `ctest --preset <name>`

### Dependency Rules

- `include/coop/` (core) never depends on `mod/`, `apps/`, `tests/`.
- `mod/dinput8_proxy.cpp` includes only `runtime_abi.hpp` — no `coop/` headers.
- `coop_net_test_support` explicitly excluded from `sekiro_coop` (production DLL).
- No circular dependencies — all arrows point inward toward core.

## Runtime Data / Control Flow

```
sekiro.exe
  └── LoadLibrary("dinput8.dll")
       └── DirectInput8Create(first call)
            ├── resolve_dinput8_impl → LoadLibraryExW(system dinput8)
            ├── Forward to real DirectInput8Create
            └── load_runtime_impl
                 ├── Find sibling sekiro_coop_prototype.dll + sekiro_coop.ini
                 ├── Parse INI → SekiroCoopRuntimeConfig
                 ├── sekiro_coop_runtime_initialize(&config)
                 │    ├── verify_supported_build (SHA-256 of .exe against manifest)
                 │    ├── Create Sekiro106LocalPlayerReader
                 │    ├── Create coop::CoopSession, session->start(config)
                 │    └── Spawn worker thread (~60 Hz)
                 │
                 └── worker_main loop:
                      ├── g_mutex.lock()
                      ├── reader->read() → optional<PlayerState>
                      ├── session->tick(optional<PlayerState>)
                      │    ├── drain transport receive → process_datagram
                      │    ├── (connected) send PlayerState at interval
                      │    ├── (connected) send Heartbeat / ClockProbe
                      │    └── peer timeout detection
                      ├── publish_session_status()
                      ├── g_mutex.unlock()
                      └── sleep 16ms - elapsed (or yield)
```

### Threading Ownership

| Thread | Code | Sync | Restrictions |
|--------|------|------|-------------|
| Game main | `DirectInput8Create` → init | `INIT_ONCE` (proxy), `g_lifecycle_mutex` (runtime) | No blocking in DllMain |
| Worker | `worker_main` → `reader->read()` → `session->tick()` | `g_mutex` | ~60 Hz |
| Any | `query_status` | `g_mutex` (cached read) | Never touches session |

## Frozen Contracts

### ABI / API (breaking change requires version bump)
- `dinput8.dll`, `sekiro_coop_prototype.dll` — artifact names.
- `DirectInput8Create` — forwarded export signature.
- `SekiroCoopRuntimeConfig` struct size = 312 bytes.
- `SekiroCoopRuntimeStatus` struct size = 64 bytes.
- `kSekiroCoopRuntimeAbiVersion` = 3.
- All six `sekiro_coop_runtime_*` exports: names, signatures, semantics.
- Package: 4 files resolved relative to proxy DLL directory.

### Private / Generated (never committed)
- `.cache/` — build system cache, dev tools.
- `build/`, `build_*/`, `_CPack_Packages/` — build artifacts.
- `reference/private/` — local reference binaries.
- `analysis/ghidra/`, `analysis/captures/`, `analysis/x64dbg/` — RE databases.
- `*.gpr`, `*.rep`, x64dbg workspaces, packet captures, raw input inventories.

## Where to Start

| Task | Start Here |
|------|-----------|
| Understand wire protocol | [`include/coop/protocol.hpp`](include/coop/protocol.hpp), [`docs/PROTOCOL.md`](docs/PROTOCOL.md) |
| Understand session state machine | [`include/coop/session.hpp`](include/coop/session.hpp), [`src/session.cpp`](src/session.cpp) |
| Build + run tests | [`CMakePresets.json`](CMakePresets.json), [`README.md`](README.md) |
| Add a new transport backend | [`include/coop/transport.hpp`](include/coop/transport.hpp) (implement `ITransport`) |
| Modify packet types | [`include/coop/protocol.hpp`](include/coop/protocol.hpp) + `src/protocol.cpp` |
| Modify session behavior | `include/coop/session.hpp` + `src/session.cpp` |
| Add game-specific reader | `mod/sekiro_1_06_local_player_reader.*` |
| Investigate future hook candidates | `analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md` and private hash-keyed analysis workspace |
| Understand injection lifecycle | `mod/dinput8_proxy.cpp` + `mod/mod_runtime.cpp` + `mod/runtime_abi.hpp` |
| Add/verify build-specific offsets | `analysis/notes/` reports + `mod/sekiro_1_06_*` source |
| Run lab harness (no game) | `coop_lab.exe self-test` (in-process) or `host`/`join` (loopback) |
