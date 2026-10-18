# Working Plan & Todo

Updated: 2026-10-18

Single source of truth for what we're doing, what's blocked, and what's next.
Reference docs (analysis notes, wiki) remain as evidence — this is the plan.

## Current State

| Layer | Status |
|---|---|
| **Network transport** (UDP/GNS/Steam P2P) | ✅ Complete. Two-process session, reconnect, clock sync, 30-min soak passes. |
| **Local player reader** | ✅ Read-only transform observation from game memory, guard-validated. |
| **Build verification** | ✅ SHA-256 manifest, prologue validation, fail-closed on mismatch. |
| **Lifecycle hook** (PeekMessageW IAT detour) | ✅ Game-thread context, GameThreadMailbox, F5 debug scanning. |
| **Session lifecycle** (host/join/lobby) | ✅ Steam lobby via CODEX emulator, session connect/disconnect/reconnect. |
| **Remote phantom spawn** | ✅ **Visible and moving (2026-10-17).** Created as an NPC player (`PlayerGameData` id `10,000,000+slot`) so `SetupModel` builds the full draw setup; body drawing enabled through the asm draw entity setter (vtable `0xF0`) and re-asserted every 500 ms. Driven by native type-1 state packets (`state_relay`), carried over the network as packet type 13. Evidence: `analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md` §4f-4g. |
| **NetPlayerHook (vtable patch)** | ✅ Implements callback, but can't install — no character has a network module at +0x2038. |
| **Tests** | ✅ 32/32 passing (MSVC x64 debug). |

### Why spawn is blocked

Corrected 2026-10-01 from the decompiler (`analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md`, labels: Static = decompiled, not yet live):
- `FUN_1408e6b50` (RVA 0x8E6B50) is `pop_event(mgr, session, type, out_buf, out_capacity)`. It returns 0 unless `net_module+0x18` (the connection object) is bound, and its 5th argument is a buffer capacity — the earlier "register_net_player(flags=1)" reading was wrong, which is why every call returned 0.
- The enqueue side (`FUN_1408e6fa0`) has the same `net_module+0x18` requirement. Forcing only the "online gates" lets the engine drain type `0x32` against session entries that were never created — the host crash.
- `net_module+0x18` is bound by the engine's own host/join routines (`FUN_141072030` / `FUN_141073050`) through the network-library factory. No earlier attempt called them.
- `FUN_14089bb20` (the "register" step after spawn) is a `return 0` stub; parts of the retail netplay stack are compiled out.

Still true from live testing (2026-07-17):
- `SpawnCharacter` (RVA 0xA4C910) returns null for every entity ID — dispatch-driven, needs a registered ID
- Netplayer vtable+0x98 = `0x300000000` (garbage) — no valid spawn function pointer
- Session context chain (localplayer[+0x20b8][+0x18]) is valid and non-null
- Slab allocator and dispatch manager are valid

## Todo (priority order)

### 🔴 Crash Fixes / Stability
- [x] Disable auto-spawn (crashes host when client connects)
- [x] Add safety check on vtable+0x98 (reject garbage pointers)
- [ ] Prevent host crash from unknown network events while client connects

### 🟡 Join flow & in-game UI (Seamless Co-op style)
Goal: host and client find and join each other from inside the game, no ini editing, modelled on
Elden Ring Seamless Co-op (session password + in-game items/menu, players stay in one persistent
world session instead of per-boss summons).
- [ ] **Session settings in one place** — `sekiro_coop.ini` keeps defaults; in-game screen edits
      them: display name, session password, mode (`coop` / `pvp`), host address / Steam lobby.
- [ ] **Host / join from the game** — host opens a session (password-protected); client sees it
      (Steam lobby list filtered by password, or direct IP) and joins. Replaces auto-host on start
      and the F6/F7 debug keys. Optionally bind to an in-game item use (an idol rest or a custom
      "Dragon's Tally Board"-style item) the way Seamless Co-op uses its Effigy/Fingers.
