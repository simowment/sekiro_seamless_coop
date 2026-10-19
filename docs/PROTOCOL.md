# Game-Independent Protocol and Session Contract

Status: implemented prototype wire version 0.4

This document describes the bytes emitted and accepted by
`include/coop/protocol.hpp`, `src/protocol.cpp`, and `src/session.cpp`. It is a
description of the current game-independent vertical slice, not a frozen
production protocol. The source and protocol tests remain authoritative if this
document falls out of date.

## Scope and authority

The current session supports exactly two roles:

- The host uses peer ID `1`. It admits the guest, creates the non-zero session
  ID, selects the capability intersection, issues reconnect tokens, and decides
  whether a reconnect is valid.
- The client uses peer ID `2`. Before admission its `Hello` uses sender ID `0`.
- Each connected peer sends its own `PlayerState`; the receiver stores only the
  newest accepted remote sample.

There are no enemy, combat-intent, damage, world-flag, reward, transition, or
progression messages yet. Therefore the master plan's host authority over those
systems is not implemented by this wire version. Adding those messages must
preserve the rule that the guest sends intent and the host sends authoritative
outcomes.

## Wire conventions

- One protocol packet occupies one transport message. Raw UDP uses one
  datagram; GNS preserves message boundaries and supplies transport
  fragmentation/reassembly when needed.
- The project still caps every message at `1200` bytes: a 40-byte header and at
  most `1160` payload bytes. GNS rejects an oversized inbound message before it
  reaches the session and releases that one-peer connection so the listener can
  accept a valid replacement.
- All unsigned integers are fixed width and encoded most-significant byte first
  (network byte order).
- A wire `f32` is the raw 32-bit C++ `float` bit pattern encoded as a `u32` in
  network byte order. Supported Windows builds use IEEE 754 binary32.
- Text is a length-prefixed byte string, not NUL terminated. The codec does not
  require UTF-8. It rejects NUL, bytes below `0x20`, and `0x7f`; bytes
  `0x80` through `0xff` are accepted.
- Every payload has an exact size. Missing bytes and trailing bytes are both
  decoding errors.

## Fixed 40-byte header

| Offset | Size | Field | Current requirement |
| ---: | ---: | --- | --- |
| 0 | 4 | Magic | ASCII `SKCP` (`53 4b 43 50`) |
| 4 | 2 | Protocol major | `0`; any other value is rejected |
| 6 | 2 | Protocol minor | Exactly `4`; both lower and higher values are rejected |
| 8 | 1 | Packet type | One of the values in the packet-type table below |
| 9 | 1 | Flags | Bit 0 declares the type-fixed reliable ordered contract; all other bits are rejected |
| 10 | 2 | Header size | Exactly `40` (`0x0028`) |
| 12 | 2 | Payload size | Exact number of bytes following the header |
| 14 | 2 | Reserved | Must be zero |
| 16 | 8 | Session ID | Zero before admission; non-zero for an admitted session |
| 24 | 4 | Sender ID | `0` before admission, host `1`, client `2` |
| 28 | 4 | Sequence | Wrapping `CoopSession` sequence in the packet's traffic class |
| 32 | 8 | Tick | Sender/session-relative milliseconds, `0` through `604800000` |

The payload begins at offset 40. Although payload size is a `u16`, the
1200-byte datagram limit is the effective bound.

### Tick origin and bound

`CoopSession` records a local monotonic-clock origin on each successful
`start`. Every outbound header tick is the elapsed whole milliseconds since that
local origin; it is not UTC and is not the host's canonical session clock. Each
peer therefore has an independent origin.

The accepted wire range is 0 through `604800000` milliseconds (seven days).
The decoder rejects a larger header tick, and the same bound applies to
`PlayerState.sample_time_ms`. There is no epoch rollover. When capability bit 2
is negotiated, four-timestamp probes estimate the offset between these
independent origins so received snapshots can be sampled on the sender's clock.

### Packet flags

Bit `0x01` means reliable ordered control. `Hello`, `Welcome`, `Reject`,
`Reconnect`, and `Goodbye` require it. `PlayerState`, `Heartbeat`, `ClockProbe`,
and `ClockReply` require zero and use unreliable transport delivery. The codec
rejects unknown bits and every type/flag mismatch.

