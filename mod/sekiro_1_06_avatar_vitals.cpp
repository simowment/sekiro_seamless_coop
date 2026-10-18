#include "sekiro_1_06_avatar_vitals.hpp"

#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <cstring>

namespace sekiro106::avatar_vitals {
namespace {

constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kPlayerInsVtableRva = 0x2A2B338;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;        // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotArrayOffset = 0x48;    // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotStride = 0x38;
constexpr std::uintptr_t kAvatarSlot = 1;                  // the created player (player_factory)
constexpr std::uintptr_t kModulesOffset = 0x1FF8;          // in ChrIns
constexpr std::uintptr_t kDataModuleOffset = 0x18;         // in the modules block
constexpr std::uintptr_t kHpOffset = 0x130;                // in SprjChrDataModule: hp, max_hp
constexpr std::uintptr_t kPostureOffset = 0x148;           // posture, max_posture
constexpr unsigned long long kResendIntervalMs = 1000;

struct Vitals {
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t posture = 0;
    std::int32_t max_posture = 0;
    bool operator==(const Vitals&) const = default;
};
static_assert(sizeof(Vitals) == 16);

std::atomic<bool> g_have_remote{false};
std::array<std::atomic<std::int32_t>, 4> g_remote{};
Vitals g_last_sent;
unsigned long long g_next_send_ms = 0;

template <typename T>
bool read_value(std::uintptr_t address, T& out) noexcept {
    SIZE_T read = 0;
    return address != 0 &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &out,
                             sizeof(T), &read) != 0 &&
           read == sizeof(T);
}

template <typename T>
bool write_value(std::uintptr_t address, const T& value) noexcept {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(address), &value,
                              sizeof(T), &written) != 0 &&
           written == sizeof(T);
}

std::uintptr_t data_module(std::uintptr_t chr, std::uintptr_t base) noexcept {
    std::uintptr_t vtable = 0, modules = 0, data = 0;
    if (!read_value(chr, vtable) || vtable != base + kPlayerInsVtableRva ||
        !read_value(chr + kModulesOffset, modules) || modules == 0 ||
        !read_value(modules + kDataModuleOffset, data)) {
        return 0;
    }
    return data;
}

}  // namespace

void tick() noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0, slots = 0, avatar = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) || world == 0 ||
        !read_value(world + kLocalPlayerOffset, local) || local == 0) {
        return;
    }

    const std::uintptr_t local_data = data_module(local, base);
    Vitals local_vitals;
    if (local_data != 0 && read_value(local_data + kHpOffset, local_vitals.hp) &&
        read_value(local_data + kHpOffset + 4, local_vitals.max_hp) &&
        read_value(local_data + kPostureOffset, local_vitals.posture) &&
        read_value(local_data + kPostureOffset + 4, local_vitals.max_posture)) {
        const unsigned long long now = GetTickCount64();
        if (!(local_vitals == g_last_sent) || now >= g_next_send_ms) {
            state_relay::StatePacket packet;
            packet.type = kMessageType;
            packet.size = sizeof(Vitals);
            std::memcpy(packet.bytes.data(), &local_vitals, sizeof(Vitals));
            state_relay::push_outbound(packet);
            g_last_sent = local_vitals;
            g_next_send_ms = now + kResendIntervalMs;
        }
    }

    if (!g_have_remote.load() || !read_value(world + kPlayerSlotArrayOffset, slots) || slots == 0 ||
        !read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar) || avatar == 0) {
        return;
    }
    const std::uintptr_t avatar_data = data_module(avatar, base);
    if (avatar_data == 0) return;
    // The engine recomputes the avatar's maxima from its own stats every frame (live: 100 HP, 0
    // posture), so the peer's values are scaled to them: the bars show the peer's real ratio.
    const auto scaled = [](std::int32_t value, std::int32_t peer_max, std::int32_t own_max) {
        if (peer_max <= 0 || own_max <= 0) return 0;
        const std::int64_t result = static_cast<std::int64_t>(value) * own_max / peer_max;
        return static_cast<std::int32_t>(value > 0 && result == 0 ? 1 : result);
    };
    std::int32_t max_hp = 0, max_posture = 0;
    if (read_value(avatar_data + kHpOffset + 4, max_hp) && max_hp > 0) {
        write_value(avatar_data + kHpOffset, scaled(g_remote[0].load(), g_remote[1].load(), max_hp));
    }
    if (read_value(avatar_data + kPostureOffset + 4, max_posture) && max_posture > 0) {
        write_value(avatar_data + kPostureOffset,
                    scaled(g_remote[2].load(), g_remote[3].load(), max_posture));
    }
}

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size != sizeof(Vitals)) return;
    Vitals vitals;
    std::memcpy(&vitals, data, sizeof(Vitals));
    if (vitals.max_hp <= 0 || vitals.hp < 0 || vitals.hp > vitals.max_hp || vitals.posture < 0 ||
        vitals.max_posture < 0 || vitals.posture > vitals.max_posture) {
        return;
    }
    g_remote[0].store(vitals.hp);
    g_remote[1].store(vitals.max_hp);
    g_remote[2].store(vitals.posture);
    g_remote[3].store(vitals.max_posture);
    g_have_remote.store(true);
}

}  // namespace sekiro106::avatar_vitals
