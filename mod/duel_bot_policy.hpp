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

// Per-frame combat observation read from live game memory + state_relay.
struct DuelObservation {
    float distance = 0.0f;             // Horizontal separation to target (m)
    float angle_rad = 0.0f;            // Signed bearing in [-pi, pi] (0 = ahead, + = right, - = left)
    float closing_speed = 0.0f;        // m/s target is approaching (>0 = rushing in)
    float local_posture_ratio = 0.0f;  // 0..1 posture buildup on local player
    float target_posture_ratio = 0.0f; // 0..1 posture buildup on target
    bool target_just_acted = false;    // Recent 0x18 attack/behavior burst or lunge
    bool riposte_ready = false;        // Window immediately after deflecting an incoming attack
    bool request_lock_on = false;      // Debounced R3 acquisition pulse (never double-toggles)
    bool aggressive_style = true;      // True = pressure shinobi, False = deflect/counter shinobi
    std::uint64_t elapsed_ms = 0;
    std::uint64_t phase_offset_ms = 0;
};

// Reactive Sekiro combat policy using standard Xbox controller bindings:
//   R3 = lock-on, RB = sword slash, LB = guard/deflect, RT = prosthetic tool (shuriken),
//   B = step-dodge, left stick = movement/spacing, right stick = camera tracking.
inline XINPUT_GAMEPAD choose_controls(const DuelObservation& obs) noexcept {
    XINPUT_GAMEPAD controls{};
    if (!std::isfinite(obs.distance) || !std::isfinite(obs.angle_rad) ||
        obs.distance < 0.0f || obs.distance > 15.0f) {
        return controls;
    }

    // 1. Frame target before acting when genuinely off-axis.
    if (std::abs(obs.angle_rad) > 0.65f) {
        const bool right = obs.angle_rad > 0.0f;
        controls.sThumbRX = right ? 28000 : -28000;
        controls.sThumbLX = right ? 22000 : -22000;
        controls.sThumbLY = (std::abs(obs.angle_rad) > 1.75f) ? -18000 : 12000;
        controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;  // Guard while turning
        return controls;
    }

    // 2. Strictly debounced lock-on pulse.
    if (obs.request_lock_on) {
        controls.wButtons = XINPUT_GAMEPAD_RIGHT_THUMB;
        return controls;
    }

    // 3. Far approach (> 7.5m): sprint straight in without wasting Spirit Emblems.
    if (obs.distance > 7.5f) {
        controls.sThumbLY = 32767;
        return controls;
    }

    constexpr std::uint64_t kCycleMs = 2800;
    const std::uint64_t phase = (obs.elapsed_ms + obs.phase_offset_ms) % kCycleMs;

    // 4. Reactive deflect when opponent swings or lunges inside threat range!
    if ((obs.target_just_acted || obs.closing_speed > 2.0f) && obs.distance <= 3.2f) {
        // Rhythmic deflect tap: brief 70ms release every 320ms keeps fresh deflect frames active.
        if ((obs.elapsed_ms % 320) < 250) {
            controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
        }
        return controls;
    }

    // 5. Immediate riposte counter-slash right after surviving/deflecting an attack.
    if (obs.riposte_ready && obs.distance <= 2.8f) {
        controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;
        controls.sThumbLY = 16000;
        return controls;
    }

    // 6. Posture safety: if our posture buildup exceeds 65%, backstep & recover with guard.
    if (obs.local_posture_ratio > 0.65f && obs.distance < 3.0f) {
        if ((obs.elapsed_ms % 700) < 180) {
            controls.sThumbLY = -28000;
            controls.wButtons = XINPUT_GAMEPAD_B;
        } else {
            controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
            controls.sThumbLY = -12000;
        }
        return controls;
    }

    // 7. Mid-range (2.6m .. 7.5m): Shuriken (RT) -> Chasing Slice (RB) -> guarded close-in!
    if (obs.distance > 2.6f) {
        const std::uint64_t ranged = phase % 1800;
        if (ranged < 200) {
            controls.bRightTrigger = 255;                  // Throw Loaded Shuriken
        } else if (ranged < 460) {
            controls.sThumbLY = 32767;
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Chasing Slice follow-up
        } else if (ranged < 820) {
            controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;   // Guard incoming shuriken
            controls.sThumbLY = 26000;
        } else {
            controls.sThumbLY = 30000;
            controls.sThumbLX = (phase < kCycleMs / 2) ? 10000 : -10000;
        }
        return controls;
    }

    // 8. Close-range (<= 2.6m): distinct shinobi styles!
    if (obs.aggressive_style) {
        // Pressure shinobi: 2-hit RB combo -> deflect check -> backstep + shuriken -> rush back in.
        if (phase < 190) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Slash 1
            controls.sThumbLY = 14000;
        } else if (phase < 330) {
            // Release gap for smooth 2-hit combo
        } else if (phase < 520) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Slash 2
            controls.sThumbLY = 14000;
        } else if (phase < 980) {
            // Ready to deflect counter-attack
            if ((phase % 260) < 200) controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
        } else if (phase < 1180) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Pressure slash 3
        } else if (phase < 1380) {
            controls.sThumbLY = -28000;
            controls.wButtons = XINPUT_GAMEPAD_B;               // Backstep to create shuriken space
        } else if (phase < 1600) {
            controls.bRightTrigger = 255;                       // Shuriken throw
        } else if (phase < 1860) {
            controls.sThumbLY = 32767;
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Chasing Slice!
        } else {
            // Circle & deflect cadence
            if ((phase % 300) < 230) controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
            controls.sThumbLX = 14000;
        }
    } else {
        // Counter-deflect shinobi: tight deflect rhythm -> fast riposte -> dodge & shuriken punish.
        if (phase < 620) {
            if ((phase % 260) < 200) controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
        } else if (phase < 820) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Counter-slash 1
            controls.sThumbLY = 14000;
        } else if (phase < 960) {
            // Combo gap
        } else if (phase < 1160) {
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Counter-slash 2
        } else if (phase < 1560) {
            controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
            controls.sThumbLX = -16000;                         // Strafe guard
        } else if (phase < 1760) {
            controls.sThumbLY = -28000;
            controls.wButtons = XINPUT_GAMEPAD_B;               // Backstep
        } else if (phase < 1980) {
            controls.bRightTrigger = 255;                       // Punish shuriken
        } else if (phase < 2240) {
            controls.sThumbLY = 28000;
            controls.wButtons = XINPUT_GAMEPAD_RIGHT_SHOULDER;  // Lunge slash
        } else {
            if ((phase % 280) < 210) controls.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
            controls.sThumbLX = 12000;
        }
    }
    return controls;
}

// Convenience overload preserving the concise 2-to-5 argument call signature.
inline XINPUT_GAMEPAD choose_controls(float distance, std::uint64_t elapsed_ms,
                                      std::uint64_t phase_offset_ms = 0,
                                      float angle_rad = 0.0f,
                                      bool request_lock_on = false) noexcept {
    DuelObservation obs{};
    obs.distance = distance;
    obs.angle_rad = angle_rad;
    obs.request_lock_on = request_lock_on || (elapsed_ms < 180);
    obs.aggressive_style = (phase_offset_ms == 0);
    obs.elapsed_ms = elapsed_ms;
    obs.phase_offset_ms = phase_offset_ms;
    return choose_controls(obs);
}
}
