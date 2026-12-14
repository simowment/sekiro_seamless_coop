#pragma once

// Co-op partner awareness, callout pings (0x88), event toast feed, and safe regroup warp.
//
// Pure bearing, warp-eligibility, and ping-wire helpers live inline here so they can be
// unit-tested directly without game memory.

#include "coop_rules.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sekiro106::coop_partner {

inline constexpr std::uint8_t kPingMessageType = 0x88;
inline constexpr std::size_t kPingWireSize = 13;  // u8 kind + 3 x f32 xyz
inline constexpr float kMaxSafeWarpDistanceMeters = 500.0f;
inline constexpr float kWarpFollowDistanceMeters = 1.5f;
inline constexpr float kWarpVerticalMarginMeters = 0.20f;
inline constexpr unsigned long long kWarpCooldownMs = 3000;
inline constexpr unsigned long long kEventLifetimeMs = 6000;

enum class PingKind : std::uint8_t {
    regroup = 1,
    danger = 2,
    ready = 3,
};

struct PingMessage {
    PingKind kind = PingKind::regroup;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct PartnerBearing {
    float distance_m = 0.0f;
    float height_delta_m = 0.0f;
    const char* direction = "";
    bool valid = false;
};

enum class WarpBlockReason {
    none,
    disabled_by_rules,
    not_connected,
    peer_position_unknown,
    local_player_downed,
    peer_downed,
    too_far_different_area,
    cooldown_active,
    world_unavailable,
};

struct PartnerHudState {
    bool connected = false;
    bool has_vitals = false;
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t posture = 0;
    std::int32_t max_posture = 0;
    bool downed = false;
    PartnerBearing bearing{};
    WarpBlockReason warp_block = WarpBlockReason::not_connected;
};

struct EventToast {
    std::string text;
    unsigned long long expires_ms = 0;
};

[[nodiscard]] inline const char* ping_label(PingKind kind) noexcept {
    switch (kind) {
        case PingKind::regroup: return "Regroup here!";
        case PingKind::danger: return "Enemy ahead!";
        case PingKind::ready: return "Ready!";
    }
    return "Ping";
}

[[nodiscard]] inline const char* warp_block_message(WarpBlockReason reason) noexcept {
    switch (reason) {
        case WarpBlockReason::none: return "Ready";
        case WarpBlockReason::disabled_by_rules: return "Disabled in current rules (Co-op only)";
        case WarpBlockReason::not_connected: return "Waiting for partner connection";
        case WarpBlockReason::peer_position_unknown: return "Partner position not yet received";
        case WarpBlockReason::local_player_downed: return "Cannot warp while downed";
        case WarpBlockReason::peer_downed: return "Partner is currently downed";
        case WarpBlockReason::too_far_different_area:
            return "Partner is too far away (different loaded area)";
        case WarpBlockReason::cooldown_active: return "Warp cooling down (3 s)";
        case WarpBlockReason::world_unavailable: return "Waiting for both worlds outside a boss fight";
    }
    return "Unavailable";
}

[[nodiscard]] inline bool encode_ping(const PingMessage& msg,
                                      std::array<std::uint8_t, kPingWireSize>& out) noexcept {
    if (!std::isfinite(msg.x) || !std::isfinite(msg.y) || !std::isfinite(msg.z)) return false;
    const auto raw_kind = static_cast<std::uint8_t>(msg.kind);
    if (raw_kind < 1U || raw_kind > 3U) return false;
    out[0] = raw_kind;
    std::memcpy(out.data() + 1, &msg.x, sizeof(float));
    std::memcpy(out.data() + 5, &msg.y, sizeof(float));
    std::memcpy(out.data() + 9, &msg.z, sizeof(float));
    return true;
}

[[nodiscard]] inline bool decode_ping(const std::uint8_t* data, std::size_t size,
                                      PingMessage& out) noexcept {
    if (data == nullptr || size != kPingWireSize) return false;
    if (data[0] < 1U || data[0] > 3U) return false;
    PingMessage parsed{};
    parsed.kind = static_cast<PingKind>(data[0]);
    std::memcpy(&parsed.x, data + 1, sizeof(float));
    std::memcpy(&parsed.y, data + 5, sizeof(float));
    std::memcpy(&parsed.z, data + 9, sizeof(float));
    if (!std::isfinite(parsed.x) || !std::isfinite(parsed.y) || !std::isfinite(parsed.z)) {
        return false;
    }
    out = parsed;
    return true;
}

// Computes distance, height difference, and 8-way relative compass label from local player to peer.
// Sekiro 1.06 uses DirectX left-handed Y-up coordinates (verified from live Host/Client frames):
// forward vector = (-sin(yaw), -cos(yaw)); right vector = up x fwd = (-cos(yaw), +sin(yaw)).
[[nodiscard]] inline PartnerBearing compute_partner_bearing(const float (&local_xyz)[3],
                                                            float local_yaw,
                                                            const float (&peer_xyz)[3]) noexcept {
    PartnerBearing result{};
    if (!std::isfinite(local_xyz[0]) || !std::isfinite(local_xyz[1]) ||
        !std::isfinite(local_xyz[2]) || !std::isfinite(local_yaw) ||
        !std::isfinite(peer_xyz[0]) || !std::isfinite(peer_xyz[1]) ||
        !std::isfinite(peer_xyz[2])) {
        return result;
    }
    const float dx = peer_xyz[0] - local_xyz[0];
    const float dy = peer_xyz[1] - local_xyz[1];
    const float dz = peer_xyz[2] - local_xyz[2];
    result.distance_m = std::sqrt(dx * dx + dy * dy + dz * dz);
    result.height_delta_m = dy;
    result.valid = true;

    const float horiz_sq = dx * dx + dz * dz;
    if (horiz_sq < 0.25f) {
        result.direction = "Here";
        return result;
    }
    const float fwd_x = -std::sin(local_yaw);
    const float fwd_z = -std::cos(local_yaw);
    const float right_x = -std::cos(local_yaw);
    const float right_z = std::sin(local_yaw);

    const float forward_dot = dx * fwd_x + dz * fwd_z;
    const float right_dot = dx * right_x + dz * right_z;
    constexpr float kPi = 3.14159265358979323846f;
    // Angle in [-pi, pi], 0 = straight ahead, +pi/2 = right, -pi/2 = left.
    const float angle = std::atan2(right_dot, forward_dot);
    constexpr float kSector = kPi / 8.0f;
    if (angle >= -kSector && angle < kSector) {
        result.direction = "Ahead";
    } else if (angle >= kSector && angle < 3.0f * kSector) {
        result.direction = "Ahead-Right";
    } else if (angle >= 3.0f * kSector && angle < 5.0f * kSector) {
        result.direction = "Right";
    } else if (angle >= 5.0f * kSector && angle < 7.0f * kSector) {
        result.direction = "Behind-Right";
    } else if (angle <= -kSector && angle > -3.0f * kSector) {
        result.direction = "Ahead-Left";
    } else if (angle <= -3.0f * kSector && angle > -5.0f * kSector) {
        result.direction = "Left";
    } else if (angle <= -5.0f * kSector && angle > -7.0f * kSector) {
        result.direction = "Behind-Left";
    } else {
        result.direction = "Behind";
    }
    return result;
}

[[nodiscard]] inline WarpBlockReason evaluate_warp_eligibility(
    const coop_rules::CoopSettings& rules, bool connected, bool have_positions,
    float distance_m, bool local_alive, bool peer_alive, unsigned long long now_ms,
    unsigned long long cooldown_until_ms) noexcept {
    if (!coop_rules::is_partner_warp_allowed(rules)) return WarpBlockReason::disabled_by_rules;
    if (!connected) return WarpBlockReason::not_connected;
    if (!have_positions || !std::isfinite(distance_m)) {
        return WarpBlockReason::peer_position_unknown;
    }
    if (!local_alive) return WarpBlockReason::local_player_downed;
    if (!peer_alive) return WarpBlockReason::peer_downed;
    if (distance_m > kMaxSafeWarpDistanceMeters) return WarpBlockReason::too_far_different_area;
    if (now_ms < cooldown_until_ms) return WarpBlockReason::cooldown_active;
    return WarpBlockReason::none;
}

inline void compute_warp_destination(const float (&peer_xyz)[3], float peer_yaw,
                                     float (&out_xyz)[3]) noexcept {
    // Place 1.5 m behind the partner's facing direction with a small vertical margin.
    const float back_x = std::sin(peer_yaw);
    const float back_z = std::cos(peer_yaw);
    out_xyz[0] = peer_xyz[0] + back_x * kWarpFollowDistanceMeters;
    out_xyz[1] = peer_xyz[1] + kWarpVerticalMarginMeters;
    out_xyz[2] = peer_xyz[2] + back_z * kWarpFollowDistanceMeters;
}

// Runtime API (thread-safe except tick(), which runs on the game thread).
void set_connected(bool connected) noexcept;
void request_warp_to_partner() noexcept;
void request_ping(PingKind kind) noexcept;
void post_event(const std::string& message) noexcept;

void receive_ping(const std::uint8_t* data, std::size_t size) noexcept;
void tick(bool active, bool can_regroup) noexcept;

[[nodiscard]] PartnerHudState hud_state() noexcept;
[[nodiscard]] std::vector<std::string> active_events() noexcept;

}  // namespace sekiro106::coop_partner
