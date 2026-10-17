# Tests — codemap

## Dependency direction

```
tests/  ──depends-on──►  core/ (coop_core + headers)
                          mod/ (runtime_abi.hpp, sekiro_coop, sekiro_coop_dinput8_proxy)
                          apps/coop_lab (executed as a subprocess)
                          tools/ (Python probes, inventory_inputs, sekiro_dev.ps1)
```

Tests do not link app source into test targets, but the separate-process network
test executes `coop_lab` as a real host/client subprocess. No test exports types
consumed outside `tests/`.
Shared test helpers (`test_support.hpp`, `session_test_support.hpp`) are local;
they are not installed or linked by any non-test target.

---

## Group 1 — Pure protocol/math tests (deterministic, no IO)

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `protocol_tests.cpp` | `protocol_tests` | `coop_core` | encode/decode round-trip for every packet type; header field rejection; payload validation (name length, NaN position); delivery-class → flag mapping; sequence arithmetic wraparound; 10k random fuzz (no crash); per-byte mutation corpus |
| `clock_offset_estimator_tests.cpp` | `clock_offset_estimator_tests` | `coop_core` | offset computation (+/‑/asymmetric); chronology rejection (t4 < t1, t3 < t2); RTT upper bound; timestamp range clamp; estimate jump rejection; reset; estimate_remote_ms upper/lower/input clamping |
| `interpolation_tests.cpp` | `interpolation_tests` | `coop_core` | sample between two states; extrapolation cap; teleport snap (no sweep); duplicate replacement & buffer eviction; config validation; clock-offset composition with ClockOffsetEstimator |
| `signature_scanner_tests.cpp` | `signature_scanner_tests` | `coop_core` | pattern parse (wildcard `?`, hex case, whitespace); malformed rejection; overlapping matches; span edge cases; expected‑match‑count fail‑closed |

**Proof**: real arithmetic, no mocks, no external state.  Each test is a
self-contained `main()` returning non‑zero on failure.

---

## Group 2 — Session + session_clock tests (loopback transport, deterministic clock)

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `session_tests.cpp` | `session_tests` | `coop_net_test_support` | deterministic connect/exchange/leave; loopback port conflict & bounded queue; reconnect preserves session_id; incompatible build rejection; cross‑channel sequence independence; reliable‑transport policy & delivery downgrade accounting; player‑state‑only capabilities; host goodbye stops client; invalid local configuration |
| `session_clock_tests.cpp` | `session_clock_tests` | `coop_net_test_support` | clock estimate with staggered epochs; no‑clock‑capability leaves estimator empty; dropped unreliable probes leave estimator empty; stop resets estimator; reconnect resets estimator; ClockReply accepted after probe interval; PlayerState.sample_time_ms rewritten to session epoch; tick limit fail‑stop at kMaxSessionTickMs |

**Proof**: `LoopbackTransport` + `ManualClock` + `RecordingTransport` are
deterministic test doubles, not mocks.  They implement real interfaces
(IClock, ITransport) in controlled ways.  The session state machine,
clock offset estimator, and delivery logic execute identically to
production.

---

## Group 3 — Transport / fault soak tests

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `fault_injecting_transport_tests.cpp` | `fault_injecting_transport_tests` | `coop_net_test_support` | lifecycle hook forwarding; config validation (probability [0,1], non‑negative durations, queue bounds); fixed latency delivery; drop / duplication / corruption; reliable delivery bypasses all impairments; reordering; seeded jitter is deterministic across instances and after reopen; queue-bound overflow drops |
| `network_soak_tests.cpp` | `network_soak_tests` | `coop_net_test_support` | 30‑minute simulated session with 2 % loss, 0.5 % duplication, 1 % reordering, ±50 ms jitter; run twice asserting identical `SoakSummary`; both sides end connected with >30 k samples, zero malformed, snapshot age < 1 s, queue ≤ 512 |

**Proof**: `FaultInjectingTransport` wraps real `LoopbackTransport` with
deterministic impairments.  Soak test runs the real `CoopSession` state
machine.  The paired‑run identity assertion proves no hidden nondeterminism
from the test infrastructure.

