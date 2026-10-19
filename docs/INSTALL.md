# Installation

Development build for Sekiro 1.6.0.0 (Steam, Windows x64). Two players see each other, can
fight (PvP) or play side by side (co-op); enemies, bosses and world state are not fully synced
yet (see `docs/PLAN.md`).

## Files (beside `sekiro.exe`)

| File | Purpose |
| --- | --- |
| `dinput8.dll` | Proxy: forwards `DirectInput8Create` to the system DLL, then loads the runtime. |
| `sekiro_coop_prototype.dll` | Runtime: session, avatar, sync, in-game menu. |
| `sekiro_coop.ini` | Settings. `role=disabled` (default) keeps the game unmodified. |
| `sekiro_coop_supported_builds.txt` | Executable SHA-256 allowlist; other builds fail closed. |

Requires the MSVC 2015–2022 x64 redistributable and a running Steam client. Back up any existing
`dinput8.dll` first.

## Settings

```ini
[network]
role=host            ; host | client | disabled
local_port=27050     ; client: 0 = any
remote_host=1.2.3.4  ; client only
remote_port=27050    ; client only

[gameplay]
mode=coop            ; coop | pvp (the host can switch it at runtime from the menu)
```

Two instances on one PC: start `sekiro.exe` twice with `role=host`; the second one cannot bind
the port and joins the first as client on 127.0.0.1.

## In game

- **Insert**: menu (mode, enemy sync, name, lobbies, diagnostics). **F9**: status line.
- Your Steam name is shown over your avatar on the other game; edit it in the menu.
- Diagnostics: menu button, or write any new value into `sekiro_coop_diag.trigger` beside the DLL;
  each game writes `sekiro_coop_diag_<pid>.json`.
- Crashes write `sekiro_coop_crash.log` and `sekiro_coop_crash.dmp` beside the DLL.

## Uninstall

Delete the four files and restore any backed-up `dinput8.dll`. The executable, saves and
registry are never modified.