The flag records the required delivery contract. GNS enforces it. Raw UDP
cannot, so a non-strict session explicitly downgrades control sends and
increments `delivery_downgrades`; a session configured with
`require_reliable_transport` refuses to start on raw UDP.

`DeliveryClass::unreliable` promises no delivery, ordering, or deduplication at
the transport layer. `CoopSession` assigns realtime sequence numbers in its own
sequence space and drops duplicate or non-newer arrivals. Gaps caused by packet
loss remain acceptable for latest-state traffic.

### Packet types

| Value | Name | Direction in the current session | Delivery |
| ---: | --- | --- | --- |
| 1 | `Hello` | Client to host | Reliable ordered |
| 2 | `Welcome` | Host to client | Reliable ordered |
| 3 | `Reject` | Host to client | Reliable ordered |
| 4 | `Reconnect` | Client to host | Reliable ordered |
| 10 | `PlayerState` | Either connected peer to the other | Unreliable |
| 11 | `Heartbeat` | Either connected peer to the other | Unreliable |
| 12 | `Goodbye` | Either connected peer to the other | Reliable ordered |
| 13 | `NativeState` | Either connected peer to the other | Unreliable |
| 20 | `ClockProbe` | Either connected peer to the other | Unreliable |
| 21 | `ClockReply` | Either connected peer to the other | Unreliable |

An unknown packet type is rejected.

## Payload schemas

Offsets in this section are relative to the first payload byte.

### Hello: type 1

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | Non-zero client nonce |
| 8 | 8 | Offered capability mask |
| 16 | 1 | Player-name length `N` |
| 17 | 1 | Build-ID length `B` |
| 18 | `N` | Player-name bytes |
| `18 + N` | `B` | Build-ID bytes |

Payload size is `18 + N + B`, from 20 through 114 bytes. The player name is 1
through 32 bytes and the build ID is 1 through 64 bytes. Both use the text-byte
rules above.

An initial `Hello` must have header session ID `0`, sender ID `0`, and a
non-zero payload nonce. The codec itself permits a zero nonce; the host session
rejects it as a malformed handshake.

### Welcome: type 2

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | Echo of the client's current nonce |
| 8 | 4 | Peer ID assigned to the recipient; currently `2` |
| 12 | 8 | Negotiated capability mask |
| 20 | 16 | Reconnect token |
| 36 | 1 | Resumed flag: exactly `0` or `1` |

Payload size is exactly 37 bytes. The header carries the non-zero session ID and
host sender ID `1`. A new session uses resumed `0`; a successful reconnect uses
resumed `1`. The current host retains the existing token during reconnect so it
can answer another retry if this welcome is lost.

### Reject: type 3

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | Echo of the client's `Hello` nonce |
| 8 | 1 | Reject reason |
| 9 | 1 | Message length `M` |
| 10 | `M` | Human-readable message bytes |

Payload size is `10 + M`, from 10 through 138 bytes. The message may be empty
and is otherwise subject to the text-byte rules.

| Value | Reject reason | Current use |
| ---: | --- | --- |
| 1 | Incompatible build | The build ID is not an exact match |
| 2 | Missing capability | The intersection omits a required capability |
| 3 | Session unavailable | Defined, but not currently emitted |
| 4 | Malformed handshake | Initial header identity or nonce is invalid |

Reject packets use session ID `0` and host sender ID `1`. A connecting client
accepts a rejection only when `client_nonce` equals its current nonce, which
binds a valid rejection to the corresponding `Hello` attempt. A header or
payload that the codec cannot decode is silently counted as malformed; it
cannot receive a structured rejection.

### Reconnect: type 4

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | New non-zero client nonce |
| 8 | 4 | Client peer ID; currently `2` |
| 12 | 16 | Previously issued reconnect token |

Payload size is exactly 28 bytes. Its header carries the preserved non-zero
session ID and client sender ID `2`.

### PlayerState: type 10

