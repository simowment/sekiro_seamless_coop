# analysis/

## Responsibility

Repository of reverse-engineering evidence and analysis workspace for
Sekiro binary contracts. Produces the build-specific facts (signatures,
offsets, RVAs, struct layouts) that feed into the mod runtime's local-player
reader and constrain future integration research.

## Layout

```
analysis/
  notes/       Committed, reviewed evidence reports. Every file here is
               a deliverable: static analysis reports, Ghidra maps, contract
               descriptions. These are the canonical source of truth for
               build-specific facts consumed by the rest of the codebase.

  ghidra/      Private. Gitignored. Ghidra project databases (.gpr, .rep,
               cache) keyed by target binary SHA-256. Never committed.

  x64dbg/      Private. Gitignored. x64dbg workspace and debug sessions.
               Never committed.

  captures/    Private. Gitignored. Raw packet captures and network traces.
               Never committed.
```

## Conventions

### Evidence provenance

Every committed note in `analysis/notes/` identifies its exact input binary
by file hash (SHA-256) and reference label. No claim is made without citing
the specific build it was derived from.

### Hash-keyed projects

Ghidra and x64dbg project directories under the private workspaces use the
SHA-256 of the target binary as the naming key. This guarantees that two
analysts working from the same binary hash produce reproducible, linkable
artifacts. The hash itself is the join key back to the committed note that
describes the findings.

### Fact suffix conventions

Build-specific facts (offsets, RVAs, signatures) exported from analysis
carry a suffix that identifies their origin (defined in the root
`AGENTS.md` under *Exact-Build Fact Rules*):

- `Rva` — relative virtual address (from PE section mapping).
- `Offset` — file offset (from binary analysis).
- `Pattern` — byte signature (from scanning).

Every fact references the analysis note and binary hash that produced it.

## Boundaries

- `analysis/notes/` is the only committed subtree. It is reviewed evidence.
- `analysis/ghidra/`, `analysis/captures/`, `analysis/x64dbg/` are private
  and gitignored. Their contents are never enumerated in this file or any
  committed document.
- No tool output, raw decompiler listings, or proprietary text from the
  target binary is reproduced in committed notes (see
  `SEKIRO_ONLINE_V205_STATIC_REPORT.md` for the redaction policy).

## Integration

The build-specific facts produced here flow into:

- `mod/sekiro_1_06_local_player_reader.*` — offsets and signatures for
  reading local player state from the game process.
- `analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md` — records the removed forwarding
  candidate and the evidence required before any future hook.
- Root `AGENTS.md` — exact-build fact rules and naming conventions.

No analysis artifact is consumed directly by runtime code. All facts must
be transcribed into the appropriate source files and guard-validated at
runtime.

## Current committed notes

The bird's-eye summaries of each note live under
[`docs/wiki/`](../../docs/wiki/index.md). The notes themselves are the
canonical source of values.

| Note | Source binary | Summary |
|---|---|---|
| `SEKIRO_1_06_RUNTIME_FACTS.md` | `sekiro.exe` 1.6.0.0 | Fingerprinted local-player worker, removed forwarding candidate, prohibited-assumption policy |
| `SEKIRO_1_06_SPAWN_FUNCTION.md` | `sekiro.exe` 1.6.0.0 | Spawn chain `FUN_140a4c910` → `FUN_140a2ee70`, Path A/B canary results, open questions |
| `SEKIRO_ONLINE_V205_STATIC_REPORT.md` | Sekiro Online v2.05 `dinput8.dll` | Static-clean-room PE inventory, component evidence, clean-room handoff |
| `SEKIRO_ONLINE_V205_GHIDRA_MAP.md` | Sekiro Online v2.05 `dinput8.dll` | Labelled RVA inventory (function-level) |
| `SEKIRO_ONLINE_V205_SESSION_INIT.md` | Sekiro Online v2.05 `dinput8.dll` | Boot + slot-allocation deep dive; references the Ghidra map labels and races the open layer-3 gap |

`SEKIRO_ONLINE_V205_SESSION_INIT.md` is the deliverable for the
"deep Ghidra research on the Sekiro Online DLL" task; it walks the
proxy-to-transport boot chain with RVA evidence and is explicit
about what cannot be established from the committed static evidence
(`U` markers throughout).
