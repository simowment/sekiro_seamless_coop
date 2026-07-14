# include/coop/

Game-independent public contracts for the co-op runtime. Zero knowledge of
Sekiro internals, MinHook, proxy DLL, or the mod loader.

---

## Responsibility

Provide protocol definitions, transport abstraction and implementations,
session state machine, clock/time utilities, player state interpolation,
cryptographic random, logging abstraction, signature scanning, and test
mocks — all decoupled from the game process.

Every public type, constant, and function needed to build, test, and compose
a networked co-op session lives here. Nothing that binds to a specific game
build, hooking framework, or loader lives here.

---

## Groups

### Protocol — `protocol.hpp`
Wire format, packet types, encode/decode, capability flags, constants.

| Symbol | Role |
|--------|------|
| `Packet`, `PacketType`, `PacketPayload` | Discriminated union of all wire messages |
| `Hello`, `Welcome`, `Reject`, `Reconnect`, `PlayerState`, `Heartbeat`, `Goodbye`, `ClockProbe`, `ClockReply` | Per-type payload structs |
| `kProtocolMajor`, `kProtocolMinor` | Wire version |
| `kHeaderSize`, `kMaxDatagramSize` | Wire framing constants |
| `kCapability*`, `kRequiredCapabilities`, `kDefaultCapabilities` | Feature-negotiation bitmask |
| `encode_packet`, `decode_packet` | Serialization entry points |
| `is_valid_player_name`, `is_valid_build_id` | Handshake validation |
| `Vec3` | Shared 3D vector (position/velocity) |

Depends on: `delivery.hpp`

### Session — `session.hpp`
State machine owning the co-op session lifecycle.

| Symbol | Role |
|--------|------|
| `CoopSession` | Top-level session: start, stop, tick, query state/stats |
| `SessionConfig` | Tunable intervals, role, addressing, build identity |
| `SessionStats` | Packet and event counters |
| `SessionRole`, `SessionState` | Enums for host/client and lifecycle |

Depends on: `transport.hpp`, `clock.hpp`, `clock_offset_estimator.hpp`, `protocol.hpp`, `random.hpp`, `logger.hpp`

### Transport — `transport.hpp`, `delivery.hpp`, `udp_transport.hpp`, `gns_transport.hpp`, `loopback_transport.hpp`, `fault_injecting_transport.hpp`

| File | Symbol | Role |
|------|--------|------|
| `transport.hpp` | `ITransport` | Abstract network transport (open/close/send/receive/canonicalize/flush) |
| `transport.hpp` | `Endpoint`, `Datagram` | Address + payload value types |
| `delivery.hpp` | `DeliveryClass` | `unreliable` / `reliable_ordered` enum |
| `udp_transport.hpp` | `UdpSocket` | Win32 UDP socket adapter (unreliable only) |
| `gns_transport.hpp` | `GnsTransport` | GameNetworkingSockets adapter (PIMPL) |
| `gns_transport.hpp` | `GnsMode` | `listener` / `connector` |
| `loopback_transport.hpp` | `LoopbackTransport`, `LoopbackNetwork` | In-memory loopback pair for testing |
| `fault_injecting_transport.hpp` | `FaultInjectingTransport` | Decorator: loss, duplication, corruption, reordering, latency |
| `fault_injecting_transport.hpp` | `FaultInjectionConfig`, `FaultInjectionStats` | Parameters and counters |

Depends on:
- `transport.hpp` ← `delivery.hpp`
- `udp_transport.hpp`, `gns_transport.hpp`, `loopback_transport.hpp` ← `transport.hpp`
- `fault_injecting_transport.hpp` ← `transport.hpp`, `clock.hpp`

### Time — `clock.hpp`, `clock_offset_estimator.hpp`

| File | Symbol | Role |
|------|--------|------|
| `clock.hpp` | `IClock` | Abstract monotonic clock |
| `clock.hpp` | `SteadyClock` | Production impl wrapping `std::chrono::steady_clock` |
| `clock_offset_estimator.hpp` | `ClockOffsetEstimator` | Pure computation: NTP-style offset/RTT from 4 timestamps |
| `clock_offset_estimator.hpp` | `kMaxRttMs`, `kMaxEstimateJumpMs` | Sanity bounds |

`clock.hpp` is standalone. `clock_offset_estimator.hpp` is standalone (no `coop/` includes).

### Interpolation — `interpolation.hpp`

| Symbol | Role |
|--------|------|
| `PlayerInterpolator` | Time-delayed sample buffer + interpolated read |
| `InterpolationConfig` | Delay, max extrapolation, buffer size, teleport threshold |

