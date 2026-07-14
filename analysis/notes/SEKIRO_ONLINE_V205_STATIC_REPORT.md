# Sekiro Online v2.05 static evidence report

Status: **provisional static clean-room evidence summary**

Audit date: 2026-07-11

Reference label: `Sekiro-Online-v2.05-577-2-05-1623599819-reference`

## 1. Purpose and scope

This report records reproducible, non-source observations from the locally
provided Sekiro Online v2.05 release. Its purpose is to inform independent
interfaces and testable behavior contracts for the Sekiro Seamless Co-op
masterplan. It is not a reconstruction specification and must not be used as a
source-code substitute.

The audit was static and read-only:

- The reference DLL was not loaded, registered, injected, or executed.
- Sekiro was not started.
- No network connection was made to any endpoint found in the files.
- No dynamic debugger or packet capture was used.
- File hashes, Authenticode state, PE structures, imports, exports, short
  identifiers, and selected control-flow relationships were inspected.
- No signature bytes, instruction listings, decompiler output, or proprietary
  text passages are reproduced here.
- The exact legacy service endpoint, full developer build path, and other
  unnecessary operational details are intentionally redacted.

Tools used were read-only invocations of PowerShell hashing and signature
inspection, GNU `objdump` and `strings`, plus small standard-library parsers for
PE and TrueType metadata. Raw tool output is not part of this report.

## 2. Evidence and confidence labels

The labels in this report distinguish what was present in the input from what
has merely been inferred:

| Label | Meaning |
| --- | --- |
| `F` | File fact mechanically parsed from bytes or filesystem metadata. |
| `DOC` | Behavior claimed by the bundled readme; not runtime-tested here. |
| `S` | Static structural observation from imports, identifiers, or limited control-flow inspection. |
| `I` | Interpretation of static evidence. It remains a hypothesis. |
| `U` | Unresolved question requiring more analysis or dynamic validation. |

These labels do not replace the confidence vocabulary in the masterplan. Under
that vocabulary, semantic conclusions based only on static clues remain
**Hypotheses**. This audit produced no dynamically **Observed** or **Verified**
runtime facts.

## 3. Input manifest

| File | Size (bytes) | SHA-256 | Role |
| --- | ---: | --- | --- |
| `dinput8.dll` | 424,960 | `B40DD9C34B4192F546E65B2306959FFE276AF2991D551B2FABC46CC0BDA7DAD1` | Native mod/proxy DLL |
| `readme.txt` | 3,514 | `B35A95A90AB32183E971A4172DBB9EFCC90BF7B7503080E2886574547E20F91F` | Release documentation |
| `SekiroOnlineFont.ttf` | 5,577,580 | `9978D2B1A39886631A9F2D95E3B7AB3F29BB0960C9A6101242D615BBF6E8DEDD` | Bundled font asset |

`F` — At audit time, the reference files were present in the top-level
release-labeled folder. The original archive and checked-in hash manifest were
not present in the private reference layout.

## 4. PE inventory

### 4.1 Core header fields

| Field | Value |
| --- | --- |
| File format | PE32+ DLL |
| Machine | AMD64 (`0x8664`) |
| COFF timestamp | `0x60C26C70` — 2021-06-10 19:48:00 UTC |
| Number of sections | 5 |
| COFF characteristics | `0x2022` |
| Optional-header magic | `0x020B` |
| Linker version | 14.16 |
| Image base | `0x0000000180000000` |
| Entry-point RVA | `0x0004E500` |
| Base-of-code RVA | `0x00001000` |
| Size of code | `0x0004E200` |
| Size of initialized data | `0x0011F600` |
| Size of uninitialized data | `0x00000000` |
| Size of image | `0x00171000` |
| Size of headers | `0x00000400` |
| Section alignment | `0x00001000` |
| File alignment | `0x00000200` |
| OS version | 6.0 |
| Subsystem version | 6.0 |
| Subsystem | Windows GUI (`0x0002`) |
| DLL characteristics | `0x0160` |
| PE checksum | `0x00000000` |
| Stack reserve / commit | `0x100000` / `0x1000` |
| Heap reserve / commit | `0x100000` / `0x1000` |

