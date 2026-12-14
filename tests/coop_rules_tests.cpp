#include "../mod/coop_rules.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <filesystem>
#include <iostream>
#include <string>

int main() {
    using namespace coop_rules;
    int failures = 0;
    const auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::cerr << "FAIL: " << msg << "\n";
            ++failures;
        }
    };

    // 1. Mode presets & explicit rule predicates.
    const auto coop = default_settings_for_mode(GameMode::coop);
    check(coop.mode == GameMode::coop, "coop preset mode");
    check(!is_friendly_fire_enabled(coop), "coop friendly fire off");
    check(is_enemy_sync_active(coop), "coop enemy sync on by default");
    check(is_enemy_position_sync_active(coop), "coop position sync on by default");
    check(!is_enemy_ai_sync_active(coop), "coop experimental AI off by default");
    check(is_partner_warp_allowed(coop), "coop partner warp allowed by default");
    check(is_world_flag_sync_active(coop), "coop world flag sync on by default");
    check(is_item_share_active(coop), "coop item share on by default");
    check(is_follow_host_warp_active(coop), "coop follow host warp on by default");
    check(is_projectile_sync_active(coop), "coop projectile sync on by default");

    const auto pvp = default_settings_for_mode(GameMode::pvp);
    check(pvp.mode == GameMode::pvp, "pvp preset mode");
    check(is_friendly_fire_enabled(pvp), "pvp friendly fire on");
    check(!is_enemy_sync_active(pvp), "pvp enemy sync off by default");
    check(!is_partner_warp_allowed(pvp), "pvp partner warp always off");
    check(!is_world_flag_sync_active(pvp), "pvp world flag sync always off");
    check(!is_item_share_active(pvp), "pvp item share always off");
    check(!is_follow_host_warp_active(pvp), "pvp follow host warp always off");
    check(is_projectile_sync_active(pvp), "pvp projectile sync on by default");

    // 2. Sanitization enforces invariants.
    CoopSettings dirty{GameMode::pvp, false, true, true, true, true, true, true, true};
    const auto cleaned = sanitize_settings(dirty);
    check(!cleaned.allow_partner_warp, "sanitize clears partner warp in pvp");
    check(!cleaned.world_flag_sync, "sanitize clears world flag sync in pvp");
    check(!cleaned.item_share, "sanitize clears item share in pvp");
    check(!cleaned.follow_host_warp, "sanitize clears follow host warp in pvp");
    check(cleaned.projectile_sync, "sanitize preserves projectile sync in pvp");
    check(!cleaned.enemy_position_sync && !cleaned.enemy_ai_sync,
          "sanitize clears enemy sub-toggles when enemy_sync is off");

    CoopSettings ai_on{GameMode::coop, true, true, true, true, true, true, true, true};
    check(is_enemy_ai_sync_active(ai_on), "AI sync active when enabled");
    check(!is_enemy_position_sync_active(ai_on),
          "position sync suppressed while experimental AI owns movement");

    // 3. Exact 9-byte settings contract.
    std::array<std::uint8_t, kWireSettingsSize> wire{};
    encode_wire_settings(coop, wire);
    CoopSettings decoded{};
    check(decode_wire_settings(wire.data(), wire.size(), decoded) && decoded == coop,
          "9-byte wire round-trip for coop");

    check(!decode_wire_settings(wire.data(), 3, decoded),
          "short settings must not implicitly enable partner warp");
    check(!decode_wire_settings(wire.data(), 6, decoded),
          "old 6-byte settings rejected by 9-byte codec");

    const std::array<std::uint8_t, kWireSettingsSize> bad_mode{2, 1, 0, 1, 1, 1, 1, 1, 1};
    check(!decode_wire_settings(bad_mode.data(), bad_mode.size(), decoded),
          "invalid mode byte rejected");
    check(!decode_wire_settings(nullptr, kWireSettingsSize, decoded), "null pointer rejected");
    check(!decode_wire_settings(wire.data(), 4, decoded), "invalid wire length rejected");
    for (auto& flag : wire) {
        const auto previous = flag;
        flag = 2;
        check(!decode_wire_settings(wire.data(), wire.size(), decoded), "reject non-boolean flag");
        flag = previous;
    }

    // 4. INI save & load round-trip (including display_name).
    const std::filesystem::path temp_ini =
        std::filesystem::temp_directory_path() /
        ("sekiro_coop_rules_test_" + std::to_string(GetCurrentProcessId()) + ".ini");
    std::error_code ec;
    std::filesystem::remove(temp_ini, ec);

    CoopSettings custom{GameMode::coop, true, false, false, false, false, false, false, false};
    check(save_to_ini(temp_ini.c_str(), custom, "AshinaWolf"), "save_to_ini succeeds");
    const CoopSettings loaded = load_from_ini(temp_ini.c_str());
    check(loaded == custom, "load_from_ini round-trips custom gameplay flags");

    wchar_t name_buf[34] = {};
    GetPrivateProfileStringW(L"network", L"display_name", L"", name_buf, 34, temp_ini.c_str());
    check(std::wstring(name_buf) == L"AshinaWolf", "save_to_ini persists display_name");
    std::filesystem::remove(temp_ini, ec);

    // 5. Rules summary text is non-empty and mode-accurate.
    check(format_rules_summary(coop).find("Friendly fire OFF") != std::string::npos,
          "coop summary states friendly fire off");
    check(format_rules_summary(pvp).find("Friendly fire ON") != std::string::npos,
          "pvp summary states friendly fire on");

    // 6. game_mode() delegates to coop_rules single source of truth.
    apply_mode_preset(GameMode::pvp);
    check(game_mode() == GameMode::pvp, "game_mode reflects pvp preset");
    apply_mode_preset(GameMode::coop);
    check(game_mode() == GameMode::coop && current().enemy_sync && current().allow_partner_warp,
          "apply_mode_preset(coop) restores coop defaults");

    std::cout << failures << " failures\n";
    return failures != 0;
}
