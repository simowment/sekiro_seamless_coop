#include "sekiro_1_06_world_sync.hpp"

#include "coop_partner.hpp"
#include "game_memory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace sekiro106::world_sync {
namespace {

// Sekiro 1.6.0.0 (dist_win64_vc2015, exact compiler unknown), SHA-256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
// SEKIRO_1_06_NETPLAY_FACTS.md: FieldArea and event flags. The runtime verifies
// the build before installing its game-thread hook. No setters or engine calls.
constexpr std::uintptr_t kFieldAreaGlobalRva = 0x3D5C0A0;
constexpr std::uintptr_t kAreaLookupRva = 0x6C64F0;
constexpr std::array<std::uint8_t, 16> kAreaLookupPattern{
    0x48, 0x8B, 0x0D, 0xA9, 0x5B, 0x69, 0x03, 0x48,
    0x85, 0xC9, 0x74, 0x26, 0x44, 0x8B, 0x41, 0x28};
constexpr std::uintptr_t kAreaTableOffset = 0x18;
constexpr std::uintptr_t kCurrentAreaIndexOffset = 0x28;
constexpr std::uintptr_t kTableCountOffset = 0x18;
constexpr std::uintptr_t kTableEntriesOffset = 0x20;
constexpr std::uintptr_t kAreaStride = 0xB0;
constexpr std::uintptr_t kAreaIdOffset = 0x08;
constexpr std::uintptr_t kAreaFlagSlotOffset = 0x20;
constexpr std::uintptr_t kFlagManagerGlobalRva = 0x3D55FE8;
constexpr std::uintptr_t kFlagGetterRva = 0x6C3E60;
constexpr std::array<std::uint8_t, 16> kFlagGetterPattern{
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0xB9,
    0x28, 0x02, 0x00, 0x00, 0x00, 0x8B, 0xDA, 0x74};
// SprjEventFlagMan::SetEventFlag (FUN_1406c4520): exact 19-byte prologue from Ghidra Listing
// on sekiro.exe 1.6.0.0 (SHA-256 23E174F0...ECECDF90). Signature: (mgr, flag_id, value, mode).
constexpr std::uintptr_t kFlagSetterRva = 0x6C4520;
constexpr std::array<std::uint8_t, 19> kFlagSetterPattern{
    0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
    0x48, 0x83, 0xEC, 0x58, 0x80, 0xB9, 0x28, 0x02,
    0x00, 0x00, 0x00};
using SetEventFlagFn = void (*)(std::uintptr_t flag_man, std::uint32_t flag_id,
                                std::uint8_t value, std::uint8_t mode);
constexpr std::uintptr_t kFlagReadyOffset = 0x228;
constexpr std::uintptr_t kCategoriesOffset = 0x218;
constexpr std::uintptr_t kCategoryStride = 0x18;
constexpr std::uintptr_t kFlagSlotStride = 0xA8;
constexpr std::uintptr_t kFlagPageStride = 0x10;
// SprjRemo::IsPlaying: RVA 0x678400 -> 0xED1A70 -> 0xEC7330.
// Exact fingerprint above. See NETPLAY_FACTS, cutscene lifecycle / coop-remo exports.
constexpr std::uintptr_t kRemoGlobalRva = 0x3D8DC08;
constexpr std::uintptr_t kRemoVtableRva = 0x2B41520;
constexpr std::uintptr_t kRemoManVtableRva = 0x2B3F9A8;
constexpr std::uintptr_t kRemoManagerOffset = 0x08; // from SprjRemo
constexpr std::uintptr_t kRemoStateOffset = 0x144; // from SprjRemoMan
constexpr std::uintptr_t kRemoLookupRva = 0x678400;
constexpr std::array<std::uint8_t, 19> kRemoLookupPattern{
    0x48, 0x8B, 0x0D, 0x01, 0x58, 0x71, 0x03, 0x48, 0x85, 0xC9,
    0x0F, 0x85, 0x60, 0x96, 0x85, 0x00, 0x32, 0xC0, 0xC3};
constexpr std::uintptr_t kRemoStateRva = 0xEC7330;
constexpr std::array<std::uint8_t, 10> kRemoStatePattern{
    0x8B, 0x81, 0x44, 0x01, 0x00, 0x00, 0x83, 0xE0, 0x01, 0xC3};

std::uintptr_t g_area_record{};
std::uint32_t g_area_count{};
std::mutex g_mutex;
Snapshot g_state;
ApplyStats g_apply_stats{};
std::uint32_t g_attempt_area{};
std::unordered_map<std::uint32_t, std::uint8_t> g_flag_attempts;
unsigned long long g_next_sample{}, g_next_send{}, g_peer_time{}, g_next_apply{};

bool call_set_event_flag_guarded(std::uintptr_t fn_addr, std::uintptr_t flag_man,
                                 std::uint32_t flag_id) noexcept {
#if defined(_MSC_VER)
    __try {
        reinterpret_cast<SetEventFlagFn>(fn_addr)(flag_man, flag_id, 1, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    (void)fn_addr;
    (void)flag_man;
    (void)flag_id;
    return false;
#endif
}

void apply_planned_flags(const Snapshot& snap, bool is_host, const FlagSyncPolicy& policy,
                         unsigned long long now) noexcept {
    if (is_host || !policy.enabled || !snap.paired() || now < g_next_apply) return;
    if (g_attempt_area != snap.area) {
        g_attempt_area = snap.area;
        g_flag_attempts.clear();
    }
    const auto planned = plan_world_flag_writes(snap, is_host, policy, 4);
    if (planned.empty()) return;

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<std::uint8_t, kFlagSetterPattern.size()> code{};
    std::uintptr_t flag_man = 0;
    std::uint8_t ready = 0;
    if (!base || !read_value(base + kFlagSetterRva, code) || code != kFlagSetterPattern ||
        !read_value(base + kFlagManagerGlobalRva, flag_man) || !flag_man ||
        !read_value(flag_man + kFlagReadyOffset, ready) || !ready) {
        return;
    }

    g_next_apply = now + 250;
    bool applied_interaction = false;
    bool applied_idol = false;
    bool applied_encounter = false;
    const char* applied_boss_name = nullptr;

    for (const auto& item : planned) {
        auto& tries = g_flag_attempts[item.flag_id];
        if (tries >= 2) continue;
        ++tries;
        if (call_set_event_flag_guarded(base + kFlagSetterRva, flag_man, item.flag_id)) {
            std::lock_guard lock(g_mutex);
            ++g_apply_stats.applied;
            switch (item.kind) {
                case PlannedFlagKind::interaction:
                    ++g_apply_stats.interactions;
                    applied_interaction = true;
                    break;
                case PlannedFlagKind::idol:
                    ++g_apply_stats.idols;
                    applied_idol = true;
                    break;
                case PlannedFlagKind::encounter:
                    ++g_apply_stats.encounters;
                    applied_encounter = true;
                    break;
                case PlannedFlagKind::boss_completion:
                    ++g_apply_stats.bosses;
                    for (const auto& boss : kBosses) {
                        if (boss.completion == item.flag_id) {
                            applied_boss_name = boss.name;
                            break;
                        }
                    }
                    break;
                case PlannedFlagKind::story:
                case PlannedFlagKind::pickup:
                    break;
            }
        } else {
            std::lock_guard lock(g_mutex);
            ++g_apply_stats.failed;
        }
    }

    if (applied_interaction) coop_partner::post_event("Synced door/shortcut from host");
    if (applied_idol) coop_partner::post_event("Synced Sculptor's Idol from host");
    if (applied_encounter) coop_partner::post_event("Synced cleared encounter from host");
    if (applied_boss_name != nullptr) {
        coop_partner::post_event(std::string("Synced boss victory: ") + applied_boss_name);
    }
}

struct FlagPage {
    std::array<std::uint32_t, 32> words;
    bool test(unsigned flag) const noexcept {
        const auto bit = flag % 1000;
        return (words[bit / 32] & (1u << (31 - bit % 32))) != 0;
    }
};

bool read_page(std::uintptr_t category, std::uint32_t slot, unsigned page, FlagPage& out) {
    std::uintptr_t ptr = 0;
    return read_value(category + slot * kFlagSlotStride + page * kFlagPageStride, ptr) &&
           ptr && read_value(ptr, out);
}

// Only fetch the pages required by this area's catalogue. Some maps do not
// allocate every page. An absent item page must not block combat replication.
void sample_pickups(std::uintptr_t categories, std::uint32_t slot,
                    const Milestones& flags, WorldState& state) noexcept {
    std::uint32_t loaded_page = UINT32_MAX;
    std::array<std::uint32_t, 4> pickups{};
    FlagPage page{};
    for (unsigned i = 0; i < flags.treasure_count; ++i) {
        const auto id = flags.treasures[i];
        const auto key = id / 1000;
        if (key != loaded_page) {
            std::uintptr_t category{};
            const auto group = id / 10000000;
            const auto area_slot = (id / 10000) % 1000 ? slot + 1 : 0;
            if (!read_value(categories + group * kCategoryStride, category) || !category ||
                !read_page(category, area_slot, key % 10, page)) return;
            loaded_page = key;
        }
        if (page.test(id)) pickups[i / 32] |= 1u << (i % 32);
    }
    state.pickups = pickups;
    state.pickups_valid = 1;
}

bool sample_flags(const Area& area, WorldState& state) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<std::uint8_t, kFlagGetterPattern.size()> code{};
    std::uintptr_t flags = 0, categories = 0, global = 0, local = 0;
    std::uint32_t slot = 0;
    std::uint8_t ready = 0;
    if (!base || !g_area_record || !read_value(base + kFlagGetterRva, code) ||
        code != kFlagGetterPattern || !read_value(base + kFlagManagerGlobalRva, flags) || !flags ||
        !read_value(flags + kFlagReadyOffset, ready) || !ready ||
        !read_value(flags + kCategoriesOffset, categories) || !categories ||
        !read_value(categories, global) || !global ||
        !read_value(categories + kCategoryStride, local) || !local ||
        !read_value(g_area_record + kAreaFlagSlotOffset, slot) || slot >= g_area_count) return false;
    FlagPage story{}, region{}, arena{};
    // The global slot precedes the per-map slots. 93xx are in category 0, page 9;
    // 1AAB0xxx and 1AAB5xxx are in category 1, pages 0 and 5 for map AA, block B.
    if (!read_page(global, 0, 9, story) || !read_page(local, slot + 1, 0, region) ||
        !read_page(local, slot + 1, 5, arena)) return false;
    for (unsigned i = 0; i < std::size(kBosses); ++i) {
        const auto& boss = kBosses[i];
        const auto bit = 1u << i;
        if (story.test(boss.completion)) {
            state.resolved |= bit;
        } else if (boss.map == area.map && boss.block == area.block) {
            if (boss.phase && arena.test(boss.phase)) state.phases |= bit;
            if (arena.test(boss.start) || (state.phases & bit)) state.active |= bit;
        }
    }
    for (unsigned i = 0; i < area.idol_count; ++i)
        if (region.test(i)) state.idols |= static_cast<std::uint16_t>(1u << i);
    for (unsigned i = 0; i < area.encounter_count; ++i)
        if (region.test(area.encounters[i])) state.encounters |= static_cast<std::uint16_t>(1u << i);
    const auto* flags_for_area = find_milestones(area.key());
    if (!flags_for_area) return false;
    for (unsigned i = 0; i < flags_for_area->interaction_count; ++i)
        if (region.test(flags_for_area->interactions[i]))
            state.interactions |= static_cast<std::uint16_t>(1u << i);
    for (unsigned i = 0; i < flags_for_area->story_count; ++i)
        if (region.test(flags_for_area->stories[i]))
            state.stories |= static_cast<std::uint16_t>(1u << i);
    sample_pickups(categories, slot, *flags_for_area, state);
    return valid_world(area, state);
}

}  // namespace

std::uint32_t current_area() noexcept {
    g_area_record = 0;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<std::uint8_t, kAreaLookupPattern.size()> code{};
    std::uintptr_t field = 0, table = 0, entries = 0;
    std::uint32_t index = 0, id = 0;
    if (!base || !read_value(base + kAreaLookupRva, code) || code != kAreaLookupPattern ||
        !read_value(base + kFieldAreaGlobalRva, field) || !field ||
        !read_value(field + kAreaTableOffset, table) || !table ||
        !read_value(field + kCurrentAreaIndexOffset, index) ||
        !read_value(table + kTableCountOffset, g_area_count) || g_area_count > 4096 ||
        index >= g_area_count || !read_value(table + kTableEntriesOffset, entries) || !entries)
        return 0;
    const auto record = entries + index * kAreaStride;
    if (!read_value(record + kAreaIdOffset, id) || !find_area(id >> 16)) return 0;
    g_area_record = record;
    return id >> 16;
}

std::optional<bool> in_cutscene() noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<std::uint8_t, kRemoLookupPattern.size()> lookup{};
    std::array<std::uint8_t, kRemoStatePattern.size()> state{};
    std::uintptr_t remo{}, manager{}, table{};
    std::uint32_t flags{};
    if (!base || !read_value(base + kRemoLookupRva, lookup) || lookup != kRemoLookupPattern ||
        !read_value(base + kRemoStateRva, state) || state != kRemoStatePattern ||
        !read_value(base + kRemoGlobalRva, remo)) return {};
    if (!remo) return false;
    if (!read_value(remo, table) || table != base + kRemoVtableRva ||
        !read_value(remo + kRemoManagerOffset, manager)) return {};
    if (!manager) return false;
    if (!read_value(manager, table) || table != base + kRemoManVtableRva ||
        !read_value(manager + kRemoStateOffset, flags)) return {};
    return (flags & 1u) != 0;
}

