# Sekiro Seamless Co-op Master Plan

Version: 0.1
Date: 2026-07-11
Status: Active

## 1. Objective

Create a stable, persistent two-player co-op mod for Sekiro: Shadows Die Twice
on Windows. Players should host or join a private session, remain connected
through ordinary deaths and area transitions, fight enemies and bosses
together, and leave with predictable save and progression outcomes.

This is a full runtime modification, not a cosmetic file replacement. Success
requires a native bootstrap, version-aware game adapter, production networking,
remote player representation, host-authoritative combat and world state,
progression policy, user-facing session controls, and broad in-game testing.

## 2. Definition of done

The project is complete only when all of these are demonstrated on supported
Sekiro builds:

1. A clean installer or files to drop in game files starts an isolated co-op profile without
   replacing game-owned files permanently.
2. two players can host and join a private session.
3. Both players see smooth movement, traversal, animation, attacks, damage,
   posture, deathblows, and resurrection for the other player.
4. Common enemies use one authoritative outcome and do
   not duplicate rewards or enter contradictory phases.
5. Idols, doors, scripted transitions, cutscenes, warps, deaths, and reconnects
   have documented deterministic behavior.
6. Progression and inventory rules cannot silently corrupt either save. Recovery
   from interrupted writes is tested.
7. A two-hour campaign soak test and a repeated boss/transition scenario suite
   complete without crash, permanent desync, or save divergence.
8. Unsupported executable builds fail closed with a useful diagnostic instead
   of applying uncertain hooks.
9. The release contains source and licenses for redistributable components but
   no game files, private Steamworks material, or reference-mod binaries.
10. Installation, uninstall, compatibility, logs, known limitations, and bug
    reporting are documented.

Passing a packet demo or spawning a second model is not completion.

## 3. Product scope

### Initial release

- Windows x64, current Steam build of Sekiro.
- Two players: one host authority and one guest.
- Private invite or direct-IP/LAN session.
- Persistent connection through player death and resurrection.
- Shared enemy and boss combat.
- Synchronized area transitions and idols for a curated campaign route.
- Session-local progression overlay with an explicit save policy.
- English UI and logs.

### Later releases

- More than two players.
- Public matchmaking and invasions.
- Non-Steam storefronts.
- Full compatibility with arbitrary regulation/param mods.
- Cross-platform support.

These are deferred until the two-player campaign is reliable.

### Active pet-project profile

The current development target is a private two-player pet project between
trusted peers over loopback, LAN, or manual direct IP. Passwords, certificates,
public matchmaking, Steam invites, hostile-peer hardening, ICE, and relays are
deferred. GameNetworkingSockets may provide basic encrypted direct-IP transport
without claiming authenticated peer identity.

This scope reduction does not relax crash/save reliability: exact executable
matching, bounded parsing, transactional hooks, known-thread memory access,
clean DLL lifecycle, and disposable backed-up saves remain required before
real-game mutation tests.

## 4. Non-negotiable engineering rules

- Host authority decides enemy AI, damage, posture breaks, boss phases, world
  flags, rewards, and transitions.
- Clients send intent and local-player state, not authoritative enemy outcomes.
- Network data is untrusted. Validate type, length, range, sequence, entity,
  session, and rate before touching game memory.
- All addresses are found by validated signatures or typed traversal from a
  validated root. No release code relies on a bare absolute address.
- Hooks install transactionally and uninstall cleanly.
- Game-memory writes and engine calls occur only on a known-safe game thread or
  through a queued command applied there. A read-only observational prototype
  may copy memory through `ReadProcessMemory` off-thread only when every pointer
  read is bounded, the final snapshot is contiguous, object identity is checked
  before and after the copy, and any failure produces no sample.
- Unsupported versions disable the runtime before patching.
- Save writes use an explicit transaction or session overlay and are backed up
  before the first co-op session.
- Reproducible evidence is kept for every reverse-engineered contract.
- Development builds never connect to unsuspecting vanilla players.

## 5. Proposed architecture

### Components

Launcher:

- Finds Sekiro, verifies executable fingerprint, chooses profile, and starts the
  game with the bootstrap.
- Keeps vanilla launch untouched.

Bootstrap:

- Minimal injected module.
- Initializes logging and crash diagnostics.
- Loads the version manifest and runtime.
- Exposes a stable C ABI so the loader can change.

Game adapter:

