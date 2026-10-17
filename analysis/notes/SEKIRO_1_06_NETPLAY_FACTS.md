# Sekiro 1.06 — Netplay Facts (consolidated, evidence-labelled)

Analysis date: 2026-10-01

Single source of truth for the engine's native netplay path. It **supersedes**
the contradictory claims in `SEKIRO_ONLINE_V205_SESSION_INIT.md` (the
"+0x98 spawn target RESOLVED" and "Registration Function resolved" sections),
`SEKIRO_1_06_NET_MODULE_GATE.md` (where it differs, below), `docs/PLAN.md`, and
the comments in `mod/sekiro_1_06_dispatch_canary.*`.

Profile: `sekiro.exe` 1.6.0.0, SHA-256
`23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`. All
addresses are absolute VAs on image base `0x140000000` (RVA = VA − base).

## Evidence labels

| Label | Meaning |
| --- | --- |
| **Static** | Read directly from Ghidra 12.1.2 decompiler output of this exact build. Reproducible with `tools/ghidra_export.ps1`. Not yet confirmed in a live process. |
| **Live** | Observed in the running game (from earlier probes/logs, not re-run for this note). |
| **Inferred** | Reasoned from Static facts; the inference is stated. |
| **Open** | Unknown. |

Decompile-only facts are never promoted to "verified" here; the project rule is
that only reproduced, typed, guarded facts enter release hooks.

## 1. Corrections to earlier notes

| Earlier claim | Correct fact | Evidence |
| --- | --- | --- |
| `FUN_1408e6b50` (`0x8E6B50`) is `register_net_player(mgr, session, 0x32, &desc, flags=1)` | It is a **dequeue**: `pop_event(mgr, session_key, type, out_buf, out_capacity)`. It returns 0 unless `net_module+0x18` is bound; otherwise it finds the session entry (`FUN_1408e4170`) and pops one queued event of `type` into `out_buf` (`FUN_1408ea440`), returning its size. The 5th argument is a **buffer capacity**, not flags; the pop only succeeds if the queued event size is `<=` capacity, so the code's `flags=1` cannot succeed for any event larger than one byte, even with a bound connection. | **Static** `FUN_1408e6b50`, `FUN_1408ea440` |
| `FUN_14089bb20` registers the spawned char (post-spawn step) | It is `return 0;` — a stub. | **Static** |
| The connection object at `net_module+0x18` is created "when a Steam P2P connection is established"; its creator is unknown | It is created by the engine's own **host** and **join** routines (section 3), through the network-library factory, and bound into `+0x18` by a ref-counted assign. | **Static** `FUN_141072030`, `FUN_141073050`, `FUN_141be0af0` |
| Forcing the two "online gates" is enough to run the dispatch path | Not sufficient and dangerous. The enqueue (`FUN_1408e6fa0`) and the dequeue both require `net_module+0x18` bound; forcing only the gate drains type `0x32` against session entries that were never created, matching the documented host crash. | **Static** + **Live** (crash, per `SEKIRO_1_06_NET_MODULE_GATE.md`) |

## 2. Net module (`DAT_143d948e8`, RVA `0x3D948E8`, size `0x388`)

Constructed by `FUN_1410709f0`. The only `WRITE` sites of the global are
`FUN_1408e0c00`, `FUN_1408e1640` (destructor) and the two debug creators in
section 5 (**Static**). **Inferred:** the non-null pointer observed live in
single-player therefore comes from `FUN_1408e0c00` (labelled the
`FrpgSessionManager` constructor in `SEKIRO_1_06_NET_MODULE_GATE.md`).

| Offset | Meaning | Evidence |
| ---: | --- | --- |
| `+0x18` | **Connection holder**: `{ ptr, lock }`. `ptr == 0` until a host/join succeeds. Constructed null by `FUN_141be0a60`. Valid-check `FUN_141be10c0`; ref-counted assign `FUN_141be0af0` (refcount at `obj+0x58`, add-ref `FUN_141be1820`, release `FUN_141be1830`); clear `FUN_141be12f0`. | Static |
| `+0x184` | State: `0` offline (ctor), `1` host starting, `2` host start failed, `3` connected, `4` join in progress, `5` join failed, `6` set elsewhere (**Open**, who sets it) | Static: `FUN_141072030` sets 1/2, `FUN_141073050` sets 4/5, handler case `0x10` sets 3, case `10` sets 0 |
| `+0x189` | "Network library initialised" flag; set by `FUN_141072980` only if `FUN_141becd70(1,1,ctx)` succeeds | Static |
| `+0x178` | cleared on every host/join attempt (purpose **Open**) | Static |

The holder's methods call through the connection object's vtable:
`+0x28` send/enqueue (`FUN_141be1350`), `+0x30` notify (`FUN_141be0cb0`),
`+0x38` (`FUN_141be0d30`), `+0x48` channel registration (`FUN_141be13f0`).
**Static**

Message handler `FUN_1410745f0(net_module, msg)` switches on `msg_type - 2`:
type `0x12` → state `3`; type `0x0c` (and `0x07`/`0x08` when flagged) → state
`0`; types `0x28`/`0x29` fill peer lists; type `0x39` → `FUN_1408e4dc0`. It is
registered by `FUN_141072980` as a callback on the network library. **Static**

## 3. The engine's native host and join entry points (new)

