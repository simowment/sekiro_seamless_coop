#include "game_overlay.hpp"

#include "duel_bot.hpp"
#include "iat_patch.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "imgui.h"

#include <atomic>
#include <string>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message,
                                                             WPARAM wparam, LPARAM lparam);

namespace game_overlay {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain* self, UINT sync, UINT flags);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain* self, UINT count, UINT width,
                                                    UINT height, DXGI_FORMAT format, UINT flags);

// IDXGISwapChain vtable slots.
constexpr std::size_t kPresentSlot = 8;
constexpr std::size_t kResizeBuffersSlot = 13;
constexpr UINT kToggleKey = VK_INSERT;

DrawFn g_draw = nullptr;
PresentFn g_original_present = nullptr;
ResizeBuffersFn g_original_resize = nullptr;
WNDPROC g_original_wndproc = nullptr;
HWND g_window = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_target = nullptr;
ImFont* g_serif_font = nullptr;
bool g_ready = false;
std::atomic<bool> g_menu_open{false};
using ClipCursorFn = BOOL(WINAPI*)(const RECT* rect);
using SetCursorPosFn = BOOL(WINAPI*)(int x, int y);
using GetCursorPosFn = BOOL(WINAPI*)(POINT* point);
ClipCursorFn g_original_clip_cursor = nullptr;
SetCursorPosFn g_original_set_cursor_pos = nullptr;
GetCursorPosFn g_original_get_cursor_pos = nullptr;
std::atomic<long> g_game_cursor_x{0};
std::atomic<long> g_game_cursor_y{0};

// The game steers the camera with the mouse by recentring the cursor every frame (SetCursorPos,
// GetCursorPos, ClipCursor; sekiro.exe imports). While the menu is open — or while running in
// off-screen headless test mode — the game must NEVER clip or move the OS cursor.
bool block_game_cursor() noexcept {
    return g_menu_open.load() || duel_bot::stats().headless;
}

BOOL WINAPI overlay_clip_cursor(const RECT* rect) {
    if (block_game_cursor()) return g_menu_open.load() ? g_original_clip_cursor(nullptr) : TRUE;
    return g_original_clip_cursor(rect);
}

BOOL WINAPI overlay_set_cursor_pos(int x, int y) {
    g_game_cursor_x.store(x);
    g_game_cursor_y.store(y);
    if (block_game_cursor()) return TRUE;
    return g_original_set_cursor_pos(x, y);
}

BOOL WINAPI overlay_get_cursor_pos(POINT* point) {
    if (block_game_cursor() && point != nullptr) {
        point->x = g_game_cursor_x.load();
        point->y = g_game_cursor_y.load();
        return TRUE;
    }
    return g_original_get_cursor_pos(point);
}

bool is_input_message(UINT message) {
    return message == WM_INPUT || (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
           (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
}

LRESULT CALLBACK overlay_wndproc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    // While the opt-in PvP duel_bot is actively driving (or running in off-screen headless test
    // mode), ignore deactivation so background instances keep polling XInput without stealing focus.
    if ((message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE) ||
        (message == WM_ACTIVATEAPP && wparam == FALSE) || message == WM_KILLFOCUS) {
        const auto bot = duel_bot::stats();
        if (bot.driving || (bot.headless && !bot.finished)) return 0;
    }
    if (message == WM_KEYDOWN && wparam == kToggleKey && (lparam & (1 << 30)) == 0) {
        const bool open = !g_menu_open.load();
        g_menu_open.store(open);
        if (open && g_original_clip_cursor != nullptr) g_original_clip_cursor(nullptr);
        return 0;
    }
    if (g_menu_open.load()) {
        ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam);
        // While the menu is open the game must not see input; let raw input reach DefWindowProc
        // so the system keeps its own bookkeeping.
        if (message == WM_INPUT) return DefWindowProcW(window, message, wparam, lparam);
        if (is_input_message(message)) return 0;
    }
    return CallWindowProcW(g_original_wndproc, window, message, wparam, lparam);
}

void create_target(IDXGISwapChain* swap_chain) {
    ID3D11Texture2D* back_buffer = nullptr;
    if (SUCCEEDED(swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                        reinterpret_cast<void**>(&back_buffer))) &&
        back_buffer != nullptr) {
        g_device->CreateRenderTargetView(back_buffer, nullptr, &g_target);
        back_buffer->Release();
    }
}

void release_target() {
    if (g_target != nullptr) {
        g_target->Release();
        g_target = nullptr;
    }
}