- Version-specific signatures, types, hooks, and safe game-thread commands.
- Reads local player state and creates or updates the remote representation.
- Converts raw game events into stable domain events.

Simulation bridge:

- Owns entity IDs, snapshots, interpolation, reconciliation, ownership, and
  transition barriers.
- Contains no hard-coded Sekiro addresses.

Session:

- Host/join lifecycle, authentication, reconnect token, capabilities, version
  negotiation, heartbeat, time synchronization, and peer timeout.

Transport:

- Interface with loopback, raw UDP test, and GameNetworkingSockets backends.
- Reliable and unreliable message channels.

Progression:

- Session overlay, flag policy, reward deduplication, checkpoint snapshots,
  commit/rollback, and save backup verification.

UI:

- Small in-game panel for host, join, invite, password, peer status, latency,
  leave, and fatal compatibility errors.

Diagnostics:

- Structured logs, rotating files, protocol trace with secrets redacted, crash
  dump metadata, executable fingerprint, and session summary.

### Target source layout

    sekiro_seamless_coop/
      CMakeLists.txt
      cmake/
      launcher/
      bootstrap/
      runtime/
        game/
        hooks/
        simulation/
        progression/
        ui/
      network/
        protocol/
        transport/
        session/
      shared/
      tests/
        unit/
        protocol/
        integration/
        net_sim/
        fixtures/
      tools/
        fingerprint/
        signature_scan/
        packet_inspect/
      analysis/
        notes/
        signatures/
        scripts/
      docs/
      reference/
      third_party/

## 6. Network model

### Authority

- Host: enemies, bosses, world flags, scripted events, rewards, transition
  barriers, and canonical session clock.
- Each player: immediate movement input and prediction for their own character.
- Guest reports attacks and interactions as intent. Host validates and emits
  authoritative results.

### Message delivery

Unreliable latest-state traffic (sequence-filtered by `CoopSession`):

- Player transform, velocity, facing, locomotion state, aim, and short-lived
  effects.
- Enemy snapshots where host simulation already provides eventual correction.

Reliable ordered:

- Join/capability negotiation.
- Spawn and despawn.
- Damage, posture break, deathblow, resurrection, and death.
- World flags, interactions, boss phase transitions, rewards, and warps.
- Checkpoint and progression commit decisions.

### Baseline rates

- Local player snapshots: 30 Hz.
- Active enemy snapshots: 10 to 15 Hz, interest managed.
- Heartbeat and clock sample: 2 Hz.
- Full recovery snapshot: every 1 to 2 seconds and on join/reconnect.
- Render interpolation buffer: start at 100 ms and tune from measured jitter.

Rates are budgets, not constants. Profiling decides final values.

### Protocol requirements

- Fixed magic, protocol major/minor, message type, payload length, session ID,
  sender ID, sequence, tick, and flags.
- Explicit endian and fixed-width fields.
- Schema evolution with required/optional capability bits.
- Maximum packet and collection sizes before allocation.
- Quantized coordinates only after measured precision tests.
- Fuzzed decoders with no direct pointer serialization.
- Reconnect uses a short-lived random token bound to the session and peer.
- Production transport encryption; no custom cryptography.

## 7. Phase roadmap

### Phase 0: Workspace, provenance, and reproducibility

Goal:
Make every later result attributable and repeatable.

Work:

- Hash the original archive, DLLs, Sekiro executable, and loader inputs.
- Establish source control, issue labels, build presets, formatting, tests, and
  an artifact naming convention.
- Define clean-room notes: behavioral facts may inform interfaces; proprietary
  implementation text does not enter release source.
- Create a private test-save backup procedure.

Deliverables:

- SHA-256 manifest tool and baseline manifest.
- Repository skeleton and CI build.
- Threat model and data-handling policy.

Gate:
Inputs are hashed and a clean checkout builds a placeholder runtime.

### Phase 1: Reference analysis

Goal:
Recover useful contracts from Sekiro Online without inheriting its bugs or code.

Static work:

- Parse PE headers, architecture, timestamp, sections, imports, exports, TLS,
  resources, signatures, compiler/runtime clues, and bundled dependencies.
- Extract strings and classify UI, item IDs, log messages, Steam calls, packet
  labels, config keys, and fatal errors.
- Build Ghidra projects keyed by SHA-256.
- Identify initialization, loader entry, hook creation, signature scanning,
  network send/receive, player construction, event dispatch, and teardown.
