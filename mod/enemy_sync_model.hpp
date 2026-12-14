#pragma once

// Pure deterministic reconciliation and pose-blending math for host-authoritative Co-op enemy sync.
// Kept free of Win32 / engine memory access so every edge case (packet loss, duplication,
// reordering, concurrent host+client hits, death latching, Idol respawn, yaw wraparound) is
// directly unit-testable.

#include "vital_scale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace sekiro106::enemy_sync {

// Team Type in the 1.06 EMEVD definitions. The map's "Enemies" collection also
// contains friendly NPCs, invisible objects and disabled actors, even with nonzero HP.
constexpr bool is_combatant_team(std::int32_t team) noexcept {
    switch (team) {
        case 6: case 7: case 9: case 10:
        case 23: case 24: case 25: case 27: case 29: case 33:
            return true;
        default:
            return false;
    }
}

struct HostEnemyState {
    std::uint32_t entity_id = 0;
    std::int32_t hp = 0;
    std::int32_t posture = 0;
    std::uint32_t ack_hp_damage = 0;
    std::uint32_t ack_posture_damage = 0;
    std::uint32_t generation = 0;
    std::int32_t max_hp = 0;
    std::int32_t max_posture = 0;
    std::uint16_t net_id = UINT16_MAX;
    std::uint16_t team = 0;
};
static_assert(sizeof(HostEnemyState) == 36);

constexpr bool is_valid_state(const HostEnemyState& state) noexcept {
    return state.entity_id && state.entity_id != UINT32_MAX && state.net_id != UINT16_MAX &&
           is_combatant_team(state.team) && state.max_hp > 0 &&
           state.hp >= 0 && state.hp <= state.max_hp &&
           state.posture >= 0 && state.posture <= state.max_posture;
}

struct ClientEnemyDamage {
    std::uint32_t entity_id = 0;
    std::uint32_t total_hp_damage = 0;
    std::uint32_t total_posture_damage = 0;
    std::uint32_t generation = 0;
};
static_assert(sizeof(ClientEnemyDamage) == 16);

struct EnemyPose {
    std::uint32_t entity_id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    std::uint32_t generation = 0;
};
static_assert(sizeof(EnemyPose) == 24);

enum class PoseAction { none, blend, snap };

inline constexpr float kPoseDeadzoneMeters = 0.35f;
inline constexpr float kPoseVerticalDeadzoneMeters = 0.25f;
inline constexpr float kPoseSnapHorizontalMeters = 6.0f;
inline constexpr float kPoseSnapVerticalMeters = 4.0f;
inline constexpr float kPoseBlendAlpha = 0.35f;
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kPoseYawDeadzoneRadians = kPi / 15.0f;  // 12 degrees

[[nodiscard]] inline bool is_valid_pose(const EnemyPose& p) noexcept {
    // Same world-space envelope as the player transform in src/protocol.cpp.
    constexpr float max_position = 1'000'000.0f;
    return p.entity_id && p.entity_id != UINT32_MAX &&
           std::abs(p.x) <= max_position && std::abs(p.y) <= max_position &&
           std::abs(p.z) <= max_position && std::abs(p.yaw) <= 10'000.0f;
}

[[nodiscard]] inline float wrap_angle(float radians) noexcept {
    return std::remainder(radians, 2.0f * kPi);
}

[[nodiscard]] inline PoseAction compute_pose_correction(const EnemyPose& current,
                                                        const EnemyPose& host,
                                                        EnemyPose& out) noexcept {
    if (current.entity_id != host.entity_id || current.generation != host.generation ||
        !is_valid_pose(current) || !is_valid_pose(host)) {
        return PoseAction::none;
    }
    const float dx = host.x - current.x;
    const float dy = host.y - current.y;
    const float dz = host.z - current.z;
    const float dist_xz = std::sqrt(dx * dx + dz * dz);
    const float abs_dy = std::abs(dy);

    const float yaw = wrap_angle(current.yaw);
    const float yaw_delta = wrap_angle(wrap_angle(host.yaw) - yaw);
    const bool horizontal = dist_xz >= kPoseDeadzoneMeters;
    const bool vertical = abs_dy >= kPoseVerticalDeadzoneMeters;
    const bool turning = std::abs(yaw_delta) >= kPoseYawDeadzoneRadians;
    if (!horizontal && !vertical && !turning) {
        return PoseAction::none;
    }
    if (dist_xz > kPoseSnapHorizontalMeters || abs_dy > kPoseSnapVerticalMeters) {
        out = host;
        return PoseAction::snap;
    }
    out.entity_id = host.entity_id;
    out.generation = host.generation;
    out.x = horizontal ? current.x + dx * kPoseBlendAlpha : current.x;
    out.z = horizontal ? current.z + dz * kPoseBlendAlpha : current.z;
    out.y = vertical ? current.y + dy * kPoseBlendAlpha : current.y;
    out.yaw = turning ? wrap_angle(yaw + yaw_delta * kPoseBlendAlpha) : current.yaw;
    return PoseAction::blend;
}

