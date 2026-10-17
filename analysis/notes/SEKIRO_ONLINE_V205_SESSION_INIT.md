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

## Slot Allocation — Structural Facts (2026-07-17)

Dynamic memory analysis on a running game process established the slot
structure (these facts are confirmed and still hold):

1. **Slot Structure Location**: `WorldChrMan + 0x48` is an array of structures
   with a stride of `0x38` bytes. The first 8 bytes of each entry is the
   pointer to the `ChrIns` structure.
2. **Player Role Offset**: `slot_ptr + 0x70` contains the multiplayer role
   (`0` = Offline, `1` = Host, `2` = Client).
3. **Single-Player Slot Restriction**: In single-player, Slot 0 (local player)
   is allocated but has role `0`, while Slots 1–4 are `Null` (unallocated).

### Crash root causes (historical, both since removed from code)

1. **Host Crash (sekiro.exe + 0x8aed37)**: Enqueuing `0x32` (network spawn)
   dispatch events for non-network NPC entity IDs (Hanbei `11000500`, Emma
   `11000100`, …). The engine's network spawner popped them and indexed the
   slot table out-of-bounds/null → access violation.
2. **DLL Crash (sekiro_coop_prototype.dll + 0x6a64e / 0x65fd5)**: (a) direct
   writes to global game state (global role `sekiro.exe + 0x3D5D654`) without a
   page-protection bypass; (b) a `0x1000`-byte shallow clone of a dummy
   `ChrIns` for Slot 1, causing an OOB read when the hook scanned
   `kNetworkModuleSlotOffset = 0x2038`.

## Force-Approach — FALSIFIED by live test (2026-07-17)

A later iteration attempted a "force-approach": override Slot 0's role at
`slot_ptr + 0x70`, write the global netplay role at `0x3D5D654` via
`WriteProcessMemory`, and enqueue a type-`0x32` dispatch event **only** for the
network-player ID `16777217u`, expecting the engine to natively allocate the
network slots. A slot census was added to `attempt_auto_spawn` to read slots
0–5 (ChrIns ptr + network module at `+0x2038`) on every ~3s tick.

**Live result (host loaded into world, Steam session up):**

```
auto-spawn census: slot 0 char=0x...84C0 [LOCAL] net_module=0x142B86048
auto-spawn census: slot 1 = null      (2 = null, 3 = null, 4 = null, 5 = null)
auto-spawn: configured global netplay role to 1
auto-spawn: dispatch enqueue accepted id=16777217
   <-- log ends; host crashes on world load here
```

Two conclusions, both `S` (directly observed on the live process):

- **Ineffective**: slots 1–5 stay `null` across every tick even after the role
  writes and the `0x32` enqueue. The engine does **not** allocate a network
  character from forced globals.
- **Fatal**: writing the global netplay role flips the engine into netplay
  dispatch processing; the `0x32` event is then serviced against network-slot
  infrastructure single-player never allocated (no `NetPlayerMemoryManager`,
  slots 1–4 null) → null/garbage deref → **crash on world load**.

**Resolution shipped**: the entire mutating tail of `attempt_auto_spawn` was
removed (Slot 0 role write, global role write, native spawn loop, `0x32`
enqueue). Only the read-only census remains. Rebuilt + redeployed; the host
now loads into the world with no crash (confirmed live). This falsifies the
`U` hypothesis at lines 176–180 above: hostile takeover of the `0x32` queue is
**not** sufficient to populate `NetPlayerMemoryManager` — slot population is
genuinely downstream of a real engine-level netplay session, exactly as the
reference mod's Steam P2P path implies.

### Consequence for direction

The remaining viable path is **native-session integration**: reproduce the
reference mod's own peer roster + character-fabrication path rather than trying
to coerce the stock engine into allocating network slots (proven impossible by
the census above).

## Enqueue chain — RESOLVED (2026-07-17)

The "missing link" enqueue is `FUN_180046e20` (RVA `0x046e20`), the
`NetPlayerMemoryManager::allocate_slot` function. It scans the manager's slot
array (`manager + 0x10`, stride 0x10, capacity via `FUN_180046d10`) for the
first free (null) entry, grabs a preallocated `CNetPlayer` object at
`manager + idx*2 + 0x20e`, initializes it (`+0x24 = 0xffffffff`,
`+0x111 = 0xffff`, `+0x00 = SteamID`), and stores the object pointer back at
`manager + idx*2 + 0xe`. `calls.tsv` shows it has exactly **two** callers, and
both are Steam Matchmaking lobby callbacks — NOT engine code:

