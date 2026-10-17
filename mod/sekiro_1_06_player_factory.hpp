#pragma once

// Creates and places an extra PlayerIns through the engine's own factory (experiments E1/E2).
//
// The contract (WorldChrMan::CreatePlayer, PlayerSpec, the 0x32 spawn consumer's activate /
// init / transform sequence) is documented with evidence in
// analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 4d. Nothing here runs on its own:
// every action is started by dropping a trigger file beside the runtime DLL.
//
//   sekiro_coop_e1_check.trigger   read-only: verify every precondition, change nothing
//   sekiro_coop_e1_create.trigger  verify, then make exactly one CreatePlayer call
//   sekiro_coop_e2_place.trigger   activate + init (first time only) and move the created
//                                  player next to the local player
//   sekiro_coop_e3_relay.trigger   "<delay_ms> <offset_x>": feed the local player's own state
//                                  packets to the created player (sekiro_1_06_state_relay)
//   sekiro_coop_e3_relay_status.trigger  read-only: relay counters and both transforms
//
// Each action deletes its trigger file and writes sekiro_coop_<action>.json next to it.
// At most one create is attempted per process.

namespace sekiro106::player_factory {

// Game thread. Creates (at most once per process) and initialises the avatar that shows the
// peer, then attaches the state relay to the local player and the avatar. Returns true once the
// avatar exists and both relay ends are attached; cheap to call again.
bool ensure_remote_avatar() noexcept;

// Any thread. Shows or hides the avatar's body; applied on the game thread within 500 ms.
void set_remote_avatar_shown(bool shown) noexcept;

// Called from the lifecycle hook on the game thread. Throttled internally; cheap when no
// trigger file exists.
void poll_trigger_files() noexcept;

}  // namespace sekiro106::player_factory
