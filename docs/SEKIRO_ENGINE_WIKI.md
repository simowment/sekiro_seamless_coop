# Sekiro Engine Wiki

This document serves as the central knowledge base for the Sekiro: Shadows Die Twice (v1.06) engine internals, structures, and memory layouts as discovered during the development of the Seamless Coop mod.

---

## 1. Engine Architecture

### WorldChrMan (World Character Manager)
The central manager singleton for all characters, players, and NPCs in the active world partition.
* **Global Pointer RVA**: `0x3D7A1E0`
* **Layout**:
  * `WorldChrMan + 0x00`: Vtable pointer
  * `WorldChrMan + 0x48`: `table_start` pointer (Start of the character slot table)
  * `WorldChrMan + 0x60`: `table_end` pointer (End of the character slot table)
  * `WorldChrMan + 0x88`: Local Player pointer (`PlayerIns`)

### The Character Slot Table
The slot table contains pointers to active instances of characters and related systems.
* **Slot Stride**: `0x38` (56 bytes)
* **Max Clamp Size**: `50,000` slots (safety boundary for scanning)
* **Elements**:
  * Element `0` is typically the local player (`PlayerIns`).
  * Other elements contain pointers to `EnemyIns` (NPCs/Enemies) and `ReplayGhostIns` (Remnants/Ghosts).

---

## 2. Character Struct Layout (ChrIns)

Every character in Sekiro inherits from `ChrIns` (Character Instance), which has the following layout offsets relative to the instance base address:

| Offset | Type | Description |
|---|---|---|
| `+0x00` | `void**` | Vtable pointer |
| `+0x68` | `uint32_t` | Entity ID |
| `+0x6C` | `uint32_t` | Character Init Param ID (`chara_init_id`) |
| `+0x1AF5` | `uint16_t` | Visibility Flag (Set to `1` to render, `0` to hide) |
| `+0x1FF8` | `void**` | Pointer to Modules Array |
| `+0x2038` | `void*` | Pointer to Network Module (Module Index 8: `1FF8 + 0x40`) |

### Physics Module Offset Layout
Inside the Modules Array:
* **Physics Module Pointer**: Located at `modules + 0x68`
* **Coordinate Offsets** (relative to the Physics Module base pointer):
  * `+0x74` | `float` | Yaw (Facing Angle)
  * `+0x80` | `float` | X Coordinate
  * `+0x84` | `float` | Y Coordinate
  * `+0x88` | `float` | Z Coordinate

---

## 3. Game Function Reference

Below are the relative virtual addresses (RVAs) for key engine functions in `sekiro.exe` (v1.06):

| Function Name | RVA | Type/Signature | Description |
|---|---|---|---|
| `spawn_character` | `0xA4C910` | `ChrIns* (WorldChrMan*, uint32_t, uint32_t, uint32_t)` | Decompiled as `FUN_140a4c910`. Attempts to spawn/lookup an entity. |
| `init_character` | `0xA2EE70` | `void (ChrIns*)` | Decompiled as `FUN_140a2ee70`. Runs vtable initialization chains. |
| `remote_reconcile` | `0xA7A080` | Hook Target | Per-frame character/state update loop. |
| `dispatch_next` | `0x8E6D20` | Engine Internal | Reads event type queue (e.g. type `0x32` for spawning). |
| `dispatch_singleton`| `0x8E4010` | Engine Internal | Returns the global event dispatch singleton. |
| `dispatch_event` | `0x8E6B50` | Engine Internal | Queues/dispatches engine events. |

---

## 4. Key Singletons & Globals

* **WorldChrMan Global Pointer**: `0x3D7A1E0`
* **PlayerDebugSession Singleton**: `0x3D93618`
* **PlayerDebugSession Vtable**: `0x2B86048`

---

## 5. Network Player System & Coop Strategy

### The Single-Player Limit
* Single-player Sekiro does not populate the network module pointer at `ChrIns + 0x2038`.
* To support coop, we must determine how the Sekiro Online DLL forces the engine to instantiate the network modules or how it hooks the session allocation pipeline to bypass solo limitations.

*(Note: Additional details on the network session pipeline, vtable replacement callbacks, and hook flows are currently being researched by our subagent and will be merged here.)*