| Function | Role | Behaviour (all **Static**) |
| --- | --- | --- |
| `FUN_141072030(net_module, float, int, byte)` | **Host** | If `+0x18` unbound: fetch the session object via `FUN_141bdeff0()->vtable[0x18]` (see section 3a — this *gets* an existing session object, it does not create one), assign into `+0x18`, set config entries (keys `0x80000001/2/6`, and keys `0..7` with values `10005 + 10000*i`), register channels (`FUN_141072d70`), state `1`, then `Start(config)` (`FUN_141be0bd0` → `FUN_141bf4a30`). On start failure: state `2`, clear. |
| `FUN_141073050(net_module)` | **Join** | Same factory + assign, `FUN_1410751f0`, register channels, state `4`, then `Join(addr at +0x50)` (`FUN_141be1110` → `FUN_141bf5480`). On failure: state `5`, clear. |

Callers (**Static**): host ← `FUN_1408e2080` (session-manager cluster),
`FUN_140ae6040` and a vtable slot at `0x14403e898`; join ← `FUN_140ae3de0`,
`FUN_141073030` and a vtable slot at `0x14403e97c`. **Inferred:** `FUN_140ae6040`
and `FUN_140ae3de0` are debug code, since they sit beside the "okas test" creators
in section 5; whether the session-manager caller `FUN_1408e2080` is reachable in
retail is **Open**.

The factory `FUN_141bec910` lazily creates the library singleton
(`DAT_143f0fb80 = FUN_141bebf10()`) — real code, not a stub. **Static**

No earlier attempt in this project called these routines.

## 3a. The network library is Steam-backed (new, supersedes the "factory creates a connection" reading)

**Static**, decompiled from `FUN_141bebf10`, `FUN_141bed5e0`, `FUN_141bec350`,
`FUN_141bffd60/70`, `FUN_141c07f70`, `FUN_141c08300`, `FUN_141c07d30`:

- The library is FromSoftware's **"NexusRevolution Main"** (`FUN_141bebf10`,
  vtable `0x142e1fb40`; thread-affinity config key
  `NexusRevolution2.Main.ThreadAffinityMask`). The factory interface used by the net
  module is the sub-object at `library + 0x88` with vtable `0x142e1fb70`.
- Factory slot `+0x18` (`FUN_141bec350`) is **`get_session_object(id)`**: it asks the
  SessionManager at `library+0x98` (`vtable[0x40](&out, id)`), requires
  `library+0xB0 != 0` (the flag stored by init), runs two checks on the object
  (`vtable[8]`, `vtable[0x10]`), registers it in the repository at `library+0xB8`
  (`FUN_141c001a0`) and returns it in a ref-counted holder. Source path in its error
  string: `..\..\source\matching\SessionManager.cpp`.
- Library init `FUN_141bed5e0(lib, flag)`: `flag == 0` → `FUN_141bffd60()` which is a
  **stub returning 0** (non-Steam variant removed); `flag != 0` → `FUN_141bffd70()`,
  which builds a **Steam** SessionManager (`FUN_141c07f70`, from
  `..\..\source\matching\steam\SteamFactory.cpp`) and a
  `SteamSessionManagerRepository` (`FUN_141c08300`). The net module calls init with
  `flag = 1` (`FUN_141072980` → `FUN_141becd70(1,1,ctx)`), so retail takes the Steam
  path.
- `FUN_141bf4a30` (**Start**) and `FUN_141bf5480` (**Join**) are *asynchronous*: each
  allocates a command object (`0x238` bytes, `FUN_141bf40c0`), sets its kind (`7` =
  start, `8` = join), stamps a sequence number and posts it to the library queue
  (`FUN_141bfca80`). They are non-virtual member functions of a session class whose
  instance is at least `0x390` bytes.
- **Inferred:** the dormant online stack in retail is a working Steam
  matching/session layer (lobbies/P2P) with the gameplay-level handlers stripped. That
  is consistent with the reference mod depending on real Steam and with its need to
  patch engine function pointers. It also means the engine's *own* host/join is tied to
  real Steam and cannot carry our direct-IP transport as-is.
- **Live (2026-10-13, single-player, sekiro.exe 1.6.0.0, PID 37832, `tools/sekiro_netplay_probe.py`):**
  the Steam SessionManager and repository are constructed (vtables match), the library
  vtable and factory vtable match, `library+0xB0` = 1, `net_module+0x189` = 1. The probe
  is read-only and exited 0. A 25-second read-only sample (every 5 s) showed no change in
  net state, holder, dispatch mode, or online flags while idle in single-player.

## 4. Dispatch queue gating

- `FUN_1408e6fa0(mgr, session_key, type, buf, size)` — **enqueue**. Requires
  `net_module+0x18` bound, more than one session entry (`FUN_1408e3e60 > 1`), a
  valid session key, and `size + 8 <= 0x5000`; then `conn->vtable[0x28]`. If the
  send fails and `type > 6`, a copy is stored in the manager's pending list
  (`FUN_1408e6840`). **Static**
- `FUN_1408ea440(entry, type, out, capacity)` — pops one event of `type`
  (`< 0x4e`). Allowed when the online gate `FUN_1408e47e0(mgr)` is true **or**
  `type` is in the always-allowed set `{7..0xd, 0x10, 0x11, 0x1e, 0x21, 0x23,
  0x28, 0x36, 0x48..0x4c}`. Type `0x32` is **not** in that set. **Static**
