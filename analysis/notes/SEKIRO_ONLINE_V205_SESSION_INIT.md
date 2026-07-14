# Sekiro Online v2.05 — Session Initialization and Slot Allocation

Companion to [`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](SEKIRO_ONLINE_V205_GHIDRA_MAP.md).
The map gives the per-function RVA table; this note walks the **session-init
and slot-allocation sequence** end-to-end so we can decide what is reusable
and what is not in our direct-IP GNS-only build.

## Profiles

- Reference input: `dinput8.dll` from Sekiro Online v2.05,
  SHA-256 `B40DD9C34B4192F546E65B2306959FFE276AF2991D551B2FABC46CC0BDA7DAD1`,
  size `424,960` bytes.
- Provenance: Ghidra 12.1.2 PE x86-64 export. The hash-keyed Ghidra
  project lives under the local `analysis/ghidra/B40DD9C3.../` directory
  (gitignored). Private decompiled pseudocode is not committed.
- All RVAs in this note are **module-relative**, scoped to this exact
  `dinput8.dll` binary. They are analysis labels, not stable APIs.
- Evidence labels follow `SEKIRO_ONLINE_V205_STATIC_REPORT.md`:
  `F` file fact, `DOC` documentation claim, `S` static observation,
  `I` interpretation, `U` unresolved.

## What we want to learn from this note

Two questions for our independent build:

1. **Boot sequence**: what is the minimum required chain for the
   reference DLL to be ready to receive a coop peer?
2. **Slot allocation**: where does the `NetPlayerMemoryManager` get its
   250 entries populated, and is that population step something we can
   trigger ourselves in single-player Sekiro without the full Steam
   lobby/relay/socket boot?

If (2) is reproducible in single-player, the existing
`Sekiro1_06RemotePlayerWriter` (`mod/`) can write position into a real
network-backed character. If it is not, we need a different path for the
in-world second Wolf.

## Boot chain — what the Ghidra map establishes

The committed RVA labels in [`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](SEKIRO_ONLINE_V205_GHIDRA_MAP.md)
support the following hypothetical sequence. Each step lists the labelled
function and the reason we believe it sits there.

### Step 1 — Proxy bootstrap

| RVA | Label | Evidence |
| ---: | --- | --- |
| `0x002960` | `proxy_dllmain` | `S` — process attach/detach branch and imported loader APIs |
| `0x0027C0` | `load_system_dinput8_and_start_runtime` | `S` — system path, `LoadLibraryA`, six `GetProcAddress` calls |
| `0x04CBC0` | `runtime_bootstrap_after_proxy` | `S` — root construction, Steam wait, worker creation |

The DLL does not perform main init inline under the loader lock — it
forwards `DirectInput8Create`, then a separate bootstrap thread creates
the root runtime object. After that, no further work happens inline;
`runtime_bootstrap_after_proxy` is the function that creates the per-role
worker threads after Steam is ready (`S`).

### Step 2 — Steam interfaces

`STATIC` (`S`) — `acquire_steam_interfaces` (RVA `0x03C6A0`) asks the
Steam client for these exact interface versions, in this order based on
exported call ordering in the static graph:

1. `SteamUser020`
2. `SteamFriends017`
3. `SteamMatchMaking009`
4. `STEAMAPPS_INTERFACE_VERSION008`
5. `SteamNetworking005`
6. `SteamNetworkingSockets009`
7. `SteamNetworkingUtils003`

The legacy `SteamNetworking005` and the newer `SteamNetworkingSockets009`
both appear, indicating the reference mod has not fully committed to
Steam's newer-sockets-only path (`I`). Our build does not need any of
these; we use direct IP through `coop_gns_transport`.

### Step 3 — Relay and signaling

| RVA | Label | Evidence |
| ---: | --- | --- |
| `0x03FDC0` | `request_steam_relay_access` | `S` — Steam networking-utils call path |
| `0x03FE00` | `create_steam_sockets_p2p_listener_candidate` | `S` — Steam sockets interface call; dynamic confirmation not done |

The `request_steam_relay_access` call allocates relay access via the
Steam networking-utilities interface. The listener candidate opens a
Steam sockets listen socket. Both are gated behind Steam being
initialized — these are exactly the steps we **cannot** reproduce in
our direct-IP GNS build.

### Step 4 — Lobby and connection-status callback

| RVA | Label | Evidence |
| ---: | --- | --- |
| `0x041540` | `lobby_created_entered_callback_setup_socket` | `S` — lobby callback and socket setup call chain |
| `0x04A410` | `steam_sockets_connection_status_callback` | `S` — registered connection-status callback shape |

`lobby_created_entered_callback_setup_socket` is what fires when the
host enters or the joiner arrives; it sets up the actual socket path
back to the host (`S`).

`steam_sockets_connection_status_callback` is the registered per-peer
connect/disconnect/state-change callback that drives the peer lifecycle
on both sides (`S`). We have the GNS analogue — our
`CoopSession::on_peer_state()` hook — but in our case the callback
originates from `gns_IsRelayStatusChanged` rather than from Steam.

