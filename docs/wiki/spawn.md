# Spawn

The gap between our current prototype and a `c0000` (Wolf) phantom
visible in single-player Sekiro — and the path we have committed to
closing that gap.

## Strategy: Option A is the plan, Option B is the fallback

| Plan | What it produces | Effort | Status |
|---|---|---|---|
| **Option A — Full Fake-Online** | Real Wolf `c0000` ChrIns, real Wolf model, real animation, real inventory container, real combat state machine, prosthetics, full co-op gameplay | 14-23 days (one engineer) | **Active plan** — 5 phases, see below |
| **Option B — Frankenstein** | Visible silhouette that looks like Wolf but whose underlying `ChrIns` is a Hanbei/Sculptor/Emma with mesh swap; carries Hanbei's animation tables and aggression | 2-3 days | **Visual-only fallback** if Option A stalls at Phase 1 |

The two plans are not alternatives — Option B is **first-verifiable-substitute
for Option A**. We pursue Option A first; if Phase 1 confirms the
MSB-derived entity ID for `c0000` is reusable, we proceed with A. If
Phase 1 stalls, we revisit Frankenstein for a quick visual proof while
re-scoping Phase 1.

## Why Option A is the only one that gives real co-op

- **Real Wolf model, real animations.** Option A goes through the
  engine's MSB loader + character factory + NetPlayerMemoryManager.
  The result is a `ChrIns` whose skeleton, hitboxes, TAE animation
  states, prosthetic sockets, posture system, and deathblow logic are
  exactly the host's Wolf. Option B inherits whatever entity type it
  hijacks (Hanbei's AI, Hanbei's animation tables) and overlays a Wolf
  mesh — the body shape matches but combat fan-out is wrong.
- **Real inventory.** Wolf's inventory lives in the ChrIns allocation
  Option A creates. We wire pickup events over our existing
  reliable-ordered control channel as a new
  `PacketType::inventory_sync` payload and copy to the peer. Option B
  inherits whatever inventory (if any) Hanbei/Emma/Sculptor have —
  typically empty or "npc-default" — so item sync degenerates into
  "host adds a Pellets memory layout to a Hanbei" which the engine
  rejects.
- **State synchronization has a single source of truth.** Option A's
  ChrIns carries the standard Wolf animation, posture, HP, and
  combat flags. Augmenting `coop::PlayerState` to carry these fields
  gives us a 13-Hz reactive sync with no host/slave model confusion.
  Option B would inherit non-player combat states that the engine
  expects to drive from local AI.

## Option A — Full Fake-Online 5 phases

Each phase produces verifiable evidence in
`sekiro_coop_debug.log` and unlocks the next.
The 5 phases are landing verticals, not heat-map milestones.

### Phase 1 — MSB `c0000` entity-ID discovery (read-only RE)

| | |
|---|---|
| **Goal** | Identify how the MSB loader translates `chr/c0000/` into a runtime entity ID, and emit that ID for later phases. |
| **Files** | New `analysis/scripts/find_msb_entity_allocator.py` (Ghidra script) + write-up in `analysis/notes/`. |
| **Test loop** | Single Sekiro launch, `sekiro_coop_debug.log` on idle: `c0000 runtime entity_id != 0`. |
| **AGENTS.md gate** | Read-only. No memory writes. Prologue-validated. |
| **Effort** | 2-4 days. |
| **Failure mode** | If we cannot derive a callable, reusable entity ID for `c0000` in single-player, **pivot to Option B** for visual evidence and re-scope Phase 1. |

### Phase 2 — Slot allocation via `NetPlayerMemoryManager` (read-only RE)

| | |
|---|---|
| **Goal** | Identify the engine's `NetPlayerMemoryManager::enqueue` RVA (currently unknown — shortlist in `SEKIRO_ONLINE_V205_SESSION_INIT.md`). Restore the missing link between the Steam connection status callback and the slot table. |
| **Files** | Replace the partial `mod/sekiro_1_06_net_player_hook.cpp` impl. |
| **Test loop** | Press **F5** in single-player; log shows `Slot N allocated with NetworkModule at vtable=…` (per-build vtable in `SEKIRO_1_06_RUNTIME_FACTS.md`). |
| **AGENTS.md gate** | Read-only. The allocation call itself is an engine subroutine — not a raw `WriteProcessMemory` from us. |
| **Effort** | 3-5 days. |

### Phase 3 — Native phantom spawn authority (first memory write)

| | |
|---|---|
| **Goal** | Call `dispatch_event(0x32)` (engine dispatch singleton + enqueue; exact RVAs in `SEKIRO_1_06_SPAWN_FUNCTION.md`) using the entity ID from Phase 1, attached to the slot from Phase 2. |
| **Files** | Update `mod/sekiro_1_06_dispatch_canary.cpp` with verified record layout. |
| **Test loop** | Peer connects via `coop_lab`: real Wolf appears, no crash. |
| **AGENTS.md gate** | **First phase where our DLL writes to game memory** (the ChrIns allocation result). Gate opens at the end of Phase 2 because Phase 3 uses engine-allocated structures, not raw byte writes. |
| **Effort** | 2-3 days. |
| **Failure mode** | If dispatch_event crashes, capture the access-violation state and treat it as new evidence — adjust the `DispatchRecord` layout to match the real struct. |

