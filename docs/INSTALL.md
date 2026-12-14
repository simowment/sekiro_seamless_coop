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
- **World Progress & Boss Sync (Current Area, Host-Authoritative)**: When paired in the same
  area with `world_flag_sync=true`, the host replicates unlocked Sculptor's Idols, doors/shortcuts/
  map interactions, cleared area encounters, and same-area boss victories to the client via
  Sekiro's guarded native `SetEventFlag` (`0x6C4520`), while keeping story branches and personal
  treasure pickups on each player's own save. Active boss fights display a live Boss Co-op banner
  on the `F9` HUD (`[BOSS SYNCED]` or `[ENTER ARENA TO SYNC]`), and session events (`0x8A`) sync
  Sculptor's Idol rests and notify in-place resurrection vs. true death.
- **Real-Time Loot & Quest Item Sharing (`0x8B`)**: Newly picked-up unique `ItemLotParam` rewards
  are broadcast cross-area and awarded natively via `MapItemMan::AwardItemLot` (`0x918810`)—even
  after loading screens or cutscenes—only if the peer has not already collected that lot.
- **Follow-Host Sculptor's Idol Travel (`0x8C`)**: When the host travels via a Sculptor's Idol,
  the client follows automatically (`follow_host_warp=true`) or on demand via **`[F8]`** / the
  `[Insert]` menu.
- **Native Player Projectile Sync (`0x8D`)**: Shurikens and prosthetic projectiles spawn natively
  as `BulletIns` owned by the partner avatar (full damage, guard, and deflect support).
- **Hideable FromSoftware-Style Top-Left HUD & Skin Toggle**: Toggle the sleek borderless
  FromSoftware-style partner HP/posture bar in the top-left, hide the entire HUD anytime with
  **`[F9]`** (`[ui] show_hud`), and switch your partner live between **Real Wolf skin** and
  **White Phantom glow** (`[ui] phantom_appearance`).
- **GitHub Releases Auto-Updater**: Checks `simowment/sekiro_seamless_coop` Releases in the
  background, verifies SHA-256 checksums (`SHA256SUMS.txt`) and x64 PE headers, stages updates
  as `*.pending`, and applies them atomically on next launch without overwriting `sekiro_coop.ini`.
- **Runtime Mode Switch**: The host can switch between **Co-op** and **PvP** at any time from the
  `[Insert]` menu; rules are synced automatically to the client every 2 s (`0x81`). Click
  **Save to INI** to persist mode, rules, UI preferences, and display name to `sekiro_coop.ini`.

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
world_flag_sync=true ; host->client current-area doors, idols, encounters & area bosses
item_share=true      ; real-time Co-op ItemLot loot & quest item sharing (cross-area)
follow_host_warp=true ; auto-follow host Sculptor's Idol fast-travel (false = manual [F8])
projectile_sync=true ; native player projectile / prosthetic bullet sync

[ui]
show_hud=true           ; show/hide top-left HUD overlay ([F9])
fromsoft_party_hud=true ; borderless FromSoftware-style top-left partner HP & posture bar
show_status_strip=false ; always show technical status strip above partner bar
phantom_appearance=false ; false = real Wolf skin, true = white phantom glow

[updater]
auto_update=true        ; check GitHub Releases on startup
auto_download=true      ; stage SHA-256 verified updates for next launch
```

Two instances on one PC: start `sekiro.exe` twice with `role=host`; the second instance cannot
bind port 27050 and automatically joins the first as client on `127.0.0.1`.

## Controls in Game

- **`Insert`**: Open/close the Co-op menu (rules, HUD & skin toggles, auto-updater, Warp to Partner, pings, display name, Save to INI, lobbies, diagnostics).
- **`F8`**: Manually follow the host's last Sculptor's Idol travel (when `follow_host_warp=false`).
- **`F9`**: Show/hide the top-left Co-op HUD.
- **Diagnostics**: Click **Write diagnostics** in the menu, or write any new value into
  `sekiro_coop_diag.trigger` beside the DLL; each game writes `sekiro_coop_diag_<pid>.json`.
- **Crash reports**: Written to `sekiro_coop_crash.log` and `sekiro_coop_crash.dmp` beside the DLL.

## Uninstall

Delete the four files and restore any backed-up `dinput8.dll`. The executable, saves, and
registry are never modified.
