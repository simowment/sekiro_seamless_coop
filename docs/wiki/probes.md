# Probes

The Python read-only probes, the canary protocol, and the offline test
scripts that back our live verification claims.

## Tools we use during live canary

| Tool | Purpose |
|---|---|
| `tools/sekiro_transform_probe.py` | Read-process-memory probe of the local player's transform; matches the production reader byte-for-byte |
| `tools/sekiro_spawn_probe.py` | Walks `WorldChrMan` slot table and prints first non-null slot + vtable signatures |
| `tools/sekiro_dev.ps1` | Launch helper for repeat-runs of the canary (we cannot reliably focus Sekiro from a non-foreground process — see the "focus issue" caveat below) |
| `tools/sekiro_auto_launch.py` | Background launcher that emits `E` keystrokes via `[System.Windows.Forms.SendKeys]` after `SwitchToThisWindow` |
| `tools/sekiro_probe.ps1` | PowerShell surface for `x64dbg`-style read-only validation |
| `apps/coop_lab` | Local lab exe that runs as a remote peer for round-trip tests |

## Live canary protocol

The protocol requires the game window be focused before keystrokes are
sent. The `tools/sekiro_auto_launch.py` is our best attempt at this
but is known-fragile: the foreground-lock API on Windows 10/11
(`AppActivate` / `SetForegroundWindow`) can silently fail if our
process is not the active foreground process.

### Step 1 — load the test save

1. Hand-launch `sekiro.exe` from the configured Steam path (see
   [`INSTALL.md`](../INSTALL.md)).
2. Stand at the Dilapidated Temple idol where it is safe to read
   without combat pressure.
3. (If using `tools/sekiro_auto_launch.py`) the launcher will attempt
   to focus and press `E` to advance menus. **Verify the title
   advanced**: read `/tmp/sekiro_auto_launch.log` for "Pressed E (n)
   result=OK OK_HWND" before continuing.
4. Wait for the save to load — the production runtime detects "in
   world" from a quiet debug log window (see Live Game Testing Notes
   in [`AGENTS.md`](../../AGENTS.md)).

### Step 2 — start the lab peer

From a separate shell, run a local host or client peer with
`coop_lab`:

```
coop_lab self-test                   # round-trip the protocol locally
coop_lab host [port]                 # bind and wait
coop_lab join <ip> [port]            # connect to a host
coop_lab gns-host [port]             # direct-IP GNS host
coop_lab gns-join <ip> [port]        # direct-IP GNS join
```

The GNS variants require the `--gns` build (`msvc-x64-gns-*-*`
preset). The UDP variants work in any preset that gives you the
binary.

### Step 3 — verify

From the same shell, run the live probes:

```
python tools/sekiro_transform_probe.py --pid <SEKIRO_PID>
python tools/sekiro_spawn_probe.py    --pid <SEKIRO_PID>
```

Compare the printed bytes against `coop_lab`'s received
`PlayerState`. They should match within one tick if both are
properly synchronized.

## Offline canary protocol

For changes that do not require a real Sekiro process:

| Command | Use case |
|---|---|
| `ctest --preset msvc-x64-debug` | All deterministic + integration tests including TCP/UDP two-process |
| `dinput8_proxy_test <proxy> <runtime>` | Loads `dinput8.dll` proxy and verifies the runtime is bootstrapped |
| `repeated_proxy_process_test.py --cycles 50` | Stress test proxy load/unload cycles |

## What the probes do **not** verify

- They cannot generate a `c0000` phantom (see [`spawn.md`](spawn.md)).
- They do not write to game memory (the
  `Sekiro_106_RemotePlayerWriter` exists as code but is not wired
  into the production runtime).
- They do not perform any debugger-based hook in committed code.

## Known fragility: window focus

The auto-launcher uses
`[Microsoft.VisualBasic.Interaction]::AppActivate` /
`SwitchToThisWindow` to focus Sekiro, then `SendKeys` to press
`E`. This works in interactive shells but fails silently when:

- The terminal holding the test is the active foreground process.
- The PowerShell host is inside a sandboxed windowed-mode session.
- A live-foreground window (e.g. an editor, another game) is
  between Sekiro and our shell.

The mitigation today is `STOP_SEKIRO_LAUNCH` — the operator stops
the launcher, clicks the Sekiro taskbar icon manually to focus,
then runs again. See [PATTERNS] below.

## See also

- [`GAME_TEST_PREREQUISITES.md`](../GAME_TEST_PREREQUISITES.md) —
  pre-flight list before any canary
- [`INSTALL.md`](../INSTALL.md) — how to deploy the runtime so
  probes can find Sekiro
- [`STATUS.md`](../STATUS.md) §"Verification matrix" — what each
  probe covers
- [`SEKIRO_1_06_RUNTIME_FACTS.md`](../../analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md) —
  what the read-only reader relies on at runtime