| Offset | Size | Field | Accepted range |
| ---: | ---: | --- | --- |
| 0 | 8 | Sender/session-relative sample time in milliseconds | `0` through `604800000` |
| 8 | 4 | Position X | Finite; absolute value at most `1,000,000` |
| 12 | 4 | Position Y | Finite; absolute value at most `1,000,000` |
| 16 | 4 | Position Z | Finite; absolute value at most `1,000,000` |
| 20 | 4 | Yaw | Finite; absolute value at most `10,000` |
| 24 | 4 | Velocity X | Finite; absolute value at most `100,000` |
| 28 | 4 | Velocity Y | Finite; absolute value at most `100,000` |
| 32 | 4 | Velocity Z | Finite; absolute value at most `100,000` |

Payload size is exactly 36 bytes. NaN and infinity are rejected. The session
accepts this type only when capability bit 0 was negotiated. Animation, action,
vitality, posture, equipment, and combat state are deliberately absent from the
minimum transport/session snapshot.

The producer is expected to use a sender/session-relative sample clock. The
codec enforces the seven-day bound but does not prove that sample time shares an
origin with the header tick, and the receiver does not compare the two.

### Heartbeat: type 11

The heartbeat payload is empty, so its size is exactly 0 bytes and the complete
datagram is the 40-byte header. Liveness uses the receiver's local monotonic
receipt time. The header tick is decoded and bounded but is not used here to
estimate RTT, offset, or drift.

### Goodbye: type 12

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 1 | Reason byte |

Payload size is exactly 1 byte. All reason values are accepted and no reason
enumeration is currently defined. Receipt performs a non-resumable disconnect.
A client receiving the host's `Goodbye` clears session state, closes its
transport, enters `stopped`, and records `host ended the session`; later ticks
do not automatically reconnect. A host receiving the client's `Goodbye`
returns to `listening`.

### ClockProbe: type 20

The payload is empty. The probe's header tick is the originate timestamp `t1`.
Only one probe is outstanding per peer; it is retained for the 3000 ms maximum
RTT rather than overwritten by a shorter probe interval. A reply must echo that
exact tick.

### ClockReply: type 21

| Offset | Size | Field | Accepted range |
| ---: | ---: | --- | --- |
| 0 | 8 | Echoed probe/originate tick `t1` | `0` through `604800000` |
| 8 | 8 | Receiver tick when the probe was handled `t2` | `0` through `604800000` |

Payload size is exactly 16 bytes. The reply header tick is send time `t3`; local
receipt supplies `t4`. The estimator uses the standard four-timestamp offset
formula and rejects impossible chronology, RTT above 3000 ms, out-of-range
timestamps, and a jump over 1000 ms from an established estimate. A reply that
does not match the outstanding originate tick is rejected before it refreshes
liveness, and a matching reply is consumed once. The estimate resets on stop or
disconnect. This estimates offset, not clock drift.

### NativeState: type 13

| Offset | Size | Field | Accepted range |
| ---: | ---: | --- | --- |
| 0 | 2 | Opaque state length `L`, little-endian | `1` through `1024` |
| 2 | `L` | Opaque state bytes | Any bytes; not interpreted by the codec |

Payload size is exactly `2 + L`. A zero length, a length above 1024, a declared
length that exceeds the remaining payload, and trailing bytes are rejected. The
total datagram stays within the 1200-byte limit (40-byte header plus at most
1026 payload bytes). The bytes are an engine-native per-frame state blob
relayed between peers; the codec does not parse them. The runtime frames each blob as
`[u8 type][message]`: engine message types below `0x4E` are relayed to the engine, types `0x80`
and up are mod messages (table in `docs/PLAN.md`). The session accepts this
type only when capability bit 3 was negotiated. Like `PlayerState`, it uses the
unreliable realtime sequence counter, so a stale or reordered blob is dropped.
The receiver keeps up to 64 accepted blobs in arrival order and discards the
oldest when full, counting each discard in `native_state_drops`.

After queueing `Goodbye`, `CoopSession::stop` gives a connection transport up
to 500 ms to drain reliable output before closing. The GNS adapter waits for
both queued and sent-but-unacknowledged reliable bytes to reach zero or the
500 ms bound to expire. On the
receiver, a GNS close callback does not destroy the handle until the application
receive queue is drained; after the host applies `Goodbye`, it releases only the
active connection and keeps its listener open for the next client.

## Capabilities and build compatibility

