#include "duel_bot.hpp"
#include "duel_bot_policy.hpp"
#include "iat_patch.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "game_mode.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Xinput.h>
#include <atomic>
#include <cmath>
#include <cstdlib>

namespace duel_bot {
namespace {
using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
std::atomic<GetStateFn> g_original{nullptr};
std::atomic<bool> g_driving{false};
std::atomic<unsigned long> g_controls{0}; // buttons in low 16 bits; forward stick in high bits
unsigned long long g_started_ms = 0;
unsigned long long g_duration_ms = 0;
std::atomic<bool> g_finished{false};
std::atomic<std::uint64_t> g_input_calls{0}, g_synthetic_calls{0};

template<class T> bool read(std::uintptr_t address, T& value) noexcept {
    SIZE_T count = 0;
    return address != 0 && ReadProcessMemory(GetCurrentProcess(),
        reinterpret_cast<const void*>(address), &value, sizeof(value), &count) && count == sizeof(value);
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
    const auto controls = driving ? g_controls.load() : 0;
    if (driving) ++g_synthetic_calls;
    *state = {};
    state->dwPacketNumber = static_cast<DWORD>(GetTickCount64());
    state->Gamepad.wButtons = static_cast<WORD>(controls & 0xFFFF);
    state->Gamepad.sThumbLY = static_cast<SHORT>(controls >> 16);
    return ERROR_SUCCESS;
}
}

void install() noexcept {
    if (g_original.load()) return;
    char seconds[16]{};
    const DWORD length = GetEnvironmentVariableA("SEKIRO_COOP_DUEL_SECONDS", seconds, sizeof(seconds));
    if (length == 0 || length >= sizeof(seconds)) return;
    char* end = nullptr;
    const auto duration = std::strtoul(seconds, &end, 10);
    if (*end != '\0' || duration == 0 || duration > 60) return;
    std::uintptr_t original = 0;
    // PE inventory confirms ordinal 2 is XInputGetState in the installed xinput1_3.dll;
    // Sekiro imports ordinal 2. Input hook is standard Win32 ABI, no engine offsets involved.
    if (patch_import("XINPUT1_3.dll", nullptr, reinterpret_cast<std::uintptr_t>(&get_state), original, 2)) {
        g_original.store(reinterpret_cast<GetStateFn>(original));
        g_duration_ms = duration * 1000;
        OutputDebugStringA("[duel_bot] armed; waiting for in-world PvP peer\n");
    }
}

Stats stats() noexcept {
    return {g_original.load() != nullptr, g_driving.load(), g_finished.load(),
            g_input_calls.load(), g_synthetic_calls.load(), g_controls.load()};
}

void tick() noexcept {
    if (!g_original.load() || g_finished) return;
    if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
        g_driving.store(false);
        g_finished = true;
        return;
    }
    const auto stats = sekiro106::state_relay::stats();
    const auto peer = sekiro106::peer_position::get_latest();
    // All reads use the exact supported 1.06 profile guarded by runtime initialization:
    // SHA256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90,
    // toolchain unknown; SEKIRO_1_06_NETPLAY_FACTS.md (local transform and player slots).
    constexpr std::uintptr_t kWorldRva = 0x3D7A1E0;
    constexpr std::uintptr_t kLocalOffset = 0x88;
    constexpr std::uintptr_t kModulesOffset = 0x1FF8;
    constexpr std::uintptr_t kPhysicsOffset = 0x68;
    constexpr std::uintptr_t kPositionOffset = 0x80;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0, modules = 0, physics = 0;
    float position[3]{};
    if (game_mode() != GameMode::pvp || !stats.local_attached || !stats.remote_attached || !peer ||
        !read(base + kWorldRva, world) || !world || !read(world + kLocalOffset, local) || !local ||
        !read(local + kModulesOffset, modules) || !modules ||
        !read(modules + kPhysicsOffset, physics) || !physics ||
        !read(physics + kPositionOffset, position)) {
        g_driving.store(false);
        return;
    }
    const auto now = GetTickCount64();
    if (g_started_ms == 0) g_started_ms = now;
    const auto elapsed = now - g_started_ms;
    if (elapsed >= g_duration_ms) {
        g_driving.store(false);
        g_finished = true;
        OutputDebugStringA("[duel_bot] finished; normal controls restored\n");
        return;
    }
    const float dx = peer->position.x - position[0], dz = peer->position.z - position[2];
    const float distance = std::sqrt(dx * dx + dz * dz);
    if (!std::isfinite(distance)) { g_driving.store(false); return; }
    // Lock-on makes the engine steer toward the opponent. The first pulse acquires it;
    // subsequent actions depend on measured separation, not injected outcomes.
    const auto controls = choose_controls(distance, elapsed);
    g_controls.store(static_cast<unsigned long>(controls.wButtons) |
                     (static_cast<unsigned long>(static_cast<unsigned short>(controls.sThumbLY)) << 16));
    g_driving.store(true);
}

void uninstall() noexcept {
    g_driving.store(false);
    const auto original = g_original.load();
    if (!original) return;
    std::uintptr_t unused = 0;
    patch_import("XINPUT1_3.dll", nullptr, reinterpret_cast<std::uintptr_t>(original), unused, 2);
    // Keep the forwarding pointer valid for any input callback already in flight.
}
}
