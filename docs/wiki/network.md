# Network

What the reference mod does over Steam, what we do over direct-IP GNS,
and the shared slot-allocation layer that neither of us can fully see.

## Three layers

We split network concerns into three well-defined layers. The reference
DLL does the same split, but uses different mechanisms:

1. **Peer transport** — moving bytes between processes.
2. **Session lifecycle** — connect, capability negotiation, reconnect,
   graceful leave.
3. **Slot allocation** — assigning each peer a place in the game's
   internal character table.

Our prototype completes (1) and (2) end-to-end over GameNetworkingSockets
direct IP. (3) is **not currently complete** for either reference or
prototype in single-player Sekiro: the engine only allocates network
slots through its online infrastructure, which is not present in our
target mode.

## Layer 1 — peer transport

| Concern | Reference mod | Our prototype |
|---|---|---|
| Library | SteamNetworkingSockets vtable | `coop::GnsTransport` wrapper around direct IP GNS |
| Discovery | Steam lobby / sign service | Direct IP via `sekiro_coop.ini` `peer=` |
| Reliability | Steam sockets' internal channels | Independent control (reliable) + realtime (best-effort unreliable) channels |
| Bootstrap | `acquire_steam_interfaces` (`S`, ref) | `CoopSession::start(peer_endpoint)` |
| Listener | `create_steam_sockets_p2p_listener_candidate` (`S`, ref) | Local UDP/SDN listener bound at `port =` INI value |

Both must hold a listener open and accept a single inbound connection
for the host posture. Multiple simultaneous peers are out of scope for
this milestone.

## Layer 2 — session lifecycle

| Transition | Reference mod | Our prototype |
|---|---|---|
| Capability negotiation | Version string `v2.05` + `DATA` manifest | `wire_version 0.3` + capability bits in HELLO/ACCEPT |
| Authentication | Steam auth ticket (redacted in static report) | Token in HELLO; reconnect token via CANCEL/RESUME |
| Reconnect | Steam lobbies + auth ticket | Bounded reconnect-token resume; 30-min soak verified |
| Heartbeat / leave | Steam connection-status callback (`S`) + item action (`DOC`) | Explicit HEARTBEAT + LEAVE; graceful leave via reliable control channel |

The reference mod uses Steam's callback infrastructure; our prototype
mirrors the contract in `CoopSession`. The wire format details live in
[`PROTOCOL.md`](../PROTOCOL.md).

## Layer 3 — slot allocation (the open gap)

> **This is the hardest open problem and the reason a `c0000` phantom
> does not appear in single-player today.**

The reference mod interacts with `NetPlayerMemoryManager` (declared in
the static report, 250-entry bound). Our prototype does not have
access to a populated `NetPlayerMemoryManager` in single-player because
single-player Sekiro doesn't allocate one.

| Question | Status |
|---|---|
| Where is `NetPlayerMemoryManager::enqueue` called from? | Unknown (`U`); likely from `steam_sockets_connection_status_callback` (`I`) |
| Is it lazily populated, or preallocated at world load? | Unknown (`U`) |
| Can we trigger the population step in single-player? | Not yet established (`U`) |
| Phantoms in single-player | Blocked until layer 3 is solved |

Full analysis lives in
[`SEKIRO_ONLINE_V205_SESSION_INIT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md).

## Steam vs. direct-IP delivery

Steam sockets give the reference mod authenticated peer identity,
relay fallback, and lobby discovery — none of which we use. Direct-IP
gives us:

- One peer, no relay, no lobby
- Auth via out-of-band token (current prototype limitation; the
  pet-project scope in [`STATUS.md`](../STATUS.md) is explicit about
  this)
- Lower complexity: numeric IPs, no DNS, no ICE

We do not currently authenticate peer identity with certificates,
passwords, or an out-of-band secret. A direct-IP deployment is not a
production security boundary. See [`STATUS.md`](../STATUS.md).

## What the reference mod does that we replace

- Steam identity / lobby / invitation stack → direct IP
- WinHTTP remote `VERSION`/`DATA` retrieval → local
  `sekiro_coop_supported_builds.txt`
- Steam relay fallback → none (radio-pinned direct IP)
- Steam auth tickets → a pet-project token

## What the reference mod does that we keep

- Per-frame position/state broadcast pattern
- Bounded decode/dispatch on inbound
- Cooperative cancellation as the target shape for teardown
  (the reference DLL itself does **not** do this — see
  [`SEKIRO_ONLINE_V205_STATIC_REPORT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md)
  §6.2 — but we keep the design)

## See also

- [`SEKIRO_ONLINE_V205_SESSION_INIT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md) —
  full boot + slot-allocation sequence with RVA evidence
- [`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](../../analysis/notes/SEKIRO_ONLINE_V205_GHIDRA_MAP.md) —
  the labelled RVA inventory
- [`PROTOCOL.md`](../PROTOCOL.md) — our wire format
- [`spawn.md`](spawn.md) — what layer 3 unblocks
