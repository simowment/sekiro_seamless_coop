#pragma once
#include <cstddef>
#include <cstdint>

namespace pvp_hits {
struct Stats { std::uint64_t received, applied, rejected, failed; };
// Worker receives fixed native type-0x14 records; game thread performs native damage calls.
void receive(const std::uint8_t* bytes, std::size_t size) noexcept;
void tick() noexcept;
Stats stats() noexcept;
}
