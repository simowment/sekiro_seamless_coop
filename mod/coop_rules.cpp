#include "coop_rules.hpp"

#include "module_directory.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <mutex>

namespace coop_rules {
namespace {

bool parse_bool(const wchar_t* value, bool fallback) noexcept {
    if (value == nullptr || value[0] == L'\0') return fallback;
    if (_wcsicmp(value, L"1") == 0 || _wcsicmp(value, L"true") == 0 ||
        _wcsicmp(value, L"yes") == 0 || _wcsicmp(value, L"on") == 0) {
        return true;
    }
    if (_wcsicmp(value, L"0") == 0 || _wcsicmp(value, L"false") == 0 ||
        _wcsicmp(value, L"no") == 0 || _wcsicmp(value, L"off") == 0) {
        return false;
    }
    return fallback;
}

bool read_ini_bool(const wchar_t* ini_path, const wchar_t* key, bool fallback) noexcept {
    wchar_t value[16] = {};
    const DWORD read = GetPrivateProfileStringW(L"gameplay", key, L"", value, 16, ini_path);
    if (read == 0) return fallback;
    return parse_bool(value, fallback);
}

bool is_valid_ini_ascii_name(const char* name) noexcept {
    if (name == nullptr || name[0] == '\0') return false;
    std::size_t len = 0;
    for (; name[len] != '\0'; ++len) {
        const auto ch = static_cast<unsigned char>(name[len]);
        if (ch < 0x20U || ch > 0x7EU) return false;
        if (len >= 32) return false;
    }
    return len > 0;
}

std::wstring default_ini_path() noexcept {
    wchar_t directory[MAX_PATH] = {};
    if (!module_directory(reinterpret_cast<const void*>(&default_ini_path), directory, MAX_PATH)) {
        return {};
    }
    return std::wstring(directory) + L"\\sekiro_coop.ini";
}

struct StateHolder {
    std::mutex mutex;
    CoopSettings settings;

