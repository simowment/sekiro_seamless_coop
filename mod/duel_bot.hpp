#pragma once
#include <cstdint>

namespace duel_bot {
struct Stats {
    bool installed, driving, finished, headless;
    std::uint64_t input_calls, synthetic_calls;
    unsigned long controls;
};
Stats stats() noexcept;
// Opt-in diagnostic bot. SEKIRO_COOP_DUEL_SECONDS=1..60, inherited per process.
// Produces ordinary controller input; never creates hits or edits character vitals.
void install() noexcept;
void tick() noexcept;
void uninstall() noexcept;
}