`F` — The DLL characteristics advertise high-entropy virtual addresses,
dynamic-base relocation, and NX compatibility. The Guard CF flag is not
advertised. Base relocations are present.

`F` — The file has no Authenticode certificate and Windows reports it as not
signed. The last section ends at the end of the file, so no PE overlay was
detected.

`I` — Linker version 14.16 together with `MSVCP140`, `VCRUNTIME140`, and UCRT
imports is consistent with a Microsoft Visual C++ release build.

### 4.2 Sections

Entropy is informational only and was calculated over each section's raw
bytes.

| Section | RVA | Virtual size | Raw offset | Raw size | Characteristics | Entropy |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `.text` | `0x001000` | `0x04E1F0` | `0x000400` | `0x04E200` | `0x60000020` | 6.455 |
| `.rdata` | `0x050000` | `0x012B18` | `0x04E600` | `0x012C00` | `0x40000040` | 5.776 |
| `.data` | `0x063000` | `0x107EB8` | `0x061200` | `0x002000` | `0xC0000040` | 3.751 |
| `.pdata` | `0x16B000` | `0x004134` | `0x063200` | `0x004200` | `0x40000040` | 5.746 |
| `.reloc` | `0x170000` | `0x000740` | `0x067400` | `0x000800` | `0x42000040` | 5.199 |

`F` — `.data` has substantially more virtual size than raw size, resulting in
roughly one MiB of zero-filled process state.

`I` — This is consistent with large global objects, fixed-capacity storage, or
preallocated runtime state. The owner and purpose of that storage have not been
established.

### 4.3 Data directories

| Directory | RVA / file position | Size | Status |
| --- | ---: | ---: | --- |
| Export | `0x0611E0` | `0x54` | Present |
| Import | `0x061234` | `0x17C` | Present |
| Resource | `0x000000` | `0x0` | Absent |
| Exception | `0x16B000` | `0x4134` | Present |
| Security | `0x000000` | `0x0` | Absent |
| Base relocation | `0x170000` | `0x740` | Present |
| Debug | `0x0599D0` | `0x70` | Present |
| Architecture | `0x000000` | `0x0` | Absent |
| Global pointer | `0x000000` | `0x0` | Absent |
| TLS | `0x059B40` | `0x28` | Present |
| Load configuration | `0x059A40` | `0x100` | Present |
| Bound import | `0x000000` | `0x0` | Absent |
| Import address table | `0x050000` | `0x6C0` | Present |
| Delay import | `0x000000` | `0x0` | Absent |
| CLR runtime header | `0x000000` | `0x0` | Absent |

### 4.4 Export, TLS, and debug metadata

`F` — The export directory names the image `dinput8.dll` and exposes exactly
one named export:

| Ordinal | Name | RVA |
| ---: | --- | ---: |
| 1 | `DirectInput8Create` | `0x04D950` |

`F` — The TLS directory describes eight bytes of raw TLS data. Its callback
array is present but begins with a null pointer; no TLS callback was found.
This is consistent with compiler/runtime TLS rather than a custom TLS entry
hook.

`F` — CodeView/RSDS debug metadata remains in the DLL. The reported identifier
is `a66b012facbd40b9a858614d93195232`, with PDB age 130. The path ends in
`Sekiro-Online-Release\x64\Release\dinput8.pdb`; the developer-specific drive
and build-root prefix are deliberately omitted.

### 4.5 Imports

The complete imported-module set is:

- `KERNEL32.dll`
- `USER32.dll`
- `steam_api64.dll`
- `MSVCP140.dll`
- `WS2_32.dll`
- `WINHTTP.dll`
- `d3d11.dll`
- `D3DCOMPILER_47.dll`
- `IMM32.dll`
- `VCRUNTIME140.dll`
- `api-ms-win-crt-string-l1-1-0.dll`
- `api-ms-win-crt-stdio-l1-1-0.dll`
- `api-ms-win-crt-utility-l1-1-0.dll`
- `api-ms-win-crt-heap-l1-1-0.dll`
- `api-ms-win-crt-convert-l1-1-0.dll`
- `api-ms-win-crt-runtime-l1-1-0.dll`
- `api-ms-win-crt-math-l1-1-0.dll`
- `api-ms-win-crt-filesystem-l1-1-0.dll`

