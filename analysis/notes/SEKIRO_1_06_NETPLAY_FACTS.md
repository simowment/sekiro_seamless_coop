# Sekiro 1.06 — Netplay Facts (consolidated, evidence-labelled)

Updated: 2026-10-19 (sections 1-4 from 2026-10-01).

Single source of truth for the engine facts the mod relies on. It **supersedes** the
contradictory claims in `SEKIRO_ONLINE_V205_SESSION_INIT.md`, `SEKIRO_1_06_NET_MODULE_GATE.md`
and the comments in the dead `mod/sekiro_1_06_dispatch_canary.*`.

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

## 1-4b. Native session stack (Static unless noted; not used by the mod)

The mod relays engine messages over its own session instead of binding this stack; kept for
reference.

- **Dispatch queue** `DAT_143d67c90`. `FUN_1408e6fa0(mgr, key, type, buf, size)` enqueues,
  `FUN_1408e6b50(mgr, key, type, out, capacity)` dequeues (5th arg is a capacity, not flags), both
  only when `net_module+0x18` is bound. Wire: `{u32 type < 0x4E; u32 len; payload}`. Broadcast
  `FUN_1408e7210(mgr, type, buf, size)`. Receive `FUN_1408e60c0` → per-type lists of max 20
  (`FUN_1408ea590`). Mode `mgr+0xDC == 5` = online (`FUN_1408e47e0`); types 1, 4, 5, 0x12..0x14
  are dropped unless online. Always-poppable types: 7..0xD, 0x10, 0x11, 0x1E, 0x21, 0x23, 0x28,
  0x36, 0x48..0x4C. Forcing the gates without a bound connection crashed the host (**Live**).
- **Net module** `DAT_143d948e8` (`0x388` bytes): `+0x18` connection holder `{ptr, lock}`
  (ref-counted assign `FUN_141be0af0`; object vtable slots `0x28` send, `0x30`, `0x38`, `0x48`),
  `+0x184` state (0 offline, 1/2 host start/fail, 3 connected, 4/5 join/fail, 6 ?), `+0x189`
  library initialised. Handler `FUN_1410745f0`. Native host `FUN_141072030`, join `FUN_141073050`.
- **Library** "NexusRevolution" (`FUN_141bebf10`) is Steam-only in retail (non-Steam init is a
  stub); Start/Join post async commands. **Live:** the Steam SessionManager exists in single-player,
  state 0, holder null, `mgr+0xDC` 0. Setting `0xDC` to 4 by hand never ticked to 5.
- Entity lookup `FUN_140a49f90(WCM, id)`: category `id >> 28`, table `WCM+0x518`.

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

Drawing was solved later (4g).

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

## 4h. Combat, vitals, names, enemies (2026-10-18/19)

All **Live** unless marked; code in `mod/`.

**PvP.** Team pairs: functor table `0x143B0CAA0` (34x34); avatar on team `6` is hostile to team `1`.
Native remote-hit application (static audit, 2026-11-14; same exact profile/hash):
`FUN_1408d7b10` receives a `0xC0` type-`0x14` record through the global session manager and
maps its session key to a peer ChrIns. `FUN_140b72a80` initializes attack scratch storage with
`FUN_140997890`, translates via `FUN_140b680c0(local_damage_module, out, peer_actor, record)`,
then applies via `FUN_140b68ff0(local_damage_module, peer_actor, out, 0)`. The damage module is
at `*(local+0x1FF8)+0x98`; its owner is at module `+0x08` (`FUN_140b271d0`), not `+0x10`.
The output constructor/translator touch through byte `0x231`; an exact padded type size is not
established. Translator reads the raw record as values; nested helper/range semantics remain
partially unaudited. Private evidence: `hit-rx-callers`, `hit-apply-leaves`, `hit-record-layout`,
and ignored `.cache/hit-rx-audit-session.c`, exported using `tools/ghidra_export.ps1`.
`mod/pvp_hits.cpp` now mirrors those native calls using guarded entries and game-thread queues.
This bypasses only the missing native session-key lookup by using the existing peer avatar;
combat outcomes still come from the engine. Live damage/deflect proof remains outstanding.
Lock-on filter `FUN_14062bf30` needs `chr+0x1A15` bits 0 and 7. Hits need a collision listener
(only the local player gets one): alloc `FUN_1419de730(size, align, *(0x143D9CE18))`, ctor
`FUN_140bcfdb0`, store `ChrCtrl(chr+0x50)+0x30`, register `FUN_1409534c0(ctrl+0x28, listener, -1)`.