### Step 5 — Transport loop

| RVA | Label | Evidence |
| ---: | --- | --- |
| `0x042890` | `poll_steam_sockets_messages` | `S` — receive worker |
| `0x042B90` | `broadcast_game_packet_to_peers` | `S` — fan-out the sender |
| `0x042C50` | `send_game_packet_to_peer` | `S` — per-peer valid + socket-pack |
| `0x042D50` | `steam_sockets_pack_and_send_message` | `S` — uses the SteamNetworkingSockets interface at root `+0x58` |
| `0x0429A0` | `decode_and_dispatch_game_packet` | `S` — bounded decode/dispatch |

The transport loop in the reference DLL is a classic producer/consumer:
the receive worker calls `poll_steam_sockets_messages`, validates and
dispatches each packet. Outbound traffic fans out from
`broadcast_game_packet_to_peers` over a per-peer sender. We use our
own `coop_gns_transport` (`include/coop/gns_transport.hpp`) for the
analogous path; the packet producer is our `CoopSession::tick()` in
[`src/session.cpp`](../../src/session.cpp).

### Step 6 — Diagnostics

| RVA | Label | Evidence |
| ---: | --- | --- |
| `0x046000` | `fetch_remote_version` | `S` — WinHTTP for `VERSION` from `raw.githubusercontent.com` |
| `0x0461E0` | `fetch_remote_data_manifest` | `S` — WinHTTP for `DATA` (16 hex Steam IDs, see static report) |

These steps are **not** optional safety checks for us; our runtime
expects a local `sekiro_coop_supported_builds.txt` (see
[`config/sekiro_coop_supported_builds.txt`](../../config/sekiro_coop_supported_builds.txt))
and rejects any executable not in the allowlist. The reference DLL
instead pulls a Steam-ID list directly — exactly the mutable-remote-
authority pattern our architecture explicitly rejects (`docs/STATUS.md`).

## Slot allocation — the missing link

The reference DLL declares these label-relevant identifiers (`S`):

- `NetPlayerMemoryManager` — owner of the 250-entry player table
- `CNetPlayer` — 8-byte wrapper per player slot
- `CNetWorldChr` — 16-byte wrapper per character slot

But no labelled RVA for the **enqueue** function (i.e. the call that
populates a `CNetPlayer` into `NetPlayerMemoryManager` after the
network socket connects) appears in the existing Ghidra map. This is
the gap.

### What we know (with confidence labels)

- `S` — `NetPlayerMemoryManager` exists, has a 250-entry bound.
- `S` — `CNetPlayer` and `CNetWorldChr` are wrapper objects around
  player/character slots, 8 and 16 bytes respectively.
- `S` — The vtable hook at `**(character + 0x2038)[+0x20]` (per
  [`SEKIRO_1_06_SPAWN_FUNCTION.md`](SEKIRO_1_06_SPAWN_FUNCTION.md),
  "Sekiro Online DLL's alternative approach") is the per-frame
  state-update replacement path. The DLL patches this vtable after the
  character has been created with a network module.
- `I` — The enqueue is most likely called from
  `steam_sockets_connection_status_callback` (`0x04A410`) when a peer
  transitions to `k_ESteamNetworkingConnectionState_Connecting` or
  `Connected`. Without dynamic confirmation we cannot name the exact
  entry.

### What we do **not** know

- `U` — Exactly which RVA calls `NetPlayerMemoryManager::enqueue` /
  `NetPlayerMemoryManager::set` after a peer connects.
- `U` — Whether `NetPlayerMemoryManager` allocation is **lazily
  populated** (the engine allocates the slot only when a peer joins
  through Steam), or whether the engine preallocates 250 entries at
  world load and the DLL merely writes pointers into them.
- `U` — Whether the engine's `dispatch_event(0x32)` queue (described
  in [`SEKIRO_1_06_SPAWN_FUNCTION.md`](SEKIRO_1_06_SPAWN_FUNCTION.md))
  is the upstream of the slot population. If yes, then a single-player
  hostile takeover of the queue via `FUN_140a2ee70` may be enough to
  make `NetPlayerMemoryManager` populate without the Steam path at all.
- `U` — Whether `CNetPlayer` lifetime is owned by the engine or by the
  DLL. The PSP/Steam shutdown branches in the DLL only suspend workers
  (`S`), they do not coordinate cleanup.

### Why this matters

The two live canaries of 2026-07-14 (`SEKIRO_1_06_SPAWN_FUNCTION.md`)
tried:

- **Path A** — Direct call to `FUN_140a4c910` from a game-thread
  mailbox. Returned `0x0` because the dispatch queue has no
  registered entity ID for `c0000`.
