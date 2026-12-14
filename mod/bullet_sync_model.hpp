#pragma once

// Pure deterministic model for native player projectile (SprjBulletEmitter / BulletIns) replication.
//
// Invariants:
//   - Only emitters owned by the local player are broadcast (never enemy/NPC projectiles).
//   - No raw pointers cross the wire; only BulletParam ID, scalar launch fields, target relation,
//     and finite 24-float world launch/aim block (96 bytes).
//   - Deduplicates active emitters by unique emitter handle so each shot emits once.
//   - Rate-limits inbound spawns to prevent flooding.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_set>

namespace sekiro106::bullet_sync {

inline constexpr std::uint8_t kMessageType = 0x8D;
inline constexpr std::size_t kTransformFloatCount = 24;  // 96 bytes = req + 0x40..+0x9F
inline constexpr std::size_t kWireSize = 32 + kTransformFloatCount * sizeof(float);  // 128 bytes
inline constexpr std::uint32_t kMaxSpawnsPerWindow = 16;
inline constexpr std::uint64_t kRateWindowMs = 1000;

inline constexpr std::uint32_t kFlagTargetIsPeer = 1u << 0;

struct BulletSpawnMsg {
    std::int32_t bullet_param_id = -1;
    std::int32_t field0 = -1;            // BulletCreateParam +0x00 (req +0x04)
    std::int32_t dummy_poly_id = -1;     // BulletCreateParam +0x08 (req +0x18)
    std::int32_t target_entity_id = -1;  // BulletCreateParam +0x14 (req +0x08)
    std::int32_t field6 = -1;            // BulletCreateParam +0x18 (req +0x0C)
    std::int32_t field7 = -1;            // BulletCreateParam +0x1C (req +0x14)
    std::uint32_t field6c = 0;           // BulletCreateParam +0x1B0 (req +0x38)
    std::uint32_t flags = 0;             // kFlagTargetIsPeer, etc.
    std::array<float, kTransformFloatCount> transform{};  // BulletCreateParam +0x610..+0x66F

    bool operator==(const BulletSpawnMsg&) const = default;
};

[[nodiscard]] inline bool is_valid_bullet_spawn(const BulletSpawnMsg& msg) noexcept {
    if (msg.bullet_param_id <= 0 || msg.bullet_param_id > 999999999) return false;
    for (float f : msg.transform) {
        if (!std::isfinite(f) || std::abs(f) > 100000.0f) return false;
    }
    return true;
}

inline bool encode_bullet_spawn(const BulletSpawnMsg& msg,
                                std::array<std::uint8_t, kWireSize>& out) noexcept {
    if (!is_valid_bullet_spawn(msg)) return false;
    std::memcpy(out.data() + 0, &msg.bullet_param_id, 4);
    std::memcpy(out.data() + 4, &msg.field0, 4);
    std::memcpy(out.data() + 8, &msg.dummy_poly_id, 4);
    std::memcpy(out.data() + 12, &msg.target_entity_id, 4);
    std::memcpy(out.data() + 16, &msg.field6, 4);
    std::memcpy(out.data() + 20, &msg.field7, 4);
    std::memcpy(out.data() + 24, &msg.field6c, 4);
    std::memcpy(out.data() + 28, &msg.flags, 4);
    std::memcpy(out.data() + 32, msg.transform.data(), kTransformFloatCount * sizeof(float));
    return true;
}

inline bool decode_bullet_spawn(const std::uint8_t* data, std::size_t size,
                                BulletSpawnMsg& out) noexcept {
    if (!data || size != kWireSize) return false;
    BulletSpawnMsg parsed{};
    std::memcpy(&parsed.bullet_param_id, data + 0, 4);
    std::memcpy(&parsed.field0, data + 4, 4);
    std::memcpy(&parsed.dummy_poly_id, data + 8, 4);
    std::memcpy(&parsed.target_entity_id, data + 12, 4);
    std::memcpy(&parsed.field6, data + 16, 4);
    std::memcpy(&parsed.field7, data + 20, 4);
    std::memcpy(&parsed.field6c, data + 24, 4);
    std::memcpy(&parsed.flags, data + 28, 4);
    std::memcpy(parsed.transform.data(), data + 32, kTransformFloatCount * sizeof(float));
    if (!is_valid_bullet_spawn(parsed)) return false;
    out = parsed;
    return true;
}

class BulletSyncModel {
public:
    void reset() {
        seen_emitters_.clear();
        window_start_ms_ = 0;
        window_spawns_ = 0;
    }

    // Tracks active emitter IDs seen on the current frame and returns true only for newly
    // observed local-player emitters (pruning IDs no longer in the active list).
    void begin_frame() { current_frame_ids_.clear(); }

    bool observe_active_emitter(std::uint32_t emitter_id, bool is_local_player_owner) {
        if (emitter_id == 0 || emitter_id == 0xFFFFFFFFu) return false;
        current_frame_ids_.insert(emitter_id);
        if (!is_local_player_owner) return false;
        return seen_emitters_.insert(emitter_id).second;
    }

    void end_frame() {
        std::erase_if(seen_emitters_, [&](std::uint32_t id) {
            return !current_frame_ids_.contains(id);
        });
    }

    bool allow_inbound_spawn(std::uint64_t now_ms) noexcept {
        if (window_start_ms_ == 0 || now_ms >= window_start_ms_ + kRateWindowMs) {
            window_start_ms_ = now_ms;
            window_spawns_ = 0;
        }
        if (window_spawns_ >= kMaxSpawnsPerWindow) return false;
        ++window_spawns_;
        return true;
    }

private:
    std::unordered_set<std::uint32_t> seen_emitters_;
    std::unordered_set<std::uint32_t> current_frame_ids_;
    std::uint64_t window_start_ms_ = 0;
    std::uint32_t window_spawns_ = 0;
};

}  // namespace sekiro106::bullet_sync