**Vitals.** `SprjChrDataModule = *(chr+0x1FF8)+0x18`: HP/max `+0x130/+0x134`, posture/max
`+0x148/+0x14C`. The engine recomputes the avatar's max HP every frame from its own stats
(`FUN_140bd5ea0`, live 100) and its max posture is 0. HP 0 makes the receiver kill the avatar
(`FUN_1409ee7e0`). Writing a lower HP after packet apply is seen as damage every message
(`FUN_140b658b0` → `FUN_140b69120`), which keeps the bar's white damage chunk forever.

**Type-1 HP wire correction (2026-11-21, static plus prior live diagnostics).** The previous
fixed `0x38/0x3A` writes did not reach the HP fields. Nov 14 diagnostics showed the 100-max avatar
at 100/100 while the receiver still decoded raw peer values such as 280/560. For the exact
Sekiro 1.06 profile above (`23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`,
binary references `dist_win64_vc2015`, exact compiler build unknown), the constructor
`FUN_1408d3c60` registers ten ordered fields at the `0x1429f8ca0` codec vtable. The
`FUN_1408d6560` / `FUN_1408dcc50` codec prefixes two mask bytes and emits only present fields.
Bits 0 and 1 prepend count-prefixed lists (`FUN_1408d6f20`, `FUN_1408d4800` and the five
vector decoders `FUN_1408dedf0` through `FUN_1408df4f0`). Bits 2 and 3 select short and extended
player forms, while bit 4 is a different form. Each player form has its own one-byte mask.
Bit 0 adds 16 or 28 bytes of transform; bit 1 contributes a 20-byte block (`FUN_1408d67b0` /
`FUN_1408dcdd0`), with little-endian u16 HP/max at offsets 8/10 relative to that block.
Bits 5–8 each add a byte, bit 9 adds four bytes, and `FUN_1408d7000` appends 16 bytes.
`FUN_1408dea40` copies the already-decoded HP/max to `+0x2980/+0x2982`, before
`FUN_140bd64e0` / `FUN_140bd6550` apply them. The correction in `sekiro_1_06_state_hp.hpp`
validates the exact layout before editing only the four HP bytes; it adds no game-memory writes.
Provenance: `tools/ghidra_export.ps1`, local `hp-wire-*` exports, and PE vtable inspection.

**Floating tag (name + HP bar).** Entries: `*(0x143D67408)+0x2354`, 8 x `0x2C` (`FUN_1408c4d10`):
`+0` handle, `+4/+8` screen x/y, `+0x14` accumulated damage, `+0x18` HP before, `+0x20/+0x24`
seconds since the last report. `FUN_1408c6720(handle, damage, hp_before)` (→ `FUN_1408baeb0`)
reports damage and resets the timers; NPC tags show only for a few seconds after a report. The tag
model is built by `FUN_140e34100` from the data module (HP, max HP, posture).

**Names.** `FUN_1410ccdd0` builds the tag name: MenuText id from the character param, overridden by
`chr+0x1FAC` when `chr+0x1FA9 != 0`; the avatar asks for 331101, which Sekiro lacks
(`FDP_MenuText(331101)`). Lookup `FUN_140c7ce90` tries MsgRepository (`*(0x143D964C8)`, version
table `+0x8`, version 0) categories 200, 0xE8, 0x110; 0xE8 and 0x110 are empty. In-memory FMG
read by `FUN_142604030`: `+0x0C` group count, `+0x18` pointer to u64 string offsets (relative to
the FMG), groups `{first index, first id, last id, pad}` from `+0x28`, UTF-16 strings. Loading a
world rebuilds the category tables. `SteamFriends()` from the game's `steam_api64.dll` returns an
interface whose methods are null in this setup (crash); the persona name is read from Steam's
`config/loginusers.vdf`.

**Appearance.** Equipment record (type 0x0C, 0xA0 bytes): serialize `FUN_1407c2c50`, apply
`FUN_1407c4dd0`; the engine's receiver then sets bit `0x04` of the slab's per-slot flag byte
(`*(slab+0x20)+slot`, `FUN_1407b8de0`). Model refresh after that: unverified.

