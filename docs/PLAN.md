# Working Plan & Todo

Updated: 2026-07-17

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
