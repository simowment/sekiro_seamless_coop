#include "ui_prefs.hpp"

#include "module_directory.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mutex>
#include <string>

namespace ui_prefs {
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

bool read_ini_bool(const wchar_t* ini_path, const wchar_t* section, const wchar_t* key,
                   bool fallback) noexcept {
    wchar_t value[16] = {};
    const DWORD read = GetPrivateProfileStringW(section, key, L"", value, 16, ini_path);
    if (read == 0) return fallback;
    return parse_bool(value, fallback);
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
    UiPrefs prefs;

    StateHolder() noexcept {
        const std::wstring ini = default_ini_path();
        prefs = ini.empty() ? UiPrefs{} : load_from_ini(ini.c_str());
    }
};

StateHolder& holder() noexcept {
    static StateHolder s_holder;
    return s_holder;
}

}  // namespace

UiPrefs load_from_ini(const wchar_t* ini_path) noexcept {
    UiPrefs p{};
    if (ini_path == nullptr || ini_path[0] == L'\0') return p;
    p.show_hud = read_ini_bool(ini_path, L"ui", L"show_hud", p.show_hud);
    p.fromsoft_party_hud =
        read_ini_bool(ini_path, L"ui", L"fromsoft_party_hud", p.fromsoft_party_hud);
    p.show_status_strip =
        read_ini_bool(ini_path, L"ui", L"show_status_strip", p.show_status_strip);
    p.phantom_appearance =
        read_ini_bool(ini_path, L"ui", L"phantom_appearance", p.phantom_appearance);
    p.auto_update = read_ini_bool(ini_path, L"updater", L"auto_update", p.auto_update);
    p.auto_download = read_ini_bool(ini_path, L"updater", L"auto_download", p.auto_download);
    return p;
}

bool save_to_ini(const wchar_t* ini_path, const UiPrefs& p) noexcept {
    if (ini_path == nullptr || ini_path[0] == L'\0') return false;
    const auto b = [](bool v) -> const wchar_t* { return v ? L"true" : L"false"; };
    bool ok = WritePrivateProfileStringW(L"ui", L"show_hud", b(p.show_hud), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"ui", L"fromsoft_party_hud",
                                          b(p.fromsoft_party_hud), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"ui", L"show_status_strip",
                                          b(p.show_status_strip), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"ui", L"phantom_appearance",
                                          b(p.phantom_appearance), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"updater", L"auto_update",
                                          b(p.auto_update), ini_path) != 0;
    ok = ok && WritePrivateProfileStringW(L"updater", L"auto_download",
                                          b(p.auto_download), ini_path) != 0;
    return ok;
}

UiPrefs current() noexcept {
    auto& h = holder();
    std::lock_guard lock(h.mutex);
    return h.prefs;
}

void set_current(UiPrefs prefs) noexcept {
    auto& h = holder();
    std::lock_guard lock(h.mutex);
    h.prefs = prefs;
}

bool save_current_to_ini() noexcept {
    const std::wstring ini = default_ini_path();
    if (ini.empty()) return false;
    return save_to_ini(ini.c_str(), current());
}

}  // namespace ui_prefs
