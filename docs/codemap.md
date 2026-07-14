# docs/ — Document inventory and responsibility

## Normative / current contracts

These documents describe the current shipped or tested state. They are the
source of truth for how things work today.

| Document | Responsibility | Status |
|----------|---------------|--------|
| `INSTALL.md` | End-user install, uninstall, dev-network setup, and verification commands. Shipping documentation for the current prototype package. | Active — reflects current DLL, INI, manifest, and probe tooling. |
| `PROTOCOL.md` | Wire format, session lifecycle, capability negotiation, timing, and compatibility rules for the implemented game-independent transport/session slice (protocol 0.3). Source of truth for codec contracts. | Implemented prototype wire version 0.3 — not a frozen production protocol. |
| `GAME_TEST_PREREQUISITES.md` | Prerequisite checklist for first safe in-game test: executable baseline, unmodified runtime baseline, save backup, loader approval, no-op lifecycle test. | Build fingerprinted; read-only transform transmission verified. |
| `TEST_SAVE_BACKUP.md` | Private test-save backup, restore, and pre-session procedure. Required safeguard before any runtime test touches game saves. | Phase 0 baseline — manual procedure; automated journal/rollback tooling deferred. |

Previously committed documents deleted from disk (no longer active contracts):

| Document | Former responsibility | Status |
|----------|----------------------|--------|
| `DATA_HANDLING.md` | Data-handling and privacy policy. | Deleted — superseded by inline policy in `TEST_SAVE_BACKUP.md` and `GAME_TEST_PREREQUISITES.md`. |
| `THREAT_MODEL.md` | Threat-model documentation for the prototype. | Deleted — superseded by the pet-project security scope in `STATUS.md` and non-negotiable rules in `MASTER_PLAN.md`. |## Roadmap / research

These documents describe planned work, investigative records, and current
progress. They are forward-looking or evidential, not normative for users.

| Document | Responsibility | Status |
|----------|---------------|--------|
| `MASTER_PLAN.md` | Full project roadmap: objective, definition of done, phase plan (0–12), architecture sketch, network model, testing program, risks, decision gates. | Active — version 0.1, 2026-07-11. |
| `RESEARCH.md` | Source ledger for external references: Mod Engine 2, MinHook, GameNetworkingSockets, Ghidra, x64dbg. Records what each source establishes and the design decisions it affects. | Last reviewed 2026-07-11. |
| `STATUS.md` | Implementation status per phase, local verification matrix, safety corrections, and pet-project security scope. | Updated 2026-07-13. |
| `SEKIRO_ENGINE_WIKI.md` | Redirect stub → split wiki under [`docs/wiki/`](wiki/index.md). Bird's-eye summaries of engine, characters, network, spawn, modding strategy, probes. | Active redirect — canonical content lives in `docs/wiki/`. |

## Engine wiki (bird's-eye summary)

The wiki is split into per-subsystem pages to keep summaries short
and cross-linked to per-fingerprint notes under
[`analysis/notes/`](../../analysis/notes/). The previous flat
`SEKIRO_ENGINE_WIKI.md` is now a redirect.

| Page | Covers |
|---|---|
| `docs/wiki/index.md` | TOC, scope, style conventions, how to extend |
| `docs/wiki/engine.md` | `sekiro.exe` 1.6.0.0 binary profile, signature-scan conventions, common RVAs |
| `docs/wiki/characters.md` | `WorldChrMan`, `ChrIns`, slot table, modules array |
| `docs/wiki/network.md` | Steam sockets pipeline, direct-IP GNS bridge, `NetPlayerMemoryManager` |
| `docs/wiki/spawn.md` | The `c0000` phantom problem and the three paths we have tried |
| `docs/wiki/modding_strategy.md` | What we copy from Sekiro Online and what we replace |
| `docs/wiki/probes.md` | Live runtime probes and canary protocol |

## Relationship rules

- `INSTALL.md` + `PROTOCOL.md` + `GAME_TEST_PREREQUISITES.md` + `TEST_SAVE_BACKUP.md`
  describe the current deliverable and its safe use. A change that alters the
  install procedure, wire format, test prerequisites, or save policy must update
  the corresponding doc.
- `MASTER_PLAN.md` defines the target; `STATUS.md` tracks progress against it.
- `RESEARCH.md` records external evidence that informs design decisions in
  the code and the master plan. It is not a commitment to adopt any referenced
  project.
- `SEKIRO_ENGINE_WIKI.md` and `docs/wiki/` are the wiki surface (bird's-eye
  view). Per-fingerprint deep dives live in `analysis/notes/`. Build-specific
  facts never appear in the wiki.
- Deleted docs are not active contracts. `DATA_HANDLING.md` and
  `THREAT_MODEL.md` were removed from disk because their content is superseded
  by normative docs above.
