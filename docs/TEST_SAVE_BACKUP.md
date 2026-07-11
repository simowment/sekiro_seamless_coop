# Private Test-Save Backup and Restore Procedure

Status: Phase 0 baseline

Use this procedure only with a legally owned PC copy of Sekiro and a disposable
test profile. Saves, backups, manifests containing player paths, and restore
artifacts are private and must remain outside this repository.

This manual procedure is the minimum development safeguard. It does not replace
the automatic backup verifier, session overlay, journal, or rollback tooling
required for release.

## Prepare the test profile

1. Create or select a save that can be discarded. Never use a valued personal
   campaign for early runtime, hook, progression, or fault-injection testing.
2. Record the Windows user, Steam account/test identity, game build fingerprint,
   mod build, save slot, and current checkpoint without publishing account IDs.
3. Locate the actual save directory for that account. A typical Steam install
   uses `%APPDATA%\Sekiro\<account-id>\`, but verify the active file by observing
   a controlled save timestamp rather than assuming a path.
4. Disable or pause cloud synchronization for the isolated test profile while
   performing restore and interruption tests. Cloud conflict resolution must
   not overwrite a known local restore point.
5. Keep development networking isolated from vanilla players and use only a
   consenting peer running a compatible development build.

## Create a verified baseline

1. Exit to the title screen normally, then close Sekiro and its launcher.
2. Confirm that no Sekiro process remains. Never copy or replace a save while
   the game can still write it.
3. Create a timestamped backup directory outside the repository, for example
   `%USERPROFILE%\SekiroCoopTestBackups\<profile>\<UTC-timestamp>\`.
4. Copy every file required by the selected profile into that directory. Do not
   move or rename the live file during backup creation.
5. Record for each copied file:
   - Original absolute path.
   - Backup relative path.
   - Byte size.
   - SHA-256.
   - UTC copy time.
6. Record the game executable SHA-256, PE timestamp/image size when available,
   mod build, test scenario, checkpoint, and whether cloud sync was disabled.
7. Recompute SHA-256 from the backup copy and compare it with the live source.
   A directory existing is not proof of a valid backup.
8. Mark the backup `verified` only when every expected file exists and every
   size and hash comparison passes. Otherwise create a new backup before tests.

Create a new verified backup before the first co-op session, before a change to
save/progression code, and before every destructive or interruption test.

## Prove that restore works

Perform one restore drill before relying on a new test profile:

1. Close the game and confirm the process has exited.
2. Make a separate verified snapshot of the current live save so the drill can
   itself be reversed.
3. Select a known backup and verify its manifest again before copying.
4. Copy the chosen backup to a temporary file in the live save directory.
5. Verify the temporary file's size and SHA-256 against the backup manifest.
6. Replace the intended disposable live save only after verification. Do not
   delete unrelated account or slot data.
7. Hash the restored live file and require an exact match with the manifest.
8. Launch the game in the isolated test configuration and verify the expected
   character, checkpoint, inventory baseline, and progression state.
9. Exit normally and record whether the drill passed. If the game rewrites the
   save on load, preserve both pre-load and post-load hashes in the private test
   record.

A backup is not approved for campaign testing until a restore drill succeeds.

## Pre-session checklist

Before each co-op test, confirm:

- Both peers have the intended executable and mod fingerprints.
- The selected test saves are disposable and their latest backups are verified.
- Sufficient free space exists for a backup, journal, logs, and crash artifacts.
- Cloud sync remains in the documented test state.
- The scenario's expected host-world, character-local, session-only, and
  forbidden outcomes are written down.
- Test identifiers and logs contain no passwords or reconnect tokens.
- A rollback point and the person responsible for restore are identified.

Abort the session if backup verification fails or the active save cannot be
identified unambiguously.

## Restore after failure

1. Stop the mod, game, launcher, and any process that can touch the save.
2. Preserve the failed live save as a separate private incident artifact if
   investigation is required; do not overwrite the only evidence.
3. Record the failure time, scenario, last progression transaction/checkpoint,
   game/mod fingerprints, and relevant sanitized log identifiers.
4. Choose the newest verified backup from before the failed operation.
5. Repeat the copy-to-temporary, hash verification, replacement, and live-hash
   verification steps from the restore drill.
6. Launch in isolation and verify the documented baseline. Do not reconnect the
   peer until both saves have been independently checked.

If hashes do not match, the backup set is incomplete, or the restored state is
unexpected, stop testing. Preserve the artifacts privately and investigate
before attempting another write.

## Required fault tests for later tooling

Automatic backup, journal, and restore tooling must eventually cover:

- Process termination before, during, and after a journal/commit operation.
- Insufficient disk space and denied writes.
- Missing, truncated, malformed, or checksum-mismatched backup/journal files.
- Duplicate reward/application attempts and replayed idempotency keys.
- Upgrade, downgrade, and unsupported journal/schema versions.
- Cloud conflict or an external modification detected between backup and commit.
- Alternating and simultaneous player death, transition interruption, host
  crash, guest crash, and reconnect after a reward or checkpoint.

Every automated commit must remain explainable from its journal, and every
failure path must either leave the original intact or produce a verified,
user-visible rollback option.

## Private backup record template

Store this record beside the private backup, not in Git:

```text
Backup ID:
Created UTC:
Created by:
Test profile alias:
Live source path:
Backup path:
Game SHA-256 / PE metadata:
Mod build and protocol version:
Checkpoint / scenario baseline:
Cloud-sync state:
Files (path, size, SHA-256):
Verification result:
Restore-drill date and result:
Notes / restrictions:
```
