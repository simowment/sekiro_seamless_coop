#pragma once

// Pure deterministic reconciliation and pose-blending math for host-authoritative Co-op enemy sync.
// Kept free of Win32 / engine memory access so every edge case (packet loss, duplication,
// reordering, concurrent host+client hits, death latching, Idol respawn, yaw wraparound) is
// directly unit-testable.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace sekiro106::enemy_sync {

struct HostEnemyState {
    std::uint32_t entity_id = 0;
    std::int32_t hp = 0;
    std::int32_t posture = 0;
    std::uint32_t ack_hp_damage = 0;
    std::uint32_t ack_posture_damage = 0;
    std::uint32_t generation = 0;
};
static_assert(sizeof(HostEnemyState) == 24);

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
};
static_assert(sizeof(EnemyPose) == 20);

enum class PoseAction { none, blend, snap };

inline constexpr float kPoseDeadzoneMeters = 0.35f;
inline constexpr float kPoseVerticalDeadzoneMeters = 0.25f;
inline constexpr float kPoseSnapHorizontalMeters = 6.0f;
inline constexpr float kPoseSnapVerticalMeters = 4.0f;
inline constexpr float kPoseBlendAlpha = 0.35f;
inline constexpr float kPi = 3.14159265358979323846f;

[[nodiscard]] inline bool is_pose_finite(const EnemyPose& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(p.yaw);
}

[[nodiscard]] inline float wrap_angle(float radians) noexcept {
    while (radians > kPi) radians -= 2.0f * kPi;
    while (radians < -kPi) radians += 2.0f * kPi;
    return radians;
}

[[nodiscard]] inline float blend_angle(float current, float target, float alpha) noexcept {
    const float diff = wrap_angle(target - current);
    return wrap_angle(current + diff * alpha);
}

[[nodiscard]] inline PoseAction compute_pose_correction(const EnemyPose& current,
                                                        const EnemyPose& host,
                                                        EnemyPose& out) noexcept {
    if (!is_pose_finite(current) || !is_pose_finite(host)) return PoseAction::none;
    const float dx = host.x - current.x;
    const float dy = host.y - current.y;
    const float dz = host.z - current.z;
    const float dist_xz = std::sqrt(dx * dx + dz * dz);
    const float abs_dy = std::abs(dy);

    if (dist_xz < kPoseDeadzoneMeters && abs_dy < kPoseDeadzoneMeters) {
        return PoseAction::none;
    }
    if (dist_xz > kPoseSnapHorizontalMeters || abs_dy > kPoseSnapVerticalMeters) {
        out = host;
        return PoseAction::snap;
    }
    out.entity_id = host.entity_id;
    out.x = current.x + dx * kPoseBlendAlpha;
    out.z = current.z + dz * kPoseBlendAlpha;
    out.y = (abs_dy >= kPoseVerticalDeadzoneMeters) ? (current.y + dy * kPoseBlendAlpha) : current.y;
    out.yaw = blend_angle(current.yaw, host.yaw, kPoseBlendAlpha);
    return PoseAction::blend;
}

// Host-side per-enemy ledger: deduplicates cumulative client damage and detects enemy respawns.
struct HostEnemyLedgerEntry {
    std::uint32_t generation = 0;
    std::uint32_t applied_hp_damage = 0;
    std::uint32_t applied_posture_damage = 0;
    bool was_dead = false;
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
    bool initialized = false;
};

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

    if (!entry.initialized || entry.generation != host.generation) {
        entry.generation = host.generation;
        entry.total_hp_damage = host.ack_hp_damage;
        entry.total_posture_damage = host.ack_posture_damage;
        entry.last_written_hp = std::max(0, host.hp);
        entry.last_written_posture = std::max(0, host.posture);
        entry.initialized = true;
        out.target_hp = entry.last_written_hp;
        out.target_posture = entry.last_written_posture;
        out.death_latched = (host.hp <= 0);
        return out;
    }

    // Host confirmed death: latch cleanly so local AI/regen cannot keep the enemy alive.
    if (host.hp <= 0) {
        entry.last_written_hp = 0;
        entry.last_written_posture = 0;
        out.target_hp = 0;
        out.target_posture = 0;
        out.death_latched = true;
        return out;
    }

    // Measure local damage dealt by the client since our last write.
    if (current_hp < entry.last_written_hp) {
        entry.total_hp_damage += static_cast<std::uint32_t>(entry.last_written_hp - current_hp);
    }
    if (current_posture < entry.last_written_posture) {
        entry.total_posture_damage +=
            static_cast<std::uint32_t>(entry.last_written_posture - current_posture);
    }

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

}  // namespace sekiro106::enemy_sync