- Entity lookup `FUN_140a49f90(WorldChrMan, id)` decodes `id` as
  `(category = id >> 28, index = low bits)` and indexes the manager's per-type
  table at `+0x518 + category*8`; it returns null for unregistered ids. **Static**

## 4a. Receive path, wire format and per-frame users of the bound object (new)

All **Static** (decompiled this session).

**Wire format** (`FUN_1408e6fa0` writes it, `FUN_1408ea590` reads it): every message is
`{ u32 type; u32 length; u8 payload[length] }`, total `length + 8` bytes, with
`type < 0x4e`. The enqueue stages it at `DAT_143d67cd0` (type), `+4` (length), `+8`
(payload) and hands `length + 8` bytes to `conn->vtable[0x28]`.

**Receive** — `FUN_1408e60c0(mgr, session_key, msg_class, bytes, len)` is the native
"message arrived" entry. It requires the connection bound (`FUN_141072fe0`), finds the
session entry for `session_key` in the manager's list at `mgr+0x50` (`FUN_1408e4170`),
then calls `FUN_1408ea590(entry, msg_class == 2, bytes, len)`:

- mode `0` (whole message): requires `len == payload_length + 8`, `type < 0x4e` and
  `FUN_1408e49f0(mgr, type) == 0`; copies the payload into a 16-byte record and appends it
  to `*(entry + 0x48)[type]`; the list is capped at **20** entries (oldest dropped).
- mode `1` (stream): reassembles fragmented messages into the same lists.

`FUN_1408e49f0(mgr, type)` returns 1 (type not queued) when `mgr+0xDC != 5` and `type`
is `1`, `4`, `5` or `0x12..0x14`. So **`dispatch_manager+0xDC == 5` means "online"**; the
"online gate" `FUN_1408e47e0` is exactly that comparison — a plain integer in the
dispatch manager, not a net-module state. (Who writes it is **Open**.)

**Drain** — `FUN_1408e6d20(mgr, type, buf, cap)` requires net-module state `3` or `6`
(`FUN_141072f80` / `FUN_141072f00`) and a non-empty local session key at
`net_module+0x120`, then calls the dequeue `FUN_1408e6b50(mgr, net_module+0x120, type,
buf, cap)`.

**Per-frame users of the `+0x18` holder** (what a stand-in object must survive):

| Caller | Holder method | Object access |
| --- | --- | --- |
| outbound flush `FUN_141074e80`, `FUN_1408e69d0` | send `FUN_141be1350` | `ptr->vtable[0x28](this, is_unreliable?, key, buf, size)` |
| same | notify `FUN_141be0cb0` | `ptr->vtable[0x30](this, key)` |
| net-module update `FUN_141073ce0`, game per-frame `FUN_140a6c8d0` (when `FUN_1408e48a0(mgr)`) | `FUN_141be0d30` | `ptr->vtable[0x38]()` |
| `FUN_141072d70` (host/join channel setup) | `FUN_141be13f0` | `ptr->vtable[0x48](this, channel_set)` |
| `FUN_141062ac0` | `FUN_141be0c50` | **non-virtual** `FUN_141bf4bc0(ptr)`: locks `ptr+0x388`, reads flag `ptr+0x2CC` and state `ptr+0xE8`, may call `ptr->vtable[0x140]` |

**Inferred:** a stand-in connection object would need a real-sized (>= `0x390` bytes),
zero-initialised block with a valid lock at `+0x388`, ref-count at `+0x58`, and a vtable
implementing slots `0x28/0x30/0x38/0x48` (and `0x140`). Whether `FUN_141062ac0` runs
every frame is **Open**.

## 4b. Session-flow state machine and library messages (new)

All **Static**. The dispatch manager (`DAT_143d67c90`) carries a session mode at `+0xDC`;
the library delivers *messages* to it through `FUN_1408e6170(mgr, msg)`.

Writers of `mgr+0xDC` (found with `tools/ghidra_export.ps1 -Mode FieldStores`, region
`0x1408d0000-0x1408f0000`) and their callers:

| Mode written | Setter | Called from |
| ---: | --- | --- |
| `5` | `FUN_1408e7750` (also walks `mgr+0xB0` list into `FUN_1408d9350`, then `FUN_1408aec90`) | `FUN_140a6d270` per-frame step, only when mode is `4` |
| `5` | `FUN_1408e4de0` | message type `7` with success flag (`FUN_1408e6170`) |
| `4` | `FUN_1408e77b0` | `FUN_14067cea0` (per-frame step; condition: `FUN_1408e4730(mgr)` or a state check) |
| `3` | `FUN_1408e77c0` | `FUN_14089dff0`, `FUN_1408dd030` |
| `2` | inside `FUN_1408e77e0` | — |
| `1` | `FUN_1408e5230` | message types `8`/`9` with success flag |
| var | `FUN_1408e5b70` | failure/disconnect paths (message `7`/`8`/`9` failure, `0xC`) |

Predicates: `FUN_1408e4b40/4b30/4b20/4b10/47e0` test mode `== 1/2/3/4/5`. The meaning of
modes `1`–`3` is **Open**; mode `5` is "online" for the gates in section 4a.

