#include "game_overlay.hpp"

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
bool g_ready = false;
std::atomic<bool> g_menu_open{false};

bool is_input_message(UINT message) {
    return message == WM_INPUT || (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
           (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
}

LRESULT CALLBACK overlay_wndproc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_KEYDOWN && wparam == kToggleKey && (lparam & (1 << 30)) == 0) {
        g_menu_open.store(!g_menu_open.load());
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
        ImGui::GetIO().MouseDrawCursor = menu_open;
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
    if (swap_chain != nullptr) swap_chain->Release();
    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
    DestroyWindow(window);
    UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
    return hooked;
}

}  // namespace game_overlay