- Rename and type functions only when evidence supports the claim.

Dynamic work, after the game is installed:

- Trace module load and initialization.
- Set breakpoints around network and hook APIs.
- Capture host, join, movement, attack, death, leave, and area-change sessions.
- Correlate packets with game events and static functions.
- Reproduce known crash/deathblow issues where safe.

Deliverables:

- Module map, import/export report, strings catalog, call graph, packet/event
  observations, hook inventory, item/action mapping, and uncertainty log.

Gate:
At least initialization, session lifecycle, player update, and teardown paths
are understood well enough to specify independent interfaces.

### Phase 2: Game-independent vertical slice

Goal:
Prove the architecture with two local processes before touching Sekiro.

Work:

- Migrate and harden the existing packet/UDP prototype.
- Define only demonstrated boundaries: transport, clock, logging, and random sources. Add game/save interfaces only when multiple real implementations require polymorphism.
- Add loopback and fault-injection transports.
- Implement handshake, version negotiation, host/join, heartbeat, timeout,
  reconnect, player snapshots, interpolation, and clean leave.
- Keep one lab-only deterministic moving transform for timing and transport
  evidence. Do not invent enemy or gameplay behavior before verified Sekiro
  observations define those contracts.
- Add packet-loss, latency, jitter, duplication, reordering, and corruption
  simulation.

Deliverables:

- Console host/client lab.
- Runtime DLL with a stable exported C ABI.
- Protocol specification and packet inspector.
- Unit, decoder fuzz, and two-process integration tests.

Gate:
Two processes exchange state for 30 minutes under 2 percent loss and 100 ms
jitter without crash, unbounded memory, or permanent desync.

### Phase 3: Bootstrap and game-version safety

Goal:
Load a guarded read-only runtime into Sekiro and prove safe lifecycle handling.

Work:

- Compare Mod Engine 2, me3, launcher injection, and dinput8 proxy loading.
- Select the least invasive maintainable bootstrap.
- Detect executable SHA-256, PE timestamp, image size, and stable code hashes.
- Implement masked signature scanning with expected match counts.
- Add guarded hook lifecycle, structured logging, and crash metadata. Design a
  game-write dispatch path only after a verified native lifecycle and concrete
  write use case define its producer, consumer, payload, and teardown contract.
- Verify unload/exit behavior repeatedly.

Deliverables:

- Launcher/bootstrap spike.
- Version manifest format.
- Signature scanner and offline scanner tests.
- Guarded in-game forwarding-canary log.

Gate:
The read-only runtime completes a bounded title-to-world stability run without
crash or unexpected file changes. A modified executable fails closed. Any future
hook requires a separate exact-ABI canary before integration.

### Phase 4: Local player extraction and remote avatar

Goal:
Show one stable remote character in a controlled local two-process session.

**Active plan: Path 1 — Force Online Mode + Dispatch Spawn** (full
architectural sketch and 5-phase breakdown live in
[`docs/wiki/spawn.md`](../wiki/spawn.md)). The Path 1 approach forces the
engine's online mode by patching the two single-player gates
(`FUN_141072fe0` and `FUN_1408e47e0`), then enqueues a type-0x32 dispatch
event via `FUN_1408e6b50` with the net-player slot index as the entity ID.
The per-frame update dequeues this event and calls `FUN_140a4c910` to
create a real `c0000` ChrIns with a `NetworkModule` at +0x2038, which we
then hook to drive transform, animation, HP, posture, and inventory from
peer state.

Work:

- Locate world, player manager, local character, transforms, animation state,
  vitality, posture, equipment appearance, and map/area identifiers.
- Discover a safe remote-character construction path. Prefer existing phantom or
  NPC machinery over manual allocation. **For Option A this means
  traversing the dispatch queue + NetPlayerMemoryManager path, not writing
  raw bytes over an empty `ChrIns` slot.**
- Assign stable network entity IDs separate from game pointers.
- Implement spawn, despawn, interpolation, teleport correction, animation
  mapping, equipment appearance, and culling behavior.
- Prevent remote avatar input, camera ownership, save writes, and local-only
  scripts.

Deliverables:

- GameAdapter v1.
- Remote avatar visible and moving in one test area.
- Transform and animation capture traces.
- **Option A sub-phases landing from this Phase 4 work — see
  [`docs/wiki/spawn.md`](../wiki/spawn.md) §“Option A” for the per-phase
  test loops and AGENTS.md gate-passing rules.**

