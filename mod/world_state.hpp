#pragma once

#include "world_milestones.hpp"

#include <array>
#include <bit>
#include <cstdint>

namespace sekiro106::world_sync {

// Local catalogue, derived from Sekiro 1.06 EMEVD (see SEKIRO_1_06_NETPLAY_FACTS.md).
// Only bitsets cross the network. A peer can never supply an engine address or flag id.
struct Area {
    std::uint8_t map, block, idol_count, encounter_count;
    std::array<std::uint16_t, 11> encounters;
    constexpr std::uint32_t key() const { return (map << 8) | block; }
};

inline constexpr Area kAreas[]{
    {10, 0, 6, 10, {300, 301, 330, 353, 450, 451, 452, 453, 459, 460}},
    {11, 0, 8, 5, {300, 301, 310, 330, 480}},
    {11, 1, 8, 9, {305, 316, 410, 440, 504, 511, 620, 652, 660}},
    {11, 2, 2, 4, {390, 450, 521, 530}},
    {13, 0, 2, 1, {200}},
    {15, 0, 4, 5, {200, 460, 490, 562, 680}},
    {17, 0, 9, 7, {200, 201, 425, 450, 451, 500, 520}},
    {20, 0, 7, 3, {279, 690, 691}},
    {25, 0, 9, 11, {406, 550, 570, 580, 610, 611, 612, 621, 622, 623, 627}},
};

constexpr const Area* find_area(std::uint32_t key) {
    for (const auto& area : kAreas) if (area.key() == key) return &area;
    return nullptr;
}

struct Boss {
    std::uint8_t map, block;
    std::uint16_t completion, start, phase;
    const char* name;
    std::uint16_t primary_slot, alternate_slot = UINT16_MAX;
};

// Zero-based MSBS Parts.Enemies slots for actors explicitly named in the
// corresponding health-bar or defeat event. Never use these to address memory.
inline constexpr Boss kBosses[]{
    {11, 0, 9301, 5801, 0, "Gyoubu", 123},
    {10, 0, 9302, 5801, 5802, "Lady Butterfly", 170, 171},
    {11, 1, 9303, 5801, 5802, "Genichiro", 261, 264},
    {17, 0, 9304, 5801, 5802, "Guardian Ape", 172},
    {20, 0, 9305, 5801, 0, "Folding Screen Monkeys", 7},
    {15, 0, 9306, 5801, 0, "Corrupted Monk", 191},
    {17, 0, 9307, 5851, 0, "Headless Ape", 173},
    {11, 1, 9308, 5851, 5852, "Great Shinobi Owl", 255},
    {25, 0, 9309, 5951, 5952, "True Monk", 159},
    {25, 0, 9310, 5881, 0, "Divine Dragon", 170},
    {11, 2, 9312, 5861, 5862, "Sword Saint Isshin", 47},
    {11, 0, 9313, 5901, 5902, "Demon of Hatred", 126},
    {11, 1, 9315, 5901, 0, "Emma", 271},
    {11, 1, 9316, 5921, 5922, "Isshin Ashina", 258},
    {10, 0, 9317, 5901, 5902, "Owl (Father)", 166},
    {11, 2, 9300, 5810, 0, "Reservoir prologue", 50},
    {11, 2, 9311, 5831, 0, "Genichiro, Way of Tomoe", 51},
    {25, 0, 9318, 5801, 0, "Old Dragons", 186},
};

struct WorldState {
    std::uint32_t resolved{}, active{}, phases{};
    std::uint16_t idols{}, encounters{};
    std::array<std::uint32_t, 4> pickups{};
    std::uint16_t interactions{}, stories{};
    std::uint32_t pickups_valid{};

    [[nodiscard]] constexpr unsigned pickup_count() const noexcept {
        unsigned count = 0;
        for (auto bits : pickups) count += static_cast<unsigned>(std::popcount(bits));
        return count;
    }
    bool operator==(const WorldState&) const = default;
};
static_assert(sizeof(WorldState) == 40);
static_assert(std::size(kBosses) < 32);

struct Snapshot {
    std::uint32_t area{}, peer_area{};
    WorldState local{}, peer{};
    bool local_valid{}, peer_valid{};
    bool cutscene{}, peer_cutscene{};

    [[nodiscard]] constexpr bool paired() const noexcept {
        return local_valid && peer_valid && !cutscene && !peer_cutscene && area && area == peer_area;
    }

    [[nodiscard]] constexpr bool can_regroup() const noexcept {
        return paired() && !(local.active | peer.active);
    }

    [[nodiscard]] constexpr bool same_encounter() const noexcept {
        return paired() && local.active == peer.active && local.phases == peer.phases;
    }

    // Both native scripts must put the same actor in play. A stale completion
    // or a local phase transition must not import a previous HP bar/AI state.
    [[nodiscard]] constexpr bool can_share_enemy(std::uint16_t net_id) const noexcept {
        if (!same_encounter() || net_id == UINT16_MAX) return false;
        const auto slot = net_id & 0x7ffu;
        for (unsigned i = 0; i < std::size(kBosses); ++i) {
            const auto& boss = kBosses[i];
            if (boss.map != (area >> 8) || boss.block != (area & 255) ||
                (boss.primary_slot != slot && boss.alternate_slot != slot)) continue;
            return (local.active & (1u << i)) != 0;
        }
        return true;
    }
};

constexpr bool valid_world(const Area& area, const WorldState& state) {
    const auto* flags = find_milestones(area.key());
    if (!flags || state.pickups_valid > 1 || (!state.pickups_valid && state.pickup_count()) ||
        state.interactions >> flags->interaction_count ||
        state.stories >> flags->story_count) return false;
    for (unsigned i = flags->treasure_count; i < state.pickups.size() * 32; ++i)
        if (state.pickups[i / 32] & (1u << (i % 32))) return false;
    if (state.resolved >> std::size(kBosses) || state.idols >> area.idol_count ||
        state.encounters >> area.encounter_count || (state.active & state.resolved) ||
        (state.phases & ~state.active)) return false;
    for (std::size_t i = 0; i < std::size(kBosses); ++i) {
        const auto& boss = kBosses[i];
        if ((state.active & (1u << i)) &&
            (boss.map != area.map || boss.block != area.block ||
             (!boss.phase && (state.phases & (1u << i))))) return false;
    }
    return !(state.active >> std::size(kBosses));
}

}  // namespace sekiro106::world_sync
