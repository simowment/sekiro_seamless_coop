#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace sekiro106::avatar_vitals {

// Native type-1 payload, Sekiro 1.06. See SEKIRO_1_06_NETPLAY_FACTS.md for the
// fingerprint and serializer trace. Handles the short and extended player forms only.
inline bool normalize_state_hp(std::span<std::uint8_t> payload, std::uint16_t avatar_max) noexcept {
    constexpr std::size_t kOuterMaskSize = 2;
    constexpr std::size_t kTrailerSize = 16;
    constexpr std::size_t kVitalsBlockSize = 20;
    constexpr std::size_t kHpOffset = 8;  // from the start of the inner vitals block
    if (avatar_max == 0 || payload.size() < kOuterMaskSize + kTrailerSize) return false;

    const auto read_u16 = [&payload](std::size_t offset) {
        return static_cast<unsigned>(payload[offset]) | (static_cast<unsigned>(payload[offset + 1]) << 8);
    };
    const unsigned mask = read_u16(0);
    const unsigned form = mask & 0x1c;
    if ((mask & ~0x3ffu) != 0 || (form != 0x04 && form != 0x08)) return false;

    // After the player block: four optional bytes, one optional u32 and two trailing u64s.
    const std::size_t tail = kTrailerSize + static_cast<std::size_t>(std::popcount(mask & 0x1e0u)) +
                             ((mask & 0x200u) != 0 ? 4u : 0u);
    if (payload.size() < kOuterMaskSize + tail) return false;
    const std::size_t player_end = payload.size() - tail;
    std::size_t cursor = kOuterMaskSize;
    // Before the player block: optional u32 list, then a masked collection of five lists.
    const auto skip_list = [&](std::size_t stride) {
        if (cursor >= player_end) return false;
        const auto count = payload[cursor++];
        if (count == 0 || count > (player_end - cursor) / stride) return false;
        cursor += count * stride;
        return true;
    };
    if ((mask & 1u) != 0 && !skip_list(4)) return false;
    if ((mask & 2u) != 0) {
        constexpr std::array<std::size_t, 5> kEntrySizes{3, 4, 6, 6, 18};
        if (cursor >= player_end) return false;
        const unsigned lists = payload[cursor++];
        if ((lists & ~0x1fu) != 0) return false;
        for (std::size_t list = 0; list < kEntrySizes.size(); ++list) {
            if ((lists & (1u << list)) != 0 && !skip_list(kEntrySizes[list])) return false;
        }
    }
    if (cursor >= player_end) return false;
    const unsigned inner = payload[cursor++];
    if (inner != 2 && inner != 3) return false;  // bit 1 must carry vitals
    if ((inner & 1u) != 0) cursor += form == 0x04 ? 16u : 28u;
    if (cursor > player_end || player_end - cursor != kVitalsBlockSize) return false;

    const auto hp_offset = cursor + kHpOffset;
    const auto max_offset = hp_offset + 2;
    const auto hp = read_u16(hp_offset);
    const auto peer_max = read_u16(max_offset);
    if (peer_max == 0 || hp > peer_max) return false;
    // Round up so nonzero peer HP never takes the avatar through the engine's death path.
    const unsigned scaled = (hp * avatar_max + peer_max - 1) / peer_max;
    payload[hp_offset] = static_cast<std::uint8_t>(scaled);
    payload[hp_offset + 1] = static_cast<std::uint8_t>(scaled >> 8);
    payload[max_offset] = static_cast<std::uint8_t>(avatar_max);
    payload[max_offset + 1] = static_cast<std::uint8_t>(avatar_max >> 8);
    return true;
}

}  // namespace sekiro106::avatar_vitals