**Enemies.** Entity ids (`chr+0x8`) and net ids (u16 `chr+0x78`) are equal on both games for the
same map enemy. ChrSets: `WCM+0x518 + i*8` (i < 0x23): `{i32 count, entries*}`, stride 0x38, entry+0
= ChrIns. Each `EnemyIns` (ctor `FUN_140a11f60`) owns a `ComManipulator` (`+0x2000`, active at
`+0x58`) and, when it has a net id, a standby `NetAIManipulator` (`+0x2008`, vtable `0x1429D3EB8`;
update slot 9 `FUN_1407ea5c0`). Per-enemy net store `WCM+0x630` (bucket = id >> 11 at `+0x10`,
index = id & 0x7FF; bucket `+0x20` 0x1C-byte position/facing records (flag 0x01), `+0x28` 0x158-byte
action records (flag 0x04), `+0x40` 0x30-byte movement records (flag 0x40), `+0x38` u16 flags; lock
at store `+0x69b0`). The host's AI publishes all three offline (`FUN_1407e54f0`); native send/receive
is message 0x46 (`FUN_140a1b320` / `FUN_140a1af40`), gated on the online check `FUN_141072fe0`.
Switching client enemies to their `NetAIManipulator` and feeding the store froze the client's world
(every thread waiting; main thread in the frame step `FUN_141194e00`). Cause open.

**Offline handover audit (2026-11-07).** Exact profile/fingerprint as above; compiler remains
unknown. Private exports `netai-handover-audit/decompiled.c`, `netai-xrefs/decompiled.c`, and
`netai-ctor-callers/decompiled.c`, produced/read with `tools/ghidra_export.ps1`:

- `FUN_1407ea400` (RVA `0x7EA400`, NetAI vtable byte offset `0x30`) initializes position/facing
  at object offsets `0x350/0x360`, clears motion at `0x370..0x38F`, and resets two native state
  objects at `0x3A0/0x3E0`. The current relay's active-pointer swap does not call this routine.
  Whether another engine path already initialized it before the swap is **unverified**.
- `FUN_140a11f60` creates both manipulators, binds the NetAI id through `FUN_1407ea4c0`,
  selects the local manipulator, then binds the controller through `FUN_1407e8830` and
  `FUN_1407de3d0`. A valid handover must establish which controller bindings must change;
  replacing only `EnemyIns+0x58` is not yet a verified handover contract.
- Position getter `FUN_140a1bd10` consumes flag `0x01` and sets `0x100`. Action getter
  `FUN_140a1ae90` tests flag `0x04`, and `FUN_140a1b2d0` clears it after application.
  None of these three routines contains a lock acquisition in the exported decompilation.
  This weakens a direct getter-lock explanation but does **not** exclude a lock elsewhere.
- `FUN_140a1af40` is the online-gated native action receive path. Its presence alone does not
  prove a native online session is required by the NetAI update routine.

Next evidence: trace the engine's normal manipulator handover/caller of the initializer and
capture thread stacks during a bounded live reproduction. Do not call initialization or change
controller fields based solely on these observations. No root cause is claimed yet.

**Normal handover traced.** Private `netai-controller-audit` and `netai-native-switch` exports
confirm `FUN_140a14b50` (RVA `0xA14B50`, EnemyIns vtable byte offset `0x128`) selects local/remote
AI using ownership plus its boolean argument. On switching to remote it calls remote vtable
slot 31 (`+0xF8`, `FUN_1407ea3c0`), selects the active pointer at enemy `+0x58`, initializes the
new manipulator through slot 6 (`+0x30`) using `FUN_1409f0870` / `FUN_1409eec10` outputs, then
calls `FUN_1407de3d0` on the controller at enemy `+0x50`. That binding routine writes controller
`+0x120` and invokes manipulator slot 2 (`+0x10`) with the controller's owner. The existing relay
does not execute these steps. This is a verified handover mismatch, **not yet proof of the freeze
cause**. Calling the whole switch routine with false is not sufficient to force remote ownership:
its `FUN_140a4a650` ownership check can still select local AI.

Nearest-character diagnostics now report active/controller/remote AI pointers and remote owner
for exact EnemyIns vtable RVA `0x2A27F28`, plus binding-match booleans, so the mismatch can be
checked on the next live capture without enabling additional writes.

