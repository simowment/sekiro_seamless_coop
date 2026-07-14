# src/ — Core Implementation

## Responsibility

Implementations for all game-independent core abstractions declared in `include/coop/`.
No knowledge of Sekiro internals, MinHook, or the proxy DLL.

## Build Targets

Every source in `src/` belongs to exactly one CMake static library target.
The target graph is strict: `coop_core` depends on nothing project-internal;
all other targets depend on `coop_core` and add domain-specific implementations.

```
coop_core (STATIC)
  ├── coop_gns_transport    (STATIC, optional, COOP_ENABLE_GNS)
  ├── coop_net_test_support (STATIC, test-only)
  ├── coop_lab_support      (STATIC, test/lab-only)
  │
  ├── sekiro_coop              (SHARED, production runtime DLL)
  ├── sekiro_coop_test_runtime (SHARED, test-only runtime DLL)
  ├── sekiro_coop_dinput8_proxy (SHARED, Windows-only proxy DLL)
  │
  ├── coop_lab          (EXECUTABLE)
  ├── packet_inspect    (EXECUTABLE)
  └── test executables  (preset-dependent C++, Python, and PowerShell)
```

---

## Target Breakdown

### `coop_core` — Production Core (STATIC)

| Source file | Header | Responsibility |
|---|---|---|
| `session.cpp` | `coop/session.hpp` | `CoopSession` state machine: handshake, tick loop, packet dispatch, reconnect, clock sync, peer timeout |
| `protocol.cpp` | `coop/protocol.hpp` | Wire format: `encode_packet` / `decode_packet`, `Writer`/`Reader`, payload validation, `is_sequence_newer` |
| `udp_transport.cpp` | `coop/udp_transport.hpp` | `UdpSocket` — RAII UDP socket (Win32/Linux), `ITransport` implementation, blocking/non-blocking, `getaddrinfo` resolution |
| `clock_offset_estimator.cpp` | `coop/clock_offset_estimator.hpp` | NTP-style offset/RTT estimator with bounded-jump rejection |
| `interpolation.cpp` | `coop/interpolation.hpp` | `PlayerInterpolator` — sample buffer, Lerp + angle interpolation, teleport detection, extrapolation |
| `random.cpp` | `coop/random.hpp` | `SystemRandomSource` — OS entropy (`BCryptGenRandom` / `getrandom`) |
| `signature_scanner.cpp` | `coop/signature_scanner.hpp` | `MaskedBytePattern` parse/match, `scan_signature` — byte-pattern scanner for build fingerprinting |

- Links: `Threads::Threads` (PUBLIC), `ws2_32` + `bcrypt` (PUBLIC, Win32)
- Position-independent code ON (linked into DLLs)
- Zero dependency on mod/, apps/, tests/

### `coop_gns_transport` — Optional GNS Backend (STATIC, if `COOP_ENABLE_GNS`)

| Source file | Header | Responsibility |
|---|---|---|
| `gns_transport.cpp` | `coop/gns_transport.hpp` | `GnsTransport` — `ITransport` over Steam GameNetworkingSockets direct-IP. PIMPL (`GnsTransportImpl`). Listener + connector modes. Process-scoped GNS runtime with refcount. Callback routing via `process_state()` registry. |

- Links: `coop_core` (PUBLIC), `GameNetworkingSockets` (PRIVATE)
- Requires Windows MSVC x64
- Not installed in packages (dev-only)

### `coop_net_test_support` — Network Test Infrastructure (STATIC)

| Source file | Header | Responsibility |
|---|---|---|
| `loopback_transport.cpp` | `coop/loopback_transport.hpp` | `LoopbackTransport` + `LoopbackNetwork` — in-process peer-to-peer delivery over a shared `unordered_map`. Ephemeral port allocation, bounded inboxes, drop-on-full for unreliable |
| `fault_injecting_transport.cpp` | `coop/fault_injecting_transport.hpp` | `FaultInjectingTransport` — decorator over `ITransport`. Configurable loss, duplication, corruption, reordering, fixed/jitter latency. Scheduled-delivery queue with `IClock` |

- Links: `coop_core` (PUBLIC)
- **Not** linked into `sekiro_coop` (production runtime DLL) — explicitly excluded
- Consumed by: `session_tests`, `session_clock_tests`, `fault_injecting_transport_tests`, `network_soak_tests`

### `coop_lab_support` — Lab Executable Support (STATIC)

| Source file | Header | Responsibility |
|---|---|---|
| `mock_game_adapter.cpp` | `coop/mock_game_adapter.hpp` | `MockGameAdapter` — concrete lab-only player source. `sample_mock_player()` — deterministic circular motion for two roles |

- Links: `coop_core` (PUBLIC)
- Consumed by: `coop_lab` (executable), `mock_game_adapter_tests`

