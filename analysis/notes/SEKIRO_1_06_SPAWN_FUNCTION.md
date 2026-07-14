# Sekiro 1.06 Character Spawn Function Analysis

Status: **static analysis evidence; prologue-validated against the on-disk binary**

Analysis date: 2026-07-14

## Profile

- Executable: `sekiro.exe` 1.6.0.0, AMD64
- SHA-256: `23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`
- File size: `68,005,448` bytes (`0x40DAE48`)
- PE `SizeOfImage`: `70,066,176` bytes (`0x42D2000`)
- Section count: 10

Provenance: the private Ghidra project under
`analysis/ghidra/23E174.../` and the cross-validation tool
`tools/find_spawn_function.py`.

## Spawn function chain

The native character creation path was identified by combining the
`spawn-dispatch`, `spawn-dispatch-handlers`, `remote-reconcile-hook-target`,
and `remote-reconcile-original` Ghidra analysis directories. The call chain is:

```
FUN_140a7a080 (per-frame update, RVA 0xA7A080)
  └─ FUN_1408e6d20 (dispatch_next, RVA 0x8E6D20) — event type 0x32
     └─ FUN_140a4c910 (spawn_character, RVA 0xA4C910)
        └─ FUN_140a2ee70 (init_character, RVA 0xA2EE70)
           └─ vtable+0x568 (set_transform)
```

### FUN_140a4c910 — spawn_character (RVA 0xA4C910)

This is the engine's native character creation function. Its signature
inferred from the decompiled call site is:

```c
ChrIns* FUN_140a4c910(
    void* world_chr_man,   // RCX = DAT_143d7a1e0 (WorldChrMan global)
    uint32_t entity_id,    // RDX = dispatch entity ID
    uint32_t sub_type,     // R8  = dispatch sub-type (1, 2, or 3)
    uint32_t mode_flag     // R9  = 1=normal, 3=alt, 0=other
);
```

- **Returns**: a pointer to the created `ChrIns` object, or null on failure.
- **Prologue** (first 16 bytes, file-offset-validated):
  `44 89 44 24 18 89 54 24 10 56 48 83 EC 40 48 8B 0D`
- **WorldChrMan reference**: at function offset `+0x0E`, a
  `MOV RCX, [rip+disp32]` instruction loads the WorldChrMan global from
  RVA `0x3D7A1E0`. The RIP-relative displacement resolves correctly to
  the same RVA verified by the live read-only transform probe.

### FUN_140a2ee70 — init_character (RVA 0xA2EE70)

Called immediately after `spawn_character` returns a non-null pointer.
Its decompiled body calls through the character's vtable at offset `+0x1B8`:

```c
void FUN_140a2ee70(ChrIns* character) {
    // Calls character->vtable->init_chain (vtable offset 0x1B8)
    // This initializes the character's modules, physics, appearance, etc.
}
```

- **Prologue**: `48 89 74 24 18 57 48 83 EC 20 48 8B 01 48 8B F9`

### Post-spawn configuration (from remote-reconcile-hook-target)

After `spawn_character` and `init_character` succeed, the per-frame update
applies the following configuration to the new character:

1. **Set transform** via `vtable+0x568`:
   ```c
   (*character->vtable[0x568/8])(character, &position, &rotation, 1);
   ```
   The position is a 3-float vector; the rotation is a 3-float quaternion-like
   with W=1.0 (`0x3f800000`).

2. **Set visibility flag** at character offset `+0x1AF5`:
   ```c
   *(uint16_t*)((uintptr_t)character + 0x1AF5) = 1;
   ```

3. **Register in PlayerDebugSession** via `FUN_14089bb20`:
   ```c
   FUN_14089bb20(
       debug_session,           // from FUN_140832290()
       character->field_0x08,   // character type ID
       *FUN_1409eeec0(character), // param ID
       2                        // registration mode
   );
   ```

### Dispatch mechanism

The dispatch system uses `FUN_1408e6d20` to iterate pending events by type.
Character spawn requests use event type `0x32` (50). Each event carries:
- A 32-bit entity ID
- A 32-bit sub-type (1=normal, 2=alt, 3=alt2)
- Position/rotation data (stride 0x38 in the dispatch queue)

The dispatch singleton is accessed via `FUN_1408e4010` (RVA 0x8E4010),
which returns `DAT_143d948e8 + 0x158`.

## WorldChrMan global

- **RVA**: `0x3D7A1E0` (in `.rdata`)
- **Live-verified** by `sekiro_transform_probe.py` and the production
  `Sekiro106LocalPlayerReader`.
