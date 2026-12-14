#include "duel_bot.hpp"
#include "duel_bot_policy.hpp"
#include "enemy_sync_model.hpp"
#include "iat_patch.hpp"
#include "sekiro_1_06_idol_warp.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "sekiro_1_06_world_sync.hpp"
#include "game_mode.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Xinput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace duel_bot {
namespace {
using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using GetHwndFn = HWND(WINAPI*)();
std::atomic<GetStateFn> g_original{nullptr};
std::atomic<GetHwndFn> g_original_foreground{nullptr};
std::atomic<GetHwndFn> g_original_active{nullptr};
std::atomic<HWND> g_game_hwnd{nullptr};
std::atomic<bool> g_driving{false};
std::atomic<bool> g_headless{false};
bool g_headless_window_parked = false;
char g_warp_spec[32]{};
bool g_warp_done = false;
unsigned long long g_warp_in_world_since_ms = 0;
unsigned long long g_warp_cooldown_until_ms = 0;
unsigned long long g_last_pad_poll_ms = 0;
bool g_pad_override_active = false;
XINPUT_GAMEPAD g_pad_override{};
// Lock-free packed gamepad state:
//   g_buttons_triggers: bits 0..15 wButtons, 16..23 bLeftTrigger, 24..31 bRightTrigger
//   g_thumbs: bits 0..15 sThumbLX, 16..31 sThumbLY, 32..47 sThumbRX, 48..63 sThumbRY
std::atomic<std::uint32_t> g_buttons_triggers{0};
std::atomic<std::uint64_t> g_thumbs{0};
unsigned long long g_ready_since_ms = 0;
unsigned long long g_started_ms = 0;
unsigned long long g_duration_ms = 0;
unsigned long long g_phase_offset_ms = 0;
unsigned long long g_lock_pulse_until_ms = 0;
unsigned long long g_last_lock_pulse_ms = 0;
unsigned long long g_off_axis_since_ms = 0;
unsigned long long g_last_tick_ms = 0;
unsigned long long g_target_acted_until_ms = 0;
unsigned long long g_riposte_until_ms = 0;
float g_prev_distance = -1.0f;
std::int32_t g_prev_local_posture = -1;
std::uint64_t g_prev_behavior_rx = 0;
bool g_needs_lock_on = true;
bool g_target_enemy = false;
int g_shuriken_role = 0;  // 0 = normal, 1 = thrower (4.5m RT bursts), 2 = target (idle then LB guard)
std::atomic<bool> g_finished{false};
std::atomic<std::uint64_t> g_input_calls{0}, g_synthetic_calls{0};

BOOL CALLBACK find_own_window_cb(HWND hwnd, LPARAM lparam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd)) return TRUE;
    RECT rc{};
    if (GetWindowRect(hwnd, &rc) && (rc.right - rc.left) >= 320 && (rc.bottom - rc.top) >= 200) {
        *reinterpret_cast<HWND*>(lparam) = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND own_game_window() noexcept {
    HWND hwnd = g_game_hwnd.load();
    if (hwnd && IsWindow(hwnd)) return hwnd;
    HWND found = nullptr;
    EnumWindows(&find_own_window_cb, reinterpret_cast<LPARAM>(&found));
    if (found) g_game_hwnd.store(found);
    return found;
}

HWND WINAPI duel_get_foreground_window() {
    const auto orig = g_original_foreground.load();
    if (!g_finished.load() && (g_driving.load() || g_headless.load())) {
        if (HWND hwnd = own_game_window()) return hwnd;
    }
    return orig ? orig() : nullptr;
}

HWND WINAPI duel_get_active_window() {
    const auto orig = g_original_active.load();
    if (!g_finished.load() && (g_driving.load() || g_headless.load())) {
        if (HWND hwnd = own_game_window()) return hwnd;
    }
    return orig ? orig() : nullptr;
}

void store_gamepad(const XINPUT_GAMEPAD& controls) noexcept {
    const std::uint32_t bt =
        static_cast<std::uint32_t>(controls.wButtons) |
        (static_cast<std::uint32_t>(controls.bLeftTrigger) << 16) |
        (static_cast<std::uint32_t>(controls.bRightTrigger) << 24);
    const std::uint64_t th =
        static_cast<std::uint64_t>(static_cast<std::uint16_t>(controls.sThumbLX)) |
        (static_cast<std::uint64_t>(static_cast<std::uint16_t>(controls.sThumbLY)) << 16) |
        (static_cast<std::uint64_t>(static_cast<std::uint16_t>(controls.sThumbRX)) << 32) |
        (static_cast<std::uint64_t>(static_cast<std::uint16_t>(controls.sThumbRY)) << 48);
    g_buttons_triggers.store(bt);
    g_thumbs.store(th);
}

void poll_external_pad_file(unsigned long long now) noexcept {
    if (now - g_last_pad_poll_ms < 40) return;
    g_last_pad_poll_ms = now;
    char path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    char* slash = std::strrchr(path, '\\');
    if (!slash) return;
    std::snprintf(slash + 1, sizeof(path) - static_cast<std::size_t>(slash + 1 - path),
                  "sekiro_coop_pad_%lu.txt", static_cast<unsigned long>(GetCurrentProcessId()));
    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") != 0 || !f) {
        g_pad_override_active = false;
        return;
    }
    unsigned int buttons = 0, rt = 0;
    int lx = 0, ly = 0, rx = 0;
#if defined(_MSC_VER)
    const int n = fscanf_s(f, "%u %d %d %d %u", &buttons, &lx, &ly, &rx, &rt);
#else
    const int n = std::fscanf(f, "%u %d %d %d %u", &buttons, &lx, &ly, &rx, &rt);
#endif
    std::fclose(f);
    if (n >= 1) {
        g_pad_override = {};
        g_pad_override.wButtons = static_cast<WORD>(buttons & 0xFFFFu);
        g_pad_override.sThumbLX = static_cast<SHORT>(std::clamp(lx, -32768, 32767));
        g_pad_override.sThumbLY = static_cast<SHORT>(std::clamp(ly, -32768, 32767));
        g_pad_override.sThumbRX = static_cast<SHORT>(std::clamp(rx, -32768, 32767));
        g_pad_override.bRightTrigger = static_cast<BYTE>(std::clamp(rt, 0u, 255u));
        g_pad_override_active = true;
    } else {
        g_pad_override_active = false;
    }
}