// Host-side per-enemy ledger: deduplicates cumulative client damage and detects enemy respawns.
struct HostEnemyLedgerEntry {
    std::uint32_t generation = 0;
    std::uint32_t applied_hp_damage = 0;
    std::uint32_t applied_posture_damage = 0;
    bool was_dead = false;
    std::uintptr_t actor{};
    std::uint16_t net_id{UINT16_MAX};
    std::uint16_t team{};
};

struct HostDamageDelta {
    std::int32_t hp_delta = 0;       // non-negative amount to subtract from host HP
    std::int32_t posture_delta = 0;  // non-negative amount to subtract from host posture
};

inline void observe_host_vitals(HostEnemyLedgerEntry& entry, std::int32_t current_hp) noexcept {
    if (current_hp <= 0) {
        entry.was_dead = true;
    } else if (entry.was_dead) {
        // Enemy respawned (e.g., Sculptor's Idol rest): advance generation and reset client acks.
        ++entry.generation;
        entry.applied_hp_damage = 0;
        entry.applied_posture_damage = 0;
        entry.was_dead = false;
    }
}

inline void observe_host_actor(HostEnemyLedgerEntry& entry, std::uintptr_t actor,
                               const HostEnemyState& sample) noexcept {
    if (entry.actor && (entry.actor != actor || entry.net_id != sample.net_id ||
                        entry.team != sample.team)) {
        // Loading a cell may replace the actor without an intervening zero-HP frame.
        const auto generation = entry.generation + 1;
        entry = {};
        entry.generation = generation;
    }
    entry.actor = actor;
    entry.net_id = sample.net_id;
    entry.team = sample.team;
    observe_host_vitals(entry, sample.hp);
}

[[nodiscard]] inline HostDamageDelta consume_client_damage(HostEnemyLedgerEntry& entry,
                                                           const ClientEnemyDamage& msg) noexcept {
    HostDamageDelta delta{};
    if (msg.generation != entry.generation) return delta;
    if (msg.total_hp_damage > entry.applied_hp_damage) {
        const std::uint32_t diff = msg.total_hp_damage - entry.applied_hp_damage;
        delta.hp_delta = static_cast<std::int32_t>(
            std::min<std::uint32_t>(diff, static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())));
        entry.applied_hp_damage = msg.total_hp_damage;
    }
    if (msg.total_posture_damage > entry.applied_posture_damage) {
        const std::uint32_t diff = msg.total_posture_damage - entry.applied_posture_damage;
        delta.posture_delta = static_cast<std::int32_t>(
            std::min<std::uint32_t>(diff, static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())));
        entry.applied_posture_damage = msg.total_posture_damage;
    }
    return delta;
}

// Client-side per-enemy ledger: tracks optimistic unacked damage so hits never snap back and
// retries automatically across UDP packet loss until host ack catches up.
struct ClientEnemyLedgerEntry {
    std::uint32_t generation = 0;
    std::uint32_t total_hp_damage = 0;
    std::uint32_t total_posture_damage = 0;
    std::int32_t last_written_hp = 0;
    std::int32_t last_written_posture = 0;
    std::uint32_t ack_hp_damage = 0;
    std::uint32_t ack_posture_damage = 0;
    bool initialized = false;
    bool confirmed_dead = false;
    std::uintptr_t actor{};
    std::uint16_t net_id{UINT16_MAX};
    std::uint16_t team{};
};

constexpr bool can_drive_actor(const ClientEnemyLedgerEntry& entry, std::uintptr_t actor,
                               std::uint32_t generation, std::uint16_t net_id,
                               std::int32_t team) noexcept {
    return entry.initialized && !entry.confirmed_dead && entry.generation == generation &&
           entry.actor == actor && entry.net_id == net_id && entry.team == team;
}

// Neither cumulative acknowledgement can go backwards during the same life.
template <typename Previous>
[[nodiscard]] inline bool is_stale_state(const Previous& previous, const HostEnemyState& host) noexcept {
    if (previous.generation != host.generation) return host.generation < previous.generation;
    return host.ack_hp_damage < previous.ack_hp_damage ||
           host.ack_posture_damage < previous.ack_posture_damage;
}

struct ClientReconcileResult {
    std::int32_t target_hp = 0;
    std::int32_t target_posture = 0;
    bool send_damage = false;
    ClientEnemyDamage outbound_damage{};
    bool death_latched = false;
};

