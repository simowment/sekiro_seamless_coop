#include "sekiro_1_06_ui_overlay.hpp"

#include "coop_partner.hpp"
#include "coop_rules.hpp"
#include "game_mode.hpp"
#include "game_overlay.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_lifecycle_hook.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_player_factory.hpp"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

bool Sekiro106UiOverlay::initialized_ = false;
bool Sekiro106UiOverlay::visible_ = true;
std::mutex Sekiro106UiOverlay::mtx_;
std::string Sekiro106UiOverlay::session_state_ = "Stopped";
std::string Sekiro106UiOverlay::role_ = "Disabled";
std::string Sekiro106UiOverlay::lobby_info_ = "None";
std::string Sekiro106UiOverlay::peer_info_ = "None";
std::vector<std::string> Sekiro106UiOverlay::lobby_list_;
std::string Sekiro106UiOverlay::status_;

namespace {

std::atomic<bool> g_drawing{false};

float safe_ratio(std::int32_t value, std::int32_t max_value) noexcept {
    if (max_value <= 0) return 0.0f;
    return std::clamp(static_cast<float>(value) / static_cast<float>(max_value), 0.0f, 1.0f);
}

void draw_partner_bars(const sekiro106::coop_partner::PartnerHudState& partner,
                       const std::string& partner_name, float bar_width) {
    const char* name = partner_name.empty() ? "Partner" : partner_name.c_str();
    ImGui::Text("%s", name);
    ImGui::SameLine();
    if (partner.downed) {
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "[DOWNED]");
    } else {
        ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f), "[ALIVE]");
    }
    if (partner.bearing.valid) {
        ImGui::SameLine();
        if (std::abs(partner.bearing.height_delta_m) >= 2.0f) {
            ImGui::TextDisabled("%.1fm %s (%+.0fm)",
                                static_cast<double>(partner.bearing.distance_m),
                                partner.bearing.direction,
                                static_cast<double>(partner.bearing.height_delta_m));
        } else {
            ImGui::TextDisabled("%.1fm %s", static_cast<double>(partner.bearing.distance_m),
                                partner.bearing.direction);
        }
    }

    if (partner.has_vitals && partner.max_hp > 0) {
        char hp_label[48] = {};
        std::snprintf(hp_label, sizeof(hp_label), "HP %d / %d", partner.hp, partner.max_hp);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.78f, 0.18f, 0.20f, 1.0f));
        ImGui::ProgressBar(safe_ratio(partner.hp, partner.max_hp), ImVec2(bar_width, 15.0f),
                           hp_label);
        ImGui::PopStyleColor();
    }
    if (partner.has_vitals && partner.max_posture > 0) {
        // Sekiro stores remaining posture (starts at max, breaks at 0): fill shows buildup.
        const std::int32_t buildup = std::clamp(partner.max_posture - partner.posture, 0,
                                                partner.max_posture);
        char posture_label[48] = {};
        std::snprintf(posture_label, sizeof(posture_label), "Posture %d / %d", buildup,
                      partner.max_posture);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.88f, 0.62f, 0.14f, 1.0f));
        ImGui::ProgressBar(safe_ratio(buildup, partner.max_posture), ImVec2(bar_width, 12.0f),
                           posture_label);
        ImGui::PopStyleColor();
    }
}

}  // namespace

bool Sekiro106UiOverlay::init() {
    if (initialized_) return true;
    initialized_ = game_overlay::install(&Sekiro106UiOverlay::draw);
    g_drawing.store(initialized_);
    return initialized_;
}

void Sekiro106UiOverlay::shutdown() { g_drawing.store(false); }

void Sekiro106UiOverlay::set_session_state(const char* state) {
    std::lock_guard lock(mtx_);
    session_state_ = state;
}
void Sekiro106UiOverlay::set_role(const char* role) {
    std::lock_guard lock(mtx_);
    role_ = role;
}
void Sekiro106UiOverlay::set_lobby_info(const char* info) {
    std::lock_guard lock(mtx_);
    lobby_info_ = info;
}
void Sekiro106UiOverlay::set_peer_info(const char* info) {
    std::lock_guard lock(mtx_);
    peer_info_ = info;
}
void Sekiro106UiOverlay::set_lobby_list(const std::vector<std::string>& lobbies) {
    std::lock_guard lock(mtx_);
    lobby_list_ = lobbies;
}
void Sekiro106UiOverlay::set_status(const char* msg) {
    std::lock_guard lock(mtx_);
    status_ = msg;
}