template<class T> bool read(std::uintptr_t address, T& value) noexcept {
    SIZE_T count = 0;
    return address != 0 && ReadProcessMemory(GetCurrentProcess(),
        reinterpret_cast<const void*>(address), &value, sizeof(value), &count) && count == sizeof(value);
}

// Finds nearest alive, visibly drawn hostile combatant enemy within max_distance
// (exact 1.06 ChrSet + DrawMode + ChrAsmModel offsets from SEKIRO_1_06_NETPLAY_FACTS.md §4g-4h).
bool find_nearest_enemy(std::uintptr_t world, std::uintptr_t local, const float (&local_pos)[3],
                        float max_distance, float (&out_pos)[3]) noexcept {
    constexpr std::uintptr_t kChrSetTableOffset = 0x518;
    constexpr int kChrSetCount = 0x23;
    constexpr std::uintptr_t kChrSetEntriesOffset = 0x08;
    constexpr std::uintptr_t kChrSetStride = 0x38;
    constexpr std::uintptr_t kTeamTypeOffset = 0x74;
    constexpr std::uintptr_t kDrawModeOffset = 0x110;
    constexpr std::uintptr_t kModulesOffset = 0x1FF8;
    constexpr std::uintptr_t kDataModuleOffset = 0x18;
    constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;
    constexpr std::uintptr_t kHpOffset = 0x130;
    constexpr std::uintptr_t kPositionOffset = 0x80;
    constexpr std::uintptr_t kChrAsmModelOffset = 0x2150;
    constexpr std::uintptr_t kAsmDrawEntityOffset = 0x10;
    constexpr std::uintptr_t kAsmDrawEntityFlagsOffset = 0x840;

    float best_sq = max_distance * max_distance;
    bool found = false;
    for (int set_idx = 0; set_idx < kChrSetCount; ++set_idx) {
        std::uintptr_t chr_set = 0;
        if (!read(world + kChrSetTableOffset + static_cast<std::uintptr_t>(set_idx) * 8, chr_set) ||
            !chr_set) continue;
        std::int32_t count = 0;
        std::uintptr_t entries = 0;
        if (!read(chr_set, count) || count <= 0 || count > 4096 ||
            !read(chr_set + kChrSetEntriesOffset, entries) || !entries) continue;
        for (int i = 0; i < count; ++i) {
            std::uintptr_t chr = 0;
            if (!read(entries + static_cast<std::uintptr_t>(i) * kChrSetStride, chr) ||
                !chr || chr == local) continue;
            std::int32_t team = 0, draw_mode = -1;
            if (!read(chr + kTeamTypeOffset, team) ||
                !sekiro106::enemy_sync::is_combatant_team(team) ||
                !read(chr + kDrawModeOffset, draw_mode) || draw_mode < 0) continue;
            std::uintptr_t asm_model = 0, draw_entity = 0;
            std::uint8_t draw_flags = 0;
            const bool have_draw_flag =
                read(chr + kChrAsmModelOffset, asm_model) && asm_model != 0 &&
                read(asm_model + kAsmDrawEntityOffset, draw_entity) && draw_entity != 0 &&
                read(draw_entity + kAsmDrawEntityFlagsOffset, draw_flags);
            if (have_draw_flag && (draw_flags & 1u) == 0) continue;
            std::uintptr_t modules = 0, data = 0, physics = 0;
            std::int32_t hp[2]{};
            float pos[3]{};
            if (!read(chr + kModulesOffset, modules) || !modules ||
                !read(modules + kDataModuleOffset, data) || !data ||
                !read(data + kHpOffset, hp) || hp[0] <= 0 || hp[1] <= 0 || hp[1] >= 5000 ||
                !read(modules + kPhysicsModuleOffset, physics) || !physics ||
                !read(physics + kPositionOffset, pos)) continue;
            if (!std::isfinite(pos[0]) || !std::isfinite(pos[2])) continue;
            const float dx = pos[0] - local_pos[0], dy = pos[1] - local_pos[1], dz = pos[2] - local_pos[2];
            if (std::abs(dy) > 5.0f) continue;
            const float d2 = dx * dx + dz * dz;
            if (d2 < best_sq) {
                best_sq = d2;
                out_pos[0] = pos[0];
                out_pos[1] = pos[1];
                out_pos[2] = pos[2];
                found = true;
            }
        }
    }
    return found;
}

