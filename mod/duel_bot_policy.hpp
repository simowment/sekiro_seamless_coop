#pragma once
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <Xinput.h>
#include <cmath>
#include <cstdint>

namespace duel_bot {
// Reactive demonstration policy, using the game's standard controller bindings.
// Stay neutral outside lock-on range; scene placement is a separate setup step.
inline XINPUT_GAMEPAD choose_controls(float distance, std::uint64_t elapsed_ms) noexcept {
    XINPUT_GAMEPAD controls{};
    if (!std::isfinite(distance) || distance < 0 || distance > 15) return controls;
    if (elapsed_ms < 180) controls.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
    else if (distance > 2) controls.sThumbLY = 16000;
    else if (elapsed_ms % 1800 < 250) controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;
    else controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    return controls;
}
}
