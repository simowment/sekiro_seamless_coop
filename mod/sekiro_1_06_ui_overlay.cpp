#include "sekiro_1_06_ui_overlay.hpp"

#include "game_mode.hpp"
#include "game_overlay.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_lifecycle_hook.hpp"
#include "sekiro_1_06_player_factory.hpp"

#include "imgui.h"

#include <atomic>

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
    const char* mode = game_mode() == GameMode::pvp ? "PvP" : "Co-op";

    if (visible_ && !menu_open) {
        ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f));
        ImGui::SetNextWindowBgAlpha(0.45f);
        ImGui::Begin("##coop_hud", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::Text("Co-op  %s | %s | %s   [Insert] menu", role.c_str(), session_state.c_str(),
                    mode);
        ImGui::End();
    }
    if (!menu_open) return;

    ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60.0f, 60.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Sekiro Seamless Co-op", nullptr, ImGuiWindowFlags_NoSavedSettings);

    ImGui::SeparatorText("Session");
    ImGui::Text("Role:     %s", role.c_str());
    ImGui::Text("Mode:     %s", mode);
    ImGui::Text("Session:  %s", session_state.c_str());
    ImGui::Text("Peer:     %s", peer_info.c_str());
    ImGui::Text("Lobby:    %s", lobby_info.c_str());
    if (!status.empty()) ImGui::TextWrapped("%s", status.c_str());

    {
        int mode_index = game_mode() == GameMode::pvp ? 1 : 0;
        const bool is_client = role == "Client";
        ImGui::BeginDisabled(is_client);
        ImGui::TextUnformatted("Mode:");
        ImGui::SameLine();
        if (ImGui::RadioButton("Co-op", &mode_index, 0)) set_game_mode(GameMode::coop);
        ImGui::SameLine();
        if (ImGui::RadioButton("PvP", &mode_index, 1)) set_game_mode(GameMode::pvp);
        bool enemy_sync = sekiro106::enemy_sync::enabled();
        if (ImGui::Checkbox("Enemy sync (host HP/posture)", &enemy_sync)) {
            sekiro106::enemy_sync::set_enabled(enemy_sync);
        }
        ImGui::EndDisabled();
        if (is_client) {
            ImGui::SameLine();
            ImGui::TextDisabled("(set by the host)");
        }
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
    ImGui::TextDisabled("Insert: close   F9: status line");
    ImGui::End();
}
