# Data Handling Policy

Status: Phase 0 baseline

This policy applies to source development, authorized reference analysis,
runtime testing, diagnostics, and release packaging for Sekiro Seamless Co-op.
It is designed to keep private inputs out of source control and to preserve the
clean-room boundary described in the master plan.

## Data classes

### Commit-safe project material

The following may be committed after ordinary review:

- Independently written project source, tests, build scripts, and documentation.
- Public API documentation, dependency licenses, and public source links.
- Empty templates and directory placeholders that contain no private evidence.
- Sanitized behavioral contracts, uncertainty notes, and aggregate test results
  that do not reproduce proprietary implementation text or personal data.
- Sanitized fingerprints or compatibility metadata approved for publication.

Commit-safe does not mean automatically publishable. Every generated report and
fixture still requires a privacy, license, and provenance review.

### Private local material

Keep the following uncommitted and access-controlled:

- Reference-mod archives, DLLs, fonts, bundled assets, and other original files.
- Completed permission records, message exports, screenshots, contact details,
  and any proof of authorization.
- Ghidra projects, decompiler output, debugger databases, memory dumps, raw
  call traces, and unreviewed reverse-engineering notes.
- Game executables and other game-owned files.
- Player saves, save backups, progression journals, and restore-test artifacts.
- Packet captures, raw verbose logs, crash dumps, symbols, and session summaries
  containing peer addresses, local paths, identifiers, or process data.
- Session passwords, reconnect tokens, encryption keys, invitation secrets, and
  private Steamworks material.

Private reference inputs belong under `reference/authorized/`. Ghidra,
x64dbg, and raw capture material belongs under the ignored analysis paths
defined by `.gitignore`. Saves and backups must remain outside the repository.

### Prohibited project material

Do not place any of the following in source control, build artifacts intended
for distribution, issue attachments, or public logs:

- Game files or redistributable components not licensed for redistribution.
- Reference-mod binaries or copied proprietary source/decompiler output.
- Private Steamworks configuration or materials.
- Authentication secrets or unredacted permission/contact evidence.
- A player's live save, crash dump, or raw diagnostic bundle.

## Authorization and intake

Authorized reference analysis requires all of the following before analysis:

1. The exact artifact and release/source information.
2. Authentic permission evidence from the author or relevant rights holder,
   with enough scope to cover the intended static or dynamic work.
3. A completed private permission record that points to the raw evidence.
4. SHA-256 fingerprints captured before the artifact is modified or opened in
   analysis tooling.

`reference/PERMISSION_RECORD_TEMPLATE.md` is only a blank checklist. It cannot
grant permission, and missing evidence must never be invented, inferred, or
backfilled with placeholder statements. If permission is absent, ambiguous,
revoked, or does not match the artifact, stop binary analysis and record the
status as insufficient.

Keep the original artifact read-only where practical. Perform analysis on a
private working copy and retain the original SHA-256 as the identity anchor.

## Provenance and clean-room records

Every reverse-engineered claim must record:

- Input SHA-256 and release version.
- Source type, such as static xref, debugger observation, or packet capture.
- Module-relative RVA or other reproducible context, never a transient process
  address as the sole identifier.
- Confidence: hypothesis, observed, or verified.
- Supported game version and the independent interface consuming the fact.

Behavioral facts may inform independently designed interfaces. Decompiled
pseudocode, copied constants without provenance, proprietary implementation
text, and reconstructed source must not enter distributable code. When origin
is uncertain, quarantine the material and require clean-room review before use.

## Logs, captures, and crash artifacts

Structured diagnostics should collect only what a test or support workflow
needs. Required observability can include build/protocol version, executable
fingerprint, pseudonymous session/peer IDs, monotonic timestamps, state-machine
transitions, queue depth, network statistics, entity ownership, and progression
transaction IDs.

Redact or omit:

- Passwords, reconnect tokens, keys, invitation secrets, and authorization
  headers in every build configuration.
- Public IP addresses and stable account/platform identifiers from shared
  reports unless the affected person explicitly approves disclosure.
- Usernames and unnecessary portions of local filesystem paths.
- Packet payloads containing chat, configuration secrets, or player data.
- Memory regions unrelated to the crash investigation.

Use random test identifiers rather than real account names where possible.
Keep raw protocol traces and dumps private; publish only the smallest sanitized
reproduction needed. Separate user-facing logs from verbose developer traces.

## Saves and progression data

Use a disposable test save and follow `docs/TEST_SAVE_BACKUP.md`. Save files,
backups, restore drills, and malformed/fault-injection fixtures derived from a
real save remain private and outside the repository. Synthetic fixtures may be
committed only after confirming that they contain no game-owned or player data.

The runtime must back up and verify a save before the first co-op session. Until
the progression overlay and journal have passed fault tests, testing must not be
performed on a valued personal save.

## Storage, access, and retention

- Give private material only to team members whose work requires it and whose
  authorization scope covers that access.
- Do not upload private inputs to public malware scanners, paste sites, issue
  trackers, or third-party analysis services.
- Encrypt private archives at rest when they leave the local test machine and
  transfer them only through an approved private channel.
- Retain raw logs, packet captures, dumps, and test saves only as long as needed
  for the documented investigation. Delete redundant copies after verification.
- If permission is revoked or scope changes, stop affected analysis, quarantine
  the inputs and derived private work, and obtain direction before further use.

## Review before commit or release

Before committing a generated file or packaging a release, verify:

- The file has a documented source and independent-project purpose.
- No ignored/private path was force-added.
- No game/reference binary, save, dump, symbol file, raw capture, or permission
  evidence is present.
- Logs and reports redact secrets, personal identifiers, addresses, and private
  paths.
- Source contains no copied decompiler output or proprietary implementation
  text.
- Dependencies have approved licenses and pinned versions.
- Release checksums and third-party notices describe only distributable files.

If private data is accidentally committed or published, stop distribution,
notify the project lead, remove the artifact from current history and release
archives, rotate exposed secrets, and reassess whether the affected material
can still be used. Do not conceal the incident by silently editing a report.
