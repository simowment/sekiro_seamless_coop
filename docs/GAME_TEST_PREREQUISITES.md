# First In-Game Test Prerequisites

Status: **installed build fingerprinted; read-only transform transmission verified**

Last audited: 2026-07-13

This checklist defines the narrow path from offline development to the first
safe Sekiro process test. The first test is a no-op lifecycle check, not remote
avatar, combat, progression, or save integration.

## Current machine evidence

The installed executable has now been inventoried privately through
`tools/sekiro_probe.ps1`:

- File/product version: `1.6.0.0`.
- SHA-256: `23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`.
- File size: `68,005,448` bytes.
- PE machine: AMD64; image size: `70,066,176` bytes.
- The packaged `dinput8.dll` and `sekiro_coop_prototype.dll` were both observed
  loaded from the game directory in a live `sekiro.exe` process. The runtime was
  configured with `role=disabled`, so this was a no-network, no-game-memory load.
- With the reviewed manifest installed, a bounded live `role=host` check bound
  UDP port 27050 in the supported process. The process then closed cleanly and
  the INI was restored to `role=disabled`.
- The guarded production reader and an independent read-only process probe
  reported the same local transform through the network observer:
  `x=-92.9540`, `y=28.0177`, `z=262.1480`, `yaw=0.661822`. The game then closed
  cleanly and the INI was restored to `role=disabled`.

A private unclassified 108-module live baseline and a byte-verified save backup
now exist. A pristine pre-loader inventory, title/in-world classification, and
full restore drill remain open.

## Required sequence after legal installation

### 1. Preserve a pristine executable baseline

Install Sekiro through Steam, then stop before copying any mod or loader file
into the game directory.

Record privately:

- Canonical `sekiro.exe` path.
- SHA-256 and byte size.
- File and product version.
- PE machine, timestamp, `SizeOfImage`, entry-point RVA, and section layout.
- Authenticode state.
- Steam app manifest build identifier when available.
- A filename/size/hash inventory of the clean game root.

Run the repository inventory tool against the executable only after confirming
that its output path is private or contains publishable metadata. Do not commit
the executable or any other game file.

### 2. Establish an unmodified runtime baseline

Launch the game intentionally through Steam without a loader. Record only the
minimum evidence needed for compatibility work:

- Successful title-screen entry and clean exit.
- Module names and hashes at title screen; repeat in-world later.
- Launch command behavior and working directory.
- Crash/log locations created by vanilla execution.

Do not attach a debugger, inject a DLL, probe online services, or alter game
memory during this baseline.

### 3. Create and prove a disposable save restore point

Create a test profile that can be discarded. Identify the active
`%APPDATA%\Sekiro\<profile-id>\S0000.sl2` path without publishing the numeric
account/profile identifier.

Follow `docs/TEST_SAVE_BACKUP.md` completely:

- Close the game and verify no writer remains.
- Copy the save outside the repository.
- Record and verify source/backup SHA-256 and sizes.
- Disable or explicitly control cloud synchronization.
- Perform one restore drill and verify the expected checkpoint/profile.

No hook or progression experiment may use a valued personal save.

### 4. Approve the loader and compatibility boundary

Evaluate maintained loader options separately from the co-op runtime. Before
loading anything:

- Record loader source, exact version/commit, license, and binary hashes.
- Confirm x64 compatibility with the fingerprinted game build.
- Keep the loader/runtime boundary limited to the C ABI in `mod/runtime_abi.hpp`.
- Create a version manifest entry for the exact executable fingerprint.
- Prove that a modified or unknown executable is rejected before a hook or game
  memory write.
- Use only independently implemented code; never place Yui's DLL in the new
  runtime path.

### 5. Failed forwarding canary and current write gate

The initial no-op gate is complete. A later provisional forwarding detour
installed successfully at title, but Sekiro crashed when the test entered the
world. No callback telemetry or crash dump was captured, so the exact fault is
unknown. The detour and MinHook dependency were removed rather than retained
behind an option. Active host/client roles now use only the guarded read-only
reader and network session; the disabled role remains inert.

No remote avatar, spawn call, game-memory write, game-thread hook, or mailbox is
currently implemented or authorized. Before any future hook, recover the full
target ABI and return contract offline and pass a new bounded canary. Before
that, complete a separately authorized reader-only title-to-world stability run.

Test this matrix at least once before any game-memory write:

- Launch to title and exit.
- Start/load the disposable profile, return to title, and exit.
- Normal process close and launcher close.
- Unsupported/modified executable refusal.
- Missing/corrupt manifest refusal.
- Repeated initialization request and orderly shutdown in the integration harness.

## Offline prerequisites already available

- MinGW and MSVC x64 warning-as-error builds.
- Stable runtime C ABI and lifecycle smoke test.
- Input SHA-256/PE inventory tool.
- Masked signature scanner with exact-match-count refusal on synthetic fixtures.
- Protocol/session/fault/interpolation tests that do not touch game state.
- Private save procedures and documented data-handling/security scope.

These checks reduce risk but do not prove a future game-write path. That gate
remains closed until the native lifecycle and a complete game-thread call
contract are captured and independently validated.
