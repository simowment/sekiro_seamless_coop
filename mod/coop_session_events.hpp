#pragma once

// Pure deterministic Co-op session event codec (0x8A), player life-cycle tracker
// (distinguishing in-place Sekiro resurrection from true death/Idol respawn),
// and boss-encounter HUD banner derivation.

#include "world_state.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace sekiro106::coop_events {

inline constexpr std::uint8_t kSessionEventMessageType = 0x8A;
inline constexpr std::size_t kSessionEventWireSize = 8;

enum class SessionEventKind : std::uint8_t {
    idol_rest = 1,    // Host rested at a Sculptor's Idol (world enemies respawned)
    resurrected = 2,  // Player performed an in-place Sekiro resurrection (0 -> >0 HP, same PlayerIns)
    true_death = 3,   // Player died and reloaded at a Sculptor's Idol
};

struct SessionEvent {
    SessionEventKind kind = SessionEventKind::idol_rest;
    std::uint8_t flags = 0;
    std::uint16_t param = 0;
    std::uint32_t area = 0;

    bool operator==(const SessionEvent&) const = default;
};

[[nodiscard]] inline bool encode_session_event(
    const SessionEvent& ev, std::array<std::uint8_t, kSessionEventWireSize>& out) noexcept {
    const auto raw_kind = static_cast<std::uint8_t>(ev.kind);
    if (raw_kind < 1U || raw_kind > 3U) return false;
    out[0] = raw_kind;
    out[1] = ev.flags;
    out[2] = static_cast<std::uint8_t>(ev.param & 0xFFU);
    out[3] = static_cast<std::uint8_t>((ev.param >> 8) & 0xFFU);
    out[4] = static_cast<std::uint8_t>(ev.area & 0xFFU);
    out[5] = static_cast<std::uint8_t>((ev.area >> 8) & 0xFFU);
    out[6] = static_cast<std::uint8_t>((ev.area >> 16) & 0xFFU);
    out[7] = static_cast<std::uint8_t>((ev.area >> 24) & 0xFFU);
    return true;
}

[[nodiscard]] inline bool decode_session_event(const std::uint8_t* data, std::size_t size,
                                               SessionEvent& out) noexcept {
    if (data == nullptr || size != kSessionEventWireSize) return false;
    if (data[0] < 1U || data[0] > 3U) return false;
    out.kind = static_cast<SessionEventKind>(data[0]);
    out.flags = data[1];
    out.param = static_cast<std::uint16_t>(data[2]) |
                static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[3]) << 8);
    out.area = static_cast<std::uint32_t>(data[4]) |
               (static_cast<std::uint32_t>(data[5]) << 8) |
               (static_cast<std::uint32_t>(data[6]) << 16) |
               (static_cast<std::uint32_t>(data[7]) << 24);
    return true;
}

[[nodiscard]] constexpr const char* session_event_toast(SessionEventKind kind) noexcept {
    switch (kind) {
        case SessionEventKind::idol_rest:
            return "rested at Sculptor's Idol (world reset)";
        case SessionEventKind::resurrected:
            return "resurrected in combat!";
        case SessionEventKind::true_death:
            return "died and respawned at Idol";
    }
    return "session event";
}

// Tracks local PlayerIns identity + HP across frames to distinguish in-place Sekiro
// Resurrection (same actor pointer, 0 -> >0 HP) from true death + Idol reload.
class PlayerLifeTracker {
public:
    void reset() noexcept {
        last_identity_ = 0;
        was_downed_ = false;
        initialized_ = false;
    }

    [[nodiscard]] std::optional<SessionEventKind> observe(std::uintptr_t identity,
                                                          bool has_vitals, std::int32_t hp,
                                                          std::int32_t max_hp) noexcept {
        if (identity == 0 || !has_vitals || max_hp <= 0) {
            // Loading screen or unloaded character: preserve was_downed_ across reload so we
            // can classify a post-death reload as true_death once the new PlayerIns appears.
            return std::nullopt;
        }
        const bool downed = (hp <= 0);
        if (!initialized_) {
            initialized_ = true;
            last_identity_ = identity;
            was_downed_ = downed;
            return std::nullopt;
        }

        if (identity == last_identity_) {
            if (was_downed_ && !downed) {
                was_downed_ = false;
                return SessionEventKind::resurrected;
            }
            was_downed_ = downed;
            return std::nullopt;
        }

        // PlayerIns pointer changed (area reload or respawn at Idol).
        const bool died_before_reload = was_downed_;
        last_identity_ = identity;
        was_downed_ = downed;
        if (died_before_reload && !downed) {
            return SessionEventKind::true_death;
        }
        return std::nullopt;
    }

private:
    std::uintptr_t last_identity_ = 0;
    bool was_downed_ = false;
    bool initialized_ = false;
};

struct BossBanner {
    bool visible = false;
    const char* name = "";
    bool local_fighting = false;
    bool peer_fighting = false;
    bool local_phase_two = false;
    bool peer_phase_two = false;
    bool synced = false;
};

// Summarizes any active boss encounter in the current paired area for the compact HUD.
[[nodiscard]] constexpr BossBanner summarize_boss_encounter(
    const world_sync::Snapshot& snap) noexcept {
    BossBanner out{};
    if (!snap.paired()) return out;
    const std::uint32_t active_any = snap.local.active | snap.peer.active;
    if (active_any == 0) return out;
    for (unsigned i = 0; i < std::size(world_sync::kBosses); ++i) {
        const std::uint32_t bit = 1u << i;
        if ((active_any & bit) == 0) continue;
        out.visible = true;
        out.name = world_sync::kBosses[i].name;
        out.local_fighting = (snap.local.active & bit) != 0;
        out.peer_fighting = (snap.peer.active & bit) != 0;
        out.local_phase_two = (snap.local.phases & bit) != 0;
        out.peer_phase_two = (snap.peer.phases & bit) != 0;
        out.synced = snap.same_encounter();
        return out;
    }
    return out;
}

}  // namespace sekiro106::coop_events