    StateHolder() noexcept {
        const std::wstring ini = default_ini_path();
        settings = ini.empty() ? default_settings_for_mode(GameMode::coop)
                               : load_from_ini(ini.c_str());
    }
};

StateHolder& holder() noexcept {
    static StateHolder s_holder;
    return s_holder;
}

}  // namespace

std::string format_rules_summary(const CoopSettings& s) {
    if (s.mode == GameMode::pvp) {
        std::string summary = "PvP: Friendly fire ON | Lock-on & duel damage active | Partner warp OFF";
        if (s.enemy_sync) summary += " | Shared enemies ON";
        if (s.projectile_sync) summary += " | Projectiles ON";
        return summary;
    }
    std::string summary = "Co-op: Friendly fire OFF";
    if (s.enemy_sync) {
        summary += " | Shared enemies (host HP/posture/kills";
        if (s.enemy_ai_sync) {
            summary += " + experimental AI";
        } else if (s.enemy_position_sync) {
            summary += " + smooth pos";
        }
        summary += ")";
    } else {
        summary += " | Shared enemies OFF";
    }
    summary += s.allow_partner_warp ? " | Partner warp ON" : " | Partner warp OFF";
    summary += s.world_flag_sync ? " | World sync ON" : " | World sync OFF";
    summary += s.item_share ? " | Shared loot ON" : " | Shared loot OFF";
    summary += s.follow_host_warp ? " | Auto-follow Idol ON" : " | Manual Idol follow";
    summary += s.projectile_sync ? " | Projectiles ON" : " | Projectiles OFF";
    return summary;
}

void encode_wire_settings(const CoopSettings& raw,
                          std::array<std::uint8_t, kWireSettingsSize>& out) noexcept {
    const CoopSettings s = sanitize_settings(raw);
    out[0] = static_cast<std::uint8_t>(s.mode == GameMode::pvp ? 1U : 0U);
    out[1] = static_cast<std::uint8_t>(s.enemy_sync ? 1U : 0U);
    out[2] = static_cast<std::uint8_t>(s.enemy_ai_sync ? 1U : 0U);
    out[3] = static_cast<std::uint8_t>(s.enemy_position_sync ? 1U : 0U);
    out[4] = static_cast<std::uint8_t>(s.allow_partner_warp ? 1U : 0U);
    out[5] = static_cast<std::uint8_t>(s.world_flag_sync ? 1U : 0U);
    out[6] = static_cast<std::uint8_t>(s.item_share ? 1U : 0U);
    out[7] = static_cast<std::uint8_t>(s.follow_host_warp ? 1U : 0U);
    out[8] = static_cast<std::uint8_t>(s.projectile_sync ? 1U : 0U);
}

bool decode_wire_settings(const std::uint8_t* data, std::size_t size,
                          CoopSettings& out) noexcept {
    if (data == nullptr) return false;
    if (size != kWireSettingsSize) return false;
    for (std::size_t i = 0; i < size; ++i) if (data[i] > 1U) return false;

    CoopSettings parsed{};
    parsed.mode = (data[0] == 1U) ? GameMode::pvp : GameMode::coop;
    parsed.enemy_sync = (data[1] != 0U);
    parsed.enemy_ai_sync = (data[2] != 0U);
    parsed.enemy_position_sync = (data[3] != 0U);
    parsed.allow_partner_warp = (data[4] != 0U);
    parsed.world_flag_sync = (data[5] != 0U);
    parsed.item_share = (data[6] != 0U);
    parsed.follow_host_warp = (data[7] != 0U);
    parsed.projectile_sync = (data[8] != 0U);
    out = sanitize_settings(parsed);
    return true;
}

CoopSettings load_from_ini(const wchar_t* ini_path) noexcept {
    if (ini_path == nullptr || ini_path[0] == L'\0') {
        return default_settings_for_mode(GameMode::coop);
    }
    wchar_t mode_value[16] = {};
    GetPrivateProfileStringW(L"gameplay", L"mode", L"coop", mode_value, 16, ini_path);
    const GameMode mode = (_wcsicmp(mode_value, L"pvp") == 0) ? GameMode::pvp : GameMode::coop;

    CoopSettings s = default_settings_for_mode(mode);
    s.enemy_sync = read_ini_bool(ini_path, L"enemy_sync", s.enemy_sync);
    s.enemy_position_sync = read_ini_bool(ini_path, L"enemy_position_sync", s.enemy_position_sync);
    s.enemy_ai_sync = read_ini_bool(ini_path, L"enemy_ai_sync", s.enemy_ai_sync);
    s.allow_partner_warp = read_ini_bool(ini_path, L"allow_partner_warp", s.allow_partner_warp);
    s.world_flag_sync = read_ini_bool(ini_path, L"world_flag_sync", s.world_flag_sync);
    s.item_share = read_ini_bool(ini_path, L"item_share", s.item_share);
    s.follow_host_warp = read_ini_bool(ini_path, L"follow_host_warp", s.follow_host_warp);
    s.projectile_sync = read_ini_bool(ini_path, L"projectile_sync", s.projectile_sync);
    return sanitize_settings(s);
}

bool save_to_ini(const wchar_t* ini_path, const CoopSettings& raw,
                 const char* display_name) noexcept {
    if (ini_path == nullptr || ini_path[0] == L'\0') return false;
    const CoopSettings s = sanitize_settings(raw);
    const auto bool_str = [](bool v) -> const wchar_t* { return v ? L"true" : L"false"; };

    bool ok = WritePrivateProfileStringW(L"gameplay", L"mode",
                                         s.mode == GameMode::pvp ? L"pvp" : L"coop", ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"enemy_sync",
                                          bool_str(s.enemy_sync), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"enemy_position_sync",
                                          bool_str(s.enemy_position_sync), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"enemy_ai_sync",
                                          bool_str(s.enemy_ai_sync), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"allow_partner_warp",
                                          bool_str(s.allow_partner_warp), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"world_flag_sync",
                                          bool_str(s.world_flag_sync), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"item_share",
                                          bool_str(s.item_share), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"follow_host_warp",
                                          bool_str(s.follow_host_warp), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"gameplay", L"projectile_sync",
                                          bool_str(s.projectile_sync), ini_path) != 0;

    if (ok && is_valid_ini_ascii_name(display_name)) {
        wchar_t wide_name[34] = {};
        std::size_t idx = 0;
        for (; display_name[idx] != '\0' && idx < 32; ++idx) {
            wide_name[idx] = static_cast<wchar_t>(static_cast<unsigned char>(display_name[idx]));
        }
        wide_name[idx] = L'\0';
        ok = WritePrivateProfileStringW(L"network", L"display_name", wide_name, ini_path) != 0;
    }
    return ok;
}

CoopSettings current() noexcept {
    auto& h = holder();
    std::lock_guard lock(h.mutex);
    return h.settings;
}

void set_current(CoopSettings settings) noexcept {
    auto& h = holder();
    std::lock_guard lock(h.mutex);
    h.settings = sanitize_settings(settings);
}

void set_mode_only(GameMode mode) noexcept {
    auto& h = holder();
    std::lock_guard lock(h.mutex);
    h.settings.mode = mode;
    h.settings = sanitize_settings(h.settings);
}

void apply_mode_preset(GameMode mode) noexcept {
    set_current(default_settings_for_mode(mode));
}

bool save_current_to_ini(const char* display_name) noexcept {
    const std::wstring ini = default_ini_path();
    if (ini.empty()) return false;
    return save_to_ini(ini.c_str(), current(), display_name);
}

}  // namespace coop_rules
