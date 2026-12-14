#pragma once

// Local client-only UI, visual appearance, and auto-updater preferences.
// Persisted in sekiro_coop.ini ([ui] and [updater] sections) beside the runtime DLL.
// Intentionally separate from coop_rules::CoopSettings so local HUD/skin preferences
// never alter the host->client gameplay wire protocol (0x81).

namespace ui_prefs {

struct UiPrefs {
    bool show_hud = true;             // Top-left HUD visibility (toggleable anytime via [F9] or menu)
    bool fromsoft_party_hud = true;   // Sleek borderless FromSoftware-style top-left partner HP/Posture bar
    bool show_status_strip = false;   // Optional technical [Co-op] Host | Connected status strip
    bool phantom_appearance = false;  // false = real opaque Wolf skin, true = white spectral phantom
    bool auto_update = true;          // Check GitHub Releases on startup
    bool auto_download = true;        // Automatically stage verified updates for next launch

    bool operator==(const UiPrefs&) const = default;
};

[[nodiscard]] UiPrefs load_from_ini(const wchar_t* ini_path) noexcept;
[[nodiscard]] bool save_to_ini(const wchar_t* ini_path, const UiPrefs& prefs) noexcept;

[[nodiscard]] UiPrefs current() noexcept;
void set_current(UiPrefs prefs) noexcept;
[[nodiscard]] bool save_current_to_ini() noexcept;

}  // namespace ui_prefs