- **Path B** — `NetPlayerMemoryManager` vtable hook via
  `FUN_1800396f0` analog. No network modules found at
  `ChrIns + 0x2038`; only the local player's slot was scanned. This
  confirms that **single-player Sekiro does not preallocate any
  network character slots**.

Both paths fail because we trigger the **wrong layer**: Path A relies
on the engine's dispatch queue (which has no `c0000` ID pre-registered
in single-player); Path B relies on `NetPlayerMemoryManager` having
existing slots (which single-player does not allocate).

## Cross-cutting static notes

These three observations were consolidated here from
[`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](SEKIRO_ONLINE_V205_GHIDRA_MAP.md)
on 2026-07-14 (the Ghidra map is now a pure RVA ledger with no prose
runtime model). They are **not** part of the boot chain but are useful
context for the clean-room stance in
[`docs/wiki/modding_strategy.md`](../../docs/wiki/modding_strategy.md).

| ID | Note | Status |
|----|------|--------|
| X-1 | A raw Winsock client exists as a **separate transport** for a legacy service. The committed evidence does not make it the gameplay channel. Replace with direct-IP or a discovery service of our own. | `S` (presence of path); `I` (purpose inferred, not confirmed) |
| X-2 | Hook installation uses executable-memory protection changes, instruction-cache flushes, and thread-context manipulation. Hook state is centralized in a `CHooks`-identified object. | `S` |
| X-3 | Teardown is **not** a model to copy: process detach only releases the system proxy DLL; deeper cleanup **suspends** workers rather than cooperatively cancelling and joining them. We deliberately use cooperative cancellation + bounded joins. | `S` (suspension pattern observed); `I` (claim "not a model" is our own design decision) |

## What we can reuse in our direct-IP GNS build

| Reference step | Reusable here? |
|---|---|
| Proxy bootstrap | **Yes** — `mod/dinput8_proxy.cpp` already loads system `dinput8.dll` and forwards `DirectInput8Create` |
| Steam interface acquisition | **No** — replaced by `coop::GnsTransport` |
| Relay signaling | **No** — replaced by direct IP |
| Lobby + connection callback | **Partial** — we have an analogue (`CoopSession::on_peer_state` via GNS connection-state callbacks), but no lobby/discovery |
| Transport loop | **Replaced** — `sport=PlayerState` over GNS reliable-ordered message channel |
| WinHTTP version fetch | **No** — replaced by local `sekiro_coop_supported_builds.txt` allowlist |
| Slot allocation | **Unknown** — the missing link above |

## Decision aid for Path C (MSB pipeline)

The combined picture is now:

1. **Engine layer** — to spawn a fresh `ChrIns`, the engine expects an
   entity ID enqueued via the `0x32` dispatch event. `c0000` is the
   **model name**; the entity ID is allocated by something earlier in
   the MSB pipeline we have not analyzed.
2. **Network layer** — to make that `ChrIns` carry a coop-driven
   `NetworkModule`, the engine's `NetPlayerMemoryManager` must have a
   slot allocated for it. The reference DLL does this through Steam,
   which is not available to us.
3. **Game-thread layer** — even if we got both right, all hooks and
   writes must run on the verified game thread (currently
   `mod/sekiro_1_06_lifecycle_hook.cpp` is gated behind
   `Sekiro106LifecycleHook::install()`, which the production runtime
   does not enable in active roles).

So a `c0000` phantom in single-player requires resolving at least one
unknown across layers 1, 2, or 3 before it can be observed at runtime.

## Next analysis targets (for future work)

The static map covers boot/transport well. To close the slot gap:

1. Export calls into `NetPlayerMemoryManager::enqueue` from the
   Ghidra-call graph rooted at `steam_sockets_connection_status_callback`.
   This targets the presumably-missing RVA. The export script must add
   the per-call arguments, not just the targets, to be useful here.
2. Re-export the dispatch queue consumers to see whether an entity ID
   is allocated and enqueued there for any `c0000`-referencing MSB
   loader call site.
3. Trace the MSB loader's character registration to learn what
   translates `chr/c0000/` (a folder on disk) into a `ChrIns`-shaped
   enqueue record.
4. After the gap is closed, correlate any new entity IDs with a
   live, controlled registry read while a saved game with a `c0000`
   proxy is loaded in single-player.

## Cross-references

- [`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](SEKIRO_ONLINE_V205_GHIDRA_MAP.md) —
  full RVA table and confirmed runtime model.
- [`SEKIRO_1_06_SPAWN_FUNCTION.md`](SEKIRO_1_06_SPAWN_FUNCTION.md) —
  Path A and Path B canary evidence, and `FUN_140a4c910`
  decompilation.
- [`SEKIRO_ONLINE_V205_STATIC_REPORT.md`](SEKIRO_ONLINE_V205_STATIC_REPORT.md) —
  byte-level evidence behind the labels used here.
- [`../../docs/wiki/network.md`](../../docs/wiki/network.md) — the
  bird's-eye summary of the same sequence for the project's wiki.