void reset() noexcept {
    std::lock_guard lock(g_mutex);
    g_state = {};
    g_flag_attempts.clear();
    g_attempt_area = 0;
    g_next_sample = g_next_send = g_peer_time = g_next_apply = 0;
}

void tick(std::uint32_t area, std::uint32_t peer_area, bool enabled, bool is_host,
          bool cutscene, bool peer_cutscene, const FlagSyncPolicy& policy) noexcept {
    const auto now = GetTickCount64();
    const auto* entry = find_area(area);
    {
        std::lock_guard lock(g_mutex);
        g_state.area = area;
        g_state.peer_area = peer_area;
        g_state.cutscene = cutscene;
        g_state.peer_cutscene = peer_cutscene;
        if (!enabled || !entry || area != peer_area) {
            g_state.local_valid = g_state.peer_valid = false;
            g_next_send = g_next_sample = g_next_apply = 0;
            return;
        }
        if (now - g_peer_time > 3000) g_state.peer_valid = false;
    }
    if (now < g_next_sample) return;
    g_next_sample = now + 180;
    WorldState sample{};
    const bool valid = sample_flags(*entry, sample);
    Snapshot snap_for_apply{};
    bool should_send = false;
    {
        std::lock_guard lock(g_mutex);
        if (!valid) {
            g_state.local_valid = false;
            return;
        }
        should_send = !(g_state.local_valid && g_state.local == sample && now < g_next_send);
        g_state.local = sample;
        g_state.local_valid = true;
        snap_for_apply = g_state;
    }
    if (should_send) {
        state_relay::StatePacket packet{kMessageType, sizeof(sample)};
        std::memcpy(packet.bytes.data(), &sample, sizeof(sample));
        state_relay::push_outbound(packet);
        g_next_send = now + 900;
    }
    apply_planned_flags(snap_for_apply, is_host, policy, now);
}