DWORD WINAPI get_state(DWORD user, XINPUT_STATE* state) {
    ++g_input_calls;
    if (g_finished.load() || user != 0 || state == nullptr) {
        const auto original = g_original.load();
        return original ? original(user, state) : ERROR_DEVICE_NOT_CONNECTED;
    }
    // Present a connected neutral pad while armed. Sekiro enumerates devices before
    // loading the world and may never poll a slot that reported disconnected then.
    const bool driving = g_driving.load();
    const std::uint32_t bt = driving ? g_buttons_triggers.load() : 0;
    const std::uint64_t th = driving ? g_thumbs.load() : 0;
    if (driving) ++g_synthetic_calls;
    *state = {};
    state->dwPacketNumber = static_cast<DWORD>(GetTickCount64());
    state->Gamepad.wButtons = static_cast<WORD>(bt & 0xFFFFu);
    state->Gamepad.bLeftTrigger = static_cast<BYTE>((bt >> 16) & 0xFFu);
    state->Gamepad.bRightTrigger = static_cast<BYTE>((bt >> 24) & 0xFFu);
    state->Gamepad.sThumbLX = static_cast<SHORT>(th & 0xFFFFu);
    state->Gamepad.sThumbLY = static_cast<SHORT>((th >> 16) & 0xFFFFu);
    state->Gamepad.sThumbRX = static_cast<SHORT>((th >> 32) & 0xFFFFu);
    state->Gamepad.sThumbRY = static_cast<SHORT>((th >> 48) & 0xFFFFu);
    return ERROR_SUCCESS;
}
}

