#include "game_mode.hpp"

#include "module_directory.hpp"

#include <string>

GameMode game_mode() noexcept {
    static const GameMode s_mode = []() noexcept {
        wchar_t directory[MAX_PATH];
        if (!module_directory(reinterpret_cast<const void*>(&game_mode), directory, MAX_PATH)) {
            return GameMode::coop;
        }
        const std::wstring ini = std::wstring(directory) + L"\\sekiro_coop.ini";
        wchar_t value[16] = {};
        GetPrivateProfileStringW(L"gameplay", L"mode", L"coop", value, 16, ini.c_str());
        return _wcsicmp(value, L"pvp") == 0 ? GameMode::pvp : GameMode::coop;
    }();
    return s_mode;
}
