#include "sekiro_1_06_ui_overlay.hpp"

#include <cstdio>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// Static members
bool Sekiro106UiOverlay::initialized_ = false;
bool Sekiro106UiOverlay::visible_ = true;
HWND Sekiro106UiOverlay::hwnd_ = nullptr;
HWND Sekiro106UiOverlay::game_hwnd_ = nullptr;
std::mutex Sekiro106UiOverlay::mtx_;
char Sekiro106UiOverlay::session_state_[64] = "Stopped";
char Sekiro106UiOverlay::role_[32] = "Disabled";
char Sekiro106UiOverlay::lobby_info_[256] = "None";
char Sekiro106UiOverlay::peer_info_[256] = "None";
std::vector<std::string> Sekiro106UiOverlay::lobby_list_;
char Sekiro106UiOverlay::status_[512] = "";

namespace {

// Find the game's top-level visible window for this process.
BOOL CALLBACK find_game_window_proc(HWND hwnd, LPARAM lParam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetParent(hwnd) != nullptr) return TRUE;
    // Skip tiny windows (tooltips etc.)
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    if ((rc.right - rc.left) < 100 || (rc.bottom - rc.top) < 100) return TRUE;
    *reinterpret_cast<HWND*>(lParam) = hwnd;
    return FALSE;
}

}  // namespace

HWND Sekiro106UiOverlay::find_game_window() {
    HWND result = nullptr;
    EnumWindows(find_game_window_proc, reinterpret_cast<LPARAM>(&result));
    return result;
}

bool Sekiro106UiOverlay::init() {
    if (initialized_) return true;
    game_hwnd_ = find_game_window();
    if (!game_hwnd_) return false;

    create_window();
    if (!hwnd_) return false;

    initialized_ = true;
    return true;
}

void Sekiro106UiOverlay::shutdown() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    game_hwnd_ = nullptr;
    initialized_ = false;
}

void Sekiro106UiOverlay::create_window() {
    static bool class_registered = false;
    if (!class_registered) {
        WNDCLASSEXA wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = DefWindowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
        wc.lpszClassName = "SekiroCoopOverlay";
        RegisterClassExA(&wc);
        class_registered = true;
    }

    RECT game_rect{};
    GetWindowRect(game_hwnd_, &game_rect);

    constexpr int kWidth = 520;
    constexpr int kHeight = 450;

    hwnd_ = CreateWindowExA(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        "SekiroCoopOverlay",
        "Sekiro Coop",
        WS_POPUP,
        game_rect.left + 10, game_rect.top + 10,
        kWidth, kHeight,
        nullptr, nullptr,
        GetModuleHandleW(nullptr),
        nullptr);

    if (hwnd_) {
        SetLayeredWindowAttributes(hwnd_, 0, 210, LWA_ALPHA);
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd_);
    }
}

void Sekiro106UiOverlay::set_session_state(const char* state) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::strncpy(session_state_, state, sizeof(session_state_) - 1);
    session_state_[sizeof(session_state_) - 1] = '\0';
}

void Sekiro106UiOverlay::set_role(const char* role) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::strncpy(role_, role, sizeof(role_) - 1);
    role_[sizeof(role_) - 1] = '\0';
}

void Sekiro106UiOverlay::set_lobby_info(const char* info) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::strncpy(lobby_info_, info, sizeof(lobby_info_) - 1);
    lobby_info_[sizeof(lobby_info_) - 1] = '\0';
}

void Sekiro106UiOverlay::set_peer_info(const char* info) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::strncpy(peer_info_, info, sizeof(peer_info_) - 1);
    peer_info_[sizeof(peer_info_) - 1] = '\0';
}

void Sekiro106UiOverlay::set_lobby_list(const std::vector<std::string>& lobbies) {
    std::lock_guard<std::mutex> lock(mtx_);
    lobby_list_ = lobbies;
}

void Sekiro106UiOverlay::set_status(const char* msg) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::strncpy(status_, msg, sizeof(status_) - 1);
    status_[sizeof(status_) - 1] = '\0';
}

void Sekiro106UiOverlay::toggle_visible() {
    visible_ = !visible_;
    if (hwnd_) {
        ShowWindow(hwnd_, visible_ ? SW_SHOWNOACTIVATE : SW_HIDE);
    }
}