- [ ] **Leave / kick** — either side ends the session cleanly; avatar hides and is removed.
- [ ] **In-game overlay** — session state, peer name, ping, mode; peer name over the avatar
      (fixes the `FDP_MenuText(331101)` placeholder).
- [ ] **Mode agreement** — host's `mode` is authoritative and sent in the handshake; client
      adopts it (today both sides read their own ini).
- [ ] **Per-client save separation** — each player keeps their own progress; two instances on one
      PC must not autosave over the same slot.

### 🧭 Feature roadmap (status as of 2026-10-18)

Legend: ✅ verified live · 🟡 built, not verified live · ⬜ not started.
Principle that has worked so far: reuse the engine's own netcode messages and systems; the host is
authoritative for anything shared (enemies, world state), each player owns their own character.

**Players (milestone B)**
- ✅ Avatar spawn, render, exact position, animations (types 1 + 0x18), auto-spawn on connect.
- ✅ PvP lock-on and hits (team 6 + collision listener); damage lands on the victim's machine.
- ✅ HP mirrored onto the avatar (vitals message 0x80). 🟡 Posture mirror (value written, bar unchecked).
- 🟡 Hide avatar on disconnect / show on reconnect. 🟡 Recreate avatar after area reload.
- ⬜ **Deflect / block / posture break / deathblow in PvP.** Deflect is decided on the victim's
  machine from the attacker avatar's synced animation, so it may already work; deathblows need a
  "deathblow" event message so both sides play the grab and the victim dies.
- ⬜ **Player death, resurrection, respawn at idol**: avatar plays death, hides while the peer is
  in the loading screen, reappears at the peer's idol.
- 🟡 **Appearance sync** (mod message 0x82): each side serializes its equipment record
  (`FUN_1407c2c50`) every 500 ms, sends it on change / every 5 s; the peer applies it to the avatar
  (`FUN_1407c4dd0`). Whether the avatar's model refreshes on apply is the live question.
- ⬜ **Prosthetics and projectiles**: shuriken/firecracker/flame vent are spawned by animation
  events on each machine; check they appear and hit on the victim side.
- ⬜ **Name over the avatar** (replace `FDP_MenuText(331101)`), co-op ally colour vs PvP enemy.

**Enemies and bosses (milestone C, host-authoritative)**
- 🟡 C1 **Enemy identity and state sync** (`sekiro_1_06_enemy_sync`, menu toggle, off by
  default): host sends HP / posture of non-player characters within 60 m of either player every
  250 ms (0x83); the client writes them and forwards its own HP/posture drops as damage (0x84).
  Assumes equal entity ids on both machines — check with the diagnostics dump first.
- ⬜ C2 **Enemy movement/AI**: on clients drive enemies from the host. The engine still contains
  `NetAIManipulator` (RTTI) — the native "remote-controlled AI" — to research first; fallback is
  to relay position + animation like players.
- ⬜ C3 **Aggro and targeting**: enemies must be able to target either player (host AI sees the
  avatar of the client as a valid target: team relation + collision, partly done).
- ⬜ C4 **Bosses**: boss = enemy + arena: fog gate entry for both, phase transitions, shared
  deathblow marks, boss death → both get credit (event flags), memory/item drop per player.

**World state (milestone D)**
- ⬜ **Event flags**: doors, shortcuts, NPC quest steps, boss defeated — host sends changes,
  client applies (needs the EventFlagMan reader/writer).
- ⬜ **Item pickups**: each player keeps their own loot (Seamless-style); picked-up world items
  disappear only for the one who took them, or per host flag — decide.
- ⬜ **Idols, rest, fast travel**: resting resets enemies → must be host-driven; client travel
  follows the host or is blocked while in session (decide).
- ⬜ **Cutscenes and loading screens**: pause/hide the avatar, resync after.
- ⬜ **Saves**: each player saves their own character; separate save slots for two local copies.