Relevant imported API families establish the following structural facts:

- `S` — Process-memory and patch support: virtual allocation, protection,
  query, and instruction-cache flushing.
- `S` — Thread manipulation: thread enumeration, open/suspend/resume, context
  get/set, events, waits, and raw thread creation.
- `S` — Dynamic module forwarding: system-directory lookup, module loading,
  symbol lookup, and library release.
- `S` — Steam callback registration and call-result integration.
- `S` — Winsock connection, name resolution, send/receive, error, and lifecycle
  functions.
- `S` — WinHTTP open/connect/request/send/receive/header/read/close functions.
- `S` — D3D11 device/swap-chain creation and runtime shader compilation.
- `S` — Window procedure, keyboard/mouse, cursor, clipboard, and input-method
  support.
- `S` — Standard C++ exceptions, allocation, strings, files, conversion, and
  mathematics.

No import by itself proves which higher-level feature uses it. The component
interpretations below combine imports with short identifiers and control-flow
relationships.

## 5. Behavior baseline from bundled documentation

The following are `DOC` claims, not runtime observations:

- Both cooperative play and invasions are supported.
- A host creates a session through an in-game item action.
- Friends may join through Steam invitations; sign-like discovery may also be
  used for friendly or hostile participants.
- Leaving occurs through another item action or death. The host documentation
  says hosting cannot be stopped normally until death or process/session exit.
- Gameplay connections are peer-to-peer. A separate central service is said to
  exist only for summon-sign discovery.
- The release caps a session at one host plus five remote participants, despite
  claiming a higher theoretical internal limit.
- Matchmaking is not restricted by area or player level. Remote players are
  scaled to the local player and PvP damage is normalized.
- The release claims player, enemy, world-state, and selected event
  synchronization, smoother enemy movement, and some client prediction.
- Local progression events are described as isolated from the host's permanent
  world events.
- Pause, tutorial prompts, and ordinary item popups are disabled while the mod
  is active.
- The overlay variant exposes its menu through F1 and shows basic peer and
  latency information.
- Protocol-incompatible mod releases are intentionally prevented from
  matching.

The documentation also makes clear that this release is not seamless across
all death/session transitions. That is reference behavior to replace, not a
compatibility requirement for this project.

## 6. Static component evidence

### 6.1 Proxy bootstrap and initialization

`S` — The DLL behaves as a DirectInput proxy:

1. Its process-attach path disables per-thread DLL notifications.
2. It creates a bootstrap thread rather than performing the main initialization
   inline under the loader lock.
3. The bootstrap constructs a path to the operating system's real
   `dinput8.dll`, loads it, and resolves the normal DirectInput entry points.
4. The public `DirectInput8Create` export forwards through a resolved function
   pointer.
5. Mod initialization begins after the original library has been acquired.

`S` — The bootstrap resolves six standard DirectInput symbols even though this
particular image exports only `DirectInput8Create`.

`S` — The explicitly inspected process-detach branch releases the original
system DLL. No cooperative cancellation or worker-thread join was visible in
that branch.

`U` — C++ termination code or teardown reached through other paths may perform
additional cleanup. The full destruction graph has not been established.

Architecture implication: a proxy DLL is one proven loading option, but the
independent implementation should keep loader-specific behavior behind the
masterplan's narrow bootstrap ABI. Thread ownership must be explicit and
testable regardless of the selected loader.

### 6.2 Runtime organization and concurrency

`S` — After its root runtime object is initialized, the DLL waits for Steam
client state and creates several long-lived raw threads. One thread contains a
short-interval loop. Another waits for graphics infrastructure before building
a D3D11 hook path.

