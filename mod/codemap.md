# mod/

## Responsibility

Injected DLLs that run inside Sekiro. This directory owns proxy loading,
runtime composition, exact-build compatibility checks, and guarded read-only
game-memory observation. No game hook or game-memory write is currently active.

## File Inventory

| File | Role |
|------|------|
| `runtime_abi.hpp` | Frozen C-linkage ABI between proxy and runtime DLLs. |
| `dinput8_proxy.cpp` | Forwards `DirectInput8Create` and lazily loads the sibling runtime. |
| `mod_runtime.cpp` | Composes the session, read-only reader, worker thread, and status ABI. Arms `crash_telemetry` for active roles only. Over the 1000-line ceiling (pre-existing). |
| `crash_telemetry.hpp/.cpp` | Unhandled-exception filter: on a fatal fault writes `sekiro_coop_crash.log` (exception, registers, module+RVA stack, recent first-chance faults) and `sekiro_coop_crash.dmp` beside the runtime DLL, then chains to the previous filter. No allocation on the crash path, no game-memory writes. |
| `sekiro_1_06_local_player_reader.hpp` | Exact-build local-player reader contract. |
| `sekiro_1_06_local_player_reader.cpp` | Validated signature scan, pointer traversal, and transform extraction. |

> **Stale (2026-10-01):** this inventory predates `game_thread_mailbox`,
> `sekiro_1_06_lifecycle_hook`, `*_dispatch_canary`, `*_character_spawner`,
> `*_net_player_hook`, `*_peer_position`, `*_remote_player_writer` and
> `*_ui_overlay`, and the statement above that no game hook is active is no longer
> accurate. A full refresh is pending.

The former `sekiro_1_06_forwarding_hook.*` implementation was deleted after its
first in-world canary crashed. Its MinHook dependency was removed as well.

## Runtime ABI

`runtime_abi.hpp` exposes six `sekiro_coop_runtime_*` functions and two
fixed-size structs:

| Struct | Size | Purpose |
|--------|------|---------|
| `SekiroCoopRuntimeConfig` | 312 B | Role, ports, host, display name. |
| `SekiroCoopRuntimeStatus` | 64 B | Session and packet status. Legacy hook fields remain zero. |

`kSekiroCoopRuntimeAbiVersion` remains 3. Changing names, signatures, struct
sizes, or existing field semantics requires an ABI version bump.

## Proxy Flow

`dinput8_proxy.cpp` keeps `DllMain` passive: it stores the module handle and
disables thread notifications. The first `DirectInput8Create` call:

1. Resolves and forwards to `%SystemRoot%\System32\dinput8.dll` through
   `InitOnceExecuteOnce`.
2. Locates sibling `sekiro_coop_prototype.dll` and `sekiro_coop.ini`.
3. Verifies runtime ABI version.
4. Parses bounded ASCII configuration with strict decimal ports.
5. Calls `sekiro_coop_runtime_initialize` without impairing DirectInput when
   runtime setup fails.

## Runtime Flow

For active host/client roles, `mod_runtime.cpp`:

1. Validates the frozen config structure.
2. Hashes the host executable and validates the supported-build manifest.
3. Creates `Sekiro106LocalPlayerReader` for production builds.
4. Starts `coop::CoopSession` with the UDP transport.
5. Starts one worker thread at approximately 60 Hz.

The worker serializes access with `g_mutex`, reads an optional local
`PlayerState`, calls `session->tick`, publishes cached status, and sleeps for the
remainder of the 16 ms interval. It performs no game-memory writes or engine
calls.

`sekiro_coop_runtime_shutdown` stops and joins the worker, resets the session
and reader, clears status, and marks the runtime uninitialized. The production
proxy does not hot-unload the runtime.

## Sekiro106LocalPlayerReader

`create` parses the loaded PE image, bounds the `.text` section, scans the
`WorldChrMan` pattern exactly once, and requires the resolved global RVA to be
`0x3D7A1E0` for the supported executable hash.

`read` follows the guarded chain
`world_root → [0x88] → [0x1FF8] → [0x68]`, copies the contiguous transform at
`physics + 0x74`, re-reads the physics pointer to reject races, validates finite
bounds, and derives velocity from consecutive observations. Any failed check
returns no sample and resets history.

Canonical provenance:
[`analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md`](../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md).

## Threading

| Thread | Code path | Synchronization | Restrictions |
|--------|-----------|-----------------|--------------|
| Game/bootstrap | `DirectInput8Create` → runtime initialize | `INIT_ONCE`, `g_lifecycle_mutex` | No work in `DllMain` beyond passive state. |
| Worker | reader → `session->tick` → cached status | `g_mutex` | Read-only game observation; no engine calls. |
| Any ABI caller | `query_status` | `g_mutex` | Reads cached state only. |

## Dependency Boundary

```text
dinput8.dll
  └── runtime_abi.hpp + Win32 API

sekiro_coop_prototype.dll
  ├── mod_runtime.cpp
  ├── sekiro_1_06_local_player_reader.cpp
  └── coop_core
```

Core never depends on `mod/`. The proxy includes no project header except
`runtime_abi.hpp`. MinHook is not a runtime or manifest dependency.

## Safety Gate

The removed forwarding candidate at callsite RVA `0xA7A275` and target RVA
`0xA7A9F0` remains offline evidence only. No future hook may be implemented
until a concrete operation requires it and the complete function boundary,
arguments, return value, thread context, patch compatibility, and teardown are
independently verified. Native `c0000` lifecycle and all game-memory writes
remain unverified and prohibited.