void install() noexcept {
    if (g_original.load()) return;
    char headless_buf[8]{};
    const bool headless =
        GetEnvironmentVariableA("SEKIRO_COOP_HEADLESS", headless_buf, sizeof(headless_buf)) == 1 &&
        headless_buf[0] == '1';
    char seconds[16]{};
    const DWORD length = GetEnvironmentVariableA("SEKIRO_COOP_DUEL_SECONDS", seconds, sizeof(seconds));
    unsigned long duration = 0;
    if (length > 0 && length < sizeof(seconds)) {
        char* end = nullptr;
        duration = std::strtoul(seconds, &end, 10);
        if (*end != '\0' || duration > 60) duration = 0;
    }
    char warp_buf[32]{};
    const DWORD warp_len = GetEnvironmentVariableA("SEKIRO_COOP_WARP_IDOL", warp_buf, sizeof(warp_buf));
    const bool has_warp = (warp_len > 0 && warp_len < sizeof(warp_buf));
    if (!headless && duration == 0 && !has_warp) return;
    if (has_warp) std::memcpy(g_warp_spec, warp_buf, warp_len + 1);
    std::uintptr_t original = 0;
    // PE inventory confirms ordinal 2 is XInputGetState in the installed xinput1_3.dll;
    // Sekiro imports ordinal 2. Input hook is standard Win32 ABI, no engine offsets involved.
    if (patch_import("XINPUT1_3.dll", nullptr, reinterpret_cast<std::uintptr_t>(&get_state), original, 2)) {
        g_original.store(reinterpret_cast<GetStateFn>(original));
        g_duration_ms = duration * 1000;
        g_headless.store(headless);
        char phase_buf[16]{};
        const DWORD phase_len = GetEnvironmentVariableA("SEKIRO_COOP_DUEL_PHASE_MS", phase_buf, sizeof(phase_buf));
        if (phase_len > 0 && phase_len < sizeof(phase_buf)) {
            char* phase_end = nullptr;
            const auto phase = std::strtoul(phase_buf, &phase_end, 10);
            if (*phase_end == '\0' && phase <= 60000) g_phase_offset_ms = phase;
        }
        char target_buf[24]{};
        const DWORD target_len = GetEnvironmentVariableA("SEKIRO_COOP_DUEL_TARGET", target_buf, sizeof(target_buf));
        g_target_enemy = (target_len == 5 && std::strcmp(target_buf, "enemy") == 0);
        if (std::strcmp(target_buf, "shuriken_thrower") == 0) g_shuriken_role = 1;
        else if (std::strcmp(target_buf, "shuriken_target") == 0) g_shuriken_role = 2;
        // Keep both local instances polling XInput side-by-side while the bounded duel runs.
        std::uintptr_t orig_fg = 0, orig_act = 0;
        if (patch_import("USER32.dll", "GetForegroundWindow",
                         reinterpret_cast<std::uintptr_t>(&duel_get_foreground_window), orig_fg)) {
            g_original_foreground.store(reinterpret_cast<GetHwndFn>(orig_fg));
        }
        if (patch_import("USER32.dll", "GetActiveWindow",
                         reinterpret_cast<std::uintptr_t>(&duel_get_active_window), orig_act)) {
            g_original_active.store(reinterpret_cast<GetHwndFn>(orig_act));
        }
        OutputDebugStringA("[duel_bot] armed; waiting for in-world PvP peer\n");
    }
}