**Library message object** (what `FUN_1408e6170` and the net-module handler `FUN_1410745f0`
read): `u32 type @+0x00`, `u8 flag @+0x04` (success), `u32 value @+0x08`, sub-objects at
`+0x20`, `+0xB8`, `+0xD8`, `+0x158`, and a pointer at `+0x1B8` (accessors
`FUN_141bdd180/210/1b0/1a0/1d0/200/1e0/1f0`). Types handled by `FUN_1408e6170`: `2`, `3`,
`5`, `6` (flag bytes at `mgr+0x114/0x116`), `7` (start result), `8`/`9` (join result),
`0xC` (disconnect), `0xE`, `0xF`, `0x1E`, `0x22`. The same message stream drives the net
module (type `0x12` → state `3`, section 2). Start/Join commands (kinds `7` and `8`,
section 3a) produce the matching `7` / `8` results.

**Inferred:** the whole native "online" condition is *data*: library messages feed two
state machines (net module `+0x184`, dispatch manager `+0xDC`) plus a bound connection
holder (`net_module+0x18`). A Steam-free session could in principle be produced by
delivering synthetic messages to the two handlers and providing a stand-in connection
object (section 4a); nothing here has been executed.

## 4c. Real class names (RTTI), live baseline, and the spawn consumer (2026-10-01, later)

**Class map** - **Static**, from MSVC RTTI recovered by scanning `sekiro.exe` on disk
(vtable VAs in brackets). This **renames** several labels used above:

| Earlier label | Real class | Vtable |
| --- | --- | --- |
| dispatch manager `DAT_143d67c90` | `NS_SPRJ::FrpgSessionManagerImp` | `0x1429F9E88` |
| net module `DAT_143d948e8` | `NS_SPRJ::SprjSessionManagerImp` | `0x142B8ADB8` |
| "library" singleton | `DLNRD::SessionManager` (factory = subobject at `+0x88`) | `0x142E1FB40` / `0x142E1FB70` |
| `PlayerIns+0x2038` module | `NS_SPRJ::PlayerSession`, implementations `PlayerNetworkSession` `0x142B86150`, `PlayerNullSession` `0x142B86308`, `PlayerDebugSession` `0x142B86048` (local player offline) | |
| `PlayerIns+0x20B8` module | `NS_SPRJ::RingEquipCtrl` (**not** a session context) | `0x142A2E568` |

Other classes present: `PlayerIns` `0x142A2B338`, `WorldChrMan` `0x142946F48`,
`PlayerGameData` `0x1429CC9A0`, `CSNetPlayerWatcher`, `CSPlatformNetworkManImp`,
`CSNetworkFlowStep`, `FrpgNetManImp`, `SosSignMan`, `PartyMemberInfo`,
`NetAIManipulator`, `NetworkManipulator`, and EMEVD conditions `EcTestIsOnlineMode` /
`EcTestMultiplayState`.

**Live baseline** - **Live** (read-only probes, game 1.06, mod `role=disabled`; title screen
and in the world, identical): `SprjSessionManagerImp` present, state `0 (offline)`, no
connection bound, `network_initialized = 1`; `DLNRD::SessionManager` constructed with a
**Steam** SessionManager and Repository (vtables match); config online flag `0`;
`FrpgSessionManagerImp` mode `0xDC = 0`; net roster empty (`begin == end`); all five slab
slots allocated and initialised; WorldChrMan slot table has only slot 0 (local player);
ChrSet buckets `[1]` (144 entries) and `[2]` (284 entries) loaded, `[0]` null.

**Message types** (sender / receiver clusters `0x1408D7000-0x1408DC000`):

| Type | Meaning (**Static**, inferred from the handler) | Sender | Receiver |
| ---: | --- | --- | --- |
| `0x08` | remote player's full record (`0x1A0` bytes: stats, appearance, equipment) copied into slab slot `idx` | `FUN_1408da6d0` | `FUN_1408d88d0` |
| `0x0C` | remote player data (`0xA0` bytes) copied into slab slot `idx` via `FUN_1407c4dd0` | `FUN_1408d9bf0` | `FUN_1408d7930` |
| `0x32` | spawn request, consumed every frame by `FUN_140a7a080` | (engine) | `FUN_140a7a080` |
| `0x14,0x25,0x26,0x17,0x3C,0x3D,0x27` | per-player state traffic emitted by `PlayerNetworkSession` slots | `PlayerNetworkSession` | typed receivers |

Slab (`DAT_143d5aac0`, slot table at `+0x10`, stride `0xA10`, five slots) holds each
player's `PlayerGameData`-like snapshot. Types `0x08`/`0x0C` fill it; neither creates a
character.

**Spawn consumer** `FUN_140a7a080` (every frame; it also ticks `FrpgSessionManagerImp` via
`FUN_1408e77e0`): pops type `0x32` records
`{u32 entity_id @0; u32 kind @0xC; f32 x,y,z @0x20..0x28; f32 angle @0x30}`, then calls
`FUN_140a4c910(WorldChrMan, id, kind, flag)`, which **looks up a pre-existing ChrIns** in a
ChrSet (`FUN_140a49f90`: bucket index from the id, slot array stride `0x38`) and activates
it. If the lookup returns null the code only *logs* and then calls `FUN_140a2ee70(null)`,
which dereferences it - **this is the documented host crash.**

