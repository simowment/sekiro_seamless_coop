#pragma once

// Pure deterministic model for seamless Host -> Client Sculptor's Idol fast-travel sync.
//
// Invariants:
//   - Only map IDs matching the verified local area catalogue (world_sync::find_area) and
//     plausible bonfire entity IDs are accepted from the network.
//   - Initial baseline Idol at session connect is never broadcast as a warp.
//   - Client deduplicates by sequence number and suppresses redundant warps if already at the
//     same target Idol or while in cooldown during a loading screen.
//   - When follow_host_warp is ON, Client follows automatically; when OFF, the latest warp is
//     held pending so the player can trigger it on demand ([F8] or menu button).

#include "world_state.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace sekiro106::idol_warp {

inline constexpr std::uint8_t kMessageType = 0x8C;
inline constexpr std::size_t kWireSize = 16;
inline constexpr std::uint64_t kBroadcastIntervalMs = 1000;
inline constexpr std::uint64_t kBroadcastLifetimeMs = 15000;
inline constexpr std::uint64_t kClientWarpCooldownMs = 8000;

struct HostIdolWarp {
    std::uint32_t map_id = 0;            // packed {map, block, 0, 0} in big-endian byte order (e.g. 0x0B010000)
    std::uint32_t bonfire_entity_id = 0; // Idol entity ID (e.g. 1102957, 1112812, 1112951)
    std::uint32_t spawn_entity_id = 0;   // optional spawn region entity ID (0 when using bonfire_entity_id)
    std::uint32_t seq = 0;

    bool operator==(const HostIdolWarp&) const = default;
};

[[nodiscard]] constexpr std::uint32_t map_id_from_bonfire_entity(std::uint32_t bonfire_eid) noexcept {
    const std::uint32_t map = (bonfire_eid / 100000u) % 100u;
    const std::uint32_t block = (bonfire_eid / 10000u) % 10u;
    return ((map << 8) | block) << 16;
}

[[nodiscard]] constexpr bool is_valid_host_warp(const HostIdolWarp& msg) noexcept {
    return msg.seq != 0 && msg.bonfire_entity_id >= 1000000u &&
           msg.bonfire_entity_id <= 99999999u &&
           world_sync::find_area(msg.map_id >> 16) != nullptr;
}

inline bool encode_host_idol_warp(const HostIdolWarp& msg,
                                  std::array<std::uint8_t, kWireSize>& out) noexcept {
    if (!is_valid_host_warp(msg)) return false;
    std::memcpy(out.data(), &msg.map_id, 4);
    std::memcpy(out.data() + 4, &msg.bonfire_entity_id, 4);
    std::memcpy(out.data() + 8, &msg.spawn_entity_id, 4);
    std::memcpy(out.data() + 12, &msg.seq, 4);
    return true;
}

inline bool decode_host_idol_warp(const std::uint8_t* data, std::size_t size,
                                  HostIdolWarp& out) noexcept {
    if (!data || size != kWireSize) return false;
    HostIdolWarp parsed{};
    std::memcpy(&parsed.map_id, data, 4);
    std::memcpy(&parsed.bonfire_entity_id, data + 4, 4);
    std::memcpy(&parsed.spawn_entity_id, data + 8, 4);
    std::memcpy(&parsed.seq, data + 12, 4);
    if (!is_valid_host_warp(parsed)) return false;
    out = parsed;
    return true;
}

struct HostWarpObservation {
    std::uint32_t next_map_id = 0xFFFFFFFFu;
    std::int32_t spawn_entity_id = -1;
    std::int32_t warp_bonfire_id = -1;
    std::int32_t last_bonfire_id = -1;
    std::int32_t override_bonfire_id = -1;
};

class IdolWarpModel {
public:
    void reset_session() noexcept {
        host_baseline_ready_ = false;
        last_host_bonfire_ = 0;
        last_sent_bonfire_ = 0;
        last_sent_map_ = 0;
        active_broadcast_.reset();
        next_broadcast_ms_ = 0;
        broadcast_expires_ms_ = 0;
        pending_client_warp_.reset();
        last_client_seq_ = 0;
        client_cooldown_until_ms_ = 0;
    }