Stats stats() noexcept {
    const std::uint32_t bt = g_buttons_triggers.load();
    const std::uint64_t th = g_thumbs.load();
    const unsigned long packed = static_cast<unsigned long>((bt & 0xFFFFu) | (((th >> 16) & 0xFFFFu) << 16));
    return {g_original.load() != nullptr, g_driving.load(), g_finished.load(), g_headless.load(),
            g_input_calls.load(), g_synthetic_calls.load(), packed};
}

void tick() noexcept {
    if (!g_original.load() || g_finished) return;
    const bool headless = g_headless.load();
    if (!headless && (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
        g_driving.store(false);
        g_finished = true;
        return;
    }
    const auto now = GetTickCount64();
    if (headless && !g_headless_window_parked) {
        if (HWND hwnd = own_game_window()) {
            const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW);
            SetWindowPos(hwnd, nullptr, -4000, 0, 960, 540,
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED);
            PostMessageW(hwnd, WM_ACTIVATEAPP, TRUE, 0);
            PostMessageW(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
            PostMessageW(hwnd, WM_SETFOCUS, 0, 0);
            g_headless_window_parked = true;
        }
    }
    const auto stats = sekiro106::state_relay::stats();
    const auto peer = sekiro106::peer_position::get_latest();
    const auto world_snap = sekiro106::world_sync::snapshot();
    // All reads use the exact supported 1.06 profile guarded by runtime initialization:
    // SHA256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90,
    // toolchain unknown; SEKIRO_1_06_NETPLAY_FACTS.md (local transform and player slots).
    constexpr std::uintptr_t kWorldRva = 0x3D7A1E0;
    constexpr std::uintptr_t kLocalOffset = 0x88;
    constexpr std::uintptr_t kModulesOffset = 0x1FF8;
    constexpr std::uintptr_t kPhysicsOffset = 0x68;
    constexpr std::uintptr_t kYawOffset = 0x74;
    constexpr std::uintptr_t kPositionOffset = 0x80;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0, modules = 0, physics = 0;
    float position[3]{};
    float local_yaw = 0.0f;
    const bool in_world =
        read(base + kWorldRva, world) && world && read(world + kLocalOffset, local) && local &&
        read(local + kModulesOffset, modules) && modules &&
        read(modules + kPhysicsOffset, physics) && physics &&
        read(physics + kPositionOffset, position) &&
        read(physics + kYawOffset, local_yaw);

    if (g_warp_spec[0] != '\0' && !g_warp_done) {
        if (in_world) {
            if (g_warp_in_world_since_ms == 0) g_warp_in_world_since_ms = now;
            if (now - g_warp_in_world_since_ms >= 1500) {
                g_warp_done = true;
                g_warp_cooldown_until_ms = now + 7000;
                g_ready_since_ms = 0;
                g_driving.store(false);
                store_gamepad(XINPUT_GAMEPAD{});
                sekiro106::idol_warp::execute_debug_warp_spec(g_warp_spec);
                return;
            }
        } else {
            g_warp_in_world_since_ms = 0;
        }
    }
    if (g_warp_cooldown_until_ms != 0 && now < g_warp_cooldown_until_ms) {
        g_ready_since_ms = 0;
        g_driving.store(false);
        store_gamepad(XINPUT_GAMEPAD{});
        return;
    }

    if (headless) {
        if (!in_world) {
            // Auto-advance title screen & Continue via virtual gamepad A without ever stealing focus.
            XINPUT_GAMEPAD auto_a{};
            if ((now % 650) < 200) auto_a.wButtons = XINPUT_GAMEPAD_A;
            store_gamepad(auto_a);
            g_driving.store(true);
            return;
        }
        poll_external_pad_file(now);
        if (g_pad_override_active) {
            store_gamepad(g_pad_override);
            g_driving.store(true);
            return;
        }
        if (g_duration_ms == 0) {
            store_gamepad(XINPUT_GAMEPAD{});
            g_driving.store(false);
            return;
        }
    }

    const GameMode required_mode = g_target_enemy ? GameMode::coop : GameMode::pvp;
    if (!in_world || game_mode() != required_mode || !stats.local_attached || !stats.remote_attached || !peer ||
        !world_snap.area || world_snap.peer_area != world_snap.area) {
        g_ready_since_ms = 0;
        g_driving.store(false);
        return;
    }
    if (g_ready_since_ms == 0) g_ready_since_ms = now;
    // Let both loading screens finish fading and the peer settle before moving.
    if (now - g_ready_since_ms < 2500) {
        g_driving.store(false);
        return;
    }
    if (g_started_ms == 0) g_started_ms = now;
    const auto elapsed = now - g_started_ms;
    if (elapsed >= g_duration_ms) {
        g_driving.store(false);
        g_finished = true;
        OutputDebugStringA("[duel_bot] finished; normal controls restored\n");
        return;
    }
    float target_pos[3] = {peer->position.x, peer->position.y, peer->position.z};
    if (g_target_enemy) {
        if (!find_nearest_enemy(world, local, position, 55.0f, target_pos)) {
            g_driving.store(false);
            return;
        }
    }
    const float dx = target_pos[0] - position[0], dz = target_pos[2] - position[2];
    const float raw_distance = std::sqrt(dx * dx + dz * dz);
    if (!std::isfinite(raw_distance) || !std::isfinite(local_yaw)) { g_driving.store(false); return; }
    const float policy_distance = (g_target_enemy && raw_distance > 14.5f && raw_distance <= 35.0f)
                                      ? 14.5f
                                      : raw_distance;

    // Left-handed Y-up relative bearing to target (0 = straight ahead, + = right, - = left).
    const float fwd_x = -std::sin(local_yaw), fwd_z = -std::cos(local_yaw);
    const float right_x = -std::cos(local_yaw), right_z = std::sin(local_yaw);
    const float angle_rad = std::atan2(dx * right_x + dz * right_z, dx * fwd_x + dz * fwd_z);

    // Measure local posture buildup & closing speed for reactive deflect/riposte logic.
    constexpr std::uintptr_t kDataModuleOffset = 0x18;
    constexpr std::uintptr_t kPostureOffset = 0x148;
    std::uintptr_t data_mod = 0;
    std::int32_t posture[2]{};
    float local_posture_ratio = 0.0f;
    if (read(modules + kDataModuleOffset, data_mod) && data_mod &&
        read(data_mod + kPostureOffset, posture) && posture[1] > 0) {
        const float buildup = static_cast<float>(posture[1] - posture[0]);
        local_posture_ratio = std::clamp(buildup / static_cast<float>(posture[1]), 0.0f, 1.0f);
        // Detecting fresh posture loss while defending triggers an immediate riposte window!
        if (g_prev_local_posture >= 0 && posture[0] < g_prev_local_posture && raw_distance <= 3.0f) {
            g_riposte_until_ms = now + 380;
        }
        g_prev_local_posture = posture[0];
    }

    float closing_speed = 0.0f;
    if (g_prev_distance >= 0.0f && g_last_tick_ms > 0 && now > g_last_tick_ms) {
        const float dt = static_cast<float>(now - g_last_tick_ms) / 1000.0f;
        if (dt > 0.005f && dt < 0.5f) {
            closing_speed = (g_prev_distance - raw_distance) / dt;
        }
    }
    g_prev_distance = raw_distance;
    g_last_tick_ms = now;

    // Detect opponent combat action bursts from incoming type-0x18 behavior packets.
    const auto rx_types = sekiro106::state_relay::receive_calls_by_type();
    const std::uint64_t behavior_rx = rx_types[sekiro106::state_relay::kBehaviorMessageType];
    if (!g_target_enemy && g_prev_behavior_rx > 0 && behavior_rx > g_prev_behavior_rx + 3 &&
        raw_distance <= 3.2f && now >= g_riposte_until_ms) {
        g_target_acted_until_ms = now + 340;
    }
    g_prev_behavior_rx = behavior_rx;

    // Strictly debounced lock-on: only re-pulse R3 if off-axis continuously for >= 550ms
    // and at least 2500ms after the last R3 pulse (prevents accidental unlock!).
    if (std::abs(angle_rad) > 0.85f || raw_distance > 14.0f) {
        if (g_off_axis_since_ms == 0) g_off_axis_since_ms = now;
        if (now - g_off_axis_since_ms >= 550) g_needs_lock_on = true;
    } else {
        g_off_axis_since_ms = 0;
        if (g_needs_lock_on && std::abs(angle_rad) <= 0.45f && raw_distance <= 12.0f &&
            (g_last_lock_pulse_ms == 0 || now - g_last_lock_pulse_ms >= 2500)) {
            g_needs_lock_on = false;
            g_last_lock_pulse_ms = now;
            g_lock_pulse_until_ms = now + 150;
        }
    }

    XINPUT_GAMEPAD controls{};
    if (g_shuriken_role == 1) {
        // Isolated ranged projectile thrower: frame target, lock on, back off to ~4.5m, throw shurikens only (no RB!).
        if (std::abs(angle_rad) > 0.55f) {
            const bool right = angle_rad > 0.0f;
            controls.sThumbRX = right ? 26000 : -26000;
            controls.sThumbLX = right ? 20000 : -20000;
        } else if (now < g_lock_pulse_until_ms) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
        } else if (raw_distance < 3.6f) {
            controls.sThumbLY = -24000;  // Step back outside sword reach
        } else if (raw_distance > 6.5f) {
            controls.sThumbLY = 20000;
        } else if (elapsed > 2000 && (elapsed % 2000) < 220) {
            controls.bRightTrigger = 255;  // Fire Loaded Shuriken every 2s
        }
    } else if (g_shuriken_role == 2) {
        // Isolated projectile target: 0..9s completely unguarded (test HP damage), 9s+ hold LB (test block/posture).
        if (std::abs(angle_rad) > 0.55f) {
            const bool right = angle_rad > 0.0f;
            controls.sThumbRX = right ? 26000 : -26000;
            controls.sThumbLX = right ? 20000 : -20000;
        } else if (now < g_lock_pulse_until_ms) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
        } else if (elapsed >= 9000) {
            controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;  // Hold Guard to block shurikens
        }
    } else {
        DuelObservation obs{};
        obs.distance = policy_distance;
        obs.angle_rad = angle_rad;
        obs.closing_speed = closing_speed;
        obs.local_posture_ratio = local_posture_ratio;
        obs.target_just_acted = now < g_target_acted_until_ms;
        obs.riposte_ready = now < g_riposte_until_ms;
        obs.request_lock_on = now < g_lock_pulse_until_ms;
        obs.aggressive_style = (g_phase_offset_ms == 0);
        obs.elapsed_ms = elapsed;
        obs.phase_offset_ms = g_phase_offset_ms;

        controls = choose_controls(obs);
    }
    store_gamepad(controls);
    if (!g_driving.exchange(true)) {
        // Tell the engine's own WndProc the window is active so an unfocused side-by-side
        // instance resumes polling XInputGetState immediately.
        if (HWND hwnd = own_game_window()) {
            PostMessageW(hwnd, WM_ACTIVATEAPP, TRUE, 0);
            PostMessageW(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
            PostMessageW(hwnd, WM_SETFOCUS, 0, 0);
        }
    }
}

void uninstall() noexcept {
    g_driving.store(false);
    std::uintptr_t unused = 0;
    if (const auto fg = g_original_foreground.load()) {
        patch_import("USER32.dll", "GetForegroundWindow", reinterpret_cast<std::uintptr_t>(fg), unused);
    }
    if (const auto act = g_original_active.load()) {
        patch_import("USER32.dll", "GetActiveWindow", reinterpret_cast<std::uintptr_t>(act), unused);
    }
    const auto original = g_original.load();
    if (!original) return;
    patch_import("XINPUT1_3.dll", nullptr, reinterpret_cast<std::uintptr_t>(original), unused, 2);
    // Keep the forwarding pointer valid for any input callback already in flight.
}
}