`I` — The threads appear to divide graphics/overlay setup, networking/update
work, and internal orchestration. Only the graphics role is strongly
distinguished statically; exact responsibilities and synchronization are not
verified.

Architecture implication: preserve those responsibilities as separate
components, but use owned workers, stop tokens, bounded queues, and deterministic
join order rather than global raw-thread lifetime.

### 6.3 Steam integration

`S` — The DLL waits for `steamclient64.dll` and `steam_api64.dll` state, obtains
the Steam client interface dynamically, and asks for these exact interface
versions:

- `SteamUser020`
- `SteamFriends017`
- `SteamMatchMaking009`
- `STEAMAPPS_INTERFACE_VERSION008`
- `SteamNetworking005`
- `SteamNetworkingSockets009`
- `SteamNetworkingUtils003`

`S` — RTTI and callback identifiers cover lobby creation, lobby search and
entry, lobby membership changes, friend join requests, authentication-ticket
validation, relay-access initialization, and networking connection-status
changes.

`S` — Short networking identifiers include `YKNX`, `YKNW`,
`YuiKeyNetworking`, `1.04`, and `1.09`. Their exact protocol meaning is not
known. The binary also includes an authentication-ticket packing diagnostic.

`I` — Steam lobbies/friends likely provide discovery and invitations, Steam
authentication tickets likely identify peers, and legacy plus newer Steam
network APIs coexist in the gameplay path.

`U` — The exact division between the legacy networking interface and Steam
Networking Sockets, including reliability/channel policy, is not established.

Architecture implication: keep identity, discovery, invitation, relay, and
payload transport behind separate interfaces. Direct-IP/open
GameNetworkingSockets remains the primary masterplan path; Steam support must
remain optional, version-guarded, and legally reviewed.

### 6.4 Separate service networking

`S` — A second network path uses Winsock connection-oriented APIs and contains
a fixed IPv4 endpoint and decimal port. The values are intentionally omitted
from this report to avoid traffic to or operational dependence on a legacy
third-party service.

`S` — Relevant RTTI identifiers include `CProtoServer` and
`CSummonSignManager`. Static code also shows a fixed-size prefix before service
payloads and bounded/fixed-capacity message storage. Field semantics are not
recorded here.

`I` — Combining these facts with the bundled documentation strongly suggests
that this path is the summon-sign/rendezvous service rather than the main
peer-to-peer gameplay channel.

`U` — The exact service protocol, authentication, retention, error recovery,
and current service availability are unknown and must not be probed against the
legacy service.

Architecture implication: discovery/rendezvous is a replaceable service, not a
required gameplay dependency. The new implementation should support LAN/direct
join when discovery is unavailable, validate every service response, and avoid
compiled-in production endpoints.

### 6.5 Remote version and data retrieval

`S` — WinHTTP code makes secure requests to `raw.githubusercontent.com` for two
resources identified as `VERSION` and `DATA`. The local mod version identifier
is `v2.05`.

`S` — The response from `VERSION` is compared with local version data. The
`DATA` response is read and transformed before later use.

`F` — A read-only retrieval on 2026-07-12 found that the historical `DATA`
resource remains available and contains sixteen comma-separated 64-bit
hexadecimal Steam identifiers. The identifiers are intentionally not reproduced
here. It is not an executable-offset or signature manifest.

`I` — Static parsing and the observed shape are consistent with a remote Steam
identifier list. The exact admission, exclusion, or feature semantics of that
list remain unverified without controlled runtime correlation.

`S` — No Windows cryptography or signature-verification API is present in the
static import table. This does not exclude an embedded implementation or other
validation.

`U` — Integrity checks beyond HTTPS transport, update-failure behavior, caching,
and offline behavior are unresolved.

Architecture implication: executable fingerprints and compatibility manifests
should be local, reviewable, schema-validated, and optionally signed. Runtime
hook safety must not depend on an opaque mutable network response.

### 6.6 Game access, signatures, and hooks

`S` — Short RTTI identifiers include:

- `CSigScan`
- `CHooks`
- `CInternal`
- `CNetPlayer`
- `CNetWorldChr`
- `CPacket`
- `CP2P`
- `CProtoGame`
- `CProtoServer`
- `CGraphics`
- `CLogManager`
- `CSummonSignManager`

`S` — Other short identifiers name `WorldChrMan`, `EventFlagMan`, and
`NetPlayerMemoryManager`. Normalized source-unit remnants identify areas for
game functions, internal hooks, packets, players, and top-level runtime
orchestration.

`S` — Thirty-three mask-shaped signature identifiers were found. Their values
are deliberately not recorded. At least 64 static sites also load absolute
addresses in Sekiro's usual image range. No addresses or target bytes are
included here.

`S` — Memory-protection, trampoline-support, instruction-cache, and thread
context APIs corroborate runtime detouring or patching.

`I` — The reference mixes signature scanning with substantial absolute-address
coupling and is therefore tightly bound to one or a small number of game
builds.

Architecture implication: all game knowledge belongs in a version-specific
`GameAdapter`. Every supported executable needs a cryptographic fingerprint,
masked signature with expected match count, typed validation, and a fail-closed
guard. Absolute game addresses must not leak into session, simulation,
transport, progression, or UI code.

### 6.7 Graphics and overlay

`S` — D3D11 device/swap-chain creation, D3D shader compilation, embedded shader
source, and Dear ImGui DX11/Win32 identifiers are present. Window, clipboard,
mouse, keyboard, input-method, and dynamically resolved XInput support are also
present.

`S` — The graphics setup waits for DXGI-related process state and creates a
temporary window/swap-chain path suitable for locating graphics interfaces.

`DOC` — F1 opens the overlay menu in the overlay release.

`S` — Short UI evidence covers regional invasion matching, an invasion grace
period, and a text-chat control marked as unfinished.

Architecture implication: the masterplan's UI should expose only stable
session commands and diagnostics. Graphics-hook ownership must be isolated so
the networking and simulation core can run in tests without D3D or ImGui.

### 6.8 Diagnostics

`S` — The binary identifies ordinary and fatal log files, including
`SekiroOnlineLog.txt` and `SekiroOnlineErrorLog.txt`.

`S` — Fatal diagnostics include mod version, module identity/base, fault
offset, x64 register values, and selected stack values. An unhandled-exception
filter is installed in the inspected runtime path.

Architecture implication: retain early crash diagnostics and executable/module
identity, but use the masterplan's structured rotating logs, redaction rules,
protocol trace controls, and session summary. Never log session passwords,
auth tickets, reconnect tokens, or raw personal identifiers.

## 7. Observed behavior identifiers and inferred contracts

The binary corroborates the documentation's item-driven session model without
requiring the independent implementation to copy item text or identifiers.

| Reference behavior | Evidence | Clean-room contract |
| --- | --- | --- |
| Host session | `DOC` plus short item/action identifiers | `Session::host()` domain command |
| Join through a friend | `DOC`, Steam friends and join callbacks | Optional invitation/discovery adapter |
| Invade a session | `DOC` plus matchmaking identifiers | Explicit hostile-join policy/capability |
| Invite friendly or hostile participants | `DOC`, lobby/sign evidence | Typed discovery intent, separate from transport |
| Leave or die | `DOC` | Separate `leave`, `local_death`, and `respawn` events |
| Peer/ping display | `DOC`, D3D/ImGui evidence | Read-only session diagnostics model |
| Version incompatibility rejection | `DOC`, version retrieval evidence | Protocol/build capability negotiation |
| Remote player and world representation | `DOC`, `CNetPlayer`/`CNetWorldChr` | Stable entity IDs and game-adapter commands |

The reference's death-driven disconnect is explicitly not the target contract.
The seamless implementation must keep the session alive while recreating or
reconciling a remote avatar, subject to safe game-state barriers.

## 8. Architecture implications for the masterplan

### 8.1 Concepts worth preserving

- Separate peer gameplay transport from discovery/rendezvous.
- Treat host, join, invite, invade, leave, death, and area transition as typed
  session events rather than UI side effects.