| Bit | Value | Capability | Requirement |
| ---: | ---: | --- | --- |
| 0 | `0x0000000000000001` | Player-state snapshots | Required |
| 1 | `0x0000000000000002` | Reconnect | Optional, enabled by default |
| 2 | `0x0000000000000004` | Clock synchronization | Optional, enabled by default |
| 3 | `0x0000000000000008` | Native state blobs (`NativeState`) | Optional, enabled by default |

The default mask is `0xF`; the required mask is `0x1`. Session startup fails if
the local mask omits the required bit. On `Hello`, the host computes
`client_mask & host_mask`. It rejects the connection if that intersection omits
bit 0, then returns the intersection in `Welcome`. The client requires bit 0 and
also requires every returned bit to have been in its own offer.

The host generates a non-zero reconnect token only when bit 1 survives that
intersection. Without bit 1 it sends an all-zero token, retains no resumable
identity after timeout, and rejects every `Reconnect`. Preserving identity after
a timeout also explicitly requires negotiated bit 1, positive grace, and a
non-zero token.

Unknown capability bits are not rejected by the codec. They survive negotiation
only when both configurations set them, but this wire version defines no
behavior for them.

The build ID is a separate, stricter compatibility gate: host and client build
IDs must match byte for byte. Equal protocol versions and compatible capability
masks do not override a build mismatch.

## Initial handshake

1. The host opens its transport in `listening`; the client opens in
   `connecting`. Both delivery-class sequence counters begin at 1. Host/client
   peer IDs are fixed to 1/2. Before sending, the client asks the transport to
   canonicalize its configured host endpoint. UDP resolves and pins one numeric
   IPv4 endpoint; the first GNS slice accepts and pins numeric IPv4/IPv6
   direct-IP endpoints.
2. While connecting, the client sends `Hello` every `hello_interval` (250 ms by
   default).
3. The host first applies the normal wire decoder. It then requires session ID
   0, sender ID 0, a non-zero nonce, an exact build-ID match, and the required
   capability intersection.
4. A listening host binds the sender endpoint, creates a non-zero session ID,
   records the client's nonce, records the initial sequence, and sends
   `Welcome(resumed = 0)`. It generates a non-zero 16-byte reconnect token only
   if reconnect was negotiated; otherwise the token is all zero.
5. A connecting client accepts a fresh `Welcome` only from the exact canonical
   endpoint pinned at startup. Its header must have a non-zero session ID and
   host sender ID 1; the payload must assign peer ID 2, echo the current nonce,
   have `resumed = 0`, contain required capabilities, and contain no unoffered
   capability. Its sequence must also be newer than any preserved receive
   baseline.
6. On acceptance, the client binds its active peer and fresh session identity to
   that endpoint and the host-issued session ID.

A structured `Reject` echoes the `Hello` nonce. In addition to its pre-session
header checks, the client requires the exact canonical endpoint and current
nonce before entering the failed state. Reject is fresh-handshake-only: a
client preserving a non-zero session for resume counts a `Reject` as rejected
traffic and remains in the reconnect flow. Failed reconnect validation at the
host is also silent; it does not emit a pre-session rejection that could abort a
resume.

For a fresh-handshake rejection, the host makes the same bounded reliable-drain
attempt used for `Goodbye`, then releases the candidate peer while keeping its
listener open. A client that accepts the matching `Reject` closes its transport
before entering `failed`. Malformed or wrong-delivery traffic received by a
listening one-peer host is dropped and the transport candidate is released, so
it cannot monopolize the listener.

The GNS listener also gives a newly accepted candidate three seconds to deliver
its first transport message. A silent pre-admission connection is closed at that
bound while the listen socket remains open.

If a welcome is lost, a connected host will answer a later `Hello` only from the
same endpoint, with the same nonce and a newer sequence. A `Hello` from another
endpoint while the host is connected is currently ignored rather than answered
with `Session unavailable`.

## Sequencing and stale-packet handling

Each peer has two independent `u32` sequence spaces. Reliable control packets
use one; unreliable realtime packets use the other. Both begin at 1 and wrap
naturally. This is required because GNS does not order unreliable messages with
respect to reliable ones.

Given candidate `C` and previous accepted value `P`, the implementation treats
`C` as newer exactly when:

```text
C != P && u32(C - P) < 0x80000000
```