bool attach(IDXGISwapChain* swap_chain) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swap_chain->GetDesc(&desc)) || desc.OutputWindow == nullptr ||
        FAILED(swap_chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_device)))) {
        return false;
    }
    g_device->GetImmediateContext(&g_context);
    g_window = desc.OutputWindow;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.Fonts->AddFontDefault();
    char win_dir[MAX_PATH] = {};
    if (GetWindowsDirectoryA(win_dir, MAX_PATH) > 0) {
        constexpr const char* kSerifCandidates[] = {
            "\\Fonts\\georgia.ttf", "\\Fonts\\times.ttf", "\\Fonts\\cambria.ttc"};
        for (const char* rel : kSerifCandidates) {
            const std::string font_path = std::string(win_dir) + rel;
            if (GetFileAttributesA(font_path.c_str()) != INVALID_FILE_ATTRIBUTES) {
                g_serif_font = io.Fonts->AddFontFromFileTTF(font_path.c_str(), 19.0f);
                if (g_serif_font != nullptr) break;
            }
        }
    }
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(g_window);
    ImGui_ImplDX11_Init(g_device, g_context);
    g_original_wndproc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&overlay_wndproc)));
    create_target(swap_chain);
    return true;
}

HRESULT STDMETHODCALLTYPE overlay_present(IDXGISwapChain* self, UINT sync, UINT flags) {
    if (!g_ready) g_ready = attach(self);
    if (g_ready && g_target != nullptr && g_draw != nullptr) {
        const bool menu_open = g_menu_open.load();
        ImGuiIO& io = ImGui::GetIO();
        io.MouseDrawCursor = menu_open;
        if (menu_open) {
            // The game's DirectInput mouse can keep button messages from the window; read the
            // buttons directly as well.
            io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
            io.AddMouseButtonEvent(1, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        g_draw(menu_open);
        ImGui::Render();
        g_context->OMSetRenderTargets(1, &g_target, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    return g_original_present(self, sync, flags);
}

HRESULT STDMETHODCALLTYPE overlay_resize(IDXGISwapChain* self, UINT count, UINT width, UINT height,
                                         DXGI_FORMAT format, UINT flags) {
    release_target();
    const HRESULT result = g_original_resize(self, count, width, height, format, flags);
    if (g_ready) create_target(self);
    return result;
}

bool patch_slot(void** slot, void* hook, void*& original) {
    DWORD old_protect = 0;
    if (*slot == hook || !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) {
        return false;
    }
    original = *slot;
    *slot = hook;
    VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
    return true;
}

}  // namespace

bool install(DrawFn draw) noexcept {
    if (g_draw != nullptr || draw == nullptr) return false;
    // A throwaway device and swap chain on a hidden window, only to read the shared vtable.
    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"sekiro_coop_overlay_probe";
    RegisterClassExW(&window_class);
    const HWND window = CreateWindowExW(0, window_class.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0,
                                        0, 64, 64, nullptr, nullptr, window_class.hInstance, nullptr);
    if (window == nullptr) return false;

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 1;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* swap_chain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT created = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc,
        &swap_chain, &device, nullptr, &context);
    bool hooked = false;
    if (SUCCEEDED(created) && swap_chain != nullptr) {
        g_draw = draw;
        auto** vtable = *reinterpret_cast<void***>(swap_chain);
        void* original = nullptr;
        if (patch_slot(&vtable[kResizeBuffersSlot], reinterpret_cast<void*>(&overlay_resize),
                       original)) {
            g_original_resize = reinterpret_cast<ResizeBuffersFn>(original);
            if (patch_slot(&vtable[kPresentSlot], reinterpret_cast<void*>(&overlay_present),
                           original)) {
                g_original_present = reinterpret_cast<PresentFn>(original);
                hooked = true;
            }
        }
    }
    if (hooked) {
        // The game thread calls these while they are patched: the detours need the real functions
        // before the import table points at them.
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        g_original_clip_cursor =
            reinterpret_cast<ClipCursorFn>(GetProcAddress(user32, "ClipCursor"));
        g_original_set_cursor_pos =
            reinterpret_cast<SetCursorPosFn>(GetProcAddress(user32, "SetCursorPos"));
        g_original_get_cursor_pos =
            reinterpret_cast<GetCursorPosFn>(GetProcAddress(user32, "GetCursorPos"));
        std::uintptr_t original = 0;
        if (patch_import("user32.dll", "ClipCursor",
                         reinterpret_cast<std::uintptr_t>(&overlay_clip_cursor), original)) {
            g_original_clip_cursor = reinterpret_cast<ClipCursorFn>(original);
        }
        if (patch_import("user32.dll", "SetCursorPos",
                         reinterpret_cast<std::uintptr_t>(&overlay_set_cursor_pos), original)) {
            g_original_set_cursor_pos = reinterpret_cast<SetCursorPosFn>(original);
        }
        if (patch_import("user32.dll", "GetCursorPos",
                         reinterpret_cast<std::uintptr_t>(&overlay_get_cursor_pos), original)) {
            g_original_get_cursor_pos = reinterpret_cast<GetCursorPosFn>(original);
        }
    }
    if (swap_chain != nullptr) swap_chain->Release();
    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
    DestroyWindow(window);
    UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
    return hooked;
}

ImFont* serif_font() noexcept { return g_serif_font; }

}  // namespace game_overlay
