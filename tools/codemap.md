# tools/

Offline/operational scripts and harnesses for analysis, development, and
validation. Not built into the runtime. Never linked into the mod DLLs.

---

## Groups

### Offline inventory / packet inspection

| Tool | Input | Output | Live process? |
|------|-------|--------|---------------|
| `inventory_inputs.py` | PE files on disk | JSON manifest (SHA-256, PE metadata: sections, imports, exports, machine) | No |
| `packet_inspect.cpp` | Binary `.bin` file or `--hex` string | Decoded protocol packet fields to stdout | No |
| `sekiro_extract_animations.ps1` | Sekiro `Data*.bhd/.bdt` archives or loose ANIBND files | Offline original bundles, HKX clips/skeletons, TAE timelines, JSON manifest | No |
| [`animation_preview/`](animation_preview/README.md) | Extracted animation library and optional local Banana Agent rig | Loopback 3D player, native skeleton playback, optional textured retarget | No |

- `inventory_inputs.py` is a standalone script — no imports from project code.
- `packet_inspect.cpp` is compiled against `coop_core` (links `protocol.hpp`). Not shipped.
- Animation extractor quick start from the repo root: `pwsh -File tools/sekiro_extract_animations.ps1`.
  Defaults to Wolf (`c0000`) and `.cache/animations/c0000/`. Use `-Character all -List` to
  browse known character bundles or `-Character all` to extract them. Use `-GameDir` for another
  install, `-Bundle` for a loose ANIBND and `-Output` to select a new output folder. The tool uses
  the DS Anim Studio release's `SoulsFormats.dll` (`-SoulsFormats` overrides its cache path),
  the game's existing Oodle DLL, and SHA-256-pinned metadata from UXM. It never patches the
  game or exports to interchangeable formats such as FBX.

---

### Operational PowerShell (dev environment)

| Tool | Action | Side effects |
|------|--------|-------------|
| `sekiro_dev.ps1` | `status` | None (reports installed paths, versions, SHA-256) |
| `sekiro_dev.ps1` | `open` | Launches external tool (x64dbg, RenderDoc, ReClass, etc.) |
| `sekiro_dev.ps1` | `crash-watch` | Attaches ProcDump to running Sekiro (read-only dump on crash) |

- `crash-watch` is the only action that touches a live process — it attaches
  ProcDump which reads process memory during crash dump generation.
