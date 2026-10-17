#include "sekiro_1_06_player_factory.hpp"

#include "module_directory.hpp"
#include "sekiro_1_06_player_factory_internal.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

// Trigger-file experiments (E1 create, E2 place, E3 relay); see sekiro_1_06_player_factory.hpp.

namespace sekiro106::player_factory {
namespace {

using detail::Context;
using detail::Report;
using detail::Transform;

constexpr unsigned long long kPollIntervalMs = 500;

enum class Action { check, create, place, relay, relay_status };

void report_relay_stats(Report& report) {
    const state_relay::Stats stats = state_relay::stats();
    report.flag("relay_local_attached", stats.local_attached);
    report.flag("relay_remote_attached", stats.remote_attached);
    report.number("relay_tapped", static_cast<long long>(stats.tapped));
    report.number("relay_fed", static_cast<long long>(stats.fed));
    report.number("relay_receive_calls", static_cast<long long>(stats.receive_calls));
    report.number("relay_dropped", static_cast<long long>(stats.dropped));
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

void write_report(const wchar_t* directory, Action action, const Report& report) noexcept {
    const wchar_t* name = L"sekiro_coop_e1_check.json";
    if (action == Action::create) name = L"sekiro_coop_e1_create.json";
    if (action == Action::place) name = L"sekiro_coop_e2_place.json";
    if (action == Action::relay) name = L"sekiro_coop_e3_relay.json";
    // Status is per process: two game instances can share one install directory.
    static const std::wstring s_status_name =
        L"sekiro_coop_e3_relay_status_" + std::to_wstring(GetCurrentProcessId()) + L".json";
    if (action == Action::relay_status) name = s_status_name.c_str();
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

}  // namespace sekiro106::player_factory
