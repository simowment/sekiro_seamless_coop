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

    const auto pvp = default_settings_for_mode(GameMode::pvp);
    check(pvp.mode == GameMode::pvp, "pvp preset mode");
    check(is_friendly_fire_enabled(pvp), "pvp friendly fire on");
    check(!is_enemy_sync_active(pvp), "pvp enemy sync off by default");
    check(!is_partner_warp_allowed(pvp), "pvp partner warp always off");

    // 2. Sanitization enforces invariants.
    CoopSettings dirty{GameMode::pvp, false, true, true, true};
    const auto cleaned = sanitize_settings(dirty);
    check(!cleaned.allow_partner_warp, "sanitize clears partner warp in pvp");
    check(!cleaned.enemy_position_sync && !cleaned.enemy_ai_sync,
          "sanitize clears enemy sub-toggles when enemy_sync is off");

    CoopSettings ai_on{GameMode::coop, true, true, true, true};
    check(is_enemy_ai_sync_active(ai_on), "AI sync active when enabled");
    check(!is_enemy_position_sync_active(ai_on),
          "position sync suppressed while experimental AI owns movement");

    // 3. 5-byte wire round-trip & legacy 3-byte compatibility.
    std::array<std::uint8_t, kWireSettingsSize> wire{};
    encode_wire_settings(coop, wire);
    CoopSettings decoded{};
    check(decode_wire_settings(wire.data(), wire.size(), decoded) && decoded == coop,
          "5-byte wire round-trip for coop");

    const std::array<std::uint8_t, kLegacyWireSettingsSize> legacy_coop{0, 1, 0};
    check(decode_wire_settings(legacy_coop.data(), legacy_coop.size(), decoded),
          "legacy 3-byte decode succeeds");
    check(decoded.mode == GameMode::coop && decoded.enemy_sync && decoded.enemy_position_sync &&
              !decoded.enemy_ai_sync && decoded.allow_partner_warp,
          "legacy 3-byte coop infers sensible defaults");

    const std::array<std::uint8_t, kWireSettingsSize> bad_mode{2, 1, 0, 1, 1};
    check(!decode_wire_settings(bad_mode.data(), bad_mode.size(), decoded),
          "invalid mode byte rejected");
    check(!decode_wire_settings(nullptr, 5, decoded), "null pointer rejected");
    check(!decode_wire_settings(wire.data(), 4, decoded), "invalid wire length rejected");

    // 4. INI save & load round-trip (including display_name).
    const std::filesystem::path temp_ini =
        std::filesystem::temp_directory_path() /
        ("sekiro_coop_rules_test_" + std::to_string(GetCurrentProcessId()) + ".ini");
    std::error_code ec;
    std::filesystem::remove(temp_ini, ec);

    CoopSettings custom{GameMode::coop, true, false, false, false};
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
