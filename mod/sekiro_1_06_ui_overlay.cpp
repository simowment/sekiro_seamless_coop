#include "sekiro_1_06_ui_overlay.hpp"

#include "auto_updater.hpp"
#include "coop_partner.hpp"
#include "coop_rules.hpp"
#include "coop_session_events.hpp"
#include "game_mode.hpp"
#include "game_overlay.hpp"
#include "sekiro_1_06_bullet_sync.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_idol_warp.hpp"
#include "sekiro_1_06_item_sync.hpp"
#include "sekiro_1_06_lifecycle_hook.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_world_sync.hpp"
#include "ui_prefs.hpp"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <bit>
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
    if (!partner.has_vitals) {
        ImGui::TextDisabled("[AWAITING VITALS]");
    } else if (partner.downed) {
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

// Minimalist FromSoftware-style top-left partner HP bar (Elden Ring / Sekiro aesthetic):
// zero background box, crisp serif name with soft drop-shadow, metallic bronze-beveled crimson HP
// bar, and an on-demand razor-thin Sekiro posture line that appears only during posture buildup.
void draw_fromsoft_party_widget(const sekiro106::coop_partner::PartnerHudState& partner,
                                const std::string& partner_name, GameMode /*mode*/) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = game_overlay::serif_font();
    if (font != nullptr) ImGui::PushFont(font);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float bar_w = 186.0f;
    const float bar_h = 7.0f;
    const float text_h = ImGui::GetFontSize();

    // Crisp serif partner name directly over the 3D scene (no box, soft shadow).
    const char* name = partner_name.empty() ? "Wolf" : partner_name.c_str();
    const ImVec2 name_pos(origin.x + 2.0f, origin.y);
    dl->AddText(ImVec2(name_pos.x + 1.0f, name_pos.y + 2.0f), IM_COL32(0, 0, 0, 175), name);
    dl->AddText(ImVec2(name_pos.x + 1.0f, name_pos.y + 1.0f), IM_COL32(0, 0, 0, 215), name);
    dl->AddText(name_pos,
                partner.downed ? IM_COL32(198, 174, 152, 225) : IM_COL32(236, 228, 206, 245),
                name);

    if (partner.has_vitals && partner.downed) {
        const char* downed_txt = "Downed";
        const ImVec2 dsz = ImGui::CalcTextSize(downed_txt);
        const ImVec2 dpos(origin.x + bar_w - dsz.x, origin.y);
        dl->AddText(ImVec2(dpos.x + 1.0f, dpos.y + 1.0f), IM_COL32(0, 0, 0, 210), downed_txt);
        dl->AddText(dpos, IM_COL32(204, 78, 70, 240), downed_txt);
    }

    // Thin metallic-beveled FromSoftware HP bar.
    const float hp_y = origin.y + text_h + 4.0f;
    const float hp_ratio =
        (partner.has_vitals && partner.max_hp > 0) ? safe_ratio(partner.hp, partner.max_hp) : 0.0f;

    // Soft drop shadow behind bar frame.
    dl->AddRectFilled(ImVec2(origin.x + 1.0f, hp_y + 1.0f),
                      ImVec2(origin.x + bar_w + 2.0f, hp_y + bar_h + 2.0f),
                      IM_COL32(0, 0, 0, 165));
    // Dark recessed trough.
    dl->AddRectFilled(ImVec2(origin.x, hp_y), ImVec2(origin.x + bar_w, hp_y + bar_h),
                      IM_COL32(20, 14, 13, 228));
    // Deep FromSoft crimson fill gradient with subtle warm top & right-tip sheen.
    if (hp_ratio > 0.0f) {
        const float fill_x = origin.x + 1.0f + (bar_w - 2.0f) * hp_ratio;
        dl->AddRectFilledMultiColor(
            ImVec2(origin.x + 1.0f, hp_y + 1.0f), ImVec2(fill_x, hp_y + bar_h - 1.0f),
            IM_COL32(158, 42, 34, 255), IM_COL32(142, 36, 30, 255),
            IM_COL32(84, 18, 16, 255), IM_COL32(98, 22, 18, 255));
        dl->AddLine(ImVec2(origin.x + 1.0f, hp_y + 1.0f), ImVec2(fill_x, hp_y + 1.0f),
                    IM_COL32(214, 94, 78, 115), 1.0f);
        if (fill_x > origin.x + 4.0f) {
            dl->AddLine(ImVec2(fill_x - 1.0f, hp_y + 1.0f),
                        ImVec2(fill_x - 1.0f, hp_y + bar_h - 1.0f),
                        IM_COL32(236, 178, 146, 150), 1.0f);
        }
    }
    // Antique-bronze metallic bevel frame + crisp bright end caps.
    dl->AddLine(ImVec2(origin.x, hp_y), ImVec2(origin.x + bar_w, hp_y),
                IM_COL32(152, 136, 102, 225), 1.0f);
    dl->AddLine(ImVec2(origin.x, hp_y), ImVec2(origin.x, hp_y + bar_h),
                IM_COL32(152, 136, 102, 225), 1.0f);
    dl->AddLine(ImVec2(origin.x, hp_y + bar_h), ImVec2(origin.x + bar_w, hp_y + bar_h),
                IM_COL32(68, 58, 44, 235), 1.0f);
    dl->AddLine(ImVec2(origin.x + bar_w, hp_y), ImVec2(origin.x + bar_w, hp_y + bar_h + 1.0f),
                IM_COL32(168, 152, 116, 230), 1.0f);
    // Subtle corner gleam on left/right caps.
    dl->AddLine(ImVec2(origin.x - 1.0f, hp_y + 1.0f), ImVec2(origin.x - 1.0f, hp_y + bar_h - 1.0f),
                IM_COL32(182, 166, 128, 190), 1.0f);
    dl->AddLine(ImVec2(origin.x + bar_w + 1.0f, hp_y + 1.0f),
                ImVec2(origin.x + bar_w + 1.0f, hp_y + bar_h - 1.0f),
                IM_COL32(182, 166, 128, 190), 1.0f);

    float total_h = (hp_y - origin.y) + bar_h + 4.0f;

    // Sekiro Posture line: appears seamlessly underneath ONLY while partner has posture buildup.
    const std::int32_t buildup =
        (partner.has_vitals && partner.max_posture > 0)
            ? std::clamp(partner.max_posture - partner.posture, 0, partner.max_posture)
            : 0;
    if (buildup > 0 && partner.max_posture > 0) {
        const float po_y = hp_y + bar_h + 3.0f;
        const float po_h = 3.0f;
        const float po_ratio = safe_ratio(buildup, partner.max_posture);
        dl->AddRectFilled(ImVec2(origin.x, po_y), ImVec2(origin.x + bar_w, po_y + po_h),
                          IM_COL32(22, 18, 12, 215));
        const float pfill_x = origin.x + 1.0f + (bar_w - 2.0f) * po_ratio;
        dl->AddRectFilledMultiColor(
            ImVec2(origin.x + 1.0f, po_y), ImVec2(pfill_x, po_y + po_h),
            IM_COL32(232, 174, 48, 255), IM_COL32(214, 118, 22, 255),
            IM_COL32(178, 84, 16, 255), IM_COL32(198, 136, 28, 255));
        dl->AddRect(ImVec2(origin.x, po_y), ImVec2(origin.x + bar_w, po_y + po_h),
                    IM_COL32(120, 104, 72, 190), 0.0f, 0, 1.0f);
        total_h = (po_y - origin.y) + po_h + 4.0f;
    }

    if (font != nullptr) ImGui::PopFont();
    ImGui::Dummy(ImVec2(bar_w + 4.0f, total_h));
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

void Sekiro106UiOverlay::toggle_visible() {
    auto prefs = ui_prefs::current();
    prefs.show_hud = !prefs.show_hud;
    visible_ = prefs.show_hud;
    ui_prefs::set_current(prefs);
}
bool Sekiro106UiOverlay::is_visible() { return ui_prefs::current().show_hud; }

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
    const auto prefs = ui_prefs::current();
    visible_ = prefs.show_hud;
    const auto upd = auto_update::status();
    const char* mode = coop_rules::mode_label(rules.mode);
    const auto partner = sekiro106::coop_partner::hud_state();
    const auto enemy_stats = sekiro106::enemy_sync::stats();
    const auto item_stats = sekiro106::item_sync::stats();
    const auto idol_stats = sekiro106::idol_warp::stats();
    const auto bullet_stats = sekiro106::bullet_sync::stats();
    const auto world = sekiro106::world_sync::snapshot();
    const auto world_apply = sekiro106::world_sync::apply_stats();
    const auto boss_banner = sekiro106::coop_events::summarize_boss_encounter(world);
    const std::string peer_name = sekiro106::peer_name::peer_name();
    const auto events = sekiro106::coop_partner::active_events();

    if (prefs.show_hud && !menu_open) {
        const bool pure_fromsoft =
            partner.connected && prefs.fromsoft_party_hud && !prefs.show_status_strip;
        ImGui::SetNextWindowPos(pure_fromsoft ? ImVec2(32.0f, 28.0f) : ImVec2(14.0f, 14.0f));
        if (pure_fromsoft) {
            ImGui::SetNextWindowBgAlpha(0.0f);
        } else {
            ImGui::SetNextWindowBgAlpha(0.55f);
        }
        ImGuiWindowFlags hud_flags = ImGuiWindowFlags_NoDecoration |
                                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                     ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (pure_fromsoft) hud_flags |= ImGuiWindowFlags_NoBackground;
        ImGui::Begin("##coop_hud", nullptr, hud_flags);

        if (!pure_fromsoft) {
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
            ImGui::TextDisabled("  [Insert] Menu  [F9] Hide");
        }

        if (partner.connected) {
            if (!pure_fromsoft) ImGui::Separator();
            if (prefs.fromsoft_party_hud) {
                draw_fromsoft_party_widget(partner, peer_name, rules.mode);
            } else {
                draw_partner_bars(partner, peer_name, 260.0f);
            }
            if (boss_banner.visible) {
                const bool phase2 = boss_banner.local_phase_two || boss_banner.peer_phase_two;
                const ImVec4 boss_color = boss_banner.synced
                                              ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f)
                                              : ImVec4(0.95f, 0.78f, 0.25f, 1.0f);
                const char* state_tag =
                    boss_banner.synced
                        ? "[BOSS SYNCED]"
                        : (boss_banner.peer_fighting && !boss_banner.local_fighting
                               ? "[ENTER ARENA TO SYNC]"
                               : "[WAITING FOR PARTNER]");
                ImGui::TextColored(boss_color, "BOSS: %s%s %s", boss_banner.name,
                                   phase2 ? " (Phase 2)" : "", state_tag);
            } else if (world.cutscene || world.peer_cutscene) {
                ImGui::TextDisabled("Paused for %s cutscene",
                                    world.cutscene ? "your" : "partner's");
            } else if (world.area && world.peer_area && world.area != world.peer_area) {
                ImGui::TextDisabled("Different map: m%02u_%02u / m%02u_%02u",
                                    world.area >> 8, world.area & 255, world.peer_area >> 8,
                                    world.peer_area & 255);
            }
            if (idol_stats.pending_follow) {
                ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.35f, 1.0f),
                                   "[F8] Follow host to Sculptor's Idol (m%02u_%02u)",
                                   (idol_stats.pending_map_id >> 24) & 0xFFu,
                                   (idol_stats.pending_map_id >> 16) & 0xFFu);
            }
        }
        if (!events.empty()) {
            if (!pure_fromsoft) ImGui::Separator();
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
        if (idol_stats.pending_follow) {
            if (ImGui::Button("Follow Host Idol [F8]")) {
                sekiro106::idol_warp::request_follow_now();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Target: m%02u_%02u (Idol %u)",
                                (idol_stats.pending_map_id >> 24) & 0xFFu,
                                (idol_stats.pending_map_id >> 16) & 0xFFu,
                                idol_stats.pending_bonfire_id);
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
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.90f, 1.0f, 1.0f));
        ImGui::TextWrapped("%s", summary.c_str());
        ImGui::PopStyleColor();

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
        if (ImGui::Checkbox("Sync world doors, idols & area bosses (host -> client)",
                            &edited.world_flag_sync)) {
            changed = true;
        }
        if (ImGui::Checkbox("Share loot & quest items (real-time ItemLot sync)",
                            &edited.item_share)) {
            changed = true;
        }
        if (ImGui::Checkbox("Auto-follow host Sculptor's Idol travel",
                            &edited.follow_host_warp)) {
            changed = true;
        }
        ImGui::EndDisabled();
        if (ImGui::Checkbox("Sync player projectiles (shurikens & prosthetics)",
                            &edited.projectile_sync)) {
            changed = true;
        }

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
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped(
                "Enemy sync: %u nearby | client hits applied: %llu | kills: %llu | pose blend/snap: %llu/%llu",
                enemy_stats.synced_enemies,
                static_cast<unsigned long long>(enemy_stats.client_damage_applied),
                static_cast<unsigned long long>(enemy_stats.deaths_synced),
                static_cast<unsigned long long>(enemy_stats.poses_blended),
                static_cast<unsigned long long>(enemy_stats.poses_snapped));
            ImGui::PopStyleColor();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped(
            "Seamless sync: loot shared/granted %llu/%llu (%u catalog) | idol warps %llu/%llu | projectiles tx/spawn %llu/%llu",
            static_cast<unsigned long long>(item_stats.items_shared),
            static_cast<unsigned long long>(item_stats.items_granted),
            item_stats.catalog_entries,
            static_cast<unsigned long long>(idol_stats.warps_sent),
            static_cast<unsigned long long>(idol_stats.warps_executed),
            static_cast<unsigned long long>(bullet_stats.sent),
            static_cast<unsigned long long>(bullet_stats.spawned));
        ImGui::PopStyleColor();
    }

    if (world.area || world.peer_area) {
        ImGui::SeparatorText("World");
        if (world.cutscene || world.peer_cutscene) {
            ImGui::TextDisabled("Connected - waiting for %s cutscene",
                                world.cutscene ? "your" : "partner's");
        } else if (!world.area || !world.peer_area) {
            ImGui::TextDisabled("Waiting for both maps to finish loading");
        } else if (world.area != world.peer_area) {
            ImGui::TextWrapped("Different maps: m%02u_%02u / m%02u_%02u. Play resumes in the same area.",
                               world.area >> 8, world.area & 255, world.peer_area >> 8, world.peer_area & 255);
        } else if (game_mode() == GameMode::coop) {
            if (!world.local_valid || !world.peer_valid) {
                ImGui::TextDisabled("Waiting for campaign state");
            } else {
                const auto& local = world.local;
                const auto& peer = world.peer;
                if (!world.same_encounter())
                    ImGui::TextWrapped("Enemy sync paused: waiting for the same boss encounter and phase.");
                ImGui::Text("You / partner: %d / %d boss events   %d / %d area idols   %d / %d encounters",
                            std::popcount(local.resolved), std::popcount(peer.resolved),
                            std::popcount(local.idols), std::popcount(peer.idols),
                            std::popcount(local.encounters), std::popcount(peer.encounters));
                ImGui::Text("Map interactions %d / %d    Story checkpoints %d / %d",
                            std::popcount(local.interactions), std::popcount(peer.interactions),
                            std::popcount(local.stories), std::popcount(peer.stories));
                if (local.pickups_valid && peer.pickups_valid) {
                    int missing = 0, peer_missing = 0;
                    for (std::size_t i = 0; i < local.pickups.size(); ++i) {
                        missing += std::popcount(peer.pickups[i] & ~local.pickups[i]);
                        peer_missing += std::popcount(local.pickups[i] & ~peer.pickups[i]);
                    }
                    ImGui::Text("Treasures %u / %u    Only you %d    Only partner %d",
                                local.pickup_count(), peer.pickup_count(), peer_missing, missing);
                } else {
                    ImGui::TextDisabled("Treasure markers unavailable");
                }
                ImGui::TextDisabled("Story and inventory stay with each save.");
                for (unsigned i = 0; i < std::size(sekiro106::world_sync::kBosses); ++i) {
                    const auto bit = 1u << i;
                    if (!((local.active | peer.active | (local.resolved ^ peer.resolved)) & bit)) continue;
                    const auto stage = [bit](const sekiro106::world_sync::WorldState& s) {
                        if (s.resolved & bit) return "completed";
                        if (s.phases & bit) return "later phase";
                        return s.active & bit ? "fighting" : "outside";
                    };
                    ImGui::Text("%s: %s / %s", sekiro106::world_sync::kBosses[i].name,
                                stage(local), stage(peer));
                }
                if (coop_rules::is_world_flag_sync_active(rules)) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped(
                        "World sync ON (current-area doors, idols, encounters & area bosses) | "
                        "applied: %llu (doors %llu, idols %llu, enc %llu, bosses %llu)",
                        static_cast<unsigned long long>(world_apply.applied),
                        static_cast<unsigned long long>(world_apply.interactions),
                        static_cast<unsigned long long>(world_apply.idols),
                        static_cast<unsigned long long>(world_apply.encounters),
                        static_cast<unsigned long long>(world_apply.bosses));
                    ImGui::PopStyleColor();
                } else {
                    ImGui::TextDisabled("World flag sync OFF (observation only).");
                }
            }
        } else {
            ImGui::TextDisabled("Same map: m%02u_%02u", world.area >> 8, world.area & 255);
        }
    }

    ImGui::SeparatorText("HUD & Partner Appearance");
    {
        auto ui = ui_prefs::current();
        bool ui_changed = false;
        if (ImGui::Checkbox("Show top-left HUD overlay [F9]", &ui.show_hud)) ui_changed = true;
        ImGui::BeginDisabled(!ui.show_hud);
        if (ImGui::Checkbox("FromSoftware-style top-left partner HP & Posture bar",
                            &ui.fromsoft_party_hud)) {
            ui_changed = true;
        }
        if (ImGui::Checkbox("Always show technical status strip on HUD", &ui.show_status_strip)) {
            ui_changed = true;
        }
        ImGui::EndDisabled();

        int look = ui.phantom_appearance ? 1 : 0;
        ImGui::TextUnformatted("Partner skin:");
        ImGui::SameLine();
        if (ImGui::RadioButton("Real Wolf skin", &look, 0)) {
            ui.phantom_appearance = false;
            ui_changed = true;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("White Phantom glow", &look, 1)) {
            ui.phantom_appearance = true;
            ui_changed = true;
        }
        if (ui_changed) {
            visible_ = ui.show_hud;
            ui_prefs::set_current(ui);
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
            const bool saved = coop_rules::save_current_to_ini(name.empty() ? nullptr : name.c_str()) &&
                               ui_prefs::save_current_to_ini();
            sekiro106::coop_partner::post_event(saved ? "Saved settings to sekiro_coop.ini"
                                                      : "Failed to save sekiro_coop.ini");
        }
        ImGui::Text("Partner name: %s", peer_name.empty() ? "(waiting)" : peer_name.c_str());
    }

    ImGui::SeparatorText("Auto-Update (GitHub Releases)");
    {
        auto ui = ui_prefs::current();
        bool upd_pref_changed = false;
        if (ImGui::Checkbox("Check GitHub Releases on launch", &ui.auto_update)) {
            upd_pref_changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Auto-download", &ui.auto_download)) {
            upd_pref_changed = true;
        }
        if (upd_pref_changed) ui_prefs::set_current(ui);

        const ImVec4 status_col =
            upd.phase == auto_update::UpdatePhase::update_staged
                ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f)
                : (upd.phase == auto_update::UpdatePhase::update_available
                       ? ImVec4(0.95f, 0.82f, 0.30f, 1.0f)
                       : (upd.phase == auto_update::UpdatePhase::error
                              ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                              : ImVec4(0.75f, 0.85f, 0.95f, 1.0f)));
        ImGui::Text("Version: v%s", upd.current_version.c_str());
        ImGui::SameLine();
        ImGui::TextColored(status_col, "| %s", upd.message.c_str());

        const bool busy = upd.phase == auto_update::UpdatePhase::checking ||
                          upd.phase == auto_update::UpdatePhase::downloading;
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Check for Updates")) {
            auto_update::trigger_check(ui.auto_download);
        }
        if (upd.phase == auto_update::UpdatePhase::update_available) {
            ImGui::SameLine();
            if (ImGui::Button("Download & Stage Update")) {
                auto_update::trigger_check(true);
            }
        }
        ImGui::EndDisabled();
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
    ImGui::TextDisabled("Insert: toggle menu   F8: follow host Idol   F9: toggle HUD");
    ImGui::End();
}
