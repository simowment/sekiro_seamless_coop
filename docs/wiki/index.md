# Sekiro Engine Wiki

A small, single-developer wiki covering **what the game does**, **what the
reference mod does**, and **what we are doing differently**. Bird's-eye
view only — every build-specific fact links to its per-fingerprint
note under [`analysis/notes/`](../../analysis/notes/).

## Scope statement

This wiki is the entry point when planning a new feature, deciding if a
runtime change is safe, or comparing our approach to the reference mod
(Sekiro Online v2.05). It does **not** contain executable offsets,
byte signatures, RVAs, or detailed decompilation — those are fingerprinted
and live in `analysis/notes/` per build. It also does **not** cover the
runtime code itself; that's [`AGENTS.md`](../../AGENTS.md),
[`docs/codemap.md`](../codemap.md), and
[`analysis/codemap.md`](../../analysis/codemap.md).

## Pages

| File | Covers |
|---|---|
| [`engine.md`](engine.md) | `sekiro.exe` 1.6.0.0 binary profile, signature-scan conventions, common RVAs |
| [`characters.md`](characters.md) | `WorldChrMan`, `ChrIns`, slot table, modules array |
| [`network.md`](network.md) | Steam sockets pipeline, our GNS direct-IP bridge, `NetPlayerMemoryManager` |
| [`spawn.md`](spawn.md) | The `c0000` phantom problem **and the active plan to solve it** — Option A (full fake-online 5-phase) with Option B (Frankenstein) as a visual fallback if Phase 1 stalls |
| [`modding_strategy.md`](modding_strategy.md) | What we copy from Sekiro Online and what we replace |
| [`probes.md`](probes.md) | Live runtime probes and canary protocol |

## Per-fingerprint notes

| Note | Source binary |
|---|---|
| [`analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md`](../../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md) | `sekiro.exe` 1.6.0.0, SHA-256 `23E174F0…ECDF90` |
| [`analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md) | Same `sekiro.exe` build (spawn-specific deep dive) |
| [`analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_STATIC_REPORT.md) | Sekiro Online v2.05 `dinput8.dll`, SHA-256 `B40DD9C3…7DAD1` |
| [`analysis/notes/SEKIRO_ONLINE_V205_GHIDRA_MAP.md`](../../analysis/notes/SEKIRO_ONLINE_V205_GHIDRA_MAP.md) | Same Sekiro Online build (function labels only) |
| [`analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md`](../../analysis/notes/SEKIRO_ONLINE_V205_SESSION_INIT.md) | Same Sekiro Online build (boot + slot allocation deep dive) |

## Style conventions used here

- We keep the wiki to **bird's-eye summaries** of subsystems.
- Each subsystem page ends with a **"See also"** pointer to the relevant
  `analysis/notes/` entry.
- Every fact that varies per executable fingerprint carries a shoulder
  note like `→ SEKIRO_1_06_RUNTIME_FACTS.md` pointing to the canonical
  source of the value.
- File names are `snake_case` per `AGENTS.md`. Page titles (`H1` headers)
  may use Title Case.
- We do **not** paste decompiler output, signature bytes, or proprietary
  text into the wiki.

## Cross-cutting documents

| Concern | Document |
|---|---|
| Project architecture | [`AGENTS.md`](../../AGENTS.md) |
| Roadmap & phase plan | [`MASTER_PLAN.md`](../MASTER_PLAN.md) |
| Status & verification matrix | [`STATUS.md`](../STATUS.md) |
| Wire format & protocol | [`PROTOCOL.md`](../PROTOCOL.md) |
| Install & verification commands | [`INSTALL.md`](../INSTALL.md) |
| Test prerequisites | [`GAME_TEST_PREREQUISITES.md`](../GAME_TEST_PREREQUISITES.md) |
| External source ledger | [`RESEARCH.md`](../RESEARCH.md) |

## How to extend this wiki

- A new page must answer a recurring question across phases, not a
  one-off task. If it only belongs to one note, it lives in the note.
- Split a page when it crosses ~150 lines. The wiki is a glovebox, not
  a book.
- Build-specific RVAs and prologues belong in `analysis/notes/`, never
  in the wiki.
