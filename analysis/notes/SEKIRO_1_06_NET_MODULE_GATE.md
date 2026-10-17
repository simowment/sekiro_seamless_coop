# Sekiro 1.06 — Net Module Gate & Spawn Chain (corrected)

Analysis date: 2026-08-14

Supersedes and corrects parts of `SEKIRO_ONLINE_V205_SESSION_INIT.md` and
`SEKIRO_1_06_SPAWN_FUNCTION.md`. All RVAs are for `sekiro.exe` 1.6.0.0,
SHA-256 `23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`.

## TL;DR

The entire co-op spawn pipeline is gated on one singleton — the **net module**
(`DAT_143d948e8`, RVA `0x3D948E8`) — which is a message-driven state machine.
CODEX never runs the online handshake, so the module stays "offline" and every
spawn returns 0. The spawn itself (`FUN_140a4c910`) does **not** check the net
module, which is the one opening for a bypass.

## Net module structure (0x388 bytes, constructed at boot)

Constructor `FUN_1410709f0` (RVA `0x10709F0`), initializer `FUN_1408e0c00`
(`FrpgSessionManager` ctor, RVA `0x8E0C00`).

| Offset | Field | Meaning |
| ---: | --- | --- |
| `+0x00` | vtable | `PTR_FUN_142b8adb8` |
| `+0x18` | `{ ptr, mutex }` | **connection object** (vtable interface); ptr is NULL offline |
| `+0x184` | int | **state**: `0` offline, `3` connected, `6` alternate-ready |
| `+0x189` | byte | "network initialized" flag (set by `FUN_141072980`) |

The connection object is a vtable interface used by the enqueue path:

- `vtable[0x28]` = enqueue (writes an event into the real queue)
- `vtable[0x30]` = notify (wakes the drain)

It is created when a Steam P2P connection is established; `+0x18` stays null
otherwise (verified live: single-player leaves it null).

## State machine (message-driven)

`FUN_1410745f0` (RVA `0x10745F0`) is the net module's receive-message handler,
installed as a callback by `FUN_141072980` via `FUN_1410726e0`. It switches on
`message_type - 2`:

| message type | case | effect |
| ---: | --- | --- |
| `0x0c` (12) | `0x0a` | `*(net_module + 0x184) = 0` (disconnect) |
| `0x12` (18) | `0x10` | `*(net_module + 0x184) = 3` (connected) |
| `0x28` / `0x29` | `0x26`/`0x27` | peer-list updates |
| `0x39` | `0x37` | `FUN_1408e4dc0` (dispatch manager) |

So "ready" is literally a message: receive type `0x12` and the module flips to
connected. This means the state gate can be opened by feeding that message —
but the **connection object** (`+0x18`) must also exist for the enqueue to work.

## Corrected spawn chain

The prior note labelled `FUN_1408e6b50` (RVA `0x8E6B50`) as "register_net_player".
That is **wrong**. The real chain, decompiled and verified:

```
enqueue  FUN_1408e6fa0(dispatch_mgr, session, type, record, size)
   │  gate: FUN_141072fe0(net_module)  ->  net_module+0x18 != 0
   └─ FUN_141be1350(net_module+0x18, ...)  ->  connection->vtable[0x28]  (enqueue)

drain    FUN_1408e6d20(dispatch_mgr, type=0x32, &record)
   │  gate: FUN_141072f00 (state==6) OR FUN_141072f80 (state==3)
   └─ FUN_1408e6b50(...)   <- DEQUEUE, not register
        └─ FUN_1408ea440(session_entry, type, &record, flags)  <- pops event

spawn    FUN_140a4c910(WorldChrMan, entity_id, sub_type, mode)
   │  NO net-module check
   └─ FUN_140a49f90(WorldChrMan, entity_id)  <- bucket lookup
        └─ (configures existing ChrIns; vtable+0x1a8 gate)

init     FUN_140a2ee70(char)  ->  vtable+0x1B8

post-spawn config (from per-frame updater after FUN_140a4c910):
  set transform   vtable+0x568 (position vec + rotation, W=1.0)
  visible         *(uint16*)(char + 0x1AF5) = 1
  register        FUN_14089bb20(debug_session, char+0x08, *FUN_1409eeec0(char), 2)
```

- `FUN_1408e6b50` = **dequeue/drain** (pops one event of `type` from the session
  queue into `record`). Not the register.
- `FUN_140a4c910` = **spawn** (looks up a *registered* entity id in the manager's
  per-type bucket at `manager+0x518`; returns the ChrIns). It does **not** touch
  the net module — it only needs a valid registered id.
- The per-frame updater `FUN_140a7a080` (RVA `0xA7A080`) drives the drain loop
  for event type `0x32` and calls `FUN_140a4c910`.

## Live ground truth (2026-08-14, single-player host)

```
net_module          = 0x7FF419FC6CB0   (constructed, NOT null)
net_module state(+0x184) = 0           (NOT ready; needs 3|6)
dispatch_manager    = 0x7FF49E82D820   (valid)
session_chain local->+0x20b8->+0x18    (ALL valid — not null, corrects old note)
manager active_count = 6, only slot 0 (local) populated; slots 1-5 null
bucket[1] (type-1 MSB) = 144 entries
bucket[2] (type-2 char) = 284 entries   <- NPC/enemy registry, net-module-free
register call (dequeue) result = 0      (state gate closed)
```

The old claim "session context `*(A+0x18)` is null until a peer connects" is
**false** — the chain resolves fully in single-player. The only null gate is
`net_module + 0x18` (connection) and `state = 0`.

## Reference mod spawn (handler+0x98)

Sekiro Online resolves its 4-arg spawn via a **pattern-scan** (`FUN_18003c8a0`),
storing `match + 0xd` into `handler+0x98`. The signature (mod `.rdata`
`DAT_1800642b8` -> byte blob) anchors on `41 B9 80 00 00 00 4C 8B C2`
(`mov r9d,0x80; mov r8,rdx`), which is unique in our build at RVA `0x8D8A77`
(inside a thunk cluster near `FUN_1408d88d0`). The thunks tail-jump to
`FUN_1408d9bf0`, which calls the enqueue `FUN_1408e6fa0(dispatch_mgr, session,
0x0c, record)`. The exact `+0xd` target function boundary is still being pinned.

## The two paths

| path | what | veredict |
|---|---|---|
| **A. activate net module** | create/fabricate the connection object (`+0x18`) + flip state (`+0x184`) | **correct** — the engine's net-player spawn yields a full `c0000` Wolf (animations, moveset, abilities, control) driven by network input |
| **B. bypass (Frankenstein)** | register a `c0000` char in `bucket[2]` via the NPC path + call `FUN_140a4c910` | visual-only — NPC mesh-swap, no player animation/inventory/control. dead end for real co-op |

Path A is the target. Its remaining unknown is: **where the connection object
(`+0x18`) is created and where messages are received** (the P2P connect path).
The state can be driven by messages (`FUN_1410745f0`); the connection object is
the harder half.

## Remaining unknowns

1. `U` — the function that creates the connection object and writes it into
   `net_module + 0x18` (the P2P-connect handler).
2. `U` — the receive loop that feeds messages into `FUN_1410726e0` (where
   messages originate).
3. `U` — exact RVA of the reference mod's 4-arg spawn (`handler+0x98`), beyond
   the `0x8D8A77` landmark.
