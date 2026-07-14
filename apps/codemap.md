# apps/

## Responsibility

Local developer-facing test harnesses and integration probes. **No production code.**

Single executable `coop_lab` — exercises core session, transport, clock sync, and interpolation pipelines in-process or across real processes without a game engine or injected DLL.

## CMake Target

```
coop_lab (executable)
  ├── apps/coop_lab.cpp
  ├── PRIVATE coop_lab_support          → mock_game_adapter.cpp (static)
  └── PRIVATE [coop_gns_transport]      → only when COOP_ENABLE_GNS=ON
       PRIVATE compile definition: COOP_HAS_GNS=1
```

`coop_lab_support` is also consumed by `mock_game_adapter_tests` — not lab-specific, but extracted to avoid duplicating the mock.

## Commands / Modes

| Command | Function | Backend | Description |
|---------|----------|---------|-------------|
| `self-test` | `self_test()` | UDP | Two in-process sessions (host+client) exchange via loopback. Verifies connect, state exchange, clock sync, interpolation presentation, and clean disconnect. CTest: `two_peer_self_test`. |
| `host [port]` | `run_peer(host, port)` | UDP | Blocking 30s host session with mock local player. Prints state transitions. Default port 27050. |
| `join <host> [port]` | `run_peer(client, ...)` | UDP | Blocking 30s client session. |
| `gns-host [port]` | `run_peer(host, ..., gns)` | GNS | Same as `host` but over GNS reliable transport. |
| `gns-join <host> [port]` | `run_peer(client, ..., gns)` | GNS | Same as `join` but over GNS. |
| `process-probe-host` | `run_process_probe(host, ...)` | UDP | Host for two-process integration test. Prints `READY <port>` on stdout, runs until minimum samples received + transform validated, then prints `RESULT ...` line and exits 0. Used by `separate_process_network_test.py`. |
| `process-probe-join <host> <port>` | `run_process_probe(client, ...)` | UDP | Client side of process-probe. |
| `gns-process-probe-host <port>` | `run_process_probe(host, ..., gns)` | GNS | GNS variant. Used by `separate_process_gns_network_test.py`. |
| `gns-process-probe-join <host> <port>` | `run_process_probe(client, ..., gns)` | GNS | GNS variant. |
| `observe <host> [port]` | `observe_remote_player(...)` | UDP | Lightweight 10s client that prints first remote `PlayerState` received, then exits. |

`process-probe-host` binds ephemeral (port 0) and prints the assigned port to stdout for the Python test harness to parse.

## Data Flow

```
coop_lab.exe
  ├── make_transport(role, backend)
  │     → coop::UdpSocket           (UDP backend)
  │     → coop::GnsTransport        (GNS backend, if COOP_HAS_GNS)
  │
  ├── coop::CoopSession(transport, clock, logger)
  │     → session.start(config)
  │     → session.tick(local_state)          [every iteration]
  │     → session.latest_remote_state()      [read remote samples]
  │     → session.estimated_remote_time_ms() [clock-synced estimate]
  │
  ├── coop::MockGameAdapter(role)
  │     → game.read_local_player()           [produces circular-motion PlayerState]
  │     → game.present_remote_player(state)  [stores for assertion / probe output]
  │
  └── InterpolatedPresenter (local helper, 3 call sites)
        → PlayerInterpolator::push(sample)   [on new remote state]
        → PlayerInterpolator::sample(time)   [at estimated remote time]
        → game.present_remote_player(state)  [only interpolated states]
```

## Dependencies

| Dependency | Direction | Notes |
|------------|-----------|-------|
| `coop_core` (static lib) | link | `CoopSession`, `PlayerInterpolator`, `UdpSocket`, `ITransport`, `SteadyClock`, `NullLogger`, `SessionConfig`, `SessionRole`, `PlayerState` |
| `mock_game_adapter.cpp` | `coop_lab_support` static lib | Produces circular-motion `PlayerState` for both roles |
| `coop_gns_transport` | conditional link | Only when `COOP_ENABLE_GNS=ON` (`msvc-x64-gns-*` presets) |
| `Win32` sockets | runtime | UDP socket ops via `coop_core` |

## CTest Integration

| Test | Command | Scope |
|------|---------|-------|
| `two_peer_self_test` | `coop_lab self-test` | In-process, deterministic, no network |
| `separate_process_network_test` | Python driver `coop_lab process-probe-*` | Two real processes, UDP, CTest timeout 20s |
| `separate_process_gns_network_test` | Same driver with `gns` arg | Two real processes, GNS, labels `integration;network;two-process;gns`, timeout 20s, `PROCESSORS 2` |

## Lab-Only Status

- **Never shipped.** Not built into `dinput8.dll`, `sekiro_coop_prototype.dll`, or any user-facing package.
- **No game dependency.** No MinHook, no Sekiro offsets, no `mod_runtime.cpp`, no hook callbacks.
- **No production config read.** Uses hardcoded `fast_config()` with aggressive intervals (5ms hello) unsuitable for real gameplay.
- **Mock-only.** `MockGameAdapter` produces synthetic circular motion on a 3-unit radius — validates protocol and interpolation without a real game.
- **Build presets:** `mingw-x64-debug`, `msvc-x64-debug`, `msvc-x64-gns-debug` all include `coop_lab`.
