#include "sekiro_1_06_avatar_vitals.hpp"

#include "sekiro_1_06_state_hp.hpp"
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
// Floating name/HP tags (FUN_1408c4d10): 8 entries of 0x2C bytes at *(global)+0x2354, each with the
// character's handle at +0 and the seconds since its last damage report at +0x20. The engine shows
// a tag for a few seconds after a damage report (FUN_1408c6720(handle, damage, hp_before));
// reporting 0 damage keeps the avatar's tag up without adding a damage chunk to the bar.
constexpr std::uintptr_t kTagListGlobalRva = 0x3D67408;
constexpr std::uintptr_t kTagListOffset = 0x2354;
constexpr std::size_t kTagCount = 8;
constexpr std::uintptr_t kTagStride = 0x2C;
constexpr std::uintptr_t kTagTimerOffset = 0x20;
constexpr std::uintptr_t kReportTagDamageRva = 0x8C6720;
// Exact sekiro.exe 1.6.0.0 prologue at RVA 0x8C6720 (SHA-256 23E174F0...ECECDF90).
constexpr std::array<std::uint8_t, 16> kReportTagDamagePrologue = {
    0x48, 0x83, 0xEC, 0x28, 0x8B, 0xC2, 0x45, 0x8B,
    0xC8, 0x8B, 0xD1, 0x44, 0x8B, 0xC0, 0x48, 0x8B};
constexpr float kTagRefreshSeconds = 2.0f;  // after a real HP drop's chunk has faded
constexpr std::uintptr_t kEntityIdOffset = 0x08;  // in ChrIns
using ReportTagDamageFn = std::uint64_t (*)(std::uint32_t handle, std::int32_t damage,
                                            std::int32_t hp_before);

struct Vitals {
    std::int32_t hp = 0;
    std::int32_t max_hp = 0;
    std::int32_t posture = 0;
    std::int32_t max_posture = 0;
    bool operator==(const Vitals&) const = default;
};
static_assert(sizeof(Vitals) == 16);

std::atomic<bool> g_have_local{false};
std::atomic<bool> g_have_remote{false};
std::atomic<int> g_scale_stage{0};
std::atomic<unsigned> g_scaled_count{0};
std::array<std::atomic<std::int32_t>, 4> g_local{};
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

void call_report_tag_damage_guarded(std::uintptr_t fn_addr, std::uint32_t handle,
                                    std::int32_t damage, std::int32_t hp_before) noexcept {
#if defined(_MSC_VER)
    __try {
        reinterpret_cast<ReportTagDamageFn>(fn_addr)(handle, damage, hp_before);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)fn_addr;
    (void)handle;
    (void)damage;
    (void)hp_before;
#endif
}

void keep_tag_shown(std::uintptr_t base, std::uintptr_t avatar, std::uintptr_t avatar_data) noexcept {
    std::array<std::uint8_t, 16> prologue{};
    if (!read_value(base + kReportTagDamageRva, prologue) || prologue != kReportTagDamagePrologue) {
        return;
    }
    std::uintptr_t tags = 0;
    std::uint32_t handle = 0;
    std::int32_t hp = 0;
    if (!read_value(base + kTagListGlobalRva, tags) || !read_value(avatar + kEntityIdOffset, handle) ||
        !read_value(avatar_data + kHpOffset, hp)) {
        return;
    }
    for (std::size_t index = 0; index < kTagCount; ++index) {
        const std::uintptr_t entry = tags + kTagListOffset + index * kTagStride;
        std::uint32_t entry_handle = 0;
        float seconds = 0.0f;
        if (read_value(entry, entry_handle) && entry_handle == handle) {
            if (!read_value(entry + kTagTimerOffset, seconds) || seconds < kTagRefreshSeconds) return;
            break;
        }
    }
    call_report_tag_damage_guarded(base + kReportTagDamageRva, handle, 0, hp);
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
        if (local_vitals.max_hp > 0) {
            g_local[0].store(local_vitals.hp);
            g_local[1].store(local_vitals.max_hp);
            g_local[2].store(local_vitals.posture);
            g_local[3].store(local_vitals.max_posture);
            g_have_local.store(true);
        }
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
    keep_tag_shown(base, avatar, avatar_data);
    // HP arrives with the engine's own state message (scale_state_hp); posture does not. The
    // avatar's max posture comes from its own stats, so the peer's ratio is kept.
    const auto scaled = [](std::int32_t value, std::int32_t peer_max, std::int32_t own_max) {
        if (peer_max <= 0 || own_max <= 0) return 0;
        return static_cast<std::int32_t>(static_cast<std::int64_t>(value) * own_max / peer_max);
    };
    std::int32_t max_posture = 0;
    if (read_value(avatar_data + kPostureOffset + 4, max_posture) && max_posture > 0) {
        write_value(avatar_data + kPostureOffset,
                    scaled(g_remote[2].load(), g_remote[3].load(), max_posture));
    }
}

void scale_state_hp(std::uint8_t* payload, std::size_t size) noexcept {
    g_scale_stage.store(1);
    if (payload == nullptr || size == 0) return;
    g_scale_stage.store(2);
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, slots = 0, avatar = 0;
    std::int32_t own_max = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) ||
        !read_value(world + kPlayerSlotArrayOffset, slots) ||
        !read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar)) {
        return;
    }
    g_scale_stage.store(3);
    const std::uintptr_t avatar_data = data_module(avatar, base);
    if (avatar_data == 0 || !read_value(avatar_data + kHpOffset + 4, own_max) || own_max <= 0 ||
        own_max > 0xFFFF) {
        return;
    }
    g_scale_stage.store(4);
    if (!normalize_state_hp({payload, size}, static_cast<std::uint16_t>(own_max))) return;
    g_scale_stage.store(5);
    g_scaled_count.fetch_add(1);
}

int scale_stage() noexcept { return g_scale_stage.load(); }
unsigned scaled_count() noexcept { return g_scaled_count.load(); }

VitalsSnapshot local_vitals() noexcept {
    if (!g_have_local.load()) return {};
    return {g_local[0].load(), g_local[1].load(), g_local[2].load(), g_local[3].load(), true};
}

VitalsSnapshot peer_vitals() noexcept {
    if (!g_have_remote.load()) return {};
    return {g_remote[0].load(), g_remote[1].load(), g_remote[2].load(), g_remote[3].load(), true};
}

void reset_remote() noexcept {
    g_have_remote.store(false);
    for (auto& value : g_remote) value.store(0);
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
