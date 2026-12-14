#pragma once

// Canonical gameplay rules and settings for Co-op and PvP modes.
//
// Single source of truth for:
//   - Active gameplay ruleset (Co-op vs PvP, friendly fire, enemy sync, position sync, partner warp)
//   - Host -> client 0x81 settings wire encoding/decoding
//   - INI loading/saving beside the runtime DLL (sekiro_coop.ini [gameplay] and [network] display_name)

#include "game_mode.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace coop_rules {

inline constexpr std::size_t kWireSettingsSize = 9;

struct CoopSettings {
    GameMode mode = GameMode::coop;
    bool enemy_sync = true;           // Host-authoritative enemy HP, posture, and kills
    bool enemy_position_sync = true;  // Drift-gated smooth enemy position/yaw sync
    bool enemy_ai_sync = false;       // Experimental NetAIManipulator handover (off by default)
    bool allow_partner_warp = true;   // Safe regroup teleport to connected partner (Co-op only)
    bool world_flag_sync = true;      // Host->client current-area doors, idols, encounters & area bosses
    bool item_share = true;           // Real-time Co-op loot & quest ItemLot sharing (0x8B)
    bool follow_host_warp = true;     // Auto-follow host Sculptor's Idol fast-travel (0x8C)
    bool projectile_sync = true;      // Native player projectile / prosthetic bullet sync (0x8D)

    bool operator==(const CoopSettings&) const = default;
};

// Mode presets with sensible, understandable defaults.
[[nodiscard]] constexpr CoopSettings default_settings_for_mode(GameMode mode) noexcept {
    if (mode == GameMode::pvp) {
        return {GameMode::pvp, false, false, false, false, false, false, false, true};
    }
    return {GameMode::coop, true, true, false, true, true, true, true, true};
}

// Explicit rule predicates derived from CoopSettings.
[[nodiscard]] constexpr bool is_friendly_fire_enabled(const CoopSettings& s) noexcept {
    return s.mode == GameMode::pvp;
}

[[nodiscard]] constexpr bool is_partner_warp_allowed(const CoopSettings& s) noexcept {
    return s.mode == GameMode::coop && s.allow_partner_warp;
}

[[nodiscard]] constexpr bool is_enemy_sync_active(const CoopSettings& s) noexcept {
    return s.enemy_sync;
}

[[nodiscard]] constexpr bool is_enemy_position_sync_active(const CoopSettings& s) noexcept {
    return s.enemy_sync && s.enemy_position_sync && !s.enemy_ai_sync;
}

[[nodiscard]] constexpr bool is_enemy_ai_sync_active(const CoopSettings& s) noexcept {
    return s.enemy_sync && s.enemy_ai_sync;
}

[[nodiscard]] constexpr bool is_world_flag_sync_active(const CoopSettings& s) noexcept {
    return s.mode == GameMode::coop && s.world_flag_sync;
}

[[nodiscard]] constexpr bool is_item_share_active(const CoopSettings& s) noexcept {
    return s.mode == GameMode::coop && s.item_share;
}

[[nodiscard]] constexpr bool is_follow_host_warp_active(const CoopSettings& s) noexcept {
    return s.mode == GameMode::coop && s.follow_host_warp;
}

[[nodiscard]] constexpr bool is_projectile_sync_active(const CoopSettings& s) noexcept {
    return s.projectile_sync;
}

// Enforce mode invariants (e.g., partner warp, world flags, item share & idol follow are off in PvP).
[[nodiscard]] constexpr CoopSettings sanitize_settings(CoopSettings s) noexcept {
    if (s.mode == GameMode::pvp) {
        s.allow_partner_warp = false;
        s.world_flag_sync = false;
        s.item_share = false;
        s.follow_host_warp = false;
    }
    if (!s.enemy_sync) {
        s.enemy_position_sync = false;
        s.enemy_ai_sync = false;
    }
    return s;
}

[[nodiscard]] constexpr const char* mode_label(GameMode mode) noexcept {
    return mode == GameMode::pvp ? "PvP" : "Co-op";
}

// Human-readable summary of active rules for HUD / menu display.
[[nodiscard]] std::string format_rules_summary(const CoopSettings& s);

// Host -> client 0x81 wire encoding (5 bytes).
void encode_wire_settings(const CoopSettings& s,
                          std::array<std::uint8_t, kWireSettingsSize>& out) noexcept;
[[nodiscard]] bool decode_wire_settings(const std::uint8_t* data, std::size_t size,
                                        CoopSettings& out) noexcept;

// INI persistence (explicit path for unit tests; default path beside runtime DLL).
[[nodiscard]] CoopSettings load_from_ini(const wchar_t* ini_path) noexcept;
[[nodiscard]] bool save_to_ini(const wchar_t* ini_path, const CoopSettings& s,
                               const char* display_name = nullptr) noexcept;

// Process-wide thread-safe accessors (single source of truth).
[[nodiscard]] CoopSettings current() noexcept;
void set_current(CoopSettings settings) noexcept;
void set_mode_only(GameMode mode) noexcept;
void apply_mode_preset(GameMode mode) noexcept;
[[nodiscard]] bool save_current_to_ini(const char* display_name = nullptr) noexcept;

}  // namespace coop_rules