**Session and UI**
- ✅ ImGui overlay (Insert menu, F9 status line) inside the game frame.
- 🟡 Mouse in the menu: `ClipCursor` IAT hook releases the cursor while the menu is open.
- 🟡 Mode switch and enemy-sync toggle **at runtime from the menu**; the host's values are sent
  to the client every 2 s (0x81). 🟡 Diagnostics: menu button or `sekiro_coop_diag.trigger`
  (write a new number into it: every running game writes `sekiro_coop_diag_<pid>.json`).
- ⬜ Steam lobbies + password, display name.
- ⬜ Native items (Seamless-style "bell" to host/join/leave) after the ImGui flow works.

### 🧪 Batched live test session (target: 1 relaunch, 2 at most)

Everything below is prepared offline first so one launch of both games covers it.

**Prepare before launching (no game needed)**
1. Build every feature to test into one DLL, each behind a runtime switch in the menu (mode
   coop/PvP, avatar shown, appearance sync on/off, enemy sync on/off) so nothing needs a restart.
2. A `Diagnostics` panel in the menu + a per-process JSON dump (`sekiro_coop_diag_<pid>.json`,
   written on a key) with: relay counters per message type (sent / received / fed), local and
   avatar position, team, HP, posture, draw mode, `+0x110`, nearest 10 enemies (entity id, HP,
   posture, position, alive), and the last 32 event-flag changes. One file per game = one
   snapshot of both sides after each step.
3. Save prep: a save near enemies and a boss arena reachable quickly (or both instances start at
   the Dilapidated Temple idol and fast-travel once).
4. Test checklist below printed in the menu with a "mark step" button that writes a dump.

**Run order inside one launch (both games side by side)**
1. Join: client finds host, avatar appears, HUD and menu, mouse works in the menu.
2. Movement, sprint, jump, grapple, crouch: positions within 0.3 m, animations match.
3. Appearance: change an equipped prosthetic on one side, check it on the other.
4. PvP (mode switch from the menu): lock-on both ways, hits, deflect, posture break, deathblow,
   player death and respawn.
5. Co-op (switch mode): no friendly damage, lock-on disabled on the ally.
6. Enemies (travel together to the nearest enemies): HP/posture/death match on both sides,
   client damage counts on host, enemy targets either player.
7. Boss (if a boss is near the save): fog gate, phases, deathblow marks, death credit.
8. World: open a door/shortcut and pick up an item on the host, check the client.
9. Rest at an idol, fast travel, quit to menu and reload on one side: avatar hides and returns.
10. Disconnect (close the client): host hides the avatar; relaunch the client = the only second
    launch, also tests reconnect.

### 🟢 Spawn Investigation
- [x] **Located spawn function** — `FUN_140a4c910` (RVA `0xA4C910`) is the engine spawn fn
- [x] **Located dispatch queue** — `DAT_143d67c90` (RVA `0x3D67C90`), enqueue `FUN_1408d7320` (RVA `0x8D7320`)
- [x] **Identified online gates** — `FUN_141072fe0(DAT_143d948e8)` + `FUN_1408e47e0(DAT_143d67c90)`
- [ ] **Patch online gates** — deliberately deferred; the current canary does not alter executable code and waits for the native online/session context
- [ ] ~~Register spawn event~~ — **retracted**: `DispatchCanary::enqueue_spawn` calls the *dequeue* `FUN_1408e6b50`; it can never register anything. Replace with the enqueue/connection work below.
- [x] **Find the player creator** — `FUN_140a49460(WorldChrMan, kind, PlayerSpec*)` (FACTS §4d); the connection/Steam route is no longer on the critical path
- [x] **E1: create one player (live, bounded)** — PASSED (2026-10-01). Slot 1 non-null, stable 60s+, no crashes.
- [x] **E3: movement relay (live, bounded)** — PASSED (2026-10-09). Remote player mirrors local player's path via Type-1 state packet relay (`sekiro_1_06_state_relay`).
- [x] **E2: place and render** — DONE (2026-10-17). Avatar created as an NPC player, body draw enabled via the asm draw entity setter; animations relayed (type 0x18); debug clone offset removed (FACTS §4g).
- [x] **PvP basics** — lock-on and hits work with the avatar on team 6 plus a collision listener; HP/posture mirrored to the avatar. Two-instance verified 2026-10-18.
- [ ] Test with real Steam SDK DLL (not CODEX emulator) — may initialize netplayer differently

