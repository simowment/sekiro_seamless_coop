#pragma once
#include <cstdint>

namespace sekiro106::enemy_sync {
// Game thread only. Exact-build engine calls, guarded before any mutation.
bool handover_enemy(std::uintptr_t chr, bool remote) noexcept;
}
