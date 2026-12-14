#include "../mod/duel_bot_policy.hpp"
#include <limits>
#include <iostream>

int main() {
    int failures = 0;
    const auto check = [&](bool condition) { if (!condition) ++failures; };
    using duel_bot::choose_controls;
    using duel_bot::DuelObservation;

    // Initial lock-on when target is framed ahead.
    check(choose_controls(3.0f, 0).wButtons == XINPUT_GAMEPAD_RIGHT_THUMB);

    // Off-axis steering turns camera and character toward target with guard up.
    {
        const auto turn_right = choose_controls(3.0f, 500, 0, 1.2f);
        check(turn_right.sThumbRX > 0 && turn_right.sThumbLX > 0 &&
              turn_right.wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);
        const auto turn_left = choose_controls(3.0f, 500, 0, -1.2f);
        check(turn_left.sThumbRX < 0 && turn_left.sThumbLX < 0 &&
              turn_left.wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);
        const auto re_lock = choose_controls(3.0f, 1000, 0, 0.1f, true);
        check(re_lock.wButtons == XINPUT_GAMEPAD_RIGHT_THUMB);
    }

    // Reactive deflect on incoming attack burst or lunge.
    {
        DuelObservation obs{};
        obs.distance = 2.2f;
        obs.elapsed_ms = 500;
        obs.target_just_acted = true;
        check(choose_controls(obs).wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);
    }

    // Immediate riposte counter-slash right after deflecting.
    {
        DuelObservation obs{};
        obs.distance = 2.0f;
        obs.elapsed_ms = 600;
        obs.riposte_ready = true;
        check(choose_controls(obs).wButtons == XINPUT_GAMEPAD_RIGHT_SHOULDER);
    }

    // High posture buildup triggers defensive backstep / guard recovery.
    {
        DuelObservation obs{};
        obs.distance = 2.0f;
        obs.elapsed_ms = 100;
        obs.local_posture_ratio = 0.80f;
        const auto dodge = choose_controls(obs);
        check(dodge.wButtons == XINPUT_GAMEPAD_B && dodge.sThumbLY < 0);
    }

    // Far approach (>7.5m) sprints in without burning Spirit Emblems.
    {
        const auto far_run = choose_controls(10.0f, 2800);
        check(far_run.sThumbLY > 25000 && far_run.bRightTrigger == 0);
    }

    // Mid-range: Shuriken -> Chasing Slice -> guarded close-in.
    check(choose_controls(4.0f, 2800).bRightTrigger == 255);
    check(choose_controls(4.0f, 2800 + 300).wButtons == XINPUT_GAMEPAD_RIGHT_SHOULDER);
    check(choose_controls(4.0f, 2800 + 600).wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);

    // Close-range styles differ: aggressive attacks at phase=0 while counter-deflect defends.
    check(choose_controls(1.5f, 2800, 0).wButtons == XINPUT_GAMEPAD_RIGHT_SHOULDER);
    check(choose_controls(1.5f, 2800, 2800).wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);
    // Aggressive backstep + shuriken punish in close range.
    check(choose_controls(1.5f, 2800 + 1250, 0).wButtons == XINPUT_GAMEPAD_B);
    check(choose_controls(1.5f, 2800 + 1450, 0).bRightTrigger == 255);

    // Invalid / out-of-range distances stay neutral.
    for (const float invalid : { -1.0f, 16.0f, std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity() }) {
        const auto controls = choose_controls(invalid, 0);
        check(controls.wButtons == 0 && controls.sThumbLY == 0 && controls.sThumbLX == 0 &&
              controls.sThumbRX == 0 && controls.bRightTrigger == 0);
    }
    std::cout << failures << " failures\n";
    return failures != 0;
}