[[nodiscard]] inline ClientReconcileResult reconcile_client_enemy(ClientEnemyLedgerEntry& entry,
                                                                  const HostEnemyState& host,
                                                                  std::int32_t current_hp,
                                                                  std::int32_t current_posture) noexcept {
    ClientReconcileResult out{};

    if (entry.initialized && is_stale_state(entry, host)) {
        out.target_hp = current_hp;
        out.target_posture = current_posture;
        return out;
    }

    entry.ack_hp_damage = host.ack_hp_damage;
    entry.ack_posture_damage = host.ack_posture_damage;
    if (!entry.initialized || entry.generation != host.generation) {
        entry.generation = host.generation;
        entry.total_hp_damage = host.ack_hp_damage;
        entry.total_posture_damage = host.ack_posture_damage;
        entry.last_written_hp = std::max(0, host.hp);
        entry.last_written_posture = host.hp <= 0 ? 0 : std::max(0, host.posture);
        entry.initialized = true;
        out.target_hp = entry.last_written_hp;
        out.target_posture = entry.last_written_posture;
        entry.confirmed_dead = host.hp <= 0;
        out.death_latched = entry.confirmed_dead;
        return out;
    }

    // Host confirmed death: latch cleanly so local AI/regen cannot keep the enemy alive.
    if (entry.confirmed_dead || host.hp <= 0) {
        entry.confirmed_dead = true;
        entry.last_written_hp = 0;
        entry.last_written_posture = 0;
        out.target_hp = 0;
        out.target_posture = 0;
        out.death_latched = true;
        return out;
    }

    // Overkill and posture breaks can overshoot zero. Do not send the overshoot, or let
    // cumulative damage wrap back below an acknowledgement during a long fight.
    const auto accumulate = [](std::uint32_t& total, std::int32_t last, std::int32_t current) {
        const auto lost = static_cast<std::uint32_t>(std::max(0, last - std::max(0, current)));
        total += std::min(lost, std::numeric_limits<std::uint32_t>::max() - total);
    };
    accumulate(entry.total_hp_damage, entry.last_written_hp, current_hp);
    accumulate(entry.total_posture_damage, entry.last_written_posture, current_posture);

    // Never let our cumulative total fall behind what the host already acked.
    if (entry.total_hp_damage < host.ack_hp_damage) entry.total_hp_damage = host.ack_hp_damage;
    if (entry.total_posture_damage < host.ack_posture_damage) {
        entry.total_posture_damage = host.ack_posture_damage;
    }

    const std::uint32_t unacked_hp = entry.total_hp_damage - host.ack_hp_damage;
    const std::uint32_t unacked_posture = entry.total_posture_damage - host.ack_posture_damage;

    const std::int64_t predicted_hp =
        static_cast<std::int64_t>(host.hp) - static_cast<std::int64_t>(unacked_hp);
    const std::int64_t predicted_posture =
        static_cast<std::int64_t>(host.posture) - static_cast<std::int64_t>(unacked_posture);

    out.target_hp = static_cast<std::int32_t>(std::max<std::int64_t>(0, predicted_hp));
    out.target_posture = static_cast<std::int32_t>(std::max<std::int64_t>(0, predicted_posture));
    entry.last_written_hp = out.target_hp;
    entry.last_written_posture = out.target_posture;

    if (unacked_hp > 0 || unacked_posture > 0) {
        out.send_damage = true;
        out.outbound_damage = {host.entity_id, entry.total_hp_damage, entry.total_posture_damage,
                               entry.generation};
    }
    return out;
}

// Validates a NetAIManipulator position (0x1C) + action (0x158) record against the exact
// bounds checked by FUN_1407ea5c0 and FUN_1407eb2a0 before writing to WCM+0x630:
//   - position[0..23]: 6 finite floats (xyz + rot xyz); non-finite values trigger NaN traps.
//   - action[0x140]: u32 cmd count <= 16 (buffer holds 16 u32s at +0x00..0x3F).
//   - action[0x141]: u64 param count <= 32 (buffer holds 32 u64s at +0x40..0x13F).
//   - action[0x148]: u32 target mode <= 2 (0=none, 1=chr net_id, 2=world pos).
[[nodiscard]] inline bool is_valid_netai_record(const std::uint8_t* position, std::size_t pos_size,
                                                const std::uint8_t* action,
                                                std::size_t action_size) noexcept {
    if (!position || pos_size < 24 || !action || action_size < 0x158) return false;
    float floats[6] = {};
    std::memcpy(floats, position, sizeof(floats));
    for (float f : floats) {
        if (!std::isfinite(f) || std::fabs(f) > 1.0e5f) return false;
    }
    const std::uint8_t cmd_count = action[0x140];
    const std::uint8_t param_count = action[0x141];
    std::uint32_t target_mode = 0;
    std::memcpy(&target_mode, action + 0x148, sizeof(target_mode));
    if (cmd_count > 16 || param_count > 32 || target_mode > 2) return false;
    if (target_mode == 2) {
        float target_xyz[3] = {};
        std::memcpy(target_xyz, action + 0x14C, sizeof(target_xyz));
        for (float f : target_xyz) {
            if (!std::isfinite(f) || std::fabs(f) > 1.0e5f) return false;
        }
    }
    return true;
}

}  // namespace sekiro106::enemy_sync
