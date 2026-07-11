# Threat Model

Status: Phase 0 baseline

This document defines the security and safety requirements for development of
Sekiro Seamless Co-op. It records required controls; it does not claim that the
current prototype already implements them. Revisit it at every phase gate and
whenever the protocol, loader, save policy, or supported game build changes.

## Scope and assumptions

The initial product is a two-player Windows x64 mod for consenting users with
legally owned Steam copies of Sekiro. One peer is host authority and one is a
guest. Development builds must remain isolated from unsuspecting vanilla
players.

The operating system, game installation, and local user account are assumed to
be uncompromised. Defending against a malicious local administrator, a modified
kernel, or physical access to an unlocked machine is out of scope. A remote
peer, every network packet, every downloaded dependency, and every file parsed
by the launcher or runtime are untrusted.

Raw UDP is permitted only as a controlled laboratory transport. It is not a
production security boundary. Production transport must provide authenticated
encryption through a maintained library; the project will not invent its own
cryptography.

## Assets to protect

- Player saves, backups, progression journals, and rollback points.
- Game process integrity and predictable hook installation and removal.
- Session passwords, reconnect tokens, peer addresses, and other connection
  metadata.
- Reference-mod binaries, permission evidence, reverse-engineering databases,
  and proprietary observations.
- Build inputs, release archives, checksums, symbols, and dependency licenses.
- Logs and crash artifacts, which can contain paths, identifiers, addresses, or
  fragments of process memory.

The primary safety outcomes are no silent save corruption, no uncertain patch
against an unsupported executable, no acceptance of unauthorized authoritative
state, and no accidental redistribution of game or reference-mod material.

## Trust boundaries

### Network boundary

The remote peer can send malformed, stale, duplicated, reordered, spoofed, or
excessive traffic. A connected peer is not trusted merely because a handshake
completed.

Required controls:

- Validate message type, encoded length, collection count, numeric range,
  sequence, tick, session, sender, entity ownership, and rate before applying an
  event.
- Reject stale packets and packets for another session or entity owner.
- Cap packet sizes, allocations, queues, entity counts, and work per frame.
- Negotiate protocol major/minor versions and required/optional capabilities.
- Bind short-lived reconnect tokens to the session and peer. Never log a token,
  password, encryption key, or equivalent secret.
- Keep enemy, boss, world, reward, and transition authority on the host. Guest
  messages express intent, not authoritative outcomes.
- Fuzz decoders and exercise loss, latency, jitter, duplication, reordering,
  corruption, outages, and reconnects before an in-game release.

### Game-process boundary

Native hooks and game-memory access can crash the process or corrupt game
state. A game update or conflicting mod can invalidate an otherwise correct
address.

Required controls:

- Fingerprint the executable before patching and fail closed on unsupported or
  modified builds.
- Resolve addresses through validated signatures or typed traversal from a
  validated root; release code must not use unguarded absolute addresses.
- Require the expected signature match count and preserve fixture evidence for
  every supported build.
- Install hooks transactionally, roll back partial installation, and uninstall
  cleanly.
- Apply game-memory commands only on a known-safe game thread or through a
  bounded game-thread queue.
- Keep the bootstrap ABI narrow so the loader can be replaced independently.
- Detect module/file conflicts that threaten save or runtime integrity and emit
  a useful diagnostic before changing state.

### Save and filesystem boundary

Process termination, disk-full conditions, partial writes, malformed journals,
cloud synchronization, and incompatible versions can all diverge a save.

Required controls:

- Create and verify a private backup before the first co-op session.
- Use a session overlay or explicit journal rather than silently writing remote
  world state into a live save.
- Classify writes as host-world, character-local, session-only, or forbidden.
- Use idempotency keys for rewards and commit only at documented safe
  checkpoints.
- Make commit, rollback, migration, and downgrade behavior explicit and test
  interrupted writes, malformed journals, and insufficient disk space.
- Never commit saves, backups, journals containing player data, or crash dumps.

### Reference-analysis boundary

Reference material may establish behavior and independent interface contracts,
but proprietary implementation text must not enter release source.

Required controls:

- Do not begin binary analysis until authentic permission evidence and the exact
  authorized artifact are stored privately and bound together by SHA-256.
- A permission template, a public download, silence, or a project member's
  assertion is not permission evidence.
- Keep binaries, permission evidence, decompiler output, debugger databases,
  and raw captures uncommitted under the private paths defined in
  `docs/DATA_HANDLING.md`.
- Record claims as hypothesis, observed, or verified. Only reproducible,
  independently specified facts may enter release hooks.
- Do not redistribute reference binaries, private Steamworks material, game
  files, or copied decompiler output.

### Build and release boundary

Dependencies and packaging can introduce vulnerable code, license violations,
or private artifacts.

Required controls:

- Pin dependencies and document license, maintenance state, failure behavior,
  binary size, and update strategy before adoption.
- Build and test with supported x64 MSVC tooling as well as development
  toolchains selected by the project.
- Scan release contents, generate checksums and third-party notices, and verify
  that no game files, saves, reference inputs, symbols, secrets, or private
  captures are included.
- Keep symbolized builds private and publish stripped release builds.

## Principal abuse and failure cases

| Threat | Impact | Required response |
| --- | --- | --- |
| Malformed or oversized packet | Crash or resource exhaustion | Reject before allocation or game-memory access; count and rate-limit failures |
| Spoofed, replayed, or stale event | Unauthorized damage, rewards, or state | Authenticate the session; validate token, sequence, sender, tick, and ownership |
| Host/client authority confusion | Divergent combat or progression | Enforce host authority and accept guest intent only |
| Unsupported game build or ambiguous signature | Crash or arbitrary memory modification | Fail closed before hooks and report the fingerprint/mismatch |
| Partial hook install or unsafe-thread access | Crash or corrupted state | Transactional hook rollback and bounded game-thread command queue |
| Interrupted or conflicting save write | Permanent progression loss/divergence | Verified backup, journal/overlay, idempotent checkpoint commit, rollback |
| Secret or personal data in logs/dumps | Privacy or session compromise | Redact by construction; keep raw diagnostics private and minimize retention |
| Reference implementation copied into source | Legal/clean-room breach | Quarantine the change, remove derived text, and repeat independent design review |
| Private artifact included in a release | Unauthorized redistribution | Block packaging, remove artifact, rotate exposed secrets, and re-audit archive |
| Development build contacts vanilla users | Unconsented interaction | Isolate test environments and require explicit compatible-mod negotiation |

## Verification gates

Security claims require evidence. At minimum:

- Protocol unit tests cover serialization, ranges, sequence arithmetic, session
  binding, ownership, allocation limits, and version mismatch.
- Fuzzers cover every network decoder and file parser.
- Integration tests cover abrupt disconnect, reconnect, corrupted streams, and
  incompatible peers.
- Offline game tests cover fingerprint refusal, signature uniqueness, hook
  install/uninstall, and repeated lifecycle handling.
- Save fault tests cover interrupted writes, disk-full behavior, malformed
  journals, downgrade, backup verification, and restore.
- Release review checks package contents, checksums, notices, diagnostic
  redaction, and every definition-of-done requirement.

Any severity-one issue or unresolved possibility of silent save corruption
blocks release.
