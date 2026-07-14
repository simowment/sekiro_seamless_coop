# Research and source ledger

Last reviewed: 2026-07-11

This ledger records authoritative sources, what they establish, and the design
decision they affect. Forum reports are useful for hypotheses but are not
treated as proof until reproduced.

## Existing Sekiro multiplayer baseline

### Sekiro Online, Nexus Mods 577

Source:
https://www.nexusmods.com/sekiro/mods/577

Established behavior:

- Both peers need the mod.
- The released mod uses Steam heavily for connections and invitations.
- Hosting, co-op, invasion, and leave actions are represented by in-game items.
- The published implementation is not seamless: death or session events can
  end the connection.
- The author publicly states on the page that source code was not released.
- Reported defects include crashes and invalid deathblow states.

Decision:

Use this release as a feature and compatibility reference only. A provisional
static inventory/report was produced from a locally supplied artifact with
recorded version, source, and SHA-256 details. It remains quarantined hypothesis
material until reproduced through the project's evidence process. Do not
redistribute the original binary or copy decompiler output into source.

## Loading and runtime extension

### Mod Engine 2

Source:
https://github.com/soulsmods/ModEngine2

Established facts:

- It supports Sekiro and provides runtime injection, patching, extensions, file
  redirection, crash dumps, and debugger-oriented features.
- The repository is MIT licensed.
- It was archived in July 2024 and development moved toward me3.

Decision:

Evaluate Mod Engine 2 and me3 during the loader spike. Do not make an archived
loader an irreversible dependency. Keep the co-op runtime behind a narrow
bootstrap ABI so launcher or proxy-DLL loading can be changed later.

### MinHook

Source:
https://github.com/TsudaKageyu/minhook

Established facts:

- Minimal x86/x64 Windows API hooking library.
- Permissive BSD-style license and suitable for targeted detours.

Decision:

Do not include MinHook in the runtime until a concrete game-thread operation has
an independently verified target boundary, full ABI, return contract, and live
canary. The first provisional forwarding detour failed its in-world canary and
was removed rather than retained behind an option.

## Networking

### GameNetworkingSockets

Source:
https://github.com/ValveSoftware/GameNetworkingSockets

Established facts:

- Message-oriented transport over UDP with reliable and unreliable delivery.
- Supports encryption, fragmentation, reassembly, connection statistics,
  simulated latency/loss, and P2P/NAT traversal with signaling.
- Open-source implementation is BSD-3-Clause and does not require Steam for
  ordinary IP networking.

Decision:

Target transport for production. Keep the current raw-UDP prototype as a small
test transport. Protocol messages must not depend directly on Steam types.

Implementation note (2026-07-11):

- The provisional local Yui-reference report records `SteamNetworkingSockets009`,
  networking-utils, and connection-status callback evidence. That supports a
  connection-oriented transport boundary, but its packet/channel policy remains
  unknown and no reference implementation text was copied.
- The optional direct-IP backend is pinned through vcpkg to upstream v1.6.0,
  commit `2cb93a06350bb065db53abdb0d87cf297e0bfd34`.
- ICE is disabled for the first slice. It uses one listener/connector pair,
  numeric IP addresses, reliable control messages, and unreliable realtime
  snapshots.
- GNS stays behind `ITransport` and is linked into the lab only, not the
  injected runtime DLL. Two actual OS processes exercise it in CTest; real-GNS
  lifecycle regressions cover bounded graceful drain, fresh listener reuse,
  incompatible-peer and oversized-message release, abrupt-close notification,
  silent-candidate timeout, and token-based resume.
- Peer certificates/password authentication, Steam signaling, SDR, and invites
  remain out of scope for the trusted-peer pet-project milestone.

### Steam Networking

Sources:

- https://partner.steamgames.com/doc/features/multiplayer/networking
- https://partner.steamgames.com/doc/api/ISteamnetworkingSockets

Established facts:

- ISteamNetworkingMessages is closest to UDP and supports reliable messages.
- ISteamNetworkingSockets is connection-oriented and integrates with lobbies.
- Steam relay functionality can conceal peer IPs, but some features require
  Steamworks partner access and correct app integration.
- The older ISteamNetworking API is deprecated.

Decision:

LAN/direct-IP support comes first. Steam invitations and identity are an
optional adapter only after legal and technical access is verified. Never
assume access to Sekiro's private Steamworks configuration.

## Reverse engineering

### Ghidra

Source:
https://github.com/NationalSecurityAgency/ghidra

Use:

- Static PE analysis, cross references, type recovery, call graphs, signatures,
  and repeatable headless scripts.

### x64dbg

Source:
https://github.com/x64dbg/x64dbg

Use:

- Dynamic breakpoints, module and thread inspection, call tracing, and
  validation of Ghidra hypotheses.

### Microsoft PE/COFF specification

Source:
https://learn.microsoft.com/en-us/windows/win32/debug/pe-format

Use:

- Canonical definitions for sections, imports, exports, relocations, RVAs, and
  image fingerprints.

## Evidence policy

Each reverse-engineered fact must be recorded with:

- Input file SHA-256 and release version.
- Static address as module-relative RVA, not a process VA.
- At least one reproducible observation or xref.
- Confidence: hypothesis, observed, or verified.
- The game version where it was verified.
- The code interface that consumes it.