| RVA | Function | Trigger | Behavior |
| ---: | --- | --- | --- |
| `0x049460` | LobbyEnter handler | local player enters/creates a lobby | reads lobby owner (`root+0x38` matchmaking iface, `vtbl+0x118`), stores it at `root+0x88`; calls **GetNumLobbyMembers** (`vtbl+0x88`) + **GetLobbyMemberByIndex** (`vtbl+0x90`); for each non-self member: `FUN_180046e20` (allocate roster slot) → `FUN_180047110` (fetch persona name) → `FUN_18003fe00` (open Steam P2P connection, RVA 0x3fe00) |
| `0x0495a0` | LobbyChatUpdate handler | a member joins/leaves the lobby | `param_2+0x18 == 1` (`k_EChatMemberStateChangeEntered`) → find-by-SteamID (`FUN_180046f20`), if absent allocate (`FUN_180046e20`) + register (`FUN_180047110`). `else` branch = leave/cleanup (`FUN_180046f50`) |

The connection-status callback (`0x04A410`, `FUN_18004a410`) then only **finds**
the pre-allocated slot on the `Connected` (state 3) transition
(`FUN_180046f20`) and stores the `hConn` into it — it never allocates.

**Decisive architectural fact (`S`):** `NetPlayerMemoryManager`
(`DAT_180169dd8`), `DAT_180169b88` (session root), and `DAT_180169d98` all live
in the reference DLL's own `.data` (image base `0x180000000`) and are gated by
the mod's `YuiKey::GetClass(...)` registry asserts. The roster is the **mod's
own object**, keyed by SteamID, populated from Steam lobby membership. It is
**not** the engine's `WorldChrMan + 0x48` slot table our census read — which is
exactly why forcing engine globals never populated it. The reference mod does
NOT make the stock engine allocate network characters; it runs its own roster +
P2P transport and fabricates the in-world coop character itself.

### Revised critical path

Our direct-IP GNS build already owns the analogues of the roster + transport
(`CoopSession`, `GnsTransport`, per-peer state). The remaining unknown was the
**character-fabrication path** — now resolved below.

## Character fabrication — RESOLVED (2026-07-17)

Top-down trace of the inbound-packet → in-world-`ChrIns` → per-frame-hook flow.
All `_DAT_143......` globals are **absolute** (image base `0x140000000`), so
`_DAT_143d7a1e0` = `WorldChrMan` (RVA `0x3D7A1E0`) — the exact global our census
read. This is the decisive correction to the 2026-07-17 "roster" note above:
the **roster** (`NetPlayerMemoryManager`, SteamID-keyed) is the mod's own
object, but the **characters themselves are the engine's own
`WorldChrMan + 0x48` slot table entries** — the mod reads and drives that table
directly. It does not keep a parallel character array.

### Two distinct structures

| Structure | Global | Keyed by | Owner |
| --- | --- | --- | --- |
| Peer roster (`CNetPlayer[]`) | `DAT_180169dd8` (`YuiKey 58B0`) | SteamID | mod `.data` |
| In-world characters (`ChrIns`) | `*(WorldChrMan + 0x48)`, stride `0x38` | slot index | **engine** |

`FUN_1800472d0(mgr, index)` = `*(WorldChrMan + 0x48) + index*0x38` — the char
lookup by slot index (bounded by `*mgr` = slot count). `FUN_180047300` finds a
char by SteamID (`char+0x2000 → +0x7d8`), `FUN_180047350` finds the first free
slot index.

### The chain