**ChrSets**: `FUN_140a4b280(WCM, index, set)` registers/unregisters a ChrSet in
`WCM+0x518 + index*8` (index `< 0x23`). `FUN_140a4c460` creates three fixed sets inside
WorldChrMan at `+0x40` (**player set**, slot array at `+0x48`), `+0x58`, `+0x70`,
registered after the map-block sets. Slots 1-4 of the player set are null offline, so
there is nothing for `FUN_140a4c910` to activate. **What creates the PlayerIns for slots
1-4 was Open here and is answered in section 4d.** (An earlier draft of this paragraph
claimed the `PlayerIns`/`PlayerSession` constructors were referenced only from "runtime-class
factory tables" at `0x14403D...`. That was wrong: those addresses are `.pdata` exception
entries (`.pdata` = `0x143F49000-0x1441E5000`), and the query that produced the claim had a
filter bug that hid the real call sites.)

**PlayerSession interface** (12 virtual slots; **Static**): slot `4` is the per-frame
outbound hook (a stub in the debug implementation), slots `7`/`8` are generic typed sends
(`vtable[6]` with types `0x3C`/`0x3D`), slot `6` is a generic receive
(`FUN_1408e6b50`), slot `9` forwards to `SprjSessionManagerImp`, slot `10` sends type
`0x27`. The reference mod overwrites **`PlayerDebugSession` slots 4, 7, 8**
(`0x142B86068`, `0x142B86080`, `0x142B86088`) to tap the local player's outbound state.

**Corrections**:

- The reference mod's anchor `41 B9 80 00 00 00 4C 8B C2` is unique in this build but at
  **RVA `0x8D9477`**, not `0x8D8A77`. `match+0xD` is the instruction `jmp 0x8E7210`
  (`FUN_1408e7210`), a **broadcast**: `(mgr, type, buf, size)` sent to every roster peer
  via `FUN_1408e6fa0`. The thunks that precede it load `r9d = size`, `r8 = buf`,
  `edx = r9d - 0x64`; the reference enters *after* that setup, with its own registers.
  How its `(RingEquipCtrl+0x18+0x60, &descriptor, &flags, 1)` call maps onto
  `(mgr, type, buf, size)` is **unresolved**: the earlier "handler+0x98 = native spawn"
  reading is not supported by this decompilation and must be treated as a hypothesis.
- `FUN_14067cea0` (called when the manager enters mode `4`) is a **world-state snapshot
  sender**, not part of spawning.

## 4d. The native player factory and its call contract (Gate A: answered)

