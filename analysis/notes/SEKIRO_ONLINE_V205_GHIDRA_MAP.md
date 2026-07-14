# Sekiro Online v2.05 Ghidra map

Generated from the local `dinput8.dll` with SHA-256
`B40DD9C34B4192F546E65B2306959FFE276AF2991D551B2FABC46CC0BDA7DAD1`.
The hash-keyed Ghidra project and raw pseudocode remain under the ignored
`analysis/ghidra/` directory.

## Export inventory

- Ghidra 12.1.2, PE x86-64 Windows analysis.
- 968 functions exported to `functions.tsv` and `decompiled.c`.
- 2,490 direct call edges exported to `calls.tsv`.
- Zero exporter failures. Ghidra still reported one unreadable indirect target
  while analyzing `0x180043880`, so indirect-call recovery is incomplete.
- The original PDB and `steam_api64.dll` were unavailable.

## Confirmed runtime model

1. The DLL is a DirectInput 8 proxy. Its process-attach handler disables thread
   callbacks and starts a worker that loads the system `dinput8.dll`, resolves
   six exports, and forwards `DirectInput8Create`.
2. Runtime bootstrap waits for Steam, acquires lobby, identity, legacy
   networking, SteamNetworkingSockets, and networking-utils interfaces, then
   starts dedicated runtime, graphics, and network workers.
3. Gameplay packets follow a SteamNetworkingSockets path:
   packet producer -> broadcast/send wrapper -> Steam sockets message send.
   A receive worker polls Steam sockets messages and forwards them to a bounded
   decode/dispatch path.
4. A separate raw Winsock client exists for a legacy service. Static evidence
   does not make it the gameplay transport; treat it as replaceable
   discovery/control infrastructure until dynamically characterized.
5. WinHTTP retrieves the upstream `VERSION` and `DATA` resources. A read-only
   2026-07-12 retrieval found sixteen comma-separated hexadecimal Steam IDs in
   `DATA`, not executable signatures. There is no evidence that these functions
   synchronize save data.
6. Hook installation uses executable-memory protection changes, instruction
   cache flushes, and thread-context manipulation. Hook state is centralized in
   a `CHooks`-identified object.
7. Teardown is not a model to copy: process detach only releases the system
   proxy DLL, while deeper cleanup suspends workers rather than cooperatively
   cancelling and joining them.

## Evidence-bounded private labels

Addresses are module-relative RVAs for this exact binary only.

| RVA | Candidate label | Evidence |
| ---: | --- | --- |
| `0x002960` | `proxy_dllmain` | Process attach/detach branch and imported loader APIs |
| `0x0027C0` | `load_system_dinput8_and_start_runtime` | System path, `LoadLibraryA`, six `GetProcAddress` calls |
| `0x04CBC0` | `runtime_bootstrap_after_proxy` | Root construction, Steam wait, worker creation |
| `0x03C6A0` | `acquire_steam_interfaces` | Steam interface strings and generic-interface calls |
| `0x03FDC0` | `request_steam_relay_access` | Steam networking-utils call path |
| `0x03FE00` | `create_steam_sockets_p2p_listener_candidate` | Steam sockets interface call; dynamic confirmation needed |
| `0x041540` | `lobby_created_entered_callback_setup_socket` | Lobby callback and socket setup call chain |
| `0x04A410` | `steam_sockets_connection_status_callback` | Registered connection-status callback shape |
| `0x042B90` | `broadcast_game_packet_to_peers` | Iterates peers and calls the per-peer sender |
| `0x042C50` | `send_game_packet_to_peer` | Validates peer state and calls the socket pack/send path |
| `0x042D50` | `steam_sockets_pack_and_send_message` | Uses the SteamNetworkingSockets interface at root `+0x58` |
| `0x042890` | `poll_steam_sockets_messages` | Receive worker and Steam sockets receive vtable call |
| `0x0429A0` | `decode_and_dispatch_game_packet` | Message validation and packet-class dispatch |
| `0x046000` | `fetch_remote_version` | WinHTTP host/path and local-version comparison |
| `0x0461E0` | `fetch_remote_data_manifest` | WinHTTP DATA path and bounded record parsing |
| `0x0465A0` | `tcp_connect_legacy_service` | Winsock startup, resolution, socket, connect |
| `0x0466F0` | `flush_queued_legacy_service_messages` | Queue traversal and Winsock send path |
| `0x0468E0` | `send_legacy_service_request` | Framed Winsock request/response path |
| `0x046B70` | `queue_legacy_service_message` | Bounded service-message queue insertion |

These are analysis labels, not stable APIs. Do not use the RVAs as runtime
hooks without an exact executable fingerprint, byte-context validation, and a
single-match guard.

## Implications for this project

> **Superseded architecture note:** `IGameAdapter` was an early candidate, not
> a verified contract. Current build-specific memory access remains concrete in
> `mod/sekiro_1_06_*` under the rules in `AGENTS.md`.

- Keep Steam identity/lobby, gameplay transport, and discovery/service traffic
  as separate boundaries.
- Keep packet semantics independent from Steam SDK types.
- Put all version-specific memory access and signatures behind `IGameAdapter`.
- Use cooperative cancellation and bounded joins for every worker.
- Do not consume mutable remote DATA as a hook-safety authority.
- Treat packet schemas, event meanings, save behavior, and player/world
  mutations as unknown until stronger static anchors or controlled traces exist.

## Rejected labels

The current export does not support naming specific functions as spawn,
despawn, damage, death, bonfire, or save-sync handlers. Class RTTI, nearby UI
text, function size, and call proximity are insufficient evidence for those
claims.

## Next analysis targets

1. Type the SteamNetworkingSockets vtable calls and callback payloads.
2. Recover packet header fields and message-class dispatch without assigning
   gameplay meaning prematurely.
3. Map worker ownership and every shutdown edge.
4. Correlate `WorldChrMan`, `EventFlagMan`, and `NetPlayerMemoryManager` access
   with controlled in-game breakpoints once the game environment is available.
