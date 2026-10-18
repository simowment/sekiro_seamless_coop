#include "game_mode.hpp"

#include "module_directory.hpp"

#include <atomic>
#include <string>

namespace {

GameMode read_ini_mode() noexcept {
    wchar_t directory[MAX_PATH];
    if (!module_directory(reinterpret_cast<const void*>(&read_ini_mode), directory, MAX_PATH)) {
        return GameMode::coop;
    }
    const std::wstring ini = std::wstring(directory) + L"\\sekiro_coop.ini";
    wchar_t value[16] = {};
    GetPrivateProfileStringW(L"gameplay", L"mode", L"coop", value, 16, ini.c_str());
    return _wcsicmp(value, L"pvp") == 0 ? GameMode::pvp : GameMode::coop;
}

std::atomic<GameMode>& mode_state() noexcept {
    static std::atomic<GameMode> s_mode{read_ini_mode()};
    return s_mode;
}

}  // namespace

GameMode game_mode() noexcept { return mode_state().load(); }

void set_game_mode(GameMode mode) noexcept { mode_state().store(mode); }