- The spawn function loads this global via RIP-relative addressing at
  function offset `+0x0E`. The cross-validation tool confirms the
  displacement resolves to `0x3D7A1E0`.

## Sekiro Online DLL corroboration

The decompiled Sekiro Online DLL (`B40DD9C3...`, Ghidra project under
`analysis/ghidra/B40DD9C3.../`) confirms the same architecture:

- It accesses `_DAT_143d7a1e0` (WorldChrMan) at the same RVA.
- Its `GameFunctions.cpp` module wraps WorldChrMan access with an assertion
  that aborts if the global is null.
- It allocates `CNetPlayer` (8 bytes) and `CNetWorldChr` (16 bytes) wrapper
  objects, suggesting a lightweight character-to-network mapping layer.
- It has a `CSigScan` class for signature scanning and a
  `NetPlayerMemoryManager` with a 250-entry bound.
- It does **not** call `FUN_140a4c910` directly by address; instead it
  uses the game's own dispatch mechanism through hooks, which is consistent
  with the reference mod hooking the per-frame update function
  (`FUN_140a7a080`) and injecting spawn requests into the dispatch queue.

## Safety assessment

- **The spawn function is a real engine function** that creates characters
  through the game's own allocation and initialization path. It is not a
  manual memory write.
- **Calling it from a non-game thread is unsafe.** The function touches
  WorldChrMan, character module lists, physics, and the PlayerDebugSession
  ring buffer — all of which are game-thread-owned structures.
- **The existing IAT hook on PeekMessageW** provides a confirmed game-thread
  entry point (13 calls/sec verified). Spawn calls must be dispatched
  through the `GameThreadMailbox` to execute on that thread.
- **Prologue validation** is required at runtime before calling the function,
  to guard against build mismatches even after fingerprint verification.

## Confidence levels

| Fact | Level | Evidence |
|------|-------|----------|
| `FUN_140a4c910` is the character spawn function | **Observed** (static) | Ghidra decompilation shows it creates ChrIns, loads WorldChrMan, and is called from the per-frame update with entity IDs |
| WorldChrMan is loaded from RVA 0x3D7A1E0 | **Verified** | Live transform probe + RIP-relative decode from the spawn function's own prologue |
| Post-spawn transform set uses vtable+0x568 | **Observed** (static) | Ghidra decompiled call site with position/rotation vectors |
| Visibility flag at ChrIns+0x1AF5 | **Observed** (static) | Ghidra decompiled write after spawn |
| Dispatch queue uses event type 0x32 with stride 0x38 | **Observed** (static) | Ghidra decompiled loop in the per-frame update |
| Spawn call is safe from the game thread | **Not yet verified** | Requires a live canary test with a disposable save |

## Live test — 2026-07-14

A live canary was deployed with trace logging in `sekiro_1_06_character_spawner.cpp`.
The game was loaded at the Dilapidated Temple idol. A `coop_lab` client connected
over localhost and sent `PlayerState` packets. The spawner was called ~1,624
times (8,120 log lines).

### Results

| Check | Result |
|-------|--------|
| Prologue validation | ✅ Passed (16/16 spawn, 14/14 init bytes matched) |
| WorldChrMan global | ✅ Valid (`0x7FF4AB55B170`) |
| `spawn_fn_` execution | ✅ No crash — function executed cleanly |
| `spawn_fn_` return value | ❌ **Returned `0x0` (null) every time** |
| Parameters used | `entity_id=0, sub_type=1, mode_flag=1` |

### Root cause analysis

`FUN_140a4c910` is **not a standalone "spawn c0000" function**. It is a
**dispatch-driven character lookup/creation** function that expects a valid
runtime entity ID registered through the game's event dispatch system.

The decompiled call site in `FUN_140a7a080` shows the entity ID comes from
`FUN_1408e6d20(DAT_143d67c90, 0x32, &uStack_128)` — a **dispatch queue**
with event type `0x32`. The game enqueues character creation requests during
map loading (MSB `Parts.Enemies` processing), and `FUN_140a7a080` processes
them on the next frame. Calling `FUN_140a4c910` directly with `entity_id=0`
bypasses this registration, so the function returns null.

The character model ID `c0000` (confirmed by the Sekiro modding wiki as
"Player") is a **folder name** in `chr/c0000/`, not a runtime entity ID.
The translation from model name to entity ID happens earlier in the MSB
loading pipeline, which we have not yet analyzed.