- Tool paths are configured by `$TOOLS` table; WinDbg uses AppX launch.
- Required tools are stored under `.cache\dev-tools\` (gitignored).

---

### Read-only Sekiro probes

| Tool | What it reads | Validates |
|------|--------------|-----------|
| `sekiro_probe.ps1` | `sekiro.exe` disk image, loaded module list | Build fingerprint, expected DLLs loaded |
| `sekiro_transform_probe.py` | Running Sekiro .text section, WorldChrMan, player transform | Build SHA-256, WorldChrMan RVA, position/yaw plausibility |
| `sekiro_spawn_probe.py` | Running Sekiro .text section, PlayerDebugSession vtable/RTTI/singleton, proposed character slot table | Update callsite, vtable methods, RTTI name, singleton layout, sampled slot pointers and slot-zero/local comparison |
| `sekiro_netplay_probe.py` | Net module, NexusRevolution library singleton and its Steam SessionManager, dispatch manager mode | Static findings in `analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md` (state, bound connection, Steam layer constructed or not, online mode). Run live 2026-10-13 (single-player, PID 37832): Steam layer constructed, net module offline, dispatch mode 0 |

All of these are **read-only** — `OpenProcess(PROCESS_VM_READ)` only, no writes.

#### Shared symbols (from `sekiro_transform_probe.py`)

`sekiro_spawn_probe.py` imports:

```python
from sekiro_transform_probe import (
    ProcessReader,          # ReadProcessMemory wrapper
    ProbeError,             # Base probe exception
    SUPPORTED_EXE_SHA256,   # 23e174f0... — Sekiro 1.06 only
    WORLD_CHR_MAN_RVA,      # 0x3D7A1E0 — WorldChrMan global
    sha256_file,            # File hashing helper
)
```

- `ProcessReader` provides `read()`, `u64()`, `f32()`, `text_section()`.
- `text_section()` is a full PE parse from the loaded image in memory —
  reads DOS→COFF→section table to locate and dump `.text`.

#### Exit codes (`sekiro_probe.ps1`)

| Exit code | Meaning |
|-----------|---------|
| 0 | Success |
| 2 | Invalid input |
| 3 | Sekiro not running |
| 4 | Expected module not loaded |

---

### Lifecycle harness

| Tool | What it does | Evidence |
|------|-------------|----------|
| `sekiro_lifecycle_probe.ps1` | N-cycle Sekiro launch → verify → exit loop | JSONL per-cycle records to `.cache\lifecycle\` |

Per cycle:
1. Assert `role=disabled` in `sekiro_coop.ini`.
2. Assert supported build hash.
3. Assert Sekiro not already running.
4. Launch `sekiro.exe`.
5. Wait for process, module load (`dinput8.dll` + `sekiro_coop_prototype.dll`),
   main window handle, and `Responding` status.
6. Verify UDP port 27050 is **not** bound (proves disabled role).
7. Close via `CloseMainWindow()`, wait for exit.
8. Assert artifacts unchanged (no writes to game directory or save file).

Probes a live process read-only: module list, window state. Does **not** read
game memory via `ReadProcessMemory`.

---

### Ghidra analysis wrappers

| Tool | Purpose | Output |
|------|---------|--------|
| `ghidra_export.ps1 -Mode Export` | Decompile named functions and list references to data globals or function entries (via `GhidraHeadlessExport.java`) | `analysis/ghidra/<hash>/<OutputName>/{decompiled.c,data_xrefs.tsv}` |
| `ghidra_export.ps1 -Mode Range` | Decompile every function in `[Start, End)` with its callers (via `GhidraDecompileRange.java`) | one `.c` file |
| `ghidra_export.ps1 -Mode Vtable` | Print 32 vtable slots from `-Start` (via `PrintVtable.java`) | console |
| `ghidra_export.ps1 -Mode Listing` | Print disassembly (address, bytes, text) of `[Start, End)` (via `GhidraListing.java`): exact byte patterns and mid-function entry points | console |
| `ghidra_export.ps1 -Mode FieldStores` | List stores to `[reg + -Offset]` within `[Start, End)` (via `GhidraFindFieldStores.java`): who writes a known struct field | console |

Read-only (`-readOnly -noanalysis`) against the private hash-keyed project. The wrapper quotes
address lists (cmd.exe splits unquoted commas) and rejects non-hex tokens (PowerShell reads an unquoted `141074e80` as a number in scientific notation) and uses the system JDK (Ghidra caches compiled
scripts; an older `JAVA_HOME` fails with a class-version error). `GhidraForceDecompile.java`,
`FindOffsetReferences.java`, `FindScalarReferences.java`, `GetFunctionSignature.java` and
`PrintVtable.java` are older single-purpose scripts run directly.

---

## Test mapping

| Test | Covers |
|------|--------|
| CTest `packet_inspect_rejects_malformed` | `packet_inspect --hex 00` malformed-input rejection |
| `tests/sekiro_dev_test.py` | `sekiro_dev.ps1` status/open |
| `tests/sekiro_probe_test.ps1` | `sekiro_probe.ps1` all modes |
| `tests/inventory_tool_test.py` | `inventory_inputs.py` manifest + PE parsing |

---

## Rule: not runtime-linked

No file under `tools/` is compiled into `coop_core`, `sekiro_coop`,
`dinput8_proxy`, or any shipped DLL. `packet_inspect.cpp` links `coop_core`
for the protocol decoder only at build time for the lab tool, not for runtime
distribution.

No tool is packaged in the release artifact.
