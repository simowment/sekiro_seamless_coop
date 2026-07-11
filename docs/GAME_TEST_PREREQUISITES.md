# First In-Game Test Prerequisites

Status: **blocked - Sekiro is not installed on this development machine**

Last audited: 2026-07-11

This checklist defines the narrow path from offline development to the first
safe Sekiro process test. The first test is a no-op lifecycle check, not remote
avatar, combat, progression, or save integration.

## Current machine evidence

Steam is installed and two Steam libraries are registered, but Steam App
`814380` is absent from registry metadata, library manifests, and standard game
paths. No `sekiro.exe`, Sekiro game directory, `%APPDATA%\Sekiro` profile, or
game-adjacent loader configuration was found.

Consequently, the following evidence does not exist yet:

- Executable SHA-256, product/file version, PE timestamp, image size, and file
  size.
- A clean game-directory inventory before adding a loader.
- Title-screen and in-world module baselines.
- A disposable save and verified backup/restore round trip.
- Any proof that a loader can start the placeholder runtime on this build.

No game, loader, or reference DLL was launched during the audit.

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
- Keep the loader/runtime boundary limited to the C ABI in `mod/mod_runtime.hpp`.
- Create a version manifest entry for the exact executable fingerprint.
- Prove that a modified or unknown executable is rejected before a hook or game
  memory write.
- Use only independently implemented code; never place Yui's DLL in the new
  runtime path.

### 5. Run the no-op lifecycle test

The first loaded runtime may only initialize diagnostics, report the executable
fingerprint/compatibility result, receive safe lifecycle ticks, and shut down.
It must not install gameplay hooks, scan uncertain signatures, create an avatar,
open a network session, or read/write a save.

Test this matrix at least 50 times before adding a frame hook:

- Launch to title and exit.
- Start/load the disposable profile, return to title, and exit.
- Normal process close and launcher close.
- Unsupported/modified executable refusal.
- Missing/corrupt manifest refusal.
- Repeated initialization request and orderly shutdown.

Each cycle must show one initialization, one shutdown, no orphan worker, no
crash, and no game/save file change outside expected vanilla behavior.

## Offline prerequisites already available

- MinGW and MSVC x64 warning-as-error builds.
- Stable placeholder runtime C ABI and lifecycle smoke test.
- Input SHA-256/PE inventory tool.
- Masked signature scanner with exact-match-count refusal on synthetic fixtures.
- Protocol/session/fault/interpolation tests that do not touch game state.
- Data-handling, threat-model, and private save procedures.

These reduce risk but do not constitute compatibility evidence for any Sekiro
build. The game-dependent gate remains closed until every required artifact
above is captured from a legal installation.