All **Static** (decompiled and cross-checked against two independent call sites: the engine's
own `FUN_140a7a840` and the reference mod's descriptor). **Not yet executed.**

**Creation chain for a non-local player**

```
FUN_140a7a080 (every frame)
  -> FUN_140a7a9f0   only when FUN_1408e4990 (connection bound) is true
       pops the next pending peer key (FUN_1408e64c0, needs mode 0xDC == 5)
       idx  = FUN_1408e40f0(mgr, key)           slab slot index for that peer
       slab = FUN_1407b2980(idx)                PlayerGameData slot (0xA10 bytes)
       spec = FUN_1407f8910(&buf, slab[+0x10], key)
       -> FUN_140a7a840(updater, spec, &id, 0)
            -> FUN_140a49460(WorldChrMan, kind, spec)        WorldChrMan::CreatePlayer
                 -> FUN_140a07960(WorldChrMan+0x40, kind, spec)   PlayerSet::Create
                      first free slot >= 1 in the player set (slot 0 is the local player)
                      entity id = FUN_140c33180(bucket_count, slot)
                      -> FUN_140a05a80(slot_entry, entity_id, kind, spec)
                           allocates 0x2290 bytes and runs PlayerIns::PlayerIns (FUN_140a217a0)
                           then FUN_140a065a0, FUN_140a2bd90 (register), vtable[0x70] (init)
                 -> chr->vtable[0x6E8](chr, L"WorldChrMan")
            -> FUN_1409f5170(chr, id) (+0x70 = id), vtable[0x90], flag tweak at +0x1A11
```

**`PlayerSpec`** (built by `FUN_1407f8910`; consumed by the `PlayerIns` constructor):

| Offset | Field | Meaning |
| ---: | --- | --- |
| `0x00` | `u32 id` | player id (also `*(chr+0x70)`); slab slots use `slot_index + 10,000,000` for NPC players |
| `0x04` | `u32 type` | selects the controller object (`FUN_1407f8480`): `0` size `0x340`, `1` `0x450`, `2` `0x420` (network player), `3` `0x5430`, `5` `0x450`; type `6` takes a special branch in the constructor |
| `0x08` | `PlayerGameData*` | the player's `0xA10`-byte game data (`FUN_1407b2c80(id)` finds the slab slot whose `+0x10 == id`) |
| `0x10` | `void* key` | peer session key object. **`NULL` -> `PlayerDebugSession`, non-null -> `PlayerNetworkSession`** (constructor lines `FUN_141062010` vs `FUN_141062080`) |
| `0x18` | `void* ctx` | `FUN_1408c50b0()` = `DAT_143d67408 + 0x3238` |
| `0x20` | `u32` | copied to `*(chr + 0x2260)` |

So **a `PlayerIns` can be created without any session, connection or Steam by passing
`key = NULL`**: it gets a `PlayerDebugSession`, the same loopback session type the local
player has offline. Whether a `type = 2` controller (network player) idles correctly with a
debug session is **Open**.

**Related findings**

- `FUN_140a49460` has one caller (`FUN_140a7a840`); `FUN_140a493d0` (-> `FUN_140a058a0`) is
  `CreateLocalPlayer` and stores into `WorldChrMan+0x88`.
- `FUN_140a05ce0` -> `FUN_140a06180` builds a player around a *new* `PlayerGameData` taken
  from a pool of `0x28` in the slab (`FUN_1407b29a0`, id `index + 10,000,000`, named
  `"NpcPlayer<n>"`): the engine's **NPC players** (humanoid NPCs implemented as `PlayerIns`).
- `FUN_140a39100` / `FUN_140a39280` construct `ReplayGhostIns` (vtable `0x142A2D190`), a
  `PlayerIns` subclass for ghosts, each with its own `0xA10` `PlayerGameData`.
- Going online swaps the **local** player's session: `FUN_1408e4de0` (host-start success)
  and `FUN_1408e74d0` (mode 4 -> 5 step) create a `PlayerNetworkSession`; `FUN_1408e5b70`
  (disconnect/reset) restores a `PlayerDebugSession`.
- The reference mod's descriptor `{id, 2, slab slot, session address}` is this same
  `PlayerSpec`; its "handler+0x98" call therefore *is* a call into this creation path, with
  the registers set up differently from the thunk that precedes the jump target.

**Preconditions to check before any call** (read-only): `WorldChrMan` and the local player
non-null; `WCM+0x40` set count `>= 2`; slot 1 of `*(WCM+0x48)` null; slab slot table valid;
`*(base+0x3D67408)` non-null; exact build hash.

## 4e. Live results of experiments E1 and E2 (2026-10-01)

All **Live** (game 1.06, real Steam running, mod runtime built without Steam,
`role=host`, no peer). Code: `mod/sekiro_1_06_player_factory.cpp`, driven by trigger files.

**E1 - create: PASSED.** `FUN_140a49460(WorldChrMan, 1, &PlayerSpec{id 1, type 2, game_data = slab
slot, key = NULL})` returns a real `PlayerIns` stored in slot 1 of the player set (`slot_count`
is **6**, slots 1-5 free offline). It has the `PlayerIns` vtable, id `1`, a
`PlayerDebugSession`, a `NetworkManipulator` at `chr+0x58` (the local player has a
`PadManipulator`), entity id `0x10050001` (local is `0x10050000`), and the same gameplay
module table as the local player. It is ticked every frame (~130 bytes of churn per second vs ~180
for the local player). 60 s stable, no crash, saves untouched. Passing a non-null `key` (an
empty engine-initialised holder from `FUN_141bd8e70`) selects `PlayerNetworkSession` instead, also
created and stable.

**E2 - place: calls succeed, character not drawn.** Sequence that runs cleanly on the game
thread (each call under SEH):
`FUN_1409f5170(chr, kind)` -> `chr->vtable[0x90]` (`FUN_140a23790`) -> clear bit `0x08` of
`chr+0x1A11` -> equipment loopback (`FUN_1407c2c50(local gamedata)` then `FUN_1407c4dd0(new gamedata)`)
-> `FUN_140a4c910(WCM, entity_id, kind, flag)` returns the same player -> `FUN_140a2ee70(chr)` ->
`FUN_140a2c040(chr, pos, rot, 1)` -> `*(u16*)(chr+0x1AF5) = 1`.

**Lessons (each caused a real fault, contained by SEH):**

- The engine reads the transform vectors with `MOVDQA`: **position and rotation must be
  16-byte aligned** (fault at `FUN_140bc2c50`, RVA `0xBC2C87`).
- A blanket copy of the local `PlayerGameData` (95 non-pointer qwords) faults inside `init`:
  counts are copied but the destination's arrays are not equivalent. Use the engine's own
  serialize/apply pair (the type-0x0C record path) instead.
- The remote's position is **re-driven every frame by its `NetworkManipulator`**: a transform set
  with `FUN_140a2c040` is overwritten by the creation default (about local + 1.9 m in x) within a frame.
  Moving a remote player therefore needs the manipulator's network data, not a one-off transform.

**What is NOT the cause of invisibility** (checked live): `chr+0x1B94` alpha is `1.0` on both;
the `ChrModel`, `ChrRes`, `FdpChrFaceAnimModule` and parts files exist on both; the module tables are
identical except `NtcChrHitWallModule`, `CSChrDockingModule`, `CSWireActionHitChangeModule`;
`GameRend` (`chr+0x2280`) is created only for the local player (`FUN_140a6cf00`).
Differences that remain: the new `ChrModel` position is stale (matches the creation default);
`REXModelTextureSet` and two `SprjClothModelIns` exist only on the local player;
`SprjEzTaskProxy` count is 26 vs 36; `HitIns` (`chr+0x1AE8`) is null.
`chr+0x1AF5` is a *request flag* consumed by `FUN_1409f76a0` / `FUN_140a04350` (it then runs
`FUN_140a01d70`), not a visibility flag.

## 4f. The per-player state message (type 1) and experiment E3 (2026-10-09)

**Sender** (Static): `PadManipulator` (vtable `0x1429D4B30`) slot 11 `FUN_1407eeb50` fills its
net-state object (`PadManipulator+0x350`, `0x29C0` bytes, vtable `0x1429F8EC0`) from the character
(position, rotation, animation, HP-like counters) and, throttled by a counter at
`PadManipulator+0x360` (`FUN_14096f8a0(5)`), calls `FUN_1408da080`: serialize (`FUN_1408d7000`) and
`session->vtable[1](session, buf, size, type = 1)`. The session is reached through the state's
holder: `*(state+0x1E0)+0x18`, which equals `PlayerIns+0x2038`.

**Receiver** (Static): `NetworkManipulator` (vtable `0x1429D4530`, allocated with its own net state at
`+0x340` by the ctor `FUN_1407ebab0`) slot 9 `FUN_1407ec250` loops
`while (FUN_1408d8050(state))`: `session->vtable[6](session, &out, &{buf, 0x400}, type = 1)`,
deserialize into the state (position `+0x2964`, rotation `+0x2970`, flags `+0x2960`, ...) and drive
the character from it. With no message the manipulator keeps its creation default, which is the
"reset every frame" seen in E2. It also polls type `0x18` for the object at `+0x348`.

**PlayerSession slots** (Static, both implementations): 1 send `(self, buf, u32 size, u32 type)`
(network: broadcast `FUN_1408e7210`; debug: push into the loopback ring), 4 send type `0x14`
(`0xC0` bytes), 5 send type `0x17`, 6 receive `(self, out{ptr,cap,size}, in{ptr,cap}, type) -> out`,
7/8 receive types `0x3C`/`0x3D` through slot 6. `PlayerDebugSession` routes slots 1 and 6 through
`DAT_143d93618`, a 32-slot delayed loopback ring of `0x808`-byte entries `{u32 size, u32 type, data}`.

**Live** (game 1.06, single player): the debug ring exists and holds only type-1 entries of
**76 bytes**; a new one arrives every few frames from the local player. Bytes `16..27` of the message
are the world position as three `f32` (equal to the physics position).

**E3 - relay: PASSED for movement.** `mod/sekiro_1_06_state_relay.*` gives the local and the created
player's session objects private vtable copies (no code patched): slot 1 of the local copy captures
type-1 messages, slot 6 of the remote copy answers type 1 from a queue (other types read as empty).
With loopback (1 s delay, +2 m in x) the created player followed the local player's path: 108 tapped /
96 fed in ~3.5 s; remote receive calls by type `1:636 24:540`; remote transform tracked the local one.

**Still invisible.** The remote's `ChrModel` (`PlayerIns+0x48`) has the correct world matrix, the
model-update path (`FUN_140a01970`, draw state `PlayerIns+0x10C8 = 0`, map part loaded) runs the same
as for the local player, `ChrAsmModel` parts are loaded; but its two draw entities
(`ChrModel+0x10` `SprjModelDrawEntity`, `ChrModel+0x250` `SprjAsmModelDrawEntity`) were never
inserted into the spatial render structure: `entity+0x1E0..0x1F0` hold
`{cell, &sibling+0xE0, &self+0xE0}` on the local player and zero on the remote; `entity+0x20` is
`0xAF`/`0xBF` on the local player and `0x01` on the remote. Ruled out live: `PlayerIns+0x1A11`
bit 1 (it is the camera-follow flag set by `FUN_140734790`), `ChrCtrl+0x194`.

## 4g. Drawing the created player (2026-10-17): SOLVED

All **Live** unless marked, game 1.06; code in `mod/sekiro_1_06_player_factory.cpp`.

- `PlayerIns::SetupModel` (`FUN_140a2c2b0`, vtable `+0x48`) builds the model for every player at
  construction. Its draw descriptor is "full" only for the local player (id `0`) or an **NPC player**
  (`PlayerGameData+0x10` in `[10,000,000, 10,000,040)`, vtable `+0x1B0` = `FUN_140a2b4e0`, Static).
  Online phantoms (any other id) get a reduced descriptor: LOD key `7`, whose record lookup
  (`FUN_14108e2a0`) fails, so the draw entities never join `CSLodWorld` and the asm entity's flags
  are wrong. Fix: give the created player's slab game data the id `10,000,000 + slot` before
  `CreatePlayer`. Then flags, LOD record and LOD insertion match the local player with no repairs.
- The body is the asm draw entity at `ChrAsmModel (PlayerIns+0x2150) + 0x10` (not `ChrModel+0x250`,
  which is only heap-adjacent; `ChrModel` is `0x230` bytes). Its draw function `FUN_140f14a70`
  submits parts only when bit 0 of `entity+0x840` is set; the setter is the entity's vtable slot
  `0xF0` (`FUN_140f15d50`). A runtime-built player has the bit clear, and the engine clears it again
  while it handles the placement request (`PlayerIns+0x1AF5`). Calling the setter with `1` after
  placement, and re-asserting it every 500 ms, makes the second Wolf render (seen in game, drawn with
  the engine's spectral phantom look).
- Method that found it: hardware read-watchpoints on each object's vtable pointer, diffing the
  instruction addresses that touch the local vs the remote object per frame (`0x140F12544` part draw,
  `0x140F179E1` part walker), then walking up the call chain to the first gate that differs.
- Do not force other bits of `entity+0x840`: they select double buffers; setting them crashed the game
  in `memmove` (`FUN_140f15650`).

## 5. Retail build removes parts of the netplay stack

- `FUN_14089bb20` → `return 0`; `FUN_141bdf290` → `return 0`; `FUN_141bdf280` →
  empty. These are on the net-module setup path (`FUN_141073c90` calls
  `FUN_141bdf290`). **Static**
- `FUN_140ae5530` / `FUN_140ae38f0` construct the net module from leftover
  developer test scaffolding (strings `"okas test1"`, `"okas test2"`,
  `L"hohoge"`). **Static**
- **Inferred:** FromSoftware compiled out the real session setup but left the
  host/join functions and the net module state machine in the binary.

## 6. What this means for the spawn problem

**Inferred, not yet tested.** There is a concrete native route to try that no
earlier attempt used: have the engine bind a connection object (call the native
host routine, or write our own object into the `+0x18` holder via the engine's
ref-counted assign), then let the engine's own enqueue/drain run for type
`0x32`, instead of forcing gates and injecting events.

Two sub-routes, in order of risk:

1. **Native library connection.** Call `FUN_141072030`. It goes through the
   Steam matching layer (section 3a), so it needs a real, initialised Steam client
   and cannot use our direct-IP transport. Useful as an experiment to learn the
   engine's expectations; not a candidate for the product.
2. **Shim connection object.** Provide our own object implementing the vtable
   slots the engine calls (`+0x18/0x28/0x30/0x38/0x48`, refcount at `+0x58`) so
   the engine's enqueue/dequeue run over our GNS transport. Risk: layout and
   semantics of those slots must be proven first.

## 7. Open questions, in dependency order

1. **Partly answered (Static)** — the library and its Steam SessionManager are real
   code; `vtable[0x18]` is `get_session_object(id)` (section 3a). **Answered (Live, read-only):** the Steam SessionManager is constructed in single-player.
2. **Open** — Who sets `+0x184 = 6`, and what does state `6` mean? What do dispatch-manager modes `1`-`3` mean?
3. **Open** — Contract of `FUN_141bf4a30` (Start) and what it opens.
4. **Open** — What populates the per-session entries (`mgr+0x50` list /
   `entry+0x48` queues) on the receive side.
5. **Open** — The reference mod's own spawn function (pattern anchor RVA
   `0x8D8A77`): the notes tie it to an enqueue of type `0x0c`, not `0x32`.

## Reproducing

```powershell
powershell -NoProfile -File tools/ghidra_export.ps1 -Mode Export `
    -OutputName net-module-binding -Functions 141072030,141073050,141bdeff0 `
    -DataAddresses 143d948e8
powershell -NoProfile -File tools/ghidra_export.ps1 -Mode Range `
    -OutputFile .cache\range.c -Start 141be0a00 -End 141be1800
```

Exports used for this note live under the private
`analysis/ghidra/23E174F0.../{net-module-writers,net-module-conn-writers,
net-module-binding,net-module-bind-fns,net-module-entry-points,
net-library-factory}/`.
6. **Partly answered (Live, read-only)** — `tools/sekiro_netplay_probe.py` ran in
   single-player: the Steam SessionManager is constructed; net module state is `0`
   (offline) with no connection bound (`+0x18` null); `dispatch_manager+0xDC` is `0`
   (not online); `library_config+0x170` (online flag) is `0`. **Open:** what sets the
   online flag or state `6`, and whether the library needs more state for the stand-in
   route. Any test that flips these is a game-memory write, which AGENTS.md blocks until
   the lifecycle contract is verified.
7. **Answered (Static, section 4d)** - The player set creates it through
   `FUN_140a49460 -> FUN_140a07960 -> FUN_140a05a80`. **Open (Live):** what actually happens
   when it is called with `key = NULL` (see experiment E1 in the plan).
8. **Open** - What the reference mod's `(this, &descriptor, &flags, 1)` call does after the
   jump into `FUN_1408e7210`; read the reference's own pattern/offset definition (scanner
   export) before relying on it.
9. **Open (Live)** - Why a created, ticked `PlayerIns` is not drawn. Next: compare the
   `ChrModel` draw handle (`ChrModel+0x1F8`, flags byte at `+0x38`, registration into
   `DAT_143d6d640+0x98` by `FUN_1408d0fc0`) and the missing task registrations between the local
   and created player.
10. **Answered (Static, dispatch mode)** - Mode `+0xDC` writers (Ghidra `mgr-mode-setters`):
   `FUN_1408e4de0` and `FUN_1408e5230` set `1`/`5`; `FUN_1408e77b0` sets `4`; `FUN_1408e77c0`
   sets `3`; `FUN_1408e7750` sets `5` and walks the list at `+0xB0`. `FUN_140a6d270` (reached only
   through vtable slots at `143fdbe68` / `143b06918`) moves `4 -> 5` by calling `FUN_1408e7750` when
   `FUN_1408e4b10` (`mode == 4`) is true, then sets a flag on `DAT_143d7a1e0+0x88`. The 25 s live
   sample stayed at `0`, so the `0 -> 4` step never ran in single-player. **Live (one write, reverted):** with the game in single-player (PID 37832), dispatch mode was
   set `0 -> 4` at `manager+0xDC`, read back as `4`, and held for 15 s with no tick to `5`. The game
   stayed up. The mode was then restored to `0` and the probe read `0` again. This does not show
   what the online flag does; the tick needs whatever else the online path sets up.
   **Open:** what `FUN_14067cea0` (the caller of
   `FUN_1408e77b0`, which sets `4`) gates on, and what drives the vtable tick. `FUN_1408e77c0` is
   called from `FUN_14089dff0` and `FUN_1408dd030`.