This half-range rule handles ordinary wraparound. A duplicate and a value
exactly `0x80000000` away are not newer. Loss-created gaps are accepted; there
is no requirement that the next value equal `P + 1`.

The initial `Hello`/`Welcome` establishes each receiver's reliable-control
watermark. Realtime traffic establishes a separate watermark. Once connected,
a packet must match the pinned endpoint, session ID, remote peer ID, declared
delivery class, and the corresponding sequence watermark. Duplicate and
reordered packets within that class increment the stale counter. A newer
realtime snapshot cannot suppress an older valid control packet. A resumable
timeout preserves both baselines, while a non-resumable transition clears
both.

Sequence numbers provide duplicate/stale filtering only. They are not ACKs,
authentication tags, replay protection across all handshake states, or a
transport acknowledgement mechanism.

## Activity timeout and reconnect

Default timing values are:

| Setting | Default | Constraint |
| --- | ---: | --- |
| Hello/reconnect retry | 250 ms | Positive |
| Player-state send interval | 33 ms | Positive |
| Heartbeat send interval | 500 ms | Positive |
| Clock-probe interval | 2000 ms | Positive |
| Peer timeout | 3000 ms | Positive |
| Reconnect grace | 5000 ms | Non-negative |

An accepted `PlayerState`, `Heartbeat`, `ClockProbe`, or matching `ClockReply`
refreshes peer activity and the reconnect deadline. If no accepted peer activity arrives before
`peer_timeout`, both roles drop the active peer connection, clear the presented
remote state, create a new nonce, and return to listening/connecting. The client
retains its canonical host endpoint. While resume identity is preserved, the
host retains the previous source address for reconnect validation.

A connection-oriented transport reports a remote close only after draining
messages already delivered to its receive queue. If the session is connected,
that event enters the same resumable listening/connecting transition
immediately rather than waiting for `peer_timeout`. Locally initiated close and
graceful `Goodbye` do not create this abrupt-disconnect event.

Session identity is preserved only if all of the following hold:

- Reconnect was allowed by the disconnect path; `Goodbye` does not allow it.
- The session ID is non-zero.
- capability bit 1 was negotiated.
- reconnect grace is greater than zero.
- the reconnect token is not all zero bytes.

During the grace period, the client sends `Reconnect` instead of `Hello` to its
canonical host endpoint. The host accepts it only while listening or connected,
only when reconnect capability bit 1 remains negotiated, and only when session
ID, both client peer-ID fields, non-zero nonce, deadline, previous source IP
address, token, and sequence freshness match. The client's UDP source port may
change. Token comparison visits every token byte.

After acceptance, the host updates the endpoint, retains the existing token,
records the reconnect packet's sequence, and replies with
`Welcome(resumed = 1)`. The client requires the exact preserved session ID,
canonical endpoint, current nonce, `resumed = 1`, valid capabilities, and a
newer host sequence before accepting it. A fresh client rejects a resumed
welcome, and a resuming client rejects a fresh or differently bound welcome.

The client stores the retained token. If the welcome is lost, the
still-connecting client retries with the same nonce and token but a newer
sequence; the already-connected host accepts that retry and sends another
resumed welcome. Repeated retry handling does not count the same resume more
than once. The existing grace deadline still bounds these attempts; accepting a
`Reconnect` does not itself extend it.

The retained token is a prototype reliability tradeoff, not replay protection.
The reconnect path now applies sequence freshness, so an old duplicate is
stale, but the token remains a plaintext bearer and is not independently
authenticated.

If the client's grace deadline expires, it clears the preserved identity and
falls back to a fresh `Hello`. A graceful `Goodbye` clears identity immediately
and does not use the reconnect flow.

## Compatibility rules

- Major must equal 0, minor must equal 4, header size must equal 40, header tick
  must be at most seven days, reserved must be zero, flags must match the packet
  type, packet type must be known, and payload size must be exact.
- There is no minor-version negotiation or downgrade. Both encoding and
  decoding require the current minor 4; all other values fail.
- Unknown packet types, reject reasons, flag bits, type/flag combinations, and
  trailing payload fields are rejected rather than skipped.
- Exact build-ID equality currently prevents mixed builds even when their wire
  formats would otherwise be compatible.
