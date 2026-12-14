#include "../mod/sekiro_1_06_state_hp.hpp"

#ifdef _WIN32
// Exercise the real session receive callback without installing a game vtable.
#include "../mod/sekiro_1_06_state_relay.cpp"
#endif

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>

using sekiro106::avatar_vitals::normalize_state_hp;
using sekiro106::avatar_vitals::read_state_position;

int main() {
    // 76-byte fixture built from the native serializer layout. Includes a three-item
    // prefix and every optional trailer field; the old writes at 0x38/0x3a hit the trailer.
    std::array<std::uint8_t, 76> state{};
    state.fill(0xcd);
    state[0] = 0xe5;
    state[1] = 0x03;
    state[2] = 3;
    state[15] = 3;
    state[40] = 0x18;
    state[41] = 0x01;  // 280
    state[42] = 0x30;
    state[43] = 0x02;  // 560
    float position[3]{};
    constexpr float xyz[] = {23.5f, -7.25f, 4.0f};
    std::memcpy(state.data() + 16, xyz, sizeof(xyz));
    if (!read_state_position(state, position) || std::memcmp(position, xyz, sizeof(xyz))) return 1;
    auto expected = state;
    expected[40] = 50;
    expected[41] = 0;
    expected[42] = 100;
    expected[43] = 0;
#ifdef _WIN32
    {
        using namespace sekiro106::state_relay;
        StatePacket original{kStateMessageType, static_cast<std::uint32_t>(state.size())};
        std::memcpy(original.bytes.data(), state.data(), state.size());
        push_inbound(original);
        if (!latest_inbound_position(position) || std::memcmp(position, xyz, sizeof(xyz))) return 1;
        set_avatar_max_hp(100);
        std::array<std::uint8_t, 76> delivered{};
        const ReceiveBuffer buffer{delivered.data(), delivered.size()};
        ReceiveResult result{};
        feed_receive(nullptr, &result, &buffer, kStateMessageType);
        if (result.size != state.size() || delivered != expected || stats().hp_scaled != 1) return 1;
        const auto now = GetTickCount64();
        if (now >= kPacketLifetimeMs) {
            enqueue_locked(g_inbound_state, original, now - kPacketLifetimeMs);
            enqueue_locked(g_outbound, original, now - kPacketLifetimeMs);
            feed_receive(nullptr, &result, &buffer, kStateMessageType);
            if (result.size || pop_outbound(original) || stats().dropped != 2) return 1;
        }
        detach_all();
        if (stats().avatar_max_hp || latest_inbound_position(position)) return 1;
    }
#endif
    if (!normalize_state_hp(state, 100) || state != expected) {
        std::cerr << "Short state: did not normalize 280/560 to 50/100 without changing other fields\n";
        return 1;
    }

    // All five list kinds in prefix bit 1, with HP but no transform in the inner block.
    std::array<std::uint8_t, 82> lists{};
    lists[0] = 6;
    lists[2] = 0x1f;
    for (const std::size_t index : {3u, 7u, 12u, 19u, 26u}) lists[index] = 1;
    lists[45] = 2;
    lists[54] = 1;
    lists[56] = 0x30;
    lists[57] = 0x02;
    if (!normalize_state_hp(lists, 100) || lists[54] != 1 || lists[56] != 100 || lists[57] != 0) {
        std::cerr << "List prefix: did not preserve 1 HP for a living peer\n";
        return 1;
    }

    if (read_state_position(lists, position)) return 1;
    // Extended transform, plus a death snapshot.
    std::array<std::uint8_t, 67> extended{};
    extended[0] = 8;
    extended[2] = 3;
    extended[41] = 0x30;
    extended[42] = 0x02;
    std::memcpy(extended.data() + 3, xyz, sizeof(xyz));
    if (!read_state_position(extended, position) || std::memcmp(position, xyz, sizeof(xyz))) return 1;
    const auto invalid = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(extended.data() + 3, &invalid, sizeof(invalid));
    if (read_state_position(extended, position)) return 1;
    if (!normalize_state_hp(extended, 100) || extended[39] != 0 || extended[41] != 100 || extended[42] != 0) {
        std::cerr << "Extended state: did not preserve death\n";
        return 1;
    }

    const auto check_unchanged = [](auto& bytes, auto count) {
        const auto before = bytes;
        return !normalize_state_hp(std::span{bytes}.first(count), 100) && before == bytes;
    };
    if (!check_unchanged(state, state.size() - 1)) return 1;
    state[15] = 1;  // No vitals block indicated.
    std::array<std::uint8_t, 35> motion_only{};
    motion_only[0] = 4;
    motion_only[2] = 1;
    std::memcpy(motion_only.data() + 3, xyz, sizeof(xyz));
    if (!read_state_position(motion_only, position) ||
        std::memcmp(position, xyz, sizeof(xyz)) || !check_unchanged(motion_only, 35)) return 1;
    if (!check_unchanged(state, state.size())) return 1;
    state[15] = 3;
    state[40] = 101;  // HP exceeds peer max.
    if (!check_unchanged(state, state.size())) return 1;
    extended[0] = 0x10;  // Non-player form.
    if (!check_unchanged(extended, extended.size())) return 1;
    return 0;
}