bool Sekiro106UiOverlay::is_visible() { return visible_; }

void Sekiro106UiOverlay::render() {
    if (!initialized_ || !visible_ || !hwnd_) return;

    // Keep overlay positioned over game window (handles resize/move).
    if (game_hwnd_) {
        RECT game_rect{};
        GetWindowRect(game_hwnd_, &game_rect);
        RECT own_rect{};
        GetWindowRect(hwnd_, &own_rect);
        if (own_rect.left != game_rect.left + 10 ||
            own_rect.top != game_rect.top + 10) {
            SetWindowPos(hwnd_, HWND_TOPMOST,
                         game_rect.left + 10, game_rect.top + 10,
                         0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    draw_overlay();
}

void Sekiro106UiOverlay::draw_overlay() {
    HDC hdc = GetDC(hwnd_);
    if (!hdc) return;

    RECT client_rect{};
    GetClientRect(hwnd_, &client_rect);
    const int w = client_rect.right - client_rect.left;
    const int h = client_rect.bottom - client_rect.top;

    // Double-buffer: draw to memory DC, blit to window.
    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);

    // Background
    HBRUSH bg = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(mem_dc, &client_rect, bg);
    DeleteObject(bg);

    // Font
    HFONT font = CreateFontA(
        -15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    HGDIOBJ old_font = SelectObject(mem_dc, font);
    SetBkMode(mem_dc, TRANSPARENT);

    constexpr int kLineH = 20;
    int y = 8;
    char buf[512];

    // Title
    SetTextColor(mem_dc, RGB(0, 255, 100));
    TextOutA(mem_dc, 10, y, "=== Sekiro Co-op ===", 20);
    y += kLineH + 4;

    std::lock_guard<std::mutex> lock(mtx_);

    // Role + session
    SetTextColor(mem_dc, RGB(0, 255, 0));
    std::snprintf(buf, sizeof(buf), "Role: %s", role_);
    TextOutA(mem_dc, 10, y, buf, static_cast<int>(std::strlen(buf)));
    y += kLineH;

    std::snprintf(buf, sizeof(buf), "Session: %s", session_state_);
    TextOutA(mem_dc, 10, y, buf, static_cast<int>(std::strlen(buf)));
    y += kLineH;

    // Lobby
    SetTextColor(mem_dc, RGB(100, 200, 255));
    std::snprintf(buf, sizeof(buf), "Lobby: %s", lobby_info_);
    TextOutA(mem_dc, 10, y, buf, static_cast<int>(std::strlen(buf)));
    y += kLineH;

    // Peer
    SetTextColor(mem_dc, RGB(255, 200, 100));
    std::snprintf(buf, sizeof(buf), "Peer: %s", peer_info_);
    TextOutA(mem_dc, 10, y, buf, static_cast<int>(std::strlen(buf)));
    y += kLineH;

    // Keybinds
    y += kLineH / 2;
    SetTextColor(mem_dc, RGB(180, 180, 180));
    TextOutA(mem_dc, 10, y, "F5: Scan  F6: Lobby  F7: Refresh  F8: Spawn  F9: UI", 50);
    y += kLineH + 4;

    // Lobby list
    if (!lobby_list_.empty()) {
        SetTextColor(mem_dc, RGB(0, 200, 255));
        TextOutA(mem_dc, 10, y, "Discovered Lobbies:", 19);
        y += kLineH;
        for (std::size_t i = 0; i < lobby_list_.size() && i < 10; ++i) {
            std::snprintf(buf, sizeof(buf), "  %d. %s",
                          static_cast<int>(i + 1), lobby_list_[i].c_str());
            TextOutA(mem_dc, 10, y, buf, static_cast<int>(std::strlen(buf)));
            y += kLineH;
        }
    }

    // Status message
    if (status_[0] != '\0') {
        y += kLineH / 2;
        SetTextColor(mem_dc, RGB(255, 220, 0));
        TextOutA(mem_dc, 10, y, status_, static_cast<int>(std::strlen(status_)));
    }

    // Blit
    BitBlt(hdc, 0, 0, w, h, mem_dc, 0, 0, SRCCOPY);

    SelectObject(mem_dc, old_font);
    DeleteObject(font);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    ReleaseDC(hwnd_, hdc);
}