- Keep remote player and remote world-character representations distinct from
  raw game pointers.
- Negotiate protocol/build compatibility before applying game state.
- Provide a small overlay for commands, peer state, latency, and fatal
  compatibility errors.
- Capture early crash context and module fingerprints.
- Keep game-specific scanning and hooking out of protocol and simulation code.

### 8.2 Implementation choices not to inherit

- Mandatory startup dependence on internal Steam interface versions.
- Compiled-in service endpoints.
- Opaque mutable remote compatibility data.
- Absolute Sekiro addresses outside a guarded version manifest.
- Unowned raw worker threads and ambiguous teardown.
- Session termination as the normal death/respawn mechanism.
- Global fixed-capacity state without documented bounds and backpressure.
- A proprietary bundled font.
- A monolithic runtime/service-locator design whose ownership cannot be tested.

### 8.3 Proposed independent boundaries

> **Superseded architecture note:** these were early candidate boundaries, not
> implementation requirements. The current repository architecture is governed
> by `AGENTS.md`; speculative interfaces without multiple real implementations
> were removed.

The evidence supports, but does not dictate, these masterplan interfaces:

- `IBootstrap`: load runtime, initialize logging, report fatal compatibility
  failure, and stop cleanly.
- `IGameAdapter`: fingerprinted signatures, typed reads, and safe game-thread
  commands.
- `ITransport`: loopback, raw test UDP, direct GameNetworkingSockets, and
  optional Steam-backed adapters.
- `IDiscovery`: direct address, LAN, optional invitation provider, and optional
  rendezvous service.
- `ISession`: authentication, build/capability negotiation, heartbeat,
  reconnect, peer timeout, and role policy.
- `ISimulationBridge`: stable network entity IDs, snapshots, interpolation,
  ownership, reconciliation, and transition barriers.
- `ISaveOverlay`: explicit session-local progression, backup, journal,
  checkpoint, commit, and rollback.
- `IOverlayModel`: presentation-independent commands and diagnostics.
- `ILogger`/crash reporter: structured, bounded, privacy-aware evidence.

## 9. Licensing, handling, and redaction cautions

### 9.1 Closed reference material

- The DLL, readme, and font remain third-party reference inputs. Do not commit,
  redistribute, embed, or package them with this project.
- Do not copy decompiler output, original function bodies, signature bytes,
  packet constants, item descriptions, UI prose, or other expressive content
  into distributable source.
- Record behavior as independently testable contracts and implement those
  contracts from the project architecture.
- Keep any future Ghidra database, packet capture, crash dump, save, Steam
  redistributable, and private reference input outside normal source control.

### 9.2 Font

`F` — The TrueType name table identifies the bundled font as Microsoft MS UI
Gothic version 5.32. Its embedded licensing metadata describes restricted
Microsoft-supplied use and does not provide a general redistribution grant.

The project must not copy or ship this font. Select an open-licensed font with
the required glyph coverage, use an appropriate system fallback, and record
the selected asset's license. The DLL did not expose the bundled filename in
plain text, so actual runtime use of this file remains unverified.

### 9.3 Operational and personal data

- The exact legacy service endpoint is redacted and must not be contacted as
  part of clean-room development.
- The full developer PDB path is redacted because its prefix is irrelevant and
  may expose personal or workstation information.
- Future reports should redact Steam identifiers, auth tickets, IP addresses,
  session secrets, reconnect tokens, and save/account data.
- Reference provenance may be retained privately, but a public repository
  should contain only non-sensitive version, source, and hash records approved
  by the project owner.

## 10. Uncertainty log

