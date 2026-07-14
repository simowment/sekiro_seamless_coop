# Characters

`WorldChrMan` is the singleton manager the rest of the game uses to
enumerate characters. Every ChrIns-related fact we depend on goes
through this manager.

## What `WorldChrMan` owns

A single global pointer is the entry point. The exact RVA and signature
live in SEKIRO_1_06_RUNTIME_FACTS.md. Conceptually:

- A pointer to the **slot table start** (a flat array of pointers to
  character instances, stride `0x38`).
- A pointer to the **slot table end**.
- A pointer to the **local player** (`PlayerIns`, a subclass of
  `ChrIns`).

Slot stride is `0x38` (56 bytes) and the production reader clamps any
scan to a safe upper bound (16 slots in the offline canaries;
`kMaxSlots = 50,000` historically — see the note below).

> Our runtime never trusts an unbounded count read from the slot
> table. The 2.7-billion garbage value seen during the Path B canary
> (SEKIRO_1_06_SPAWN_FUNCTION.md) is exactly why: the slot-count
> field at the offset we probed does not hold what it appears to
> in single-player, and an unbounded read is unsafe. We scan a
> fixed bounded number of slots instead.

## `ChrIns` struct shape

Field offsets that every consumer (reader + spawner + remote writer)
must agree on. Values are per-fingerprint and live in the notes below.

| Offset | Type | What it is | Source of truth |
|---:|---|---|---|
| `+0x00` | `void**` | Vtable | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `+0x68` | `uint32_t` | Entity ID | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `+0x6C` | `uint32_t` | `chara_init_id` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `+0x1AF5` | `uint16_t` | Visibility flag (1 = visible) | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `+0x1FF8` | `void**` | Modules array | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `+0x2038` | `void*` | Network module pointer (index 8) | SEKIRO_1_06_SPAWN_FUNCTION.md |

These are **subsystem offsets**, not exact values for our build.
Always cite the fingerprint.

## Physics module

Inside the modules array:

| Offset from modules | Field |
|---:|---|
| `+0x68` | Physics module pointer |
| `+0x74` | Yaw (float) |
| `+0x80` | X (float) |
| `+0x84` | Y (float) |
| `+0x88` | Z (float) |

Our `Sekiro106LocalPlayerReader` reads exactly this layout under guard
validation. Output goes to the `coop` transport as `PlayerState`
position + yaw + derived velocity.

## Network module

In single-player, `ChrIns + 0x2038` is **never populated** for any
non-local character (verified live, 2026-07-14). This is the single
biggest reason Path B in our spawn canary returned 0 callbacks: the
game's online infrastructure does not run in single-player, so no
network module exists to hook.

## Visibility flag

`ChrIns + 0x1AF5` is the visibility flag. The reference Mod sets it
to `1` after a spawn to ensure rendering. We treat this as
**read-only** today; nothing in our runtime writes it.

## Visibility enum we apply when reading

| Flag value | Meaning |
|---:|---|
| `1` | Visible / rendered |
| `0` | Hidden |

## What we read today

The production runtime reads:

- The local player transform (slot 0, modules + 0x68, physics layout
  above), every tick driven by a worker thread.
- Validated by the read-only reader: pointer non-null, pointer-not-
  swapped, finite floats, bounded range.

## What we do not read today

- Non-local character slots — they have no `NetworkModule` in
  single-player (see Path B result).
- The full modules array beyond the first few indices.
- Anything under the `WorldChrMan + 0x60` end sentinel — we always
  bound our scan.

## See also

- [`SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md) —
  the per-build offsets, the Path B canary, and the slot table behavior
- [`SEKIRO_1_06_RUNTIME_FACTS.md`](../../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md) —
  the local-player reader's exact offsets and probe results
- [`spawn.md`](spawn.md) — why NetworkModule absence is the binding
  constraint for a `c0000` phantom