```
poll_steam_sockets_messages (0x42890)                       [recv worker]
  └─ decode_and_dispatch_game_packet FUN_1800429a0 (0x429a0)
       ├─ class 1 → FUN_180043cd0  stage raw payload → buf[type*0x6405 + 0x3f1fa]
       ├─ class 2 → FUN_180043d30  seq-window (FUN_1800402d0) → vtable dispatch
       │              on handler *param_1 by sub-opcode 1..0xb
       └─ class 3 → FUN_180043ac0  seq → FUN_180043b60 (Steam send/ack, root+0x40
                    vtbl+0x58) | FUN_180043c00 (per-player relay, DAT_180169e08 vtbl+0x30)

Periodic reconcile (from an engine detour FUN_18003bba0 / FUN_18003bc90):
  FUN_18003bd80
    ├─ readiness gate FUN_180040570(DAT_180169d98) != -1
    ├─ PASS 1 — for each roster CNetPlayer with no char (FUN_180047300==0),
    │     ready flags (+0xef, +0xf6, +0xf0), and steamid: pick free slot
    │     FUN_180047350 → FABRICATE via FUN_18002eeb0(handler, idx, peer);
    │     on success record slot on peer+0x24
    └─ PASS 2 — for each char whose SteamID has no roster peer → despawn/cleanup

★ FABRICATION  FUN_18002eeb0(handler = DAT_180169db8, idx, packet)
    ├─ ONE-TIME (session root+0xa1 flag): patch 3 engine fn-ptrs via
    │    DAT_180169da8 (58C0) write-API vtbl+8, at absolute addrs
    │      0x142b86068 = FUN_1800396f0   (per-frame netchar update tap)
    │      0x142b86080 = FUN_18003bba0
    │      0x142b86088 = FUN_18003bc90
    │    (0x142b86048 = local player's engine net module, seen in our census)
    ├─ read WorldChrMan (_DAT_143d7a1e0) + 0x88 = local player;
    │    localplayer[+0x20b8][+0x18] = lVar2 (spawn context object)
    ├─ build stack descriptor {type=2, id=packet[+0x111], slot-table ptr =
    │    idx*0xa10 + *(_DAT_143d5aac0+0x10), engine global _DAT_143d67408+0x3238 …}
    ├─ ★ ENGINE SPAWN:  (*(fn**)(handler + 0x98))(lVar2 + 0x60, &desc, &flags, 1)
    │      → engine allocates ChrIns into WorldChrMan+0x48 [idx*0x38]
    ├─ char = FUN_1800472d0(DAT_180169dd8, idx)   (read it back)
    ├─ apply packet transform → **(char+0x868)+0xa0 (3 vec + rot);
    │    char+0x2000+0x7d8 = SteamID; char+0x2000+0x7d8 links char→peer
    ├─ ★ INSTALL HOOK: VirtualProtect(**(char+0x2038), 0x60, RWX);
    │      (*(char+0x2038))[+0x20] = FUN_1800396f0
    └─ finalize: FUN_18002f5f0 / FUN_180047740 / FUN_1800475d0 / FUN_18002f510

★ PER-FRAME TAP  FUN_1800396f0(netmodule, ctx)   [installed at vtable+0x20]
    ├─ scan WorldChrMan+0x48 table for char with char+0x2038 == netmodule
    │    and char+0x2000 != 0
    ├─ peer = roster.find_by_steamid(char+0x2000+0x7d8)  (FUN_180046f20)
    └─ FUN_180042c50(*DAT_180169d98, peer, ctx, 0xa8, 6, 1)  enqueue outbound state
```

### The single remaining engine RVA

The actual engine "spawn networked `ChrIns`" routine is an engine function
**pointer stored at `DAT_180169db8 + 0x98`** (the `58A0` handler object,
accessed via `FUN_18004d0e0`). It is called as
`spawn(localplayer[+0x20b8][+0x18] + 0x60, &descriptor, &flags, 1)` and is the
one address not yet resolved to an engine RVA. Resolving it (where the `58A0`
constructor writes `+0x98`) is the next focused signature hunt; everything else
in the fabrication path is fully mapped.

### Consequence for our build

We do **not** need Steam lobbies. The character-fabrication half is engine-only:
given a ready peer, call the engine spawn routine to place a `ChrIns` in
`WorldChrMan+0x48[idx]`, write the peer's transform into `**(char+0x868)+0xa0`,
link `char+0x2000+0x7d8` to the peer, and install our per-frame update at
`(*(char+0x2038))[+0x20]`. Our `CoopSession`/`GnsTransport` already deliver the
peer state that feeds this; the reconcile loop (`FUN_18003bd80` analogue) and
the engine spawn call are what we must add — once the `+0x98` engine RVA is
resolved and guard-validated on build 1.6.0.0.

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

