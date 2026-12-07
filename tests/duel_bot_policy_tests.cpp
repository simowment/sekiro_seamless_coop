#include "../mod/duel_bot_policy.hpp"
#include <limits>
#include <iostream>

int main() {
    int failures = 0;
    const auto check = [&](bool condition) { if (!condition) ++failures; };
    using duel_bot::choose_controls;
    check(choose_controls(3, 0).wButtons == XINPUT_GAMEPAD_RIGHT_THUMB);
    check(choose_controls(3, 180).sThumbLY > 0);
    check(choose_controls(1, 1800).wButtons == XINPUT_GAMEPAD_RIGHT_SHOULDER);
    check(choose_controls(1, 2100).wButtons == XINPUT_GAMEPAD_LEFT_SHOULDER);
    for (const float invalid : { -1.0f, 16.0f, std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity() }) {
        const auto controls = choose_controls(invalid, 0);
        check(controls.wButtons == 0 && controls.sThumbLY == 0);
    }
    std::cout << failures << " failures\n";
    return failures != 0;
}
