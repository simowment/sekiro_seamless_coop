#pragma once

#include "idol_warp_model.hpp"

#include <cstddef>
#include <cstdint>

namespace sekiro106::idol_warp {

struct Stats {
    std::uint64_t warps_sent = 0;
    std::uint64_t warps_received = 0;
    std::uint64_t warps_executed = 0;
    std::uint64_t warp_failures = 0;
    bool pending_follow = false;
    std::uint32_t pending_map_id = 0;
    std::uint32_t pending_bonfire_id = 0;
};

[[nodiscard]] Stats stats() noexcept;

// Any thread: triggers manual follow when follow_host_warp is OFF (e.g. [F8] or menu button).
void request_follow_now() noexcept;

// Game thread: clears warp sync state on disconnect/session restart.
void reset_session() noexcept;

// Game thread: observes host Idol travel (0x8C) and executes client follow warps.
void tick(bool connected, bool coop_mode, bool is_host, bool auto_follow, bool in_world,
          bool cutscene) noexcept;

// Game thread: receives a 0x8C HostIdolWarp message from the host.
void receive(const std::uint8_t* data, std::size_t size) noexcept;

// Canonical guarded native Sculptor's Idol warp primitive (Sekiro 1.06).
// Supports "bonfire:<entity_id>", "mXX_YY:<nth>", or numeric BonfireWarpParam row ID.
// Game thread only.
bool execute_debug_warp_spec(const char* spec) noexcept;

}  // namespace sekiro106::idol_warp
