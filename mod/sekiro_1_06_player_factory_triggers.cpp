#include "sekiro_1_06_player_factory.hpp"

#include "coop_rules.hpp"
#include "game_mode.hpp"
#include "gameplay_link.hpp"
#include "mod_messages.hpp"
#include "pvp_hits.hpp"
#include "duel_bot.hpp"
#include "module_directory.hpp"
#include "sekiro_1_06_bullet_sync.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_idol_warp.hpp"
#include "sekiro_1_06_item_sync.hpp"
#include "sekiro_1_06_player_factory_internal.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "sekiro_1_06_world_sync.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

// Trigger-file experiments (E1 create, E2 place, E3 relay); see sekiro_1_06_player_factory.hpp.

namespace sekiro106::player_factory {
namespace {

using detail::Context;
using detail::Report;
using detail::Transform;

constexpr unsigned long long kPollIntervalMs = 500;

constexpr std::uintptr_t kEntityIdOffset = 0x08;       // in ChrIns
constexpr std::uintptr_t kChrTypeOffset = 0x70;        // in ChrIns (0 = real skin, 1 = phantom)
constexpr std::uintptr_t kTeamTypeOffset = 0x74;       // in ChrIns
constexpr std::uintptr_t kModulesOffset = 0x1FF8;      // in ChrIns
constexpr std::uintptr_t kDataModuleOffset = 0x18;     // in the modules block
constexpr std::uintptr_t kHpOffset = 0x130;            // in SprjChrDataModule: hp, max_hp
constexpr std::uintptr_t kPostureOffset = 0x148;       // posture, max_posture
constexpr std::uintptr_t kDrawModeOffset = 0x110;      // in ChrIns; -1 while placement is pending
constexpr std::uintptr_t kChrAsmModelOffset = 0x2150;  // in PlayerIns
constexpr std::uintptr_t kAsmDrawEntityOffset = 0x10;
constexpr std::uintptr_t kAsmDrawEntityFlagsOffset = 0x840;  // bit 0 = draw
constexpr std::size_t kNearestEnemyCount = 10;

std::atomic<bool> g_diagnostics_requested{false};

enum class Action { check, create, place, relay, relay_status, diagnostics };

void report_relay_stats(Report& report) {
    const auto bot = duel_bot::stats();
    report.flag("duel_bot_installed", bot.installed);
    report.flag("duel_bot_driving", bot.driving);
    report.flag("duel_bot_finished", bot.finished);
    report.number("duel_bot_input_calls", static_cast<long long>(bot.input_calls));
    report.number("duel_bot_synthetic_calls", static_cast<long long>(bot.synthetic_calls));
    report.number("duel_bot_controls", bot.controls);
    const auto hits = pvp_hits::stats();
    report.number("pvp_hits_received", static_cast<long long>(hits.received));
    report.number("pvp_hits_applied", static_cast<long long>(hits.applied));
    report.number("pvp_hits_rejected", static_cast<long long>(hits.rejected));
    report.number("pvp_hits_failed", static_cast<long long>(hits.failed));
    const state_relay::Stats stats = state_relay::stats();
    report.flag("relay_local_attached", stats.local_attached);
    report.flag("relay_remote_attached", stats.remote_attached);
    report.number("relay_tapped", static_cast<long long>(stats.tapped));
    report.number("relay_fed", static_cast<long long>(stats.fed));
    report.number("relay_receive_calls", static_cast<long long>(stats.receive_calls));
    report.number("relay_dropped", static_cast<long long>(stats.dropped));
    report.number("hp_scale_max", stats.avatar_max_hp);
    report.number("hp_scaled_count", static_cast<long long>(stats.hp_scaled));
    std::string by_type;
    const auto calls = state_relay::receive_calls_by_type();
    for (std::size_t type = 0; type < calls.size(); ++type) {
        if (calls[type] == 0) continue;
        if (!by_type.empty()) by_type += ' ';
        by_type += std::to_string(type) + ':' + std::to_string(calls[type]);
    }
    report.text("relay_receive_types", by_type);
    report.number("relay_hits_captured", static_cast<long long>(stats.hits_captured));
    std::string sends;
    const auto sent = state_relay::local_sends_by_type();
    for (std::size_t type = 0; type < sent.size(); ++type) {
        if (sent[type] == 0) continue;
        if (!sends.empty()) sends += ' ';
        sends += std::to_string(type) + ':' + std::to_string(sent[type]);
    }
    report.text("relay_local_send_types", sends);
}

// Experiment E3: feed the local player's own type-1 state packets to the created player,
// `delay_ms` later and `offset_x` metres to the side. Success = the created player mirrors the
// local player's movement and animation.
void run_relay(Report& report, std::uint32_t delay_ms, float offset_x) noexcept {
    Context context;
    if (!detail::check_world(report, context)) return;
    if (context.created_player == 0) {
        detail::fail(report, "relay", "no player in the E1 slot; run create first");
        return;
    }
    state_relay::set_loopback(true, delay_ms, offset_x);
    if (!state_relay::attach_local(context.local_player)) {
        detail::fail(report, "relay", "local player session is not a PlayerDebugSession");
        return;
    }
    if (!state_relay::attach_remote(context.created_player)) {
        detail::fail(report, "relay", "created player is not fed by its own PlayerDebugSession");
        return;
    }
    report.number("delay_ms", delay_ms);
    report.real("offset_x", offset_x);
    report_relay_stats(report);
    report.text("stage", "relay_attached");
    report.flag("ok", true);
}

void run_relay_status(Report& report) noexcept {
    Context context;
    if (!detail::check_world(report, context)) return;
    Transform local;
    if (detail::read_transform(context.local_player, local)) detail::report_transform(report, "local", local);
    Transform remote;
    if (context.created_player != 0 && detail::read_transform(context.created_player, remote)) {
        detail::report_transform(report, "remote", remote);
    }
    report_relay_stats(report);
    report.text("stage", "relay_status");
    report.flag("ok", true);
}

void report_character(Report& report, const std::string& prefix, std::uintptr_t chr) {
    using detail::read_value;
    // Exact sekiro.exe 1.06 profile/fingerprint: SEKIRO_1_06_NETPLAY_FACTS.md.
    // Provenance: private netai-controller-audit and netai-native-switch exports.
    constexpr std::uintptr_t kEnemyVtableRva = 0x2A27F28;
    constexpr std::uintptr_t kControllerOffset = 0x50;
    constexpr std::uintptr_t kActiveManipulatorOffset = 0x58;
    constexpr std::uintptr_t kControllerManipulatorOffset = 0x120;
    constexpr std::uintptr_t kRemoteManipulatorOffset = 0x2008;
    constexpr std::uintptr_t kManipulatorOwnerOffset = 0x300;
    constexpr std::uintptr_t kNetIdOffset = 0x78;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t vtable = 0;
    if (read_value(chr, vtable) && vtable == base + kEnemyVtableRva) {
        std::uintptr_t controller = 0, active = 0, bound = 0, remote = 0, owner = 0;
        std::uint16_t net_id = 0xFFFF;
        read_value(chr + kNetIdOffset, net_id);
        read_value(chr + kActiveManipulatorOffset, active);
        read_value(chr + kRemoteManipulatorOffset, remote);
        if (read_value(chr + kControllerOffset, controller) && controller != 0) {
            read_value(controller + kControllerManipulatorOffset, bound);
        }
        if (remote != 0) read_value(remote + kManipulatorOwnerOffset, owner);
        report.number((prefix + "_net_id").c_str(), net_id);
        report.address((prefix + "_active_ai").c_str(), active);
        report.address((prefix + "_controller_ai").c_str(), bound);
        report.address((prefix + "_remote_ai").c_str(), remote);
        report.address((prefix + "_remote_ai_owner").c_str(), owner);
        report.flag((prefix + "_ai_binding_matches").c_str(), active != 0 && active == bound);
        report.flag((prefix + "_remote_ai_owner_matches").c_str(), owner == chr);
    }
    Transform transform;
    if (detail::read_transform(chr, transform)) detail::report_transform(report, prefix, transform);
    std::uint32_t entity_id = 0;
    std::int32_t chr_type = 0, team = 0, draw_mode = 0;
    if (read_value(chr + kEntityIdOffset, entity_id)) {
        report.number((prefix + "_entity_id").c_str(), entity_id);
    }
    if (read_value(chr + kChrTypeOffset, chr_type)) {
        report.number((prefix + "_chr_type").c_str(), chr_type);
    }
    if (read_value(chr + kTeamTypeOffset, team)) report.number((prefix + "_team").c_str(), team);
    if (read_value(chr + kDrawModeOffset, draw_mode)) {
        report.number((prefix + "_draw_mode").c_str(), draw_mode);
    }
    std::uintptr_t modules = 0, data = 0;
    std::int32_t vitals[4] = {};
    if (read_value(chr + kModulesOffset, modules) && modules != 0 &&
        read_value(modules + kDataModuleOffset, data) && data != 0 &&
        read_value(data + kHpOffset, vitals[0]) && read_value(data + kHpOffset + 4, vitals[1]) &&
        read_value(data + kPostureOffset, vitals[2]) &&
        read_value(data + kPostureOffset + 4, vitals[3])) {
        report.text((prefix + "_hp").c_str(),
                    std::to_string(vitals[0]) + "/" + std::to_string(vitals[1]));
        report.text((prefix + "_posture").c_str(),
                    std::to_string(vitals[2]) + "/" + std::to_string(vitals[3]));
    }
    std::uintptr_t asm_model = 0, draw_entity = 0;
    std::uint8_t draw_flags = 0;
    if (read_value(chr + kChrAsmModelOffset, asm_model) && asm_model != 0 &&
        read_value(asm_model + kAsmDrawEntityOffset, draw_entity) && draw_entity != 0 &&
        read_value(draw_entity + kAsmDrawEntityFlagsOffset, draw_flags)) {
        report.flag((prefix + "_body_drawn").c_str(), (draw_flags & 1) != 0);
    }
}

// Every loaded character except the two players, nearest to the local player first.
void report_nearest_characters(Report& report, const Context& context, const Transform& local) {
    struct Entry {
        float distance_sq;
        std::uintptr_t chr;
    };
    std::vector<Entry> entries;
    for (const std::uintptr_t chr : enemy_sync::list_characters()) {
        Transform transform;
        if (chr == context.local_player || chr == context.created_player ||
            !detail::read_transform(chr, transform)) {
            continue;
        }
        const float dx = transform.x - local.x, dy = transform.y - local.y,
                    dz = transform.z - local.z;
        entries.push_back({dx * dx + dy * dy + dz * dz, chr});
    }
    report.number("characters_loaded", static_cast<long long>(entries.size()));
    const std::size_t shown = std::min(entries.size(), kNearestEnemyCount);
    std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(shown),
                      entries.end(),
                      [](const Entry& a, const Entry& b) { return a.distance_sq < b.distance_sq; });
    for (std::size_t index = 0; index < shown; ++index) {
        report_character(report, "near" + std::to_string(index), entries[index].chr);
    }
}

void run_diagnostics(Report& report) noexcept {
    const auto& link = mod_messages::gameplay_link();
    const auto world = world_sync::diagnostic_snapshot();
    const auto world_apply = world_sync::apply_stats();
    report.flag("gameplay_ready", mod_messages::ready());
    report.number("world_flags_applied", static_cast<long long>(world_apply.applied));
    report.number("world_flags_failed", static_cast<long long>(world_apply.failed));
    report.number("world_interactions_synced", static_cast<long long>(world_apply.interactions));
    report.number("world_idols_synced", static_cast<long long>(world_apply.idols));
    report.number("world_encounters_synced", static_cast<long long>(world_apply.encounters));
    report.number("world_bosses_synced", static_cast<long long>(world_apply.bosses));
    const auto scene = world_sync::in_cutscene();
    report.flag("cutscene_readable", scene.has_value());
    report.flag("cutscene", scene.value_or(false));
    report.flag("peer_cutscene", link.peer_in_cutscene());
    report.number("events_pending", static_cast<long long>(link.pending()));
    report.number("events_retried", static_cast<long long>(link.stats().retried));
    report.number("events_delivered", static_cast<long long>(link.stats().delivered));
    report.number("events_expired", static_cast<long long>(link.stats().expired));
    report.number("events_duplicate", static_cast<long long>(link.stats().duplicate));
    report.number("frames_rejected", static_cast<long long>(link.stats().rejected));
    report.number("frames_dropped", static_cast<long long>(link.stats().dropped));
    report.number("peer_stalls", static_cast<long long>(link.stats().stalls));
    report.number("area", world.area);
    report.number("peer_area", world.peer_area);
    report.flag("world_valid", world.local_valid);
    report.flag("peer_world_valid", world.peer_valid);
    const auto milestones = [&](const std::string& prefix, const world_sync::WorldState& state) {
        report.number((prefix + "resolved").c_str(), state.resolved);
        report.number((prefix + "arenas").c_str(), state.active);
        report.number((prefix + "phases").c_str(), state.phases);
        report.number((prefix + "idols").c_str(), state.idols);
        report.number((prefix + "encounters").c_str(), state.encounters);
        report.number((prefix + "interactions").c_str(), state.interactions);
        report.number((prefix + "stories").c_str(), state.stories);
        report.flag((prefix + "pickups_valid").c_str(), state.pickups_valid != 0);
        if (state.pickups_valid)
            report.number((prefix + "pickup_count").c_str(), state.pickup_count());
    };
    if (world.local_valid) milestones("world_", world.local);
    if (world.peer_valid) milestones("peer_world_", world.peer);
    Context context;
    const auto rules = coop_rules::current();
    const auto es = enemy_sync::stats();
    report.text("mode", coop_rules::mode_label(rules.mode));
    report.flag("enemy_sync", rules.enemy_sync);
    report.flag("enemy_position_sync", coop_rules::is_enemy_position_sync_active(rules));
    report.flag("enemy_ai_sync", coop_rules::is_enemy_ai_sync_active(rules));
    report.flag("allow_partner_warp", coop_rules::is_partner_warp_allowed(rules));
    report.flag("item_share", coop_rules::is_item_share_active(rules));
    report.flag("follow_host_warp", coop_rules::is_follow_host_warp_active(rules));
    report.flag("projectile_sync", coop_rules::is_projectile_sync_active(rules));
    const auto is = item_sync::stats();
    report.number("item_catalog_entries", is.catalog_entries);
    report.number("item_shared", static_cast<long long>(is.items_shared));
    report.number("item_received", static_cast<long long>(is.items_received));
    report.number("item_granted", static_cast<long long>(is.items_granted));
    report.number("item_grant_failures", static_cast<long long>(is.grant_failures));
    report.number("item_pending_grants", is.pending_grants);
    const auto iw = idol_warp::stats();
    report.number("idol_warps_sent", static_cast<long long>(iw.warps_sent));
    report.number("idol_warps_received", static_cast<long long>(iw.warps_received));
    report.number("idol_warps_executed", static_cast<long long>(iw.warps_executed));
    report.number("idol_warp_failures", static_cast<long long>(iw.warp_failures));
    report.flag("idol_pending_follow", iw.pending_follow);
    const auto bs = bullet_sync::stats();
    report.number("bullet_sent", static_cast<long long>(bs.sent));
    report.number("bullet_received", static_cast<long long>(bs.received));
    report.number("bullet_spawned", static_cast<long long>(bs.spawned));
    report.number("bullet_failed", static_cast<long long>(bs.failed));
    report.number("bullet_rejected", static_cast<long long>(bs.rejected));
    report.number("bullet_last_id", bs.last_bullet_id);
    report.number("enemy_synced_count", es.synced_enemies);
    report.number("enemy_client_damage_applied", static_cast<long long>(es.client_damage_applied));
    report.number("enemy_deaths_synced", static_cast<long long>(es.deaths_synced));
    report.number("enemy_poses_blended", static_cast<long long>(es.poses_blended));
    report.number("enemy_poses_snapped", static_cast<long long>(es.poses_snapped));
    report_relay_stats(report);
    if (!detail::check_world(report, context)) return;
    report_character(report, "local", context.local_player);
    if (context.created_player != 0) report_character(report, "avatar", context.created_player);
    float peer[3] = {};
    if (state_relay::latest_inbound_position(peer)) {
        report.real("peer_reported_x", peer[0]);
        report.real("peer_reported_y", peer[1]);
        report.real("peer_reported_z", peer[2]);
    }
    Transform local;
    if (detail::read_transform(context.local_player, local)) {
        report_nearest_characters(report, context, local);
    }
    report.number("tick_ms", static_cast<long long>(GetTickCount64()));
    report.text("stage", "diagnostics");
    report.flag("ok", true);
}

void write_report(const wchar_t* directory, Action action, const Report& report) noexcept {
    const wchar_t* name = L"sekiro_coop_e1_check.json";
    if (action == Action::create) name = L"sekiro_coop_e1_create.json";
    if (action == Action::place) name = L"sekiro_coop_e2_place.json";
    if (action == Action::relay) name = L"sekiro_coop_e3_relay.json";
    // Status is per process: two game instances can share one install directory.
    static const std::wstring s_status_name =
        L"sekiro_coop_e3_relay_status_" + std::to_wstring(GetCurrentProcessId()) + L".json";
    if (action == Action::relay_status) name = s_status_name.c_str();
    static const std::wstring s_diag_name =
        L"sekiro_coop_diag_" + std::to_wstring(GetCurrentProcessId()) + L".json";
    if (action == Action::diagnostics) name = s_diag_name.c_str();
    const std::wstring path = std::wstring(directory) + L"\\" + name;
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (stream) stream << report.json();
    OutputDebugStringA("[sekiro_coop] player factory report written\n");
}

}  // namespace

