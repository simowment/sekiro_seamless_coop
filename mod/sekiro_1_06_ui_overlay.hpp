#pragma once

#include <mutex>
#include <string>
#include <vector>

// In-game co-op UI drawn with Dear ImGui through game_overlay (inside the game's own frame).
//   Insert  - open/close the co-op menu (session status, lobbies, host/join)
//   F9      - show/hide the one-line status HUD
// State setters are thread-safe and callable from any thread; drawing happens on the render thread.
class Sekiro106UiOverlay {
public:
    // Installs the overlay. Call once from runtime init.
    static bool init();
    // The overlay hooks stay in place for the life of the process; this only stops drawing.
    static void shutdown();

    static void set_session_state(const char* state);
    static void set_role(const char* role);
    static void set_lobby_info(const char* info);
    static void set_peer_info(const char* info);
    static void set_lobby_list(const std::vector<std::string>& lobbies);
    static void set_status(const char* msg);

    // Status HUD visibility (F9).
    static void toggle_visible();
    [[nodiscard]] static bool is_visible();

private:
    static void draw(bool menu_open);

    static bool initialized_;
    static bool visible_;
    static std::mutex mtx_;
    static std::string session_state_;
    static std::string role_;
    static std::string lobby_info_;
    static std::string peer_info_;
    static std::vector<std::string> lobby_list_;
    static std::string status_;
};
