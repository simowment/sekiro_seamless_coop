#include "sekiro_1_06_avatar_vitals.hpp"

#include "vital_scale.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include "game_memory.hpp"

#include <array>
#include <cstring>
#include <mutex>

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

std::mutex g_vitals_mutex;
VitalsSnapshot g_local{};
VitalsSnapshot g_remote{};
unsigned long long g_remote_ms = 0;
constexpr unsigned long long kFreshMs = 3 * kResendIntervalMs;
Vitals g_last_sent;
unsigned long long g_next_send_ms = 0;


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

std::uintptr_t sample_local() noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0;
    VitalsSnapshot snapshot{};
    if (base && read_value(base + kWorldChrManGlobalRva, world) && world &&
        read_value(world + kLocalPlayerOffset, local) && local) {
        const auto data = data_module(local, base);
        std::array<std::int32_t, 2> hp{}, posture{};
        if (data && read_value(data + kHpOffset, hp) && hp[1] > 0 &&
            read_value(data + kPostureOffset, posture)) {
            snapshot = {hp[0], hp[1], posture[0], posture[1], true};
        }
    }
    std::lock_guard lock(g_vitals_mutex);
    g_local = snapshot;
    return snapshot.valid ? local : 0;
}

void tick() noexcept {
    const auto snapshot = local_vitals();
    if (!snapshot.valid) return;
    const Vitals vitals{snapshot.hp, snapshot.max_hp, snapshot.posture, snapshot.max_posture};
    const auto now = GetTickCount64();
    if (vitals != g_last_sent || now >= g_next_send_ms) {
        state_relay::StatePacket packet;
        packet.type = kMessageType;
        packet.size = sizeof(Vitals);
        std::memcpy(packet.bytes.data(), &vitals, sizeof(Vitals));
        state_relay::push_outbound(packet);
        g_last_sent = vitals;
        g_next_send_ms = now + (snapshot.is_downed() ? 100 : kResendIntervalMs);
    }
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, slots = 0, avatar = 0, avatar_data = 0;
    std::int32_t max_hp = 0;
    if (base && read_value(base + kWorldChrManGlobalRva, world) && world &&
        read_value(world + kPlayerSlotArrayOffset, slots) && slots &&
        read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar) && avatar) {
        avatar_data = data_module(avatar, base);
    }
    if (!avatar_data || !read_value(avatar_data + kHpOffset + 4, max_hp)) {
        state_relay::set_avatar_max_hp(0);
        return;
    }
    state_relay::set_avatar_max_hp(max_hp);
    const auto remote = peer_vitals();
    if (!remote.valid || !state_relay::stats().remote_attached) return;
    keep_tag_shown(base, avatar, avatar_data);
    // Posture is absent from type 1. Only mirror it on avatars with a native bar.
    std::int32_t max_posture = 0;
    if (remote.max_posture > 0 && read_value(avatar_data + kPostureOffset + 4, max_posture) &&
        max_posture > 0) {
        write_value(avatar_data + kPostureOffset,
                    scale_vital(remote.posture, remote.max_posture, max_posture));
    }
}


VitalsSnapshot local_vitals() noexcept {
    std::lock_guard lock(g_vitals_mutex);
    return g_local;
}

VitalsSnapshot peer_vitals() noexcept {
    std::lock_guard lock(g_vitals_mutex);
    return GetTickCount64() - g_remote_ms <= kFreshMs ? g_remote : VitalsSnapshot{};
}

void reset_remote() noexcept {
    std::lock_guard lock(g_vitals_mutex);
    g_remote = {};
}

void resend() noexcept { g_next_send_ms = 0; }

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size != sizeof(Vitals)) return;
    Vitals vitals;
    std::memcpy(&vitals, data, sizeof(Vitals));
    if (vitals.max_hp <= 0 || vitals.hp < 0 || vitals.hp > vitals.max_hp || vitals.posture < 0 ||
        vitals.max_posture < 0 || vitals.posture > vitals.max_posture) {
        return;
    }
    std::lock_guard lock(g_vitals_mutex);
    g_remote = {vitals.hp, vitals.max_hp, vitals.posture, vitals.max_posture, true};
    g_remote_ms = GetTickCount64();
}

}  // namespace sekiro106::avatar_vitals