**Handover implementation (experimental).** `mod/sekiro_1_06_enemy_handover.cpp` now follows
the observed remote reset/init/bind sequence and uses `FUN_140a14b50(chr, true)` for local
restoration. Calls validate mapped entry bytes and EnemyIns/NetAI vtables first; the enclosing
runtime's executable fingerprint gate remains required. Native owner setter `FUN_1407e3dd0`
stores the character at manipulator `+0x300` (not `+0x10`); diagnostics corrected accordingly.
Further Ghidra inspection (`netai-freeze-audit`, `world-netai-aggro`, `netai-deep-audit`) established:
- `FUN_140a19b10` checks bit 15 (`0x8000`) of the `u16` ownership word at `*(bucket + 0x18) + (net_id & 0x7FF) * 2` (`0` = local, `1` = remote); `FUN_140a14b50` checks `vtable[0x578](chr) == 0` before handing over. `handover_enemy` now enforces both.
- `FUN_1407ea5c0` and `FUN_1407eb2a0` enforce finite 6-float position/rotation records, `action[0x140] <= 16`, `action[0x141] <= 32`, and `action[0x148] <= 2`; `is_valid_netai_record` validates these bounds before sending or applying `0x85` records.
- `FUN_140a4ce60` iterates `WorldChrMan + 0x40` (`PlayerSet`, including slot 1 remote avatar) to encode target net IDs in the AI action record (`+0x148 = 1`, `+0x14C = u16 net_id`).
- `FUN_140a1b9f0` acquires `store + 0x69b0` and appends to the list at `store + 0x6990` when publishing movement records.
The change is statically grounded and unit-tested, awaiting a bounded live canary.

**Event flags & world sync (`SprjEventFlagMan`, Static).** Global pointer `*(base + 0x3D55FE8)`,
ready byte at `+0x228`, category table at `+0x218` (stride `0x18`), per-slot stride `0xA8`, page
stride `0x10`. `FUN_1406c63f0` decodes decimal flag IDs as `category = (id / 10000000) % 10`,
`map = (id / 100000) % 100`, `block = (id / 10000) % 10`, `page = (id / 1000) % 10`,
`bit = id % 1000`. Getter `FUN_1406c3e60` (RVA `0x6C3E60`). Native setter `FUN_1406c4520`
(RVA `0x6C4520`, 19-byte prologue `40 55 41 54 41 55 41 56 48 83 EC 58 80 B9 28 02 00 00 00`):
`(mgr, flag_id, value, mode)` notifies EMEVD watchers (`FUN_1406a7c60` / `FUN_14065da70`) when
`*(mgr + 0x2A8) != 0` and `mode == 0`, then updates the bit. `sekiro_1_06_world_sync.cpp` uses
this setter strictly for local-catalogue-derived, monotonic `0 -> 1`, current-area flags.

**Input.** `sekiro.exe` imports `ClipCursor`, `SetCursorPos`, `GetCursorPos`, `ShowCursor`; the
camera recentres the cursor every frame.

**Native Sculptor's Idol Warp (`WarpNextStage_Bonfire`, Static).** Verified from `sekiro_1_06.gpr`
on `sekiro.exe` 1.6.0.0 (`SHA-256 23E174F0...ECECDF90`):
- `FUN_14068e870` (`WarpNextStage_Bonfire`, RVA `0x68E870`, 16-byte prologue
  `40 57 48 83 EC 40 48 C7 44 24 20 FE FF FF FF 48`): `void(uintptr_t unused, int32_t entity_id, uint32_t param_row_id)`.
  When `entity_id == 0`, calls `FUN_1410cc2b0(&row_ptr, param_row_id)` (RVA `0x10CC2B0`, same
  16-byte prologue) to look up `BonfireWarpParam` (table `0x86` in `SoloParamRepositoryImp`
  `*(base + 0x3D978B0)`, slot `*(repo + 0x78 + 0x86 * 0x48)` per `FUN_1410ce0e0`), reads
  decimal `mapId` at `row_ptr + 0x4` and `bonfireEntityId` at `row_ptr + 0x8`, writes target
  map (`GameMan + 0x14`) and bonfire (`GameMan + 0x20`) on `*(base + 0x3D5C0D0)`, and tail-calls
  `FUN_1406d7070` (`WarpNextStageKick`, RVA `0x6D7070`, requires `*(base + 0x3D5AAC0) != 0`).
- Direct `GameMan` (`*(base + 0x3D5C0D0)`) warp fields and setters:
  - `+0x14` `next_map_id` (`FUN_140832be0`, RVA `0x832BE0`), `+0x1C` `spawn_entity_id` (`FUN_140832bb0`, RVA `0x832BB0`),
    `+0x20` `warp_bonfire_id` (`FUN_140832bc0`, RVA `0x832BC0`), `+0xB4C` `last_bonfire_id`,
    `+0xB50` `override_bonfire_id` (`FUN_140832790`, RVA `0x832790`).
  - `sekiro_1_06_idol_warp.cpp` observes these fields on Host (`0x8C`) and executes the guarded setter + kick sequence on Client.