    // Host: observes GameMan warp/bonfire state and returns a new HostIdolWarp when the host
    // initiates travel to a different Idol.
    std::optional<HostIdolWarp> observe_host(const HostWarpObservation& obs,
                                             std::uint64_t now_ms) noexcept {
        const std::uint32_t effective_bonfire =
            obs.override_bonfire_id >= 1000000
                ? static_cast<std::uint32_t>(obs.override_bonfire_id)
                : (obs.last_bonfire_id >= 1000000
                       ? static_cast<std::uint32_t>(obs.last_bonfire_id)
                       : 0u);

        if (!host_baseline_ready_) {
            if (effective_bonfire != 0) {
                last_host_bonfire_ = effective_bonfire;
                host_baseline_ready_ = true;
            }
            return std::nullopt;
        }

        // Case 1: Explicit warp queued on GameMan (+0x14 next_map + +0x20 warp_bonfire or +0xB50 override).
        if (obs.next_map_id != 0xFFFFFFFFu && world_sync::find_area(obs.next_map_id >> 16)) {
            std::uint32_t target_bonfire = 0;
            std::uint32_t target_spawn = 0;
            if (obs.warp_bonfire_id >= 1000000) {
                target_bonfire = static_cast<std::uint32_t>(obs.warp_bonfire_id);
            } else if (obs.override_bonfire_id >= 1000000) {
                target_bonfire = static_cast<std::uint32_t>(obs.override_bonfire_id);
                if (obs.spawn_entity_id > 0) {
                    target_spawn = static_cast<std::uint32_t>(obs.spawn_entity_id);
                }
            }
            if (target_bonfire != 0) {
                if (target_bonfire != last_sent_bonfire_ || obs.next_map_id != last_sent_map_) {
                    last_sent_bonfire_ = target_bonfire;
                    last_sent_map_ = obs.next_map_id;
                    const HostIdolWarp msg{obs.next_map_id, target_bonfire, target_spawn, ++host_seq_};
                    active_broadcast_ = msg;
                    next_broadcast_ms_ = now_ms + kBroadcastIntervalMs;
                    broadcast_expires_ms_ = now_ms + kBroadcastLifetimeMs;
                    return msg;
                }
                return std::nullopt;
            }
        }

        // Case 2: Host's active/last bonfire changed (e.g. same-map Idol travel via FieldArea).
        if (effective_bonfire != 0 && effective_bonfire != last_host_bonfire_) {
            const std::uint32_t inferred_map = map_id_from_bonfire_entity(effective_bonfire);
            last_host_bonfire_ = effective_bonfire;
            if (world_sync::find_area(inferred_map >> 16) &&
                effective_bonfire != last_sent_bonfire_) {
                last_sent_bonfire_ = effective_bonfire;
                last_sent_map_ = inferred_map;
                const HostIdolWarp msg{inferred_map, effective_bonfire, 0, ++host_seq_};
                active_broadcast_ = msg;
                next_broadcast_ms_ = now_ms + kBroadcastIntervalMs;
                broadcast_expires_ms_ = now_ms + kBroadcastLifetimeMs;
                return msg;
            }
        }
        return std::nullopt;
    }

    std::optional<HostIdolWarp> poll_host_rebroadcast(std::uint64_t now_ms) noexcept {
        if (!active_broadcast_) return std::nullopt;
        if (now_ms >= broadcast_expires_ms_) {
            active_broadcast_.reset();
            return std::nullopt;
        }
        if (now_ms >= next_broadcast_ms_) {
            next_broadcast_ms_ = now_ms + kBroadcastIntervalMs;
            return active_broadcast_;
        }
        return std::nullopt;
    }

    // Client: records an incoming warp from the host (deduplicated by seq).
    bool receive_host_warp(const HostIdolWarp& msg) noexcept {
        if (!is_valid_host_warp(msg) || msg.seq <= last_client_seq_) return false;
        last_client_seq_ = msg.seq;
        pending_client_warp_ = msg;
        return true;
    }

    [[nodiscard]] bool has_pending_warp() const noexcept { return pending_client_warp_.has_value(); }
    [[nodiscard]] std::optional<HostIdolWarp> pending_warp() const noexcept {
        return pending_client_warp_;
    }

    // Client: consumes the pending warp if allowed (auto_follow or manual trigger) and ready.
    std::optional<HostIdolWarp> consume_client_warp(bool in_world, bool cutscene, bool auto_follow,
                                                    bool manual_requested,
                                                    std::uint64_t now_ms) noexcept {
        if (!pending_client_warp_ || !in_world || cutscene) return std::nullopt;
        if (!auto_follow && !manual_requested) return std::nullopt;
        if (now_ms < client_cooldown_until_ms_) return std::nullopt;
        const HostIdolWarp warp = *pending_client_warp_;
        pending_client_warp_.reset();
        client_cooldown_until_ms_ = now_ms + kClientWarpCooldownMs;
        return warp;
    }

private:
    bool host_baseline_ready_ = false;
    std::uint32_t last_host_bonfire_ = 0;
    std::uint32_t last_sent_bonfire_ = 0;
    std::uint32_t last_sent_map_ = 0;
    std::uint32_t host_seq_ = 0;
    std::optional<HostIdolWarp> active_broadcast_;
    std::uint64_t next_broadcast_ms_ = 0;
    std::uint64_t broadcast_expires_ms_ = 0;

    std::optional<HostIdolWarp> pending_client_warp_;
    std::uint32_t last_client_seq_ = 0;
    std::uint64_t client_cooldown_until_ms_ = 0;
};

}  // namespace sekiro106::idol_warp
