# Installation

This package is an **injectable development build**. It forwards DirectInput to
the system DLL, loads the cooperative runtime, and can establish an opt-in
two-process host/client UDP session from `sekiro_coop.ini`.

> **This package does not yet provide playable co-op.** Active host/client roles
> read the local player transform from the exact supported executable build,
> and transmit it to the peer. They install no game hook and perform no
> game-memory writes. A provisional forwarding detour was removed after its
> first in-world canary crashed. No gameplay hooks, executable changes, or save
> integration are enabled. `role=disabled` performs no game-memory access.

## Files

| File | Purpose |
| ---- | ------- |
| `dinput8.dll` | Proxy DLL — forwards `DirectInput8Create` to the system `%SystemRoot%\System32\dinput8.dll` and lazily loads the cooperative runtime DLL after the first successful call. |
| `sekiro_coop_prototype.dll` | Cooperative runtime — owns the bounded host/client session worker, guarded read-only local-player transform reader, and status ABI. It performs no game-memory writes. |
| `sekiro_coop.ini` | Network settings. Defaults to `role=disabled`, so installation is inert until explicitly configured. |
| `sekiro_coop_supported_builds.txt` | Reviewed local allowlist. Active host/client roles fail closed unless the current executable SHA-256 appears here. It is an accidental-version-safety boundary, not protection from a malicious local administrator. |

## Prerequisites

- Sekiro: Shadows Die Twice (Steam)
- Windows 7+ (x64 only)
- Microsoft Visual C++ Redistributable 2015–2022 (x64).

## Install

1. **Locate your Sekiro game directory.**

   The default Steam path is:

   ```
   C:\Program Files (x86)\Steam\steamapps\common\Sekiro
   ```

   Verify `sekiro.exe` exists in this directory.

2. **Back up or remove any existing `dinput8.dll`** in the game root.

   If you have previously installed a mod or tool that placed a `dinput8.dll`
   beside `sekiro.exe`, rename or move that file before proceeding:

   ```
   ren "dinput8.dll" "dinput8.dll.backup"
   ```

3. **Copy both packaged DLLs, `sekiro_coop.ini`, and
   `sekiro_coop_supported_builds.txt`** into the game directory beside
   `sekiro.exe`.

4. **Launch Sekiro through Steam** as normal.

   The proxy will forward all `DirectInput8Create` calls to the system
   implementation and, on the first successful call, attempt to initialise the
   cooperative runtime. With `role=disabled`, the game will run unmodified.

## Development network session

This verifies connectivity and read-only local-transform transmission. It does
not create or control a remote Sekiro character.

On the host, edit `sekiro_coop.ini`:

```ini
[network]
role=host
local_port=27050
display_name=Host
```

On the client:

```ini
[network]
role=client
local_port=0
remote_host=HOST_IP_ADDRESS
remote_port=27050
display_name=Client
```

Allow the selected UDP port through the host firewall. Both peers must use the
same runtime/protocol build. The current production runtime transmits bounded
position, yaw, and derived velocity samples from the supported local Sekiro
player. It does not yet present the peer as an in-game character.

5. **Verify the proxy is loaded** (optional).

   Attach a debugger or use [Process Explorer][procexp] to confirm
   `dinput8.dll` and `sekiro_coop_prototype.dll` are loaded into the
   `sekiro.exe` process. The runtime prints diagnostic output via
   `OutputDebugStringW` — use [DebugView][dbgview] or equivalent to observe the
   "sekiro_coop" messages.

   The repository also provides a CLI probe. Run it while Sekiro is open:

   ```powershell
   powershell -NoProfile -File tools/sekiro_probe.ps1 `
     -GameDirectory "C:\path\to\Sekiro" -Mode all
   ```

   Exit code `0` means the executable was fingerprinted and both packaged
   modules were loaded from that game directory. Exit code `3` means Sekiro was
   not running; exit code `4` means one or both modules were absent. Use
   `-Mode fingerprint` while the game is closed, or add `-WaitSeconds 30` to wait
   for a launch. `-IncludeAllModules -OutputPath <private.json>` captures a
   hash-keyed module baseline for controlled compatibility work. The probe
   performs no license, DRM, or piracy checks.

[procexp]: https://learn.microsoft.com/en-us/sysinternals/downloads/process-explorer
[dbgview]: https://learn.microsoft.com/en-us/sysinternals/downloads/debugview

## Uninstall

1. **Remove `dinput8.dll`** from the game directory.
2. **Remove `sekiro_coop_prototype.dll`** from the game directory.
3. **Remove `sekiro_coop.ini`** from the game directory.
4. **Remove `sekiro_coop_supported_builds.txt`** from the game directory.
5. If you backed up a previous `dinput8.dll`, restore it.

The game will return to its exact original state. No persistent changes are
made to the game executable, game saves, registry, or Steam configuration.

## Known limitations

- The runtime enforces the local executable allowlist before active networking.
  Read-only transform transmission is live-verified on Sekiro 1.6.0.0. A
  provisional forwarding detour crashed during its first in-world canary and
  has been removed. No gameplay hooks or visible co-op gameplay are provided.
- Hot unloading is unsupported; the runtime remains loaded for the process
  lifetime. Process exit reclaims it.
- This package supports the x64 Windows platform only.