| ID | Question | Current status | Required evidence |
| --- | --- | --- | --- |
| `U-01` | How is the sixteen-entry Steam-ID `DATA` list used? | Format observed; semantics unknown | Controlled runtime correlation without publishing identifiers |
| `U-02` | Which Steam API carries each gameplay message class? | Inferred only | Typed call graph and controlled traces |
| `U-03` | What is the exact service protocol and trust model? | Deliberately unresolved | Isolated service fixture; do not probe legacy service |
| `U-04` | What are the exact worker-thread responsibilities? | Partial static classification | Full call graph and debugger thread naming/correlation |
| `U-05` | How are workers, hooks, peers, and avatars torn down? | Explicit DLL detach is only partially understood | Full destruction graph and abrupt-exit tests |
| `U-06` | Is the external font loaded by the DLL? | Not proven | Controlled file-access trace, if ever needed |
| `U-07` | Are world, enemy, event, scaling, and prediction claims accurate? | Documentation only | Two-process scenario matrix and packet/event correlation |
| `U-08` | What validation protects remote version/data responses? | Not established | Code-path typing and failure-injection tests |
| `U-09` | Which game builds are actually supported? | Not established | Executable fingerprints and version-specific fixtures |
| `U-10` | What save mutations occur during a session? | Unknown | Isolated test saves, before/after diffs, and rollback testing |

## 11. Phase 1 deliverables and gate status

| Phase 1 requirement | Status | What remains |
| --- | --- | --- |
| SHA-256 input inventory | **Partial** | Exact hashes are recorded here, but the local manifest and original archive hash are missing. |
| PE/module inventory | **Substantially complete, static** | Preserve a repeatable sanitized tool report with the local artifact manifest. |
| Import/export report | **Substantially complete, static** | Cross-reference important imports to typed functions without publishing decompiler output. |
| Sanitized strings classification | **Partial** | Finish categories for configuration, packet labels, item actions, fatal errors, and version identifiers; keep expressive text private. |
| Hash-keyed Ghidra project | **Complete** | Ghidra 12.1.2 project and private pseudocode export are keyed by the DLL SHA-256. |
| Initialization path | **Partial** | Type root object construction, hook installation order, error paths, and ownership. |
| Session lifecycle | **Unmet** | Identify host/join/auth/reconnect/leave/death transitions and failure behavior. |
| Player update path | **Unmet** | Identify local sampling, packet creation, receive dispatch, remote entity update, and game-thread handoff. |
| Teardown path | **Unmet** | Establish hook removal, worker cancellation/join, peer disconnect, avatar destruction, and DLL/process-exit behavior. |
| Hook inventory | **Unmet** | Name and type each hook only with supporting evidence; record module-relative references privately and add guarded fixtures. |
| Packet/event observations | **Unmet** | No dynamic capture or event correlation has been performed. |
| Call graph | **Partial** | 2,490 direct edges are exported; important bootstrap and transport paths are classified, but indirect game dispatch remains unresolved. |
| Executable fingerprint and signature fixtures | **Unmet** | Obtain the legally owned game build, fingerprint it, and create expected-match fixtures. |
| Dynamic validation | **Unmet** | Requires Sekiro, isolated test saves, consenting peers/processes, and the masterplan scenario matrix. |
| Independent interface contracts | **Provisional** | The component implications in this report require review and later verified evidence. |

### Gate conclusion

**Phase 1 Gate A is not met.**

The static audit is sufficient to support provisional architectural boundaries
and to reject several unsafe reference implementation choices. It is not
sufficient to claim understanding of initialization, session lifecycle, player
updates, and teardown at the level required by the masterplan. No release hook
or game-memory contract should be derived from this report alone.

## 12. Clean-room handoff summary

The v2.05 reference is a monolithic x64 DirectInput proxy that combines a
version-coupled Sekiro adapter, runtime hooks, Steam discovery/auth/networking,
a separate service client, a D3D11/ImGui overlay, remote version/data retrieval,
and crash diagnostics. That component map is useful evidence. Its absolute
address coupling, mutable remote dependency, mandatory Steam readiness, raw
thread lifetime, death-driven disconnect behavior, fixed endpoint, and bundled
font are not patterns to copy.

Implementation should continue from the masterplan's independent interfaces,
tests, executable fingerprints, explicit protocol, save overlay, and
death-resilient session model. Static findings in this document remain
hypotheses until verified dynamic work promotes them through the project's
confidence process.
