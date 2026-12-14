#include "sekiro_1_06_enemy_handover.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>

namespace sekiro106::enemy_sync {
namespace {
// sekiro.exe 1.6.0.0, toolchain unknown, SHA256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
// Provenance: SEKIRO_1_06_NETPLAY_FACTS.md, private netai-native-switch,
// netai-controller-audit, netai-handover-leaves exports; PE-mapped entry bytes.
constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kEnemyVtableRva = 0x2A27F28;
constexpr std::uintptr_t kRemoteVtableRva = 0x29D3EB8;
constexpr std::uintptr_t kControllerOffset = 0x50;
constexpr std::uintptr_t kActiveOffset = 0x58;
constexpr std::uintptr_t kNetIdOffset = 0x78;
constexpr std::uintptr_t kRemoteOffset = 0x2008;
constexpr std::uintptr_t kControllerOwnerOffset = 0x10;
constexpr std::uintptr_t kControllerActiveOffset = 0x120;
// NetStore ownership bit (FUN_140a19b10): bit 15 of u16 at *(bucket + 0x18) + (net_id & 0x7FF) * 2.
// 0 = locally owned, 1 = remotely owned. FUN_140a14b50 consults this bit via FUN_140a4a650.
constexpr std::uintptr_t kNetStoreOffset = 0x630;
constexpr std::uintptr_t kStoreBucketCountOffset = 0x08;
constexpr std::uintptr_t kStoreBucketsOffset = 0x10;
constexpr std::uintptr_t kBucketCountOffset = 0x10;
constexpr std::uintptr_t kBucketOwnersOffset = 0x18;
constexpr std::uintptr_t kEnemyInactiveVtableByteOffset = 0x578;
struct Entry {
    std::uintptr_t rva;
    std::array<unsigned char, 8> pattern;
};
constexpr Entry kResetEntry{0x7EA3C0, {0x0F,0x57,0xC0,0x66,0x0F,0x7F,0x81,0x70}};
constexpr Entry kInitializeEntry{0x7EA400, {0x40,0x53,0x48,0x81,0xEC,0x80,0,0}};
constexpr Entry kPositionEntry{0x9F0870, {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B}};
constexpr Entry kFacingEntry{0x9EEC10, {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B}};
constexpr Entry kBindEntry{0x7DE3D0, {0x48,0x89,0x91,0x20,0x01,0,0,0x4C}};
constexpr Entry kOwnerEntry{0x7E3DD0, {0x48,0x89,0x91,0,0x03,0,0,0xC3}};
constexpr Entry kLocalSwitchEntry{0xA14B50, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74}};

template<class T> bool read(std::uintptr_t address, T& value) noexcept {
    SIZE_T count = 0;
    return address != 0 && ReadProcessMemory(GetCurrentProcess(),
        reinterpret_cast<const void*>(address), &value, sizeof(value), &count) && count == sizeof(value);
}
template<class T> bool write(std::uintptr_t address, const T& value) noexcept {
    SIZE_T count = 0;
    return address != 0 && WriteProcessMemory(GetCurrentProcess(),
        reinterpret_cast<void*>(address), &value, sizeof(value), &count) && count == sizeof(value);
}
void set_store_remote_owner_bit(std::uintptr_t base, std::uint16_t net_id, bool remote) noexcept {
    if (net_id == 0xFFFF) return;
    std::uintptr_t world = 0, store = 0, bucket = 0, owners = 0;
    std::int32_t bucket_count = 0, entry_count = 0;
    const std::uint32_t bucket_index = net_id >> 11;
    const std::uint32_t slot_index = net_id & 0x7FFu;
    if (!read(base + kWorldChrManGlobalRva, world) || world == 0 ||
        !read(world + kNetStoreOffset, store) || store == 0 ||
        !read(store + kStoreBucketCountOffset, bucket_count) ||
        static_cast<std::int32_t>(bucket_index) >= bucket_count ||
        !read(store + kStoreBucketsOffset + static_cast<std::uintptr_t>(bucket_index) * 8, bucket) ||
        bucket == 0 || !read(bucket + kBucketCountOffset, entry_count) ||
        static_cast<std::int32_t>(slot_index) >= entry_count ||
        !read(bucket + kBucketOwnersOffset, owners) || owners == 0) {
        return;
    }
    const std::uintptr_t addr = owners + static_cast<std::uintptr_t>(slot_index) * 2;
    std::uint16_t owner_word = 0;
    if (!read(addr, owner_word)) return;
    const std::uint16_t next = remote ? static_cast<std::uint16_t>(owner_word | 0x8000u)
                                      : static_cast<std::uint16_t>(owner_word & 0x7FFFu);
    if (next != owner_word) write(addr, next);
}
bool matches(std::uintptr_t base, Entry entry) noexcept {
    std::array<unsigned char, 8> actual{};
    return read(base + entry.rva, actual) && actual == entry.pattern;
}
// No C++ objects requiring unwinding here: SEH contains a native call failure.
bool invoke(std::uintptr_t base, std::uintptr_t chr, std::uintptr_t controller,
            std::uintptr_t target, bool remote) noexcept {
#if defined(_MSC_VER)
    __try {
#endif
        if (!remote) {
            reinterpret_cast<void(*)(std::uintptr_t, bool)>(base + kLocalSwitchEntry.rva)(chr, true);
            return true;
        }
        // Match FUN_140a14b50 line 777: never hand over a dead/inactive enemy to NetAIManipulator.
        const auto vtable = *reinterpret_cast<std::uintptr_t*>(chr);
        const auto inactive_fn = *reinterpret_cast<unsigned char (**)(std::uintptr_t)>(
            vtable + kEnemyInactiveVtableByteOffset);
        if (inactive_fn == nullptr || inactive_fn(chr) != 0) return false;

        alignas(16) float position[4]{};
        alignas(16) float facing[4]{};
        using TransformFn = void*(*)(std::uintptr_t, void*);
        reinterpret_cast<TransformFn>(base + kFacingEntry.rva)(chr, facing);
        reinterpret_cast<TransformFn>(base + kPositionEntry.rva)(chr, position);
        reinterpret_cast<void(*)(std::uintptr_t)>(base + kResetEntry.rva)(target);
        *reinterpret_cast<std::uintptr_t*>(chr + kActiveOffset) = target;
        reinterpret_cast<void(*)(std::uintptr_t, const void*, const void*)>(
            base + kInitializeEntry.rva)(target, position, facing);
        reinterpret_cast<void(*)(std::uintptr_t, std::uintptr_t)>(
            base + kBindEntry.rva)(controller, target);
        return true;
#if defined(_MSC_VER)
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
#endif
}
}

bool handover_enemy(std::uintptr_t chr, bool remote) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t vtable = 0, controller = 0, owner = 0, target = 0, active = 0, bound = 0;
    std::uint16_t net_id = 0xFFFF;
    if (!read(chr, vtable) || vtable != base + kEnemyVtableRva ||
        !read(chr + kControllerOffset, controller) || controller == 0 ||
        !read(controller + kControllerOwnerOffset, owner) || owner != chr ||
        !read(chr + kActiveOffset, active) || !read(chr + kNetIdOffset, net_id) ||
        !matches(base, kLocalSwitchEntry)) return false;
    if (!remote) {
        set_store_remote_owner_bit(base, net_id, false);
        return invoke(base, chr, controller, 0, false);
    }
    if (!read(chr + kRemoteOffset, target) || target == 0 ||
        !read(target, vtable) || vtable != base + kRemoteVtableRva) return false;
    for (const Entry entry : {kResetEntry, kInitializeEntry, kPositionEntry,
                             kFacingEntry, kBindEntry, kOwnerEntry}) {
        if (!matches(base, entry)) return false;
    }
    if (active == target && read(controller + kControllerActiveOffset, bound) && bound == target) {
        set_store_remote_owner_bit(base, net_id, true);
        return true;
    }
    set_store_remote_owner_bit(base, net_id, true);
    if (invoke(base, chr, controller, target, true)) return true;
    // A caught native fault may follow the pointer write: restore ownership & controller binding too.
    set_store_remote_owner_bit(base, net_id, false);
    invoke(base, chr, controller, 0, false);
    return false;
}
}