**Native Loot & Quest Item Awards (`MapItemMan::AwardItemLot` & `ItemLotParam`, Static).** Verified from `sekiro_1_06.gpr` on `sekiro.exe` 1.6.0.0 (`SHA-256 23E174F0...ECECDF90`):
- `MapItemMan*` singleton global: `*(base + 0x3D6CDC0)`.
- `MapItemMan::AwardItemLot` (`FUN_140918810`, RVA `0x918810`, 16-byte prologue `48 8B C4 55 56 57 41 54 41 55 41 56 41 57 48 8D`):
  `void(uintptr_t map_item_man, uint32_t item_lot_id, uint8_t mode=0)`. Natively applies NG+ lot scaling, grants items into inventory, triggers pickup UI popup, and sets `getItemFlagId`.
- `ItemLotParam`: table index `0x13` in `SoloParamRepositoryImp` (`*(base + 0x3D978B0)`), row lookup `FUN_1410c2880` (RVA `0x10C2880`, 16-byte prologue `40 57 48 83 EC 40 48 C7 44 24 20 FE FF FF FF 48`), `i32 getItemFlagId` at `row_ptr + 0x80` (verified from `FUN_1410c2290`).

**Native Player Projectiles (`SprjBulletManager` & `CreateBullet`, Static).** Verified from `sekiro_1_06.gpr` on `sekiro.exe` 1.6.0.0 (`SHA-256 23E174F0...ECECDF90`):
- `SprjBulletManager*` live singleton global: `*(base + 0x3D84F70)` (distinct from RTTI descriptor at `0x3D84F80`).
- Active `SprjBulletEmitter` intrusive linked list head at `*(mgr + 0x28)`, next pointer at `emitter + 0x858`, unique `u32` emitter ID at `+0x00`, active `u8` at `+0x198`, embedded `BulletCreateParam` at `+0x1A0` (`+0x00` field0, `+0x04` `bullet_param_id`, `+0x08` `dummy_poly_id`, `+0x0C` `owner_entity_id`, `+0x14` `target_entity_id`, `+0x18` field6, `+0x1C` field7, `+0x1B0` field6c, `+0x610..+0x66F` 96-byte 24-float launch/aim transform).
- Native spawn: `FUN_1407d2c40` (RVA `0x7D2C40`, 16-byte prologue `48 89 5C 24 08 57 48 83 EC 20 48 C7 01 FF FF FF`) initializes a `0xB8`-byte request struct, then `FUN_140b1ad20` (RVA `0xB1AD20`, 16-byte prologue `40 55 56 57 41 56 41 57 48 8D AC 24 F0 F7 FF FF`) spawns the real `BulletIns` (`uint32_t*(mgr, &out_handle, req)`). Setting `req + 0x00 = avatar_entity_id` resolves the remote avatar via `FUN_14080cff0` so it inherits the avatar's exact team (`2` in Co-op, `6` in PvP).

## 5. Retail build removes parts of the netplay stack

- `FUN_14089bb20` → `return 0`; `FUN_141bdf290` → `return 0`; `FUN_141bdf280` →
  empty. These are on the net-module setup path (`FUN_141073c90` calls
  `FUN_141bdf290`). **Static**
- `FUN_140ae5530` / `FUN_140ae38f0` construct the net module from leftover
  developer test scaffolding (strings `"okas test1"`, `"okas test2"`,
  `L"hohoge"`). **Static**
- **Inferred:** FromSoftware compiled out the real session setup but left the
  host/join functions and the net module state machine in the binary. The mod therefore
  relays engine messages over its own session instead of binding the native connection.

## 6. Open questions

1. Why the `NetAIManipulator` switch freezes the client (C2).
2. How a deathblow / posture break is triggered on a remote character (event message?).
3. Whether applying an equipment record refreshes an existing avatar's model.
4. Event-flag manager read/write for world sync.

## Reproducing

```powershell
powershell -NoProfile -File tools/ghidra_export.ps1 -Mode Export -OutputName <dir> `
    -Functions 1407ea5c0,140a1af40 -DataAddresses 1429d3eb8
```

Exports live under the private `analysis/ghidra/23E174F0.../<dir>/`.
