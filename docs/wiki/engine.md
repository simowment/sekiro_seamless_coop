# Engine

The `sekiro.exe` executable, how we look at it, and how we decide what is
safe to read or call from our runtime.

## Supported binary

We only support one build today. Profile details and fingerprints live
in [`analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md`](../../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md).
The runtime refuses to claim compat with any other SHA-256
(`config/sekiro_coop_supported_builds.txt`).

- Profile ID: `sekiro-1.6.0.0`
- Machine: AMD64
- Size of image: `0x42D2000` (~67 MB)
- Sections: 10
- Our static analysis lives under the private
  `analysis/ghidra/<SHA-256>/` directory and is gitignored.

## How we look at it

Three complementary tools, all read-only:

| Tool | What it gives us | Where it lives |
|---|---|---|
| Ghidra 12.x project | Functions, decompilation, call graph | `analysis/ghidra/<SHA>/` (private) |
| `tools/find_spawn_function.py` | Cross-validates RVAs from the project against on-disk prologue bytes | `tools/` |
| Read-only probes in Python | Live reads of guarded memory regions for end-to-end verification | `tools/sekiro_transform_probe.py`, `tools/sekiro_spawn_probe.py` |

We never run Sekiro under a debugger in committed code paths. The
probes use `ReadProcessMemory` with bounded, validated reads.

## Signature-scan conventions

Every build-specific fact we use has a fingerprinted suffix (see
[`AGENTS.md`](../../AGENTS.md) "Exact-Build Fact Rules"):

- `Rva` — relative virtual address, scoped to one `.exe` build
- `Offset` — file offset or object-field offset, base explicit
- `Pattern` — byte signature, scan-bounded to `.text`

A fact is never published as just "offset `0x2038`". It is always
`<subsystem>+0x2038` *for profile `sekiro-1.6.0.0`* with provenance.

## Common RVAs we touch

These are the RVAs we routinely reference; the full per-fingerprint
values and prologues live in the notes referenced below.

| Subsystem | RVA symbol | Provenance |
|---|---|---|
| `WorldChrMan` global pointer | `WorldChrManRva` | SEKIRO_1_06_RUNTIME_FACTS.md |
| `FUN_140a7a080` per-frame update | `RemoteReconcileRva` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `FUN_140a4c910` dispatch-driven spawn | `SpawnCharacterRva` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `FUN_140a2ee70` character init | `InitCharacterRva` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `FUN_1408e6d20` dispatch iterator | `DispatchNextRva` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `FUN_1408e4010` dispatch singleton | `DispatchSingletonRva` | SEKIRO_1_06_SPAWN_FUNCTION.md |
| `PlayerDebugSession` singleton + vtable | n/a | SEKIRO_ENGINE_WIKI.md (predecessor) |

## Provenance policy

Every fact in this repository that depends on a build-specific byte
sequence, RVAs, struct layout, or prologue **must** cite:

1. Which `.exe` build, by profile ID and SHA-256.
2. The exact suffix (`Rva` / `Offset` / `Pattern`).
3. The analysis tool that produced it (Ghidra project, script, or
   static report).
4. Its confidence label (per `SEKIRO_ONLINE_V205_STATIC_REPORT.md`).

If any of those four are missing, the fact is treated as **unverified**.

## What we will not do here

- No debugger-based hooks in committed code. The MinHook detour was
  removed after a first-canary crash.
- No rewriting of allocations from outside the engine's own path.
  Anything we touch goes through one of the documented in-engine
  functions or through the read-only reader.
- No assumption of which build is installed. Every public surface
  checks the executable fingerprint and refuses on mismatch.

## See also

- [`analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md`](../../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md) —
  fingerprinted sekiro.exe 1.6.0.0 facts
- [`analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md`](../../analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md) —
  spawn chain RVAs and prologues
- [`characters.md`](characters.md) — what lives behind `WorldChrMan`
