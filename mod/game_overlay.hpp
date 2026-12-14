#pragma once

// In-game Dear ImGui overlay for a Direct3D 11 game.
//
// install() finds the IDXGISwapChain vtable through a throwaway device and replaces Present and
// ResizeBuffers in it (the vtable is shared by every swap chain of that DXGI class, so no game code
// is patched). On the game's first Present the overlay attaches ImGui to the game's own device and
// window, and subclasses the window procedure for input. Insert toggles the menu; while it is open
// the overlay takes the mouse and keyboard (including raw input) away from the game and releases
// the cursor clip the game sets (ClipCursor import).

struct ImFont;

namespace game_overlay {

// Called inside each ImGui frame on the render thread. `menu_open` tells whether interactive
// windows should be shown; small always-on HUD elements may be drawn either way.
using DrawFn = void (*)(bool menu_open);

// Any thread, once. Returns false when Direct3D 11 is unavailable; the game is unaffected then.
bool install(DrawFn draw) noexcept;

// Optional native Windows serif font (Georgia / Times New Roman) for FromSoftware-style HUD text.
// Returns nullptr if unavailable (caller falls back to ImGui's default font).
[[nodiscard]] ImFont* serif_font() noexcept;

}  // namespace game_overlay
