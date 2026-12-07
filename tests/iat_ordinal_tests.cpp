#include "../mod/iat_patch.hpp"
#include <iostream>

extern "C" __declspec(dllimport) int coop_probe();
extern "C" int replacement_probe() { return 29; }

int main() {
    int failures = 0;
    const auto check = [&](bool condition) { if (!condition) ++failures; };
    check(coop_probe() == 17);
    std::uintptr_t original = 0;
    check(!patch_import("ordinal_import_fixture.dll", nullptr,
                        reinterpret_cast<std::uintptr_t>(&replacement_probe), original, 9));
    check(coop_probe() == 17);
    check(patch_import("ordinal_import_fixture.dll", nullptr,
                       reinterpret_cast<std::uintptr_t>(&replacement_probe), original, 2));
    check(coop_probe() == 29);
    check(original != 0 && reinterpret_cast<int(*)()>(original)() == 17);
    std::uintptr_t replaced = 0;
    check(patch_import("ordinal_import_fixture.dll", nullptr, original, replaced, 2));
    check(replaced == reinterpret_cast<std::uintptr_t>(&replacement_probe));
    check(coop_probe() == 17);
    std::cout << failures << " failures\n";
    return failures != 0;
}
