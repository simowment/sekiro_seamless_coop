#pragma once

// Pure deterministic planner for safe, host-authoritative Sekiro 1.06 event-flag sync.
//
// Security & save-safety invariants:
//   - Only flag IDs compiled into the local verified catalogues (kAreas, kMilestones, kBosses)
//     are ever emitted. No raw flag ID or memory address is ever accepted from the network.
//   - Only monotonic 0 -> 1 transitions (host has flag set, client does not) are planned.
//   - Only active while both peers are paired in the exact same loaded area with no cutscene.
//   - Boss completion sync is strictly scoped to bosses belonging to the current area so
//     joining a later-game host never marks unrelated bosses dead in the client's save.
//   - Story checkpoints and one-time treasure pickups default to OFF to protect questlines
//     and personal inventory.

#include "world_state.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sekiro106::world_sync {

struct FlagSyncPolicy {
    bool enabled = false;
    bool sync_interactions = true;       // Doors, gates, shortcuts, levers in current area
    bool sync_idols = true;              // Sculptor's Idols in current area
    bool sync_encounters = true;         // Mini-boss / area encounters in current area
    bool sync_same_area_bosses = true;   // Boss completions belonging to current area only
    bool sync_story_checkpoints = false; // Opt-in only (protects personal quest branches)
    bool sync_pickups = false;           // Opt-in only (protects personal inventory)

    bool operator==(const FlagSyncPolicy&) const = default;
};

enum class PlannedFlagKind : std::uint8_t {
    interaction = 1,
    idol = 2,
    encounter = 3,
    boss_completion = 4,
    story = 5,
    pickup = 6,
};

struct PlannedFlag {
    std::uint32_t flag_id = 0;
    PlannedFlagKind kind = PlannedFlagKind::interaction;

    bool operator==(const PlannedFlag&) const = default;
};

struct ApplyStats {
    std::uint64_t applied = 0;
    std::uint64_t failed = 0;
    std::uint64_t interactions = 0;
    std::uint64_t idols = 0;
    std::uint64_t encounters = 0;
    std::uint64_t bosses = 0;
};

// Exact flag-ID encoding verified from SprjEventFlagMan::ResolvePage (FUN_1406c63f0):
//   category = (id / 10000000) % 10
//   map      = (id / 100000) % 100
//   block    = (id / 10000) % 10
//   page     = (id / 1000) % 10
//   bit      = id % 1000
// Regional page-0 flags (idols, encounters, interactions, stories) use category=1, page=0.
[[nodiscard]] constexpr std::uint32_t regional_flag_id(const Area& area,
                                                       std::uint32_t offset) noexcept {
    return 10000000u + static_cast<std::uint32_t>(area.map) * 100000u +
           static_cast<std::uint32_t>(area.block) * 10000u + offset;
}

[[nodiscard]] inline std::vector<PlannedFlag> plan_world_flag_writes(
    const Snapshot& snap, bool is_host, const FlagSyncPolicy& policy,
    std::size_t max_per_tick = 4) {
    std::vector<PlannedFlag> out;
    if (is_host || !policy.enabled || !snap.paired() || max_per_tick == 0) return out;

    const Area* area = find_area(snap.area);
    const Milestones* milestones = find_milestones(snap.area);
    if (!area || !milestones) return out;
    if (!valid_world(*area, snap.local) || !valid_world(*area, snap.peer)) return out;

    auto emit = [&](std::uint32_t flag_id, PlannedFlagKind kind) -> bool {
        if (flag_id == 0) return false;
        out.push_back({flag_id, kind});
        return out.size() >= max_per_tick;
    };

    // 1. Map interactions (doors, gates, shortcuts, levers) in current area.
    if (policy.sync_interactions) {
        const std::uint16_t missing =
            static_cast<std::uint16_t>(snap.peer.interactions & ~snap.local.interactions);
        for (unsigned i = 0; i < milestones->interaction_count; ++i) {
            if ((missing & (1u << i)) != 0) {
                if (emit(regional_flag_id(*area, milestones->interactions[i]),
                         PlannedFlagKind::interaction)) {
                    return out;
                }
            }
        }
    }

    // 2. Sculptor's Idols in current area.
    if (policy.sync_idols) {
        const std::uint16_t missing =
            static_cast<std::uint16_t>(snap.peer.idols & ~snap.local.idols);
        for (unsigned i = 0; i < area->idol_count; ++i) {
            if ((missing & (1u << i)) != 0) {
                if (emit(regional_flag_id(*area, i), PlannedFlagKind::idol)) return out;
            }
        }
    }

    // 3. Cleared encounters (mini-bosses / gated area skirmishes) in current area.
    if (policy.sync_encounters) {
        const std::uint16_t missing =
            static_cast<std::uint16_t>(snap.peer.encounters & ~snap.local.encounters);
        for (unsigned i = 0; i < area->encounter_count; ++i) {
            if ((missing & (1u << i)) != 0) {
                if (emit(regional_flag_id(*area, area->encounters[i]),
                         PlannedFlagKind::encounter)) {
                    return out;
                }
            }
        }
    }

    // 4. Same-area boss completions only (never touch bosses belonging to other maps).
    if (policy.sync_same_area_bosses) {
        const std::uint32_t missing = snap.peer.resolved & ~snap.local.resolved;
        for (unsigned i = 0; i < std::size(kBosses); ++i) {
            const auto& boss = kBosses[i];
            if (boss.map != area->map || boss.block != area->block) continue;
            if ((missing & (1u << i)) != 0) {
                if (emit(boss.completion, PlannedFlagKind::boss_completion)) return out;
            }
        }
    }

    // 5. Optional story checkpoints (off by default).
    if (policy.sync_story_checkpoints) {
        const std::uint16_t missing =
            static_cast<std::uint16_t>(snap.peer.stories & ~snap.local.stories);
        for (unsigned i = 0; i < milestones->story_count; ++i) {
            if ((missing & (1u << i)) != 0) {
                if (emit(regional_flag_id(*area, milestones->stories[i]), PlannedFlagKind::story)) {
                    return out;
                }
            }
        }
    }

    // 6. Optional area treasure pickups (off by default).
    if (policy.sync_pickups && snap.local.pickups_valid && snap.peer.pickups_valid) {
        for (unsigned i = 0; i < milestones->treasure_count; ++i) {
            const std::uint32_t mask = 1u << (i % 32);
            const std::size_t word = i / 32;
            if ((snap.peer.pickups[word] & mask) != 0 && (snap.local.pickups[word] & mask) == 0) {
                if (emit(milestones->treasures[i], PlannedFlagKind::pickup)) return out;
            }
        }
    }

    return out;
}

}  // namespace sekiro106::world_sync