- Optional behavior must be gated by a capability bit understood by both peers.
  The current decoder is not tolerant of appended fields, so an existing
  payload cannot be extended under the same effective schema merely by setting
  a capability bit.
- An incompatible header or existing-payload change requires a protocol-major
  change. A future minor/additive change still requires explicit decoder logic,
  capability rules where applicable, and mixed-version tests.

Protocol 0.4 is not frozen for in-game or production integration.

## Laboratory transport bounds

The in-process loopback transport and outbound fault-injection wrapper are
test/laboratory infrastructure, not additional protocol peers:

- Each loopback receiver inbox holds at most 1024 messages. Further unreliable
  sends are dropped and counted; reliable sends fail rather than silently
  violating their delivery contract.
- The fault-injection delayed queue defaults to 1024 datagrams. Configuration
  must be between 1 and 4096; extra original or duplicate copies are dropped and
  counted when the configured bound is full.
- Both transports enforce the 1200-byte message limit. The fault wrapper uses
  a deterministic seeded generator for repeatable loss, duplication,
  corruption, jitter, and reordering; this generator is unrelated to session
  secrets. The wrapper applies configured impairment only to unreliable
  traffic; reliable traffic bypasses it. End-to-end reliable faults belong
  below GNS's retransmission layer.

The session independently processes at most 64 received messages per tick.

## Raw-UDP laboratory security boundary

The default `UdpSocket` backend is for loopback, LAN, and controlled fault-test
work only. It provides no confidentiality, integrity, peer authentication,
password proof, key exchange, anti-amplification mechanism, or production-grade
denial-of-service protection.

The default `SystemRandomSource` uses the operating system CSPRNG:
`BCryptGenRandom` with the system-preferred provider on Windows and `getrandom`
on Linux. Peer nonces, host session IDs, and reconnect tokens that are actually
issued must be non-zero; generation retries an all-zero result up to four times
and otherwise fails the session closed. An `IRandomSource` can be injected for
deterministic tests. The deterministic fault-simulation generator is never used
for these identifiers or tokens.

The reconnect token is sent in plaintext and acts only as a short-lived
continuity bearer. Constant-time comparison, source-IP binding,
session/nonce/sequence checks, and the grace deadline constrain its use, but the
current retry design retains rather than rotates it after resume. These checks
do not make raw UDP an authenticated encrypted transport.

The client resolves/canonicalizes its configured UDP host once per `start` and
requires the complete numeric address and port for `Welcome`, `Reject`, and
subsequent traffic. This prevents accepting a same-port packet from another
address during that run, but DNS resolution and endpoint pinning are not peer
authentication.

The receive loop processes at most 64 datagrams per session tick and the codec
enforces packet and field limits, but there is no per-address rate limiter.
The optional GNS v1.6.0 direct-IP backend now supplies maintained encryption and
delivery semantics. It does not authenticate peer identity without certificates
or an out-of-band shared secret; that is deferred for the trusted-peer pet
project milestone.

Development builds must never use this raw transport to contact unsuspecting
vanilla players.

## Known missing behavior

- Raw-UDP reliability/encryption: raw UDP deliberately downgrades reliable
  control and keeps all traffic plaintext. Only the optional GNS backend
  provides the declared reliable/unreliable and encrypted transport behavior.
- GNS runtime integration: GNS is proven in the lab and two-process tests but
  is not yet linked into the injected runtime DLL.
- Authentication and admission: there is no session password, invitation
  proof, platform identity, certificate, authenticated initial handshake, or
  user approval step. The first valid compatible `Hello` received while the
  host is listening is admitted automatically.
- Time synchronization: bounded four-timestamp probes estimate current RTT and
  clock offset, but do not estimate or correct clock drift.
- Snapshot presentation: `coop_lab` presents buffered snapshots through the
  synchronized game-independent interpolator. The injected runtime still has no
  real game adapter, recovery snapshot, or reconciliation protocol.
- Production rate control: there is no peer-specific packet/byte budget beyond
  the 64-datagram-per-tick work bound.
- Gameplay authority: enemy, combat, traversal, death, world, reward, and save
  protocols do not exist in this version.
- Full compatibility negotiation: the minor version is an exact-match gate,
  not a negotiation, and structured rejection is unavailable for packets that
  fail decoding.