void Sekiro106UiOverlay::toggle_visible() { visible_ = !visible_; }
bool Sekiro106UiOverlay::is_visible() { return visible_; }

void Sekiro106UiOverlay::draw(bool menu_open) {
    if (!g_drawing.load()) return;
    std::string session_state, role, lobby_info, peer_info, status;
    std::vector<std::string> lobbies;
    {
        std::lock_guard lock(mtx_);
        session_state = session_state_;
        role = role_;
        lobby_info = lobby_info_;
        peer_info = peer_info_;
        status = status_;
        lobbies = lobby_list_;
    }

    const auto rules = coop_rules::current();
    const char* mode = coop_rules::mode_label(rules.mode);
    const auto partner = sekiro106::coop_partner::hud_state();
    const auto enemy_stats = sekiro106::enemy_sync::stats();
    const std::string peer_name = sekiro106::peer_name::peer_name();
    const auto events = sekiro106::coop_partner::active_events();

    if (visible_ && !menu_open) {
        ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f));
        ImGui::SetNextWindowBgAlpha(0.55f);
        ImGui::Begin("##coop_hud", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        const ImVec4 mode_color = (rules.mode == GameMode::pvp)
                                      ? ImVec4(1.0f, 0.42f, 0.42f, 1.0f)
                                      : ImVec4(0.45f, 0.90f, 0.65f, 1.0f);
        ImGui::TextColored(mode_color, "[%s]", mode);
        ImGui::SameLine();
        ImGui::Text("%s | %s", role.c_str(), session_state.c_str());
        if (partner.connected && coop_rules::is_enemy_sync_active(rules)) {
            ImGui::SameLine();
            ImGui::TextDisabled("| Enemies: %u", enemy_stats.synced_enemies);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("  [Insert] Menu  [F9] HUD");

        if (partner.connected) {
            ImGui::Separator();
            draw_partner_bars(partner, peer_name, 260.0f);
        }
        if (!events.empty()) {
            ImGui::Separator();
            for (const auto& event : events) {
                ImGui::TextColored(ImVec4(0.96f, 0.88f, 0.55f, 1.0f), "> %s", event.c_str());
            }
        }
        ImGui::End();
    }
    if (!menu_open) return;

    ImGui::SetNextWindowSize(ImVec2(500.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60.0f, 60.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Sekiro Seamless Co-op", nullptr, ImGuiWindowFlags_NoSavedSettings);

    ImGui::SeparatorText("Session & Partner");
    ImGui::Text("Role:     %s   |   Session: %s", role.c_str(), session_state.c_str());
    ImGui::Text("Lobby:    %s   |   Peer: %s", lobby_info.c_str(), peer_info.c_str());
    if (!status.empty()) ImGui::TextWrapped("%s", status.c_str());

    if (partner.connected) {
        ImGui::Spacing();
        draw_partner_bars(partner, peer_name, 340.0f);
    }

    ImGui::Spacing();
    {
        const bool can_warp =
            partner.warp_block == sekiro106::coop_partner::WarpBlockReason::none;
        ImGui::BeginDisabled(!can_warp);
        if (ImGui::Button("Warp to Partner")) {
            sekiro106::coop_partner::request_warp_to_partner();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (can_warp) {
            ImGui::TextDisabled("Teleports safely 1.5m behind your partner");
        } else {
            ImGui::TextDisabled("(%s)",
                                sekiro106::coop_partner::warp_block_message(partner.warp_block));
        }
    }

    if (partner.connected) {
        ImGui::TextUnformatted("Quick Ping:");
        ImGui::SameLine();
        if (ImGui::SmallButton("Regroup")) {
            sekiro106::coop_partner::request_ping(sekiro106::coop_partner::PingKind::regroup);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Enemy Ahead")) {
            sekiro106::coop_partner::request_ping(sekiro106::coop_partner::PingKind::danger);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Ready")) {
            sekiro106::coop_partner::request_ping(sekiro106::coop_partner::PingKind::ready);
        }
    }

    ImGui::SeparatorText("Gameplay Rules");
    {
        const std::string summary = coop_rules::format_rules_summary(rules);
        ImGui::TextColored(ImVec4(0.75f, 0.90f, 1.0f, 1.0f), "%s", summary.c_str());

        int mode_index = rules.mode == GameMode::pvp ? 1 : 0;
        const bool is_client = role == "Client";
        ImGui::BeginDisabled(is_client);
        ImGui::TextUnformatted("Mode:");
        ImGui::SameLine();
        if (ImGui::RadioButton("Co-op", &mode_index, 0)) {
            coop_rules::apply_mode_preset(GameMode::coop);
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("PvP", &mode_index, 1)) {
            coop_rules::apply_mode_preset(GameMode::pvp);
        }

        auto edited = coop_rules::current();
        bool changed = false;
        if (ImGui::Checkbox("Shared enemies (host HP, posture & kills)", &edited.enemy_sync)) {
            if (edited.enemy_sync && !edited.enemy_ai_sync) edited.enemy_position_sync = true;
            changed = true;
        }
        ImGui::BeginDisabled(!edited.enemy_sync || edited.enemy_ai_sync);
        if (ImGui::Checkbox("Smooth enemy position & facing sync", &edited.enemy_position_sync)) {
            changed = true;
        }
        ImGui::EndDisabled();

        ImGui::BeginDisabled(edited.mode != GameMode::coop);
        if (ImGui::Checkbox("Allow Warp to Partner (Co-op regroup)", &edited.allow_partner_warp)) {
            changed = true;
        }
        ImGui::EndDisabled();

        if (ImGui::TreeNode("Advanced / Experimental")) {
            ImGui::BeginDisabled(!edited.enemy_sync);
            if (ImGui::Checkbox("Enemy AI from host (C2 experimental: may freeze client)",
                                &edited.enemy_ai_sync)) {
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::TreePop();
        }
        if (changed) coop_rules::set_current(edited);
        ImGui::EndDisabled();

        if (is_client) {
            ImGui::TextDisabled("Rules are controlled by the host and synced automatically.");
        }
        if (coop_rules::is_enemy_sync_active(rules)) {
            ImGui::TextDisabled(
                "Enemy sync: %u nearby | client hits applied: %llu | kills: %llu | pose blend/snap: %llu/%llu",
                enemy_stats.synced_enemies,
                static_cast<unsigned long long>(enemy_stats.client_damage_applied),
                static_cast<unsigned long long>(enemy_stats.deaths_synced),
                static_cast<unsigned long long>(enemy_stats.poses_blended),
                static_cast<unsigned long long>(enemy_stats.poses_snapped));
        }
    }

    ImGui::SeparatorText("Identity & Config");
    {
        static char s_name[65] = {};
        static bool s_editing = false;
        if (!s_editing) {
            const std::string name = sekiro106::peer_name::local_name();
            strncpy_s(s_name, name.c_str(), _TRUNCATE);
        }
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputText("Display Name", s_name, sizeof(s_name));
        s_editing = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) sekiro106::peer_name::set_local_name(s_name);
        ImGui::SameLine();
        if (ImGui::Button("Save to INI")) {
            const std::string name = sekiro106::peer_name::local_name();
            const bool saved = coop_rules::save_current_to_ini(name.empty() ? nullptr : name.c_str());
            sekiro106::coop_partner::post_event(saved ? "Saved settings to sekiro_coop.ini"
                                                      : "Failed to save sekiro_coop.ini");
        }
        ImGui::Text("Partner name: %s", peer_name.empty() ? "(waiting)" : peer_name.c_str());
    }

    ImGui::SeparatorText("Lobbies");
    if (ImGui::Button("Host session")) g_lobby_action_requested.store(true);
    ImGui::SameLine();
    if (ImGui::Button("Refresh list")) g_lobby_refresh_requested.store(true);
    if (lobbies.empty()) {
        ImGui::TextDisabled("No lobbies found.");
    }
    for (int index = 0; index < static_cast<int>(lobbies.size()); ++index) {
        ImGui::PushID(index);
        if (ImGui::Button("Join")) g_lobby_join_index.store(index);
        ImGui::SameLine();
        ImGui::TextUnformatted(lobbies[static_cast<std::size_t>(index)].c_str());
        ImGui::PopID();
    }

    ImGui::SeparatorText("Diagnostics");
    if (ImGui::Button("Write diagnostics")) sekiro106::player_factory::request_diagnostics();
    ImGui::SameLine();
    ImGui::TextDisabled("sekiro_coop_diag_<pid>.json beside the DLL");

    ImGui::Separator();
    ImGui::TextDisabled("Insert: toggle menu   F9: toggle HUD");
    ImGui::End();
}