## +0x98 spawn target RESOLVED (2026-07-17)

> **SUPERSEDED (2026-10-01).** `FUN_1408e6b50` (RVA `0x8E6B50`) is a dequeue, not a
> registration call, and its 5th argument is a buffer capacity. See
> [`SEKIRO_1_06_NETPLAY_FACTS.md`](SEKIRO_1_06_NETPLAY_FACTS.md) §1. The text below is
> kept as historical evidence of what was believed at the time.

Supersedes the single remaining engine RVA section above.
handler+0x98 is NOT a novel fn: it registers a net-player, so the engine
emits a type-0x32 event and spawns via its OWN native pipeline. Reference
targets our build (_DAT_143d7a1e0=WorldChrMan RVA 0x3D7A1E0), addresses xfer.
Native chain: FUN_140a7a080 (0xA7A080) drains type-0x32 via FUN_1408e6d20(
DAT_143d67c90,0x32); FUN_140a4c910 (0xA4C910) spawns ChrIns; init FUN_140a2ee70
(vtable+0x1B8); transform vtable+0x568; register FUN_14089bb20.
Cross-map: 0x142b86048=PTR_FUN_142b86048 (netplayer vtable, ctors 1410614f0/
141061570); 0x142b86068=cb slot (141061880); _DAT_143d5aac0=0x3D5AAC0 slab;
_DAT_143d67408=0x3D67408 session ctx(+0x3238); DAT_143d67c90=dispatch mgr.
Explains Trial-1 null: FUN_140a4c910 is dispatch-driven, needs a registered
entity_id; the +0x98 IS that registration (arg1=localplayer[+0x20b8][+0x18]
+0x60, descriptor {type=2,id,slab,session_ctx}).

## +0x20b8 chain & Registration Function resolved on 1.6.0.0 (2026-07-17)

> **SUPERSEDED (2026-10-01).** `FUN_1408e6b50` (RVA `0x8E6B50`) is a dequeue, not a
> registration call, and its 5th argument is a buffer capacity. See
> [`SEKIRO_1_06_NETPLAY_FACTS.md`](SEKIRO_1_06_NETPLAY_FACTS.md) §1. The text below is
> kept as historical evidence of what was believed at the time.

Through Ghidra headless analysis, the local player `PlayerIns` (subclass of `ChrIns`) structures and the `+0x20b8` offset chain have been fully resolved:

1. **The Chain**:
   - `localplayer + 0x20b8` is a pointer to the 24th module `A` (`PlayerIns + 0x20b8`), which has vtable `0x142A2E568`.
   - `*(A + 0x18)` is the session context pointer `B` (initially `0`, set when a remote player connects).
   - When registering a network player, `B + 0x60` (or `localplayer[+0x20b8][+0x18] + 0x60`) is passed as the second argument (`session`) to the registration function.

2. **The Registration Function**:
   - The registration function is **`FUN_1408e6b50`** (RVA **`0x8E6B50`**).
   - Its exact Windows x64 calling convention signature is a **5-argument function**:
     ```cpp
     std::uint32_t register_net_player(
         void* dispatch_manager,  // RCX = DAT_143d67c90
         void* session,           // RDX = B (session context / lVar2 + 0x60)
         std::uint32_t type,      // R8  = 0x32
         const void* record,      // R9  = &descriptor (DispatchRecord)
         std::uint32_t flags      // Stack = 1
     );
     ```
   - **Byte Prologue**:
     `48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B F1 49 63 D8`

3. **Analysis of Previous Crashes**:
   - In previous experimental branches, the dispatch canary invoked the registration function RVA `0x8E6B50` via a 3-argument function pointer definition (`event3_(singleton, 0x32u, &rec)`).
   - This caused a severe calling convention mismatch under Microsoft x64:
     - `RCX` received `singleton` (correct).
     - `RDX` received `0x32u` (should be the session pointer!).
     - `R8` received `&rec` (should be the type `0x32u`!).
     - `R9` (where the record pointer `&rec` was expected) and the stack parameter were loaded with uninitialized stack/register garbage.
   - Consequently, the engine attempted to dereference the garbage pointer in `R9` as the `DispatchRecord`, resulting in immediate access violations and crashes on host whenever the network dispatch queue was serviced.
