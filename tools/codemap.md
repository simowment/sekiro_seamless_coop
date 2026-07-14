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

- `inventory_inputs.py` is a standalone script — no imports from project code.
- `packet_inspect.cpp` is compiled against `coop_core` (links `protocol.hpp`). Not shipped.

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

All three are **read-only** — `OpenProcess(PROCESS_VM_READ)` only, no writes.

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