void receive(std::uint32_t area, const std::uint8_t* data, std::size_t size) noexcept {
    const auto* entry = find_area(area);
    if (!entry || !data || size != sizeof(WorldState)) return;
    WorldState sample{};
    std::memcpy(&sample, data, size);
    if (!valid_world(*entry, sample)) return;
    WorldState previous{};
    {
        std::lock_guard lock(g_mutex);
        const auto now = GetTickCount64();
        const bool compare = g_state.peer_valid && now - g_peer_time <= 3000;
        previous = g_state.peer;
        g_state.peer = sample;
        g_state.peer_valid = true;
        g_peer_time = now;
        if (!compare || previous == sample) return;
    }
    for (unsigned i = 0; i < std::size(kBosses); ++i) {
        const auto bit = 1u << i;
        if (bit & sample.resolved & ~previous.resolved) {
            coop_partner::post_event(std::string("Partner completed: ") + kBosses[i].name);
        } else if (bit & sample.phases & ~previous.phases) {
            coop_partner::post_event(std::string(kBosses[i].name) + ": partner reached next phase");
        } else if (bit & sample.active & ~previous.active) {
            coop_partner::post_event(std::string("Partner engaged ") + kBosses[i].name);
        }
    }
    if (sample.idols & ~previous.idols) coop_partner::post_event("Partner unlocked an Idol");
    if (sample.encounters & ~previous.encounters) coop_partner::post_event("Partner cleared an encounter");
    if (sample.interactions & ~previous.interactions)
        coop_partner::post_event("Partner activated a map interaction");
    if (sample.stories & ~previous.stories)
        coop_partner::post_event("Partner reached a story checkpoint");
    if (sample.pickups_valid && previous.pickups_valid) {
        for (std::size_t i = 0; i < sample.pickups.size(); ++i) {
            if (sample.pickups[i] & ~previous.pickups[i]) {
                coop_partner::post_event("Partner collected treasure");
                break;
            }
        }
    }
}

Snapshot snapshot() noexcept {
    std::lock_guard lock(g_mutex);
    return g_state;
}

Snapshot diagnostic_snapshot() noexcept {
    auto result = snapshot();
    result.area = current_area();
    result.local = {};
    const auto* entry = find_area(result.area);
    result.local_valid = entry && sample_flags(*entry, result.local);
    return result;
}

ApplyStats apply_stats() noexcept {
    std::lock_guard lock(g_mutex);
    return g_apply_stats;
}

}  // namespace sekiro106::world_sync