---

## Group 4 — DLL loader / runtime integration (real Windows DLL loading)

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `dinput8_proxy_test.cpp` | `dinput8_proxy_test` | `dxguid` | loads proxy via `LoadLibraryExW` with restricted search flags; resolves & calls `DirectInput8Create`; loads runtime; verifies `sekiro_coop_runtime_is_initialized`, `query_status`, `shutdown`; optional `--wait-session` / `--wait-peer-leave` polls against a real peer process |
| `mod_smoke_test.cpp` | `mod_smoke_test` | `sekiro_coop` | ABI version mismatch rejected; invalid role rejected; unsupported build rejected; valid init → query_status → tick → shutdown lifecycle; double‑init rejected |
| `crash_telemetry_tests.cpp` | `crash_telemetry_tests` | `crash_telemetry.cpp` | **Real crash**: a child copy of the test exe installs the telemetry and writes through address `0x10`; the parent asserts exit code `0xC0000005`, the report (exception, write address, module+RVA fault and stack, registers, first-chance ring), a `MDMP` minidump, chaining to the previous filter, install/remove idempotence and previous-filter restoration, and overlong-path rejection |
| `repeated_proxy_process_test.py` | Windows/Python-gated CTest entries | Python + built DLLs | 4 modes: **repeat**, **missing-runtime**, six separately registered invalid/edge manifest cases, and **two-peer** (the valid manifest path is exercised by normal/two-peer modes) |

**Proof**: real operating‑system DLL loading with `LOAD_LIBRARY_SEARCH_*`.
The harness is a real Windows PE.  `dinput8_proxy_test` is the only C++
test that calls `LoadLibraryExW`; every other test links statically.

---

## Group 5 — Separate‑process network tests (real subprocess, real UDP/GNS)

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `separate_process_network_test.py` | `separate_process_network_test` / `separate_process_gns_network_test` | Python + `coop_lab` | spawns two `coop_lab` subprocesses (host + client) over real UDP or GNS sockets; asserts `session_id` matches, `peer_id` assignment, bidirectional state samples > 30, transform valid, zero malformed/stale, delivery downgrades present only for UDP |
| `gns_transport_tests.cpp` | `gns_transport_tests` | `coop_gns_transport`, GNS SDK (COOP_ENABLE_GNS only) | real GNS `listener`/`connector` delivery classes; oversized‑inbound rejection + listener recovery; silent‑candidate timeout + listener recovery; session graceful leave/rejoin; transport‑level `disconnect_peer()` + token‑based reconnect |

**Proof**: real OS processes, real UDP or GNS network I/O over `127.0.0.1`.
No mocks, no loopback transport.

---

## Group 6 — Sekiro probe tests (static analysis of game offsets)

| File | Target | What it proves |
|------|--------|----------------|
| `sekiro_transform_probe_test.py` | `sekiro_transform_probe_tests` | `find_signature` with exact suffix; `decode_rip_target` arithmetic; `plausible` rejects NaN and extreme values |
| `sekiro_spawn_probe_test.py` | `sekiro_spawn_probe_tests` | `decode_rel32_call` success/rejection; constants match Sekiro 1.06; `observe_player_debug_session` mock tests vtable validation |
| `sekiro_probe_test.ps1` | `sekiro_probe_tests` | fingerprint a fake `sekiro.exe` via `sekiro_probe.ps1`; assert JSON schema, AMD64 machine, valid SHA‑256 |

**Proof**: `sekiro_transform_probe_test` and `sekiro_spawn_probe_test` test
pure Python logic (byte parsing, constants) with real binary fixtures.
`sekiro_spawn_probe_test.observe_player_debug_session` uses `MagicMock` —
**mock‑limited**: it only proves the Python logic, not the live game binary.
The PowerShell probe test uses a real subprocess against a fake `sekiro.exe`.

**No live game binary is required** for any test in this group.

---

## Group 7 — Dev tool / inventory tests

