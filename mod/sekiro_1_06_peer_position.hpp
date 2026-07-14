#pragma once

#include <mutex>
#include <optional>

#include "coop/protocol.hpp"  // coop::PlayerState

// Cross-thread bridge: the worker thread writes the latest remote player
// state once per tick, and the lifecycle canary reads it on the verified
// game thread to drive the spawned phantom's physics transform.
//
// Both write and read are infrequent relative to the lock cost (~3 writes
// per second across peers, ~13 game-thread reads per second), so a single
// mutex is correct. Atomic snapshots would not save anything since the
// struct is not trivially copyable.

namespace sekiro106 {
namespace peer_position {

void set_latest(std::optional<coop::PlayerState> state) noexcept;
std::optional<coop::PlayerState> get_latest() noexcept;
bool has_latest() noexcept;

}  // namespace peer_position
}  // namespace sekiro106
