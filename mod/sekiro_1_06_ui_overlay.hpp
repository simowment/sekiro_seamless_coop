#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <mutex>
#include <string>
#include <vector>

// In-game text overlay rendered on top of the Sekiro window.
// Uses a Win32 layered window (no D3D hooking) with GDI text.
// Init/shutdown from the runtime lifecycle; render from the lifecycle canary.
class Sekiro106UiOverlay {
public:
    // Create the overlay window and show it. Call from runtime init.
    static bool init();

    // Destroy the overlay window. Call from runtime shutdown.
    static void shutdown();

    // State setters — thread-safe, callable from any thread.
    static void set_session_state(const char* state);
    static void set_role(const char* role);
    static void set_lobby_info(const char* info);
    static void set_peer_info(const char* info);
    static void set_lobby_list(const std::vector<std::string>& lobbies);
    static void set_status(const char* msg);

    // Toggle overlay visibility (F9 keybind).
    static void toggle_visible();
    [[nodiscard]] static bool is_visible();

    // Called from the lifecycle canary (game thread) to redraw the overlay.
    static void render();

private:
    static void create_window();
    static void draw_overlay();
    static HWND find_game_window();

    static bool initialized_;
    static bool visible_;
    static HWND hwnd_;
    static HWND game_hwnd_;
    static std::mutex mtx_;

    static char session_state_[64];
    static char role_[32];
    static char lobby_info_[256];
    static char peer_info_[256];
    static std::vector<std::string> lobby_list_;
    static char status_[512];
};