### Phase 4 — Transform + combat wire-up

| | |
|---|---|
| **Goal** | Drive the new `c0000` phantom's transforms, animation, HP, posture, and combat flags from peer state. |
| **Files** | Augment `coop::PlayerState` in `include/coop/protocol.hpp`; update `mod/sekiro_1_06_remote_player_writer.cpp` to write to the NetPlayerModule's state slot. Vtable-patch the network module's per-frame callback. |
| **Test loop** | Peer moves and attacks; phantom position, animation state, HP reflects peer telemetry. |
| **AGENTS.md gate** | Adds phantom-attribute writes (transform / anim / HP / posture offsets — per-build validated values in `SEKIRO_1_06_RUNTIME_FACTS.md`) on the verified game thread (13-Hz `GameThreadMailbox`). |
| **Effort** | 4-6 days. |

### Phase 5 — Inventory replication

| | |
|---|---|
| **Goal** | Pickup events → control-channel packets → peer inventory write. |
| **Files** | New `mod/sekiro_1_06_inventory_hook.cpp`, new `PacketType::inventory_sync` in `include/coop/protocol.hpp`. |
| **Test loop** | Host picks Pellets; peer's inventory count increments in lockstep. |
| **AGENTS.md gate** | Same as Phase 4 plus a new item-give function detour on the verified game thread. |
| **Effort** | 3-5 days. |

**Total realistic: see the Strategy table at the top of this page** for the per-phase breakdown and per-build Ghidra-map dependency.

## Option B — Frankenstein fallback

If Option A's Phase 1 cannot establish a callable `c0000` entity ID:

1. Spawn an existing NPC known to be alive in single-player
   (Hanbei 11000500, Emma 11000100, Sculptor 11000200 — all expected
   to return non-null because their IDs are MSB-registered).
2. Hijack its ChrIns pointers — model, animation, AI module — at
   well-known offsets. Replace them with Wolf (`c0000`) data.
3. Drive the result from our existing
   `Sekiro106RemotePlayerWriter`.

Cost: 2-3 days. Result: visible Wolf shape walking around, but
running Hanbei's animation state machine and combat brain.

## Rejected legacy attempts (archived)

These are **historical evidence** — not the active plan. They are
preserved in
[`SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md).

### Trial 1 — Direct call to the Ghidra-mapped character-factory function

Returned `0x0` for every entity ID combination. Per-build function
address and root cause live in
[`SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md):
spawn is dispatch-driven; the function expects a runtime entity ID
registered by the MSB loader, not a caller-supplied ID.

### Trial 2 — `NetPlayerMemoryManager` vtable hook

Could not install because single-player Sekiro does not allocate
network player character slots. The per-ChrIns network module
(mounted only on characters created by the game's online
infrastructure) is therefore absent — see the per-build offset in
[`SEKIRO_ONLINE_V205_SESSION_INIT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md).

### Trial 3 — `dispatch_event(0x32)` injection

The most promising remaining seam, but Phase 1 evidence is still
pending. Whether the engine accepts a synthesized record depends on
the struct layout, which has not yet been verified by crash.

## What's safe to do today

Until Option A's first phase produces verified evidence:

- Continue read-only observation of the local player.
- Continue transmitting the local player to a peer.
- Continue analyzing the boot chain (this is what session-init
  research enables).
- Do **not** call the Ghidra-mapped character-factory function with
  synthesized entity IDs (per-build RVA lives in
  [`SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md)).
- Do **not** attempt to fabricate a `ChrIns` by hand.
- Do **not** install a hook on the per-frame update of active roles
  in production. Production runtime currently does not call
  `Sekiro106LifecycleHook::install()`; the IAT hook on `PeekMessageW`
  is the verified game-thread entry point.

## See also

- [`SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md) —
  Trial 1 / Trial 2 / Trial 3 evidence and per-build RVAs
- [`SEKIRO_ONLINE_V205_SESSION_INIT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md) —
  why single-player has no `NetPlayerMemoryManager` slots (and the
  missing-link RVAs shortlist)
- [`SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](../../analysis/notes/SEKIRO_ONLINE_V205_GHIDRA_MAP.md) —
  labelled RVAs in the reference DLL, used to shortlist Phase 1 candidates
- [`network.md`](network.md) — the open layer-3 problem and how the GNS
  session state gates Option A's Phase 2
- [`MASTER_PLAN.md`](../MASTER_PLAN.md) §7 — Phase roadmap and gate authorization