---

## Important Control Flow: `CoopSession`

### Lifecycle

```
constructor (default transport=UdpSocket, clock=SteadyClock, logger=NullLogger, random=SystemRandomSource)
  └── start(SessionConfig)
        ├── validate config (name, build_id, capabilities, intervals, role-specific)
        ├── generate nonce
        ├── transport->open()
        ├── (client) canonicalize remote endpoint
        └── state = listening | connecting

tick(optional<PlayerState>)
  ├── drain: transport->receive() × up to 64 iterations
  │     └── process_datagram(datagram)
  │           ├── decode_packet → validate header, dispatch by PacketType
  │           ├── [host] Hello → validate, assign peer_id, send Welcome, state=connected
  │           ├── [host] Reconnect → constant-time token compare, send Welcome(resumed)
  │           ├── [client] Welcome → validate, state=connected
  │           ├── [client] Reject → state=failed
  │           ├── (connected) PlayerState → update latest_remote_state_
  │           ├── (connected) Heartbeat → liveness
  │           ├── (connected) ClockProbe → reply with ClockReply
  │           ├── (connected) ClockReply → estimator_.apply_measurement
  │           └── (connected) Goodbye → stop / transition_after_disconnect
  ├── take_peer_disconnect → timeout/transport disconnect handling
  ├── (connecting) send Hello/Reconnect periodically
  ├── (connected) send PlayerState at state_interval
  ├── (connected) send Heartbeat at heartbeat_interval
  ├── (connected) send ClockProbe at clock_probe_interval
  └── peer timeout detection → transition_after_disconnect

stop()
  └── send Goodbye, flush, close transport, reset state
```

### Session State Machine

```
stopped ──start()──> listening (host) / connecting (client)
                         │                          │
                    Hello from client ──> connected ←─ Welcome from host
                         │                          │
                         │                    peer timeout / Goodbye
                         │                          │
                         └──── transition_after_disconnect()
                                         │
                                    listening / connecting
                                         │
                                    reconnect if within grace
                                         │
                                    else clear_connection_identity
```

### Clock Synchronization

```
tick(): send ClockProbe → pending_clock_originate_tick_ = t1
peer receives ClockProbe:
    process_datagram → send ClockReply{originate_tick=t1, receive_tick=t2}
originator receives ClockReply:
    estimator_.apply_measurement(t1, t2, t3=reply.header.tick, t4=now)
```

### Reconnect

```
Host: on connect, generate reconnect_token if kCapabilityReconnect negotiated.
      Keep reconnect_address_, session_id_, reconnect_deadline_ during grace.
Client: on disconnect, send Reconnect{nonce, peer_id, token} in connecting state.
Host: process_datagram → constant_time_equal(token, reconnect_token_)
      → send Welcome(resumed=true) → client state=connected
```

---

## Dependencies & Consumers

| Consumer | Links | Notes |
|---|---|---|
| `sekiro_coop` (SHARED) | `coop_core` (PRIVATE) | Production runtime DLL. No `coop_net_test_support` |
| `sekiro_coop_test_runtime` (SHARED) | `coop_core` (PRIVATE) | Same source `mod_runtime.cpp` but `SEKIRO_COOP_TEST_BUILD` |
| `sekiro_coop_dinput8_proxy` (SHARED) | *(none from src/)* | Only includes `runtime_abi.hpp` from mod/ |
| `coop_lab` (EXECUTABLE) | `coop_lab_support`, `coop_gns_transport` (optionally) | Lab harness |
| `packet_inspect` (EXECUTABLE) | `coop_core` (PRIVATE) | CLI tool |
| Test executables (C++) | Various (see `CMakeLists.txt`) | Targets vary by preset |
| Python/PowerShell tests | External process running `coop_lab` | Integration/E2E |

---

## Production vs Test-Only Separation

| Target | Installed in package? | Notes |
|---|---|---|
| `coop_core` | No (static lib, linked into DLLs) | Contains production transports (UDP) and session logic |
| `coop_gns_transport` | No (dev-only, requires GNS SDK) | Never installed |
| `coop_net_test_support` | No (test instruments) | Explicitly excluded from production DLL. Note in CMake: "test instruments, not production runtime" |
| `coop_lab_support` | No (lab/test only) | MockGameAdapter, not production |
| `sekiro_coop` | Yes (as `sekiro_coop_prototype.dll`) | Production runtime |
| `sekiro_coop_dinput8_proxy` | Yes (as `dinput8.dll`) | Production proxy DLL |
| `packet_inspect` | No (dev tool) | CLI debug tool |

**Hard boundary**: `loopback_transport.cpp` and `fault_injecting_transport.cpp` live in
`coop_net_test_support` which is never linked into `sekiro_coop`. This is enforced
by the build system — no production path can accidentally pull in test fakes.