void poll_trigger_files() noexcept {
    static unsigned long long s_next_poll_ms = 0;
    const unsigned long long now = GetTickCount64();
    if (now < s_next_poll_ms) return;
    s_next_poll_ms = now + kPollIntervalMs;

    // Resolved once so the 500 ms poll allocates nothing.
    static wchar_t s_directory[MAX_PATH];
    static std::array<std::wstring, 5> s_triggers;
    if (s_triggers[0].empty()) {
        if (!module_directory(reinterpret_cast<const void*>(&poll_trigger_files), s_directory,
                              MAX_PATH)) {
            return;
        }
        const std::wstring directory = std::wstring(s_directory) + L"\\";
        s_triggers = {directory + L"sekiro_coop_e1_check.trigger",
                      directory + L"sekiro_coop_e1_create.trigger",
                      directory + L"sekiro_coop_e2_place.trigger",
                      directory + L"sekiro_coop_e3_relay.trigger",
                      directory + L"sekiro_coop_e3_relay_status_" +
                          std::to_wstring(GetCurrentProcessId()) + L".trigger"};
    }

    detail::maintain_remote_avatar();

    // Shared trigger: never deleted, a new content means "dump now" for every game instance.
    static std::wstring s_diag_trigger = std::wstring(s_directory) + L"\\sekiro_coop_diag.trigger";
    static std::string s_diag_seen;
    bool diagnostics = g_diagnostics_requested.exchange(false);
    if (GetFileAttributesW(s_diag_trigger.c_str()) != INVALID_FILE_ATTRIBUTES) {
        char text[32] = {};
        std::ifstream trigger_file(s_diag_trigger, std::ios::binary);
        trigger_file.read(text, sizeof(text) - 1);
        if (s_diag_seen != text) {
            diagnostics = diagnostics || !s_diag_seen.empty();  // not on the first sighting
            s_diag_seen = text;
        }
    }
    if (diagnostics) {
        detail::Report report;
        run_diagnostics(report);
        write_report(s_directory, Action::diagnostics, report);
    }

    for (const Action action : {Action::check, Action::create, Action::place, Action::relay,
                                Action::relay_status}) {
        const std::wstring& trigger = s_triggers[static_cast<std::size_t>(action)];
        if (GetFileAttributesW(trigger.c_str()) == INVALID_FILE_ATTRIBUTES) continue;

        // The place trigger may carry "<dx> <dz>" (metres from the local player).
        float offset_x = detail::kE2OffsetRight;
        float offset_z = 0.0f;
        bool use_network_session = false;
        bool as_npc_player = false;
        if (action == Action::create) {
            char text[16] = {};
            std::ifstream trigger_file(trigger, std::ios::binary);
            trigger_file.read(text, sizeof(text) - 1);
            use_network_session = std::strncmp(text, "net", 3) == 0;
            as_npc_player = !use_network_session;
        }
        std::uint32_t relay_delay_ms = 1000;
        float relay_offset_x = detail::kE2OffsetRight;
        if (action == Action::relay) {
            char text[64] = {};
            std::ifstream trigger_file(trigger, std::ios::binary);
            trigger_file.read(text, sizeof(text) - 1);
            char* cursor = text;
            const unsigned long delay = std::strtoul(cursor, &cursor, 10);
            char* after_first = cursor;
            const float offset = std::strtof(cursor, &cursor);
            if (after_first != text) relay_delay_ms = static_cast<std::uint32_t>(delay);
            if (cursor != after_first) relay_offset_x = offset;
        }
        if (action == Action::place) {
            char text[64] = {};
            std::ifstream trigger_file(trigger, std::ios::binary);
            trigger_file.read(text, sizeof(text) - 1);
            char* cursor = text;
            const float first = std::strtof(cursor, &cursor);
            char* after_first = cursor;
            const float second = std::strtof(cursor, &cursor);
            if (after_first != text && cursor != after_first) {
                offset_x = first;
                offset_z = second;
            }
        }
        DeleteFileW(trigger.c_str());

        detail::Report report;
        if (action == Action::check) {
            detail::Context context;
            if (detail::check_world(report, context)) {
                report.text("stage", "check_passed");
                report.flag("ok", true);
            }
        } else if (action == Action::create) {
            detail::run_create(report, use_network_session, as_npc_player);
        } else if (action == Action::place) {
            detail::run_place(report, offset_x, offset_z);
        } else if (action == Action::relay) {
            run_relay(report, relay_delay_ms, relay_offset_x);
        } else {
            run_relay_status(report);
        }
        write_report(s_directory, action, report);
        return;  // at most one action per poll
    }
}

void request_diagnostics() noexcept { g_diagnostics_requested.store(true); }

}  // namespace sekiro106::player_factory