### Sekiro Online DLL's alternative approach

The decompiled Sekiro Online DLL (`B40DD9C3...`) does **not** call
`FUN_140a4c910` directly. Instead, it hooks the game's existing
**NetPlayerMemoryManager** system:

1. **`FUN_18002eeb0`** (initialization): For a given player slot index,
   reads the character from the slot table via `FUN_1800472d0`, then:
   - Dereferences `**(character + 0x2038)` to get the network module's vtable
   - `VirtualProtect(vtable, 0x60, PAGE_EXECUTE_READWRITE, ...)` 
   - Replaces `vtable[+0x20]` with `FUN_1800396f0` (the DLL's callback)

2. **`FUN_1800396f0`** (replacement callback): Called by the game per-frame
   with `(network_module_ptr, &state_buffer)`:
   - Iterates all character slots via `FUN_1800472d0` (same slot table:
     WorldChrMan + 0x48, stride 0x38)
   - Finds the character whose `+0x2038` matches `param_1`
   - Reads that character's network component via `*(modules[1] + 0x7d8)`
   - Copies `0xA8` bytes of state into `param_2` via `FUN_180042c50`

3. **`FUN_1800472d0`** (slot reader): Simple indexed access:
   ```c
   return *(slot_table_base + index * 0x38);
   // where slot_table_base = *(WorldChrMan + 0x48)
   ```

Key insight: offset `0x2038` = `0x1FF8 + 0x40` = module index 8 in the
character's modules array (offset `0x1FF8`). This is the **network module**.
The DLL patches an existing character's network module vtable, replacing
the per-frame state-update callback. The game then renders the character
using data the DLL provides.

**Limitation**: This approach requires a character slot with a populated
network module to already exist. In single-player Sekiro, network player
slots may not be allocated. The DLL relies on the game's own online
infrastructure to create them.

### Live test — NetPlayerMemoryManager vtable hook (2026-07-14)

A second canary was deployed using the Sekiro Online DLL's
NetPlayerMemoryManager vtable hook approach
(`mod/sekiro_1_06_net_player_hook.cpp`). The game was loaded at the
Dilapidated Temple idol in single-player. A `coop_lab` client connected
over localhost and exchanged `PlayerState` packets for ~30 seconds.

### Results

| Check | Result |
|-------|--------|
| WorldChrMan global | ✅ Valid (`0x7FF4AB55B170`) |
| Slot table resolved | ✅ Table pointer valid |
| Slot count read | ⚠️ Garbage value (2,779,677,440) — clamped to 16 |
| Non-local slots scanned | 0–14 (local player skipped) |
| Network modules found | ❌ **None** — `no network module at +0x2038` ×270 |
| Vtable hook installed | ❌ No eligible character found |
| Callback fired | ❌ 0 times |

### Conclusion

**Single-player Sekiro does not allocate network player character slots.**
The `+0x2038` network module is only present on characters created by the
game's online infrastructure. The Sekiro Online DLL's vtable-hook approach
therefore cannot work in pure single-player without first creating a
network-backed character.

This answers open question **S-06**: non-local character slots in
single-player do **not** have network modules at `+0x2038`.

### Next steps

- **Path C (recommended)**: Investigate the MSB/character creation pipeline
  to find how the game translates `c0000` into a registered runtime entity
  ID and enqueues a spawn request through the dispatch system.
- **Alternative**: Force the game into an online state so it allocates
  network player slots, then apply the vtable hook. This may require
  emulating the network session handshake or patching the player manager.

## Open questions

| ID | Question | Required evidence |
|----|----------|-------------------|
| S-01 | What are valid entity_id values for a c0000 (Wolf) phantom? | **Answered (partial)**: entity_id=0 is invalid. IDs come from the dispatch queue, not model names. Valid IDs TBD from MSB loading analysis. |
| S-02 | Does the spawned character need AI disabled separately? | Post-spawn observation of AI behavior |
| S-03 | What team type / friendly flag must be set? | Comparison with Sekiro Online's post-spawn configuration |
| S-04 | Is `FUN_140a2ee70` required, or does `FUN_140a4c910` fully initialize? | Moot — `FUN_140a4c910` returns null with our parameters |
| S-05 | Does the spawned character survive area transitions? | Multi-area traversal test |
| S-06 | Do non-local character slots have network modules (+0x2038) in single-player? | Live slot enumeration with debug logging |
| S-07 | How does the MSB loader translate `c0000` to a runtime entity ID? | Static analysis of MSB loading path |