Depends on: `protocol.hpp` (for `PlayerState`)

### Random — `random.hpp`

| Symbol | Role |
|--------|------|
| `IRandomSource` | Abstract cryptographic random fill |
| `SystemRandomSource` | OS-provided CSPRNG (Win32 `BCryptGenRandom`) |

Standalone (no `coop/` includes).

### Logging — `logger.hpp`

| Symbol | Role |
|--------|------|
| `ILogger` | Abstract logger (level, component, message) |
| `NullLogger` | No-op implementation |

Standalone (no `coop/` includes).

### Signature Scan — `signature_scanner.hpp`

| Symbol | Role |
|--------|------|
| `MaskedBytePattern` | Hex pattern with wildcard `??` support |
| `scan_signature` | Finds all exact-match occurrences in a span |
| `kMaxSignaturePatternBytes` | Sanity limit |

Standalone (no `coop/` includes). Pure computation, no IO.

### Test Support — `mock_game_adapter.hpp`

| Symbol | Role |
|--------|------|
| `MockGameAdapter` | Synthetic `PlayerState` source for test/lab (deliberately minimal) |
| `sample_mock_player` | Deterministic player sample from elapsed time + role |

Depends on: `clock.hpp`, `protocol.hpp`, `session.hpp`

---

## Dependency Direction

```
delivery.hpp                        (standalone)
clock.hpp                           (standalone)
clock_offset_estimator.hpp          (standalone)
random.hpp                          (standalone)
logger.hpp                          (standalone)
signature_scanner.hpp               (standalone)

transport.hpp         ← delivery.hpp
protocol.hpp          ← delivery.hpp

udp_transport.hpp     ← transport.hpp
gns_transport.hpp     ← transport.hpp
loopback_transport.hpp ← transport.hpp
fault_injecting_transport.hpp ← transport.hpp + clock.hpp

interpolation.hpp     ← protocol.hpp

session.hpp           ← transport.hpp + clock.hpp + clock_offset_estimator.hpp
                      + protocol.hpp + random.hpp + logger.hpp

mock_game_adapter.hpp ← clock.hpp + protocol.hpp + session.hpp
```

No circular dependencies. `delivery.hpp` is the leaf-most header.

---

## Data Flow

```
 Game / Mock
    │
    ▼
 PlayerState ──► CoopSession::tick()
                      │
                      ▼
                 Packet (encode)
                      │
                      ▼
                 ITransport::send_to()
                      │
                      ├── UdpSocket (Win32 UDP)
                      ├── GnsTransport (Valve GNS)
                      ├── LoopbackTransport (test)
                      └── FaultInjectingTransport (decorator over any)
                           │
                           ▼
                      Network

 Network ──► ITransport::receive()
                 │
                 ▼
            CoopSession::process_datagram()
                 │
                 ▼
            Packet (decode) ──► remote PlayerState
                 │
                 ├── CoopSession::latest_remote_state_
                 ├── PlayerInterpolator (smoothing)
                 └── ClockOffsetEstimator (clock_probe/clock_reply)
```

---

## Consumers

| Consumer | What it uses |
|----------|-------------|
| `src/*.cpp` | Implementation: every header with a `.cpp` counterpart |
| `tests/*.cpp` | All headers via unit/integration/soak tests |
| `apps/coop_lab.cpp` | `session.hpp`, `interpolation.hpp`, `mock_game_adapter.hpp`, `udp_transport.hpp`, `gns_transport.hpp` |
| `mod/sekiro_1_06_local_player_reader.hpp` | `protocol.hpp` only (reads `PlayerState`) |
| `mod/mod_runtime.cpp` | Indirectly through core static library |
| `dinput8_proxy.cpp` | Does **not** include any `coop/` header (only `runtime_abi.hpp`) |

---

## Exclusions (Explicitly Not Here)

- **Sekiro types, offsets, signatures, RVAs** → `mod/sekiro_1_06_*`
- **Game hooks** → none active; future candidates remain analysis-only until verified
- **Loader/proxy DLL** → `mod/dinput8_proxy.cpp`
- **Game-thread mailbox** → blocked until native `c0000` lifecycle is verified
- **Speculative game/save interfaces** → removed during reorganization; no
  `GameState`, `SaveInterface`, `IGameAdapter`, or similar abstraction exists.
  The only adapter is `mock_game_adapter.hpp` (test/lab-only). A real game
  adapter will be added only when a concrete second consumer demands it.
- **Configuration parsing** → `config/sekiro_coop.ini` (shipped separately)
- **Runtime ABI** → `mod/runtime_abi.hpp` (separate stable ABI boundary)