Gate:
Thirty-minute traversal test with no leak, invalid animation, pointer reuse bug,
or remote avatar ownership violation.

### Phase 5: Real host/join session

Goal:
Connect two game processes and synchronize both players.

Work:

- Integrate GameNetworkingSockets direct-IP mode.
- Add session password, capability/build negotiation, peer identity, reconnect
  token, and explicit incompatibility errors.
- Exchange map, checkpoint, character, and mod manifest during join.
- Add interest management and remote player recovery snapshots.
- Implement disconnect, timeout, host quit, guest leave, and reconnect UX.

Deliverables:

- Two-machine host/join.
- Connection status UI and logs.
- Protocol compatibility test suite.

Gate:
LAN and internet tests complete across NAT setups available to the team, with no
crash on abrupt process termination or network loss.

### Phase 6: Traversal and interaction synchronization

Goal:
Make ordinary exploration coherent.

Work:

- Synchronize jump, crouch, sprint, grapple start/target/end, ledge and ladder
  interactions, doors, elevators, pickups, idols, and scripted prompts.
- Define host validation for interaction range and current state.
- Add area-transition barriers: ready, freeze, load, spawned, release.
- Implement out-of-bounds and stuck-player recovery.

Deliverables:

- Curated traversal scenario suite.
- Transition state machine and timeout recovery.

Gate:
Both players traverse the initial campaign route repeatedly without persistent
position, interaction, or map divergence.

### Phase 7: Enemy and combat authority

Goal:
Fight ordinary enemies together with one outcome.

Work:

- Map enemy entity lifecycle and stable identifiers.
- Keep AI and navigation on host; guest renders authoritative snapshots.
- Synchronize attack intent, hit validation, vitality, posture, status effects,
  aggro target, stagger, death, loot, and despawn.
- Design latency-tolerant deflect feedback while preserving host authority.
- Deduplicate hit and reward events.
- Add periodic enemy recovery snapshots.

Deliverables:

- Combat event protocol.
- Enemy replication adapter.
- Deterministic combat replay logs.

Gate:
The combat scenario suite passes under simulated 50, 100, and 180 ms RTT with
loss, with no duplicate damage, impossible deathblow, or reward duplication.

### Phase 8: Player death, resurrection, and persistence

Goal:
Stay connected through Sekiro's core death loop.

Work:

- Model downed, resurrecting, dead, checkpoint respawn, spectating, and rejoin
  states explicitly.
- Decide host and guest consequences for unseen aid, dragonrot, currency, and
  consumables.
- Keep session alive while re-creating the avatar after respawn.
- Add checkpoint snapshot and rollback after interrupted transitions.

Deliverables:

- Death/resurrection state machine.
- Save-overlay tests and backup verifier.

Gate:
Repeated alternating and simultaneous deaths do not disconnect the session,
duplicate avatars, or corrupt either save.

### Phase 9: Bosses, scripts, and world progression

Goal:
Complete the campaign's scripted encounters coherently.

Work:

- Inventory bosses and minibosses by arena, phase triggers, cutscenes, fog,
  rewards, and post-defeat flags.
- Build per-encounter adapters only where the generic event model is
  insufficient.
- Synchronize arena entry, boss activation, phase changes, death, rewards, and
  exit.
- Define cutscene policy: host controls start and skip; both peers acknowledge
  completion before release.
- Maintain a world-flag allowlist. Unknown flags are observed but not propagated
  until classified.

Deliverables:

- Encounter manifest.
- Boss scenario tests and flag catalog.
- Campaign route coverage report.

Gate:
Every in-scope boss is defeated repeatedly from fresh snapshots and reconnect
points without softlock, phase divergence, or duplicate progression.

### Phase 10: Progression and save policy

Goal:
Make outcomes understandable and recoverable.

Proposed policy for v1:

- Host owns canonical world progression.
- Guest retains character-local gains explicitly allowed by policy.
- World flags remain in a session overlay while connected.
- On leave, the guest receives a summary and only allowlisted character-local
  changes are committed.
- Backups are automatic and rollback is available from the launcher.

Work:

- Classify flags and inventory operations as host-world, character-local,
  session-only, or forbidden.
- Intercept and journal relevant writes.
- Add idempotency keys to rewards.
- Commit only at safe checkpoints.
- Test interrupted process, disk-full simulation, malformed journal, and
  downgrade behavior.