### ⚙ Tech Debt
- [ ] `sekiro_1_06_player_factory.cpp` is 999 lines — split (trigger experiments vs. avatar lifecycle)
- [ ] `sekiro_1_06_lifecycle_hook.cpp` is 555 lines — F5 handler could be split out
- [ ] Remove unused prologue arrays from dispatch_canary.cpp (check_prologue skipped)
- [ ] Log rotation — current hardcoded path floods single file

## Key Technical Findings (2026-07-17)

### Session context chain (VERIFIED)
```
localplayer[+0x20B8] → module_A  [verified non-null]
module_A[+0x18]       → session_ctx [verified non-null]
session_ctx + 0x60    → passed to register_net_player as arg2
```

### Dispatch manager (VERIFIED)
```
base + 0x3D67C90 → dispatch_mgr [verified non-null]
```

### Slab allocator (VERIFIED)
```
base + 0x3D5AAC0 → slab_base [+0x10] → slot_table
slot_table + idx*0xA10 → slot entry for index idx
```

### Engine session global
```
base + 0x3D67408 → global_ptr [+0x3238] → engine_ctx [verified non-null]
Address passed in descriptor: base + 0x3D67408 + 0x3238 (NOT the value)
```

### Netplayer vtable (from local player)
```
localplayer[+0x2038] → *modules_base → vtable_ptr (= 0x142B86048)
vtable[4] (+0x20) = per-frame callback (our net_player_hook target)
vtable[7] (+0x38) = ? (reference mod patches to FUN_18003bba0)
vtable[8] (+0x40) = ? (reference mod patches to FUN_18003bc90)
vtable[19] (+0x98) = 0x300000000 (GARBAGE — not a valid function pointer)
```

### Reference mod fabrication chain (from Ghidra decomp FUN_18002eeb0)
```
1. ONE-TIME: patch vtable entries at 0x142B86068/+80/+88
2. Read localplayer[+0x20B8][+0x18] → session_ctx (lVar2)
3. Build descriptor: {type=2, id, flags=1, session_addr, slot_table}
4. Call handler+0x98(session_ctx+0x60, &desc, &desc.flags, 1)
5. Read spawned char from WorldChrMan slot table
6. Write transform via **(char+0x868)+0xa0
7. Install vtable hook at **(char+0x2038)[+0x20]
```

## Build & Test

```
# Build
cmake --preset msvc-x64-debug && cmake --build --preset msvc-x64-debug

# Test
ctest --preset msvc-x64-debug

# Deploy
Copy build/msvc-x64-debug/bin/Debug/sekiro_coop_prototype.dll → game dir
Copy build/msvc-x64-debug/bin/Debug/dinput8.dll → game dir
```

## Reference

| File | Content |
|---|---|
| `analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md` | **Start here.** Consolidated, evidence-labelled netplay facts; supersedes the contradictory parts of the notes below |
| `analysis/notes/SEKIRO_1_06_NET_MODULE_GATE.md` | Net module gate and spawn chain (Aug 14); mostly consistent with FACTS |
| `analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md` | Reference mod session boot + fabrication chain analysis (its Jul-17 "+0x98" and "Registration Function" sections are superseded) |
| `analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md` | Verified offsets and reader facts |
| `docs/MASTER_PLAN.md` | Full 12-phase roadmap (reference, not active plan) |