| File | Target | What it proves |
|------|--------|----------------|
| `inventory_tool_test.py` | `inventory_tool_tests` | parses a synthetic PE32+ fixture (imports, exports, sections); manifest determinism & relative paths; malformed MZ handled without crash; section‑count bound rejection |
| `sekiro_dev_test.py` | `sekiro_dev_test` | real PowerShell subprocess for `sekiro_dev.ps1 status` (JSON schema, expected tool names); `open` without `-Tool` exits error; `crash-watch` rejects unverified game path |

**Proof**: `inventory_tool_test` uses real PE binary bytes and subprocess.
`sekiro_dev_test` uses real PowerShell subprocess — no mocking.

---

## Group 8 — Mock game adapter tests (lab support)

| File | Target | Links against | What it proves |
|------|--------|---------------|----------------|
| `mock_game_adapter_tests.cpp` | `mock_game_adapter_tests` | `coop_lab_support` | deterministic player paths (host/client mirror positions); `present_remote_player` increments presented_samples; null clock rejected |

**Proof**: `MockGameAdapter` is a lab harness, not production code.  These
tests verify the adapter itself, not the game.

---

## Shared test support

| File | Provides | Used by |
|------|----------|---------|
| `test_support.hpp` | `coop::test::ManualClock`, `coop::test::DeterministicRandomSource`, `coop::test::deterministic_random()` | session_tests, session_clock_tests, fault_injecting_transport_tests, network_soak_tests, mock_game_adapter_tests, gns_transport_tests |
| `session_test_support.hpp` | `coop::test::RecordingTransport`, `coop::test::configuration()`, `coop::test::player_state()` | session_tests, session_clock_tests |

Both are header‑only, included from `tests/` only, never installed.

---

## Real vs. mock/fixture proof summary

| Test group | Real execution | Mock/fixture elements | Unverified risk |
|-----------|---------------|----------------------|-----------------|
| Pure protocol/math (1) | Arithmetic, buffers | None | None |
| Session/clock (2) | Real CoopSession, real transport interfaces | ManualClock, LoopbackTransport, RecordingTransport (deterministic test doubles) | Real‑world clock drift, real UDP loss/reordering patterns |
| Transport/fault soak (3) | Real CoopSession + FaultInjectingTransport | Same as (2) + deterministic impairments | Real‑world network (replaced by deterministic impairment model) |
| DLL loader/runtime (4) | Real LoadLibraryExW, real DirectInput8Create, real process lifecycle | None | None (tests run on real Windows x64) |
| Separate‑process (5) | Real OS subprocess, real UDP/GNS sockets | None (127.0.0.1 loopback) | Real LAN/WAN latency, NAT traversal |
| Sekiro probes (6) | Real PowerShell subprocess (probe), real binary analysis | MagicMock for vtable validation (spawn_probe) | Live Sekiro process not tested; mock covers only Python logic |
| Dev tool / inventory (7) | Real PE bytes, real PowerShell subprocess | Synthetic PE fixture | Production `sekiro.exe` fingerprint (probe test uses fake binary) |
| Mock game adapter (8) | Determined by adapter implementation | MockGameAdapter (lab harness, not production) | N/A — adapter is test infrastructure |

---

## Key invariants

1. **Inward‑only dependencies**: `tests/` → `core/`, `mod/`, `tools/`.  Never the reverse.
2. **No game required**: all tests run without a Sekiro process.  Probe tests analyze the binary or use mocks.
3. **No network required**: groups 1‑4, 6‑8 work offline.  Group 5 needs a local loopback interface (always available on the test host).
4. **Windows x64 only**: proxy tests, GNS tests, PowerShell tests run only on
   `WIN32` / `MSVC` or `MINGW` as guarded by CMake.
5. **Zero mocks in session/core tests**: `ManualClock` and
   `LoopbackTransport` / `RecordingTransport` implement real interfaces
   (`IClock`, `ITransport`) with deterministic behavior — they are test
   doubles, not mocks.
6. **Deterministic fuzz**: `protocol_tests` uses a seeded PRNG; the soak test
   asserts identical results across two independent runs.
