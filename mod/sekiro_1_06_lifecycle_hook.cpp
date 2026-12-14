#include "sekiro_1_06_lifecycle_hook.hpp"

#include "duel_bot.hpp"
#include "game_thread_mailbox.hpp"
#include "iat_patch.hpp"
#include "mod_messages.hpp"
#include "sekiro_1_06_idol_warp.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_ui_overlay.hpp"

#if defined(COOP_HAS_STEAM)
#include "coop/steam_api_dynamic.hpp"
#include <steam_api.h>
#endif

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

using PeekMessageW_t = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
PeekMessageW_t s_original_peek_message_w = nullptr;

}  // namespace

extern "C" void sekiro106_lifecycle_canary() noexcept;
extern "C" BOOL WINAPI DetourPeekMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin,
                                          UINT wMsgFilterMax, UINT wRemoveMsg) {
    static thread_local bool s_inside_detour = false;
    if (!s_inside_detour) {
        s_inside_detour = true;
        sekiro106_lifecycle_canary();
        s_inside_detour = false;
    }
    if (s_original_peek_message_w == nullptr) {
        return FALSE;
    }
    return s_original_peek_message_w(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
}

extern "C" void sekiro106_lifecycle_canary() noexcept {
    Sekiro106LifecycleHook::record_call();

#if defined(COOP_HAS_STEAM)
    if (Dyn_SteamAPI_RunCallbacks) {
        Dyn_SteamAPI_RunCallbacks();
    }
#endif
    GameThreadMailbox::instance().drain_and_execute();
    sekiro106::player_factory::poll_trigger_files();
    mod_messages::tick();
    duel_bot::tick();

    // Keybinds: F6 lobby action, F7 lobby refresh, F8 follow host Idol, F9 HUD toggle.
    static bool was_f6 = false, was_f7 = false, was_f8 = false, was_f9 = false;
    const bool f6 = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
    const bool f7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    const bool f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f6 && !was_f6) g_lobby_action_requested.store(true);
    if (f7 && !was_f7) g_lobby_refresh_requested.store(true);
    if (f8 && !was_f8) sekiro106::idol_warp::request_follow_now();
    if (f9 && !was_f9) Sekiro106UiOverlay::toggle_visible();
    was_f6 = f6;
    was_f7 = f7;
    was_f8 = f8;
    was_f9 = f9;
}

void Sekiro106LifecycleHook::record_call() noexcept {
    s_call_count.fetch_add(1, std::memory_order_relaxed);
    s_thread_id.store(GetCurrentThreadId(), std::memory_order_relaxed);
}

bool Sekiro106LifecycleHook::install(std::uint32_t& error_code) noexcept {
    error_code = 0;
    if (s_installed.load(std::memory_order_acquire)) {
        error_code = 1;
        return false;
    }
    if (!patch_import("user32.dll", "PeekMessageW",
                      reinterpret_cast<std::uintptr_t>(DetourPeekMessageW),
                      reinterpret_cast<std::uintptr_t&>(s_original_peek_message_w))) {
        error_code = 2;
        return false;
    }
    s_installed.store(true, std::memory_order_release);
    duel_bot::install();
    return true;
}

bool Sekiro106LifecycleHook::uninstall() noexcept {
    if (!s_installed.load(std::memory_order_acquire)) {
        return false;
    }
    duel_bot::uninstall();
    if (s_original_peek_message_w != nullptr) {
        std::uintptr_t unused = 0;
        patch_import("user32.dll", "PeekMessageW",
                     reinterpret_cast<std::uintptr_t>(s_original_peek_message_w), unused);
    }
    s_installed.store(false, std::memory_order_release);
    return true;
}

bool Sekiro106LifecycleHook::is_installed() noexcept {
    return s_installed.load(std::memory_order_acquire);
}

std::uint64_t Sekiro106LifecycleHook::call_count() noexcept {
    return s_call_count.load(std::memory_order_relaxed);
}

std::uint32_t Sekiro106LifecycleHook::thread_id() noexcept {
    return s_thread_id.load(std::memory_order_relaxed);
}