Deliverables:

- Written progression contract.
- Save journal/overlay.
- Backup, restore, and migration tooling.

Gate:
Automated fault tests and manual campaign tests prove no silent corruption and
every commit is explainable from the journal.

### Phase 11: UX, configuration, and compatibility

Goal:
Make the mod usable without debugging tools.

Work:

- Launcher profile, host/join panel, password, peer list, latency, reconnect,
  leave, and compatibility diagnostics.
- Config schema with versioned migrations.
- Input rebinding and controller support.
- Mod conflict detection by hashes and replacement-file manifest.
- Separate user log from verbose developer trace.
- Accessibility basics: readable scale, no color-only state, keyboard/controller
  navigation.

Deliverables:

- Installer/launcher, in-game UI, config reference, conflict report.

Gate:
A clean user can install, host, join, recover a backup, and uninstall by
following the documented flow.

### Phase 12: Hardening, release, and maintenance

Goal:
Ship a supportable release.

Work:

- Fuzz all network decoders and file parsers.
- Add rate limits, allocation limits, entity ownership checks, and stale packet
  rejection.
- Run long soak, disconnect storm, repeated transition, and save fault tests.
- Scan packaged binaries and generate checksums and third-party notices.
- Produce symbolized internal builds and stripped release builds.
- Define crash-report privacy and redaction.
- Freeze protocol v1 and document compatibility policy.

Deliverables:

- Release candidate, installer archive, checksums, notices, docs, known issues,
  crash triage guide, and rollback package.

Gate:
All release tests pass on clean machines and supported builds. No severity-one
or unresolved save-corruption issue remains.

## 8. Testing program

### Automated layers

Unit:

- Serialization, ranges, sequence arithmetic, interpolation, entity ownership,
  flag policy, journal transactions, signature scanner, and config migration.

Property and fuzz:

- Packet decoder, config parser, manifest parser, save journal, signature
  matching, and captured-event replay.

Integration:

- Two local processes, DLL ABI smoke test, abrupt disconnect, reconnect, version
  mismatch, and corrupted packet streams.

Network simulation:

- RTT: 0, 50, 100, 180, and 300 ms.
- Loss: 0, 1, 2, 5, and 10 percent.
- Jitter: 0 to 100 ms.
- Duplication/reordering bursts and 10-second outage.

Offline game:

- Loader lifecycle, signature uniqueness, hook install/uninstall, remote spawn,
  transition, combat, progression, and save restore.

### Required manual scenario matrix

- New game and existing save.
- Host and guest in same/different checkpoint.
- Join at title, in world, near transition, and after boss activation.
- Graceful leave, cable pull, Wi-Fi change, process kill, host crash.
- Guest death, host death, simultaneous death, resurrection, checkpoint respawn.
- Grapple chains, ladders, elevators, doors, idols, cutscenes, warps.
- Enemy reset, miniboss, multi-phase boss, reward pickup, reconnect after reward.
- 30, 60, and 144 FPS where supported.
- Keyboard/mouse and controller combinations.

### Observability required in every test

- Build and protocol version.
- Executable fingerprint.
- Session and peer IDs with secrets redacted.
- Monotonic timestamp and simulation tick.
- State-machine transitions.
- Reliable message acknowledgements and queue depth.
- RTT, loss, jitter, snapshot age, and correction magnitude.
- Entity spawn/despawn and ownership.
- Progression journal transaction IDs.

## 9. Toolchain

Available now:

- CMake, Ninja, MinGW-w64 C++ compiler, PowerShell, Git, and network loopback.

Required for production Windows runtime:

- Visual Studio 2022 Build Tools with x64 MSVC and Windows SDK.
- CMake presets and vcpkg or pinned FetchContent dependencies.
- Ghidra with supported JDK for static analysis.
- x64dbg for dynamic validation.
- Wireshark for captures of our protocol.
- Optional Cheat Engine for offline structure discovery.
- A legally owned current Steam copy of Sekiro for runtime phases.
- Two PCs or two controlled Windows environments for final network testing.

Candidate libraries:

- MinHook for detours.
- GameNetworkingSockets for production transport.
- A pinned serialization library only if it passes fuzzing and schema evolution
  needs; otherwise retain explicit protocol encoding.
- Dear ImGui only if the chosen loader does not provide suitable UI support.

No dependency is accepted until its license, maintenance state, binary size,
failure behavior, and update strategy are documented.

