# Installation & Playable Co-op Guide

Development build for Sekiro 1.6.0.0 (Steam, Windows x64). Two players play side-by-side in
**Co-op mode** (default) or fight in **PvP mode**; world-event flags, bosses, and cutscenes are
still in progress (see [`docs/PLAN.md`](PLAN.md)).

## Files (beside `sekiro.exe`)

| File | Purpose |
| --- | --- |
| `dinput8.dll` | Proxy: forwards `DirectInput8Create` to System32, unlocks multi-instance mutex, loads runtime. |
| `sekiro_coop_prototype.dll` | Runtime: session, avatar, Co-op rules, enemy sync, partner HUD & warp, ImGui menu. |
| `sekiro_coop.ini` | Network and gameplay settings. `role=disabled` keeps the game completely unmodified. |
| `sekiro_coop_supported_builds.txt` | Executable SHA-256 allowlist; unsupported builds fail closed. |

Requires the MSVC 2015–2022 x64 redistributable and a running Steam client. Back up any existing
`dinput8.dll` first.

## Co-op Mechanics (Default Mode)

- **No Friendly Fire**: Your partner renders as an allied Wolf with their display name and HP bar;
  lock-on and melee damage between partners are disabled.
- **Shared Enemies (Host-Authoritative)**: Both players fight the same world enemies within 60 m.
  The host is authoritative over enemy HP, posture, and kills (`0x83`). Client hits are tracked as
  idempotent cumulative damage (`0x84`) and retried until acknowledged by the host, preventing
  double-damage, lost hits under UDP loss, and HP snap-back. Enemy respawns at Sculptor's Idols
  automatically advance a generation counter to keep both sides in sync.
- **Smooth Enemy Position & Facing Sync (`0x87`)**: Living enemies use drift-gated blending
  (deadzone 0.35 m to preserve local sword animations, smooth blend up to 6 m, immediate snap
  beyond 6 m); dead enemies are skipped so corpses stay clean.
- **Partner HUD & Status**: Always-on compact HUD (`F9` to toggle) displays your partner's name,
  `[ALIVE]` / `[DOWNED]` status, live HP and posture buildup bars, distance + 8-way relative
  compass direction, and live event toasts (joins, downs, recoveries, pings, mode switches).
- **Safe Regroup ("Warp to Partner")**: In the `[Insert]` menu, click **Warp to Partner** to
  teleport safely 1.5 m behind your partner (Co-op only, both alive, within 500 m / same loaded
  area, 3 s cooldown). If unavailable, the menu explicitly states why.
- **Quick Callout Pings (`0x88`)**: Send **Regroup**, **Enemy Ahead**, or **Ready** pings from
  the menu; your partner sees the callout with distance and direction on their HUD.
- **Runtime Mode Switch**: The host can switch between **Co-op** and **PvP** at any time from the
  `[Insert]` menu; rules are synced automatically to the client every 2 s (`0x81`). Click
  **Save to INI** to persist mode, rules, and display name to `sekiro_coop.ini`.

## Settings (`sekiro_coop.ini`)

```ini
[network]
role=host            ; host | client | disabled
local_port=27050     ; client: 0 = any
remote_host=127.0.0.1 ; client only
remote_port=27050    ; client only
; display_name=Wolf  ; optional; defaults to Steam persona name

[gameplay]
mode=coop            ; coop | pvp (controlled by host)
enemy_sync=true      ; shared host-authoritative enemy HP, posture & kills
enemy_position_sync=true ; drift-gated smooth enemy position & yaw sync
enemy_ai_sync=false  ; experimental native NetAI handover (off by default)
allow_partner_warp=true ; safe regroup warp in Co-op (always off in PvP)
```

Two instances on one PC: start `sekiro.exe` twice with `role=host`; the second instance cannot
bind port 27050 and automatically joins the first as client on `127.0.0.1`.

## Controls in Game

- **`Insert`**: Open/close the Co-op menu (rules, Warp to Partner, pings, display name, Save to INI, lobbies, diagnostics).
- **`F9`**: Show/hide the compact Co-op HUD.
- **Diagnostics**: Click **Write diagnostics** in the menu, or write any new value into
  `sekiro_coop_diag.trigger` beside the DLL; each game writes `sekiro_coop_diag_<pid>.json`.
- **Crash reports**: Written to `sekiro_coop_crash.log` and `sekiro_coop_crash.dmp` beside the DLL.

## Uninstall

Delete the four files and restore any backed-up `dinput8.dll`. The executable, saves, and
registry are never modified.
