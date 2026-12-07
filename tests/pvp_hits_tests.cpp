#include "../mod/pvp_hits.hpp"
#include <array>
#include <iostream>

int main() {
    int failures = 0;
    const auto check = [&](bool condition) { if (!condition) ++failures; };
    std::array<std::uint8_t, 0xC0> record{};
    pvp_hits::receive(nullptr, record.size());
    pvp_hits::receive(record.data(), record.size() - 1);
    check(pvp_hits::stats().rejected == 2);
    for (int i = 0; i < 65; ++i) pvp_hits::receive(record.data(), record.size());
    check(pvp_hits::stats().received == 64);
    check(pvp_hits::stats().rejected == 3);
    // Unsupported host executable / missing player relay must drain without native calls.
    pvp_hits::tick();
    check(pvp_hits::stats().applied == 0 && pvp_hits::stats().failed == 0);
    check(pvp_hits::stats().rejected == 67);
    pvp_hits::tick();
    check(pvp_hits::stats().rejected == 67);
    std::cout << failures << " failures\n";
    return failures != 0;
}