## 10. Reverse-engineering workflow

1. Hash and inventory the input.
2. Parse PE metadata and dependency/import/export tables.
3. Run strings and classify references.
4. Create a Ghidra project named by hash.
5. Identify entry, initialization, threads, hooks, networking, player/world
   access, event dispatch, and teardown.
6. Record candidates as module-relative RVAs and byte context.
7. Validate dynamically with a single controlled breakpoint.
8. Repeat the action and prove the observation is stable.
9. Convert the fact into a documented game-adapter contract.
10. Implement independently behind that contract.
11. Add a signature fixture and a runtime guard.
12. Re-test on every supported executable fingerprint.

Confidence levels:

- Hypothesis: static clue only.
- Observed: dynamic behavior seen once.
- Verified: reproduced, typed, guarded, and covered by a fixture or scenario.

Only verified facts enter release hooks.

## 11. Key risks

Game updates invalidate hooks:
Fail closed, fingerprint builds, use masked signatures with expected match
counts, and keep version manifests independent.

Remote character construction is unsafe:
Prefer an existing game-supported phantom/NPC path. Prototype spawn/despawn
before combat and instrument ownership and lifetime.

Boss scripts assume one player:
Use a conservative world-flag allowlist and encounter-specific adapters for
scripts that cannot be made generic.

Save corruption:
Use automatic backups, an overlay/journal, idempotent commits, safe checkpoints,
and fault-injection tests.

Latency makes deflection feel wrong:
Keep local audiovisual prediction, validate host-side within a bounded rewind
window, and measure rather than hide corrections.

Reference mod behavior is misunderstood:
Separate hypothesis from verified evidence and reproduce observations across
multiple sessions.

Loader project is archived:
Keep a narrow bootstrap ABI and evaluate me3 or a maintained custom launcher.

Steam APIs are unavailable to a third-party mod:
Ship direct-IP/LAN using open GameNetworkingSockets first. Treat Steam invite
integration as optional and legally gated.

Mod conflicts create invalid game state:
Record loaded files and module hashes, detect known conflicts, and refuse only
when the conflict threatens save or runtime safety.

## 12. Decision gates

Gate A, after Phase 1:
Choose loader, hook library, and what reference behavior is worth reproducing.

Gate B, after Phase 2:
Freeze protocol v0 for in-game integration and select production transport.

Gate C, after Phase 4:
Decide whether the remote avatar path is stable enough to continue or requires a
different construction strategy.

Gate D, after Phase 7:
Validate the host-authoritative combat model at real-world latency before
investing in full boss coverage.

Gate E, before Phase 10:
Approve the written progression/save policy. This is a product decision, not
only a technical one.

Gate F, before release:
Audit every definition-of-done item against current binaries, test logs,
scenario results, package contents, and documentation.

## 13. Immediate execution queue

1. Finish the Phase 2 evidence: decoder fuzzing and the impaired 30-minute
   separate-process gate.
2. Complete the disposable-save restore drill and classify title/in-world module
   baselines.
3. Derive and verify the first read-only local-player transform contract for the
   fingerprinted build; keep every memory write disabled.
4. The first provisional forwarding canary crashed entering the world and the
   detour was removed. Recover a full ABI and concrete write use case before
   implementing any future hook; keep game-memory writes disabled.
5. Derive remote-avatar contracts only from reproducible Sekiro
   observations; do not fill missing game behavior with mocks.
6. **Begin Phase 4 Option A sub-phase 1 (MSB `c0000` entity-ID discovery)**
   — the legacy spawn trials formerly called "Path A / Path B / Path C"
   in earlier discussions are now archived in
   [`docs/wiki/spawn.md`](../wiki/spawn.md) "Rejected legacy attempts"
   under their renamed labels (Trial 1 / Trial 2 / Trial 3) and superseded
   by Option A. Preserve all earlier notes as evidence; do not
   re-litigate them.

## 14. First information needed from the game install

- Exact sekiro.exe SHA-256, file version, PE timestamp, and image size.
- Steam app installation path and launch behavior.
- Whether Mod Engine 2 or me3 can load a no-op extension on that build.
- Module list at title screen and in-world.
- A disposable test save and a verified backup/restore round trip.
- A captured baseline for title, load, player spawn, idol rest, death, and exit.

Until those exist, work continues on Phases 0 through 2 and the static half of
Phase 1.
