#include "pvp_hits.hpp"
#include "game_mode.hpp"
#include "sekiro_1_06_state_relay.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>

namespace pvp_hits {
namespace {
// Exact sekiro.exe 1.6.0.0, unknown toolchain, SHA256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
// Provenance: SEKIRO_1_06_NETPLAY_FACTS.md; private hit-rx-callers, hit-apply-leaves,
// hit-record-layout exports. Mirrors the call sequence in FUN_140b72a80.
constexpr std::uintptr_t kWorldRva = 0x3D7A1E0, kPlayerVtableRva = 0x2A2B338;
constexpr std::uintptr_t kInitializeRva = 0x997890, kTranslateRva = 0xB680C0, kApplyRva = 0xB68FF0;
constexpr std::uintptr_t kLocalOffset = 0x88, kSlotsOffset = 0x48, kSlotStride = 0x38;
constexpr std::uintptr_t kModulesOffset = 0x1FF8, kDamageModuleOffset = 0x98;
constexpr std::uintptr_t kOwnerOffset = 0x08, kNetIdOffset = 0x78;
constexpr std::size_t kReactionOffset = 0xD9, kReactionPeerOffset = 0xB0;
constexpr std::array<unsigned char, 8> kInitializePattern{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B};
constexpr std::array<unsigned char, 8> kTranslatePattern{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41};
constexpr std::array<unsigned char, 8> kApplyPattern{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C};
using Record = std::array<std::uint8_t, sekiro106::state_relay::kHitMessageSize>;
std::mutex g_mutex;
std::deque<Record> g_pending;
std::atomic<std::uint64_t> g_received{0}, g_applied{0}, g_rejected{0}, g_failed{0};

template<class T> bool read(std::uintptr_t address, T& value) noexcept {
    SIZE_T count = 0;
    return address != 0 && ReadProcessMemory(GetCurrentProcess(),
        reinterpret_cast<const void*>(address), &value, sizeof(value), &count) && count == sizeof(value);
}
bool matches(std::uintptr_t address, const std::array<unsigned char,8>& pattern) noexcept {
    std::array<unsigned char,8> actual{};
    return read(address, actual) && actual == pattern;
}
bool apply_native(std::uintptr_t base, std::uintptr_t damage, std::uintptr_t attacker,
                  const Record& record, std::uint16_t local_net_id) noexcept {
#if defined(_MSC_VER)
    __try {
#endif
        // Native constructor/translator access through byte 0x231. This is bounded scratch
        // storage, not a claim that the underlying engine type is exactly 0x240 bytes.
        alignas(16) unsigned char attack[0x240]{};
        reinterpret_cast<void*(*)(void*)>(base + kInitializeRva)(attack);
        reinterpret_cast<void(*)(std::uintptr_t, void*, std::uintptr_t, const void*)>(
            base + kTranslateRva)(damage, attack, attacker, record.data());
        std::uint16_t reaction_peer = 0;
        std::memcpy(&reaction_peer, record.data() + kReactionPeerOffset, sizeof(reaction_peer));
        if (reaction_peer != 0xFFFF && (attack[kReactionOffset] == 1 || attack[kReactionOffset] == 3) &&
            local_net_id != reaction_peer) attack[kReactionOffset] = 0;
        reinterpret_cast<void(*)(std::uintptr_t, std::uintptr_t, void*, char)>(
            base + kApplyRva)(damage, attacker, attack, 0);
        return true;
#if defined(_MSC_VER)
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
#endif
}
}

void receive(const std::uint8_t* bytes, std::size_t size) noexcept {
    if (!bytes || size != sizeof(Record)) { ++g_rejected; return; }
    Record record{};
    std::memcpy(record.data(), bytes, record.size());
    std::lock_guard lock(g_mutex);
    if (g_pending.size() >= 64) { ++g_rejected; return; }
    g_pending.push_back(record);
    ++g_received;
}

void tick() noexcept {
    std::deque<Record> records;
    { std::lock_guard lock(g_mutex); records.swap(g_pending); }
    if (records.empty()) return;
    // Live melee can already damage the local player through the replicated avatar's native
    // collision path (2026-11-14). Keep the separate report-application canary opt-in so one
    // strike cannot acquire a second damage path before its event semantics are verified.
    char enabled[2]{};
    if (GetEnvironmentVariableA("SEKIRO_COOP_NATIVE_HITS", enabled, sizeof(enabled)) != 1 ||
        enabled[0] != '1') {
        g_rejected.fetch_add(records.size());
        return;
    }
    const auto relay = sekiro106::state_relay::stats();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0, slots = 0, attacker = 0, modules = 0, damage = 0, vtable = 0, owner = 0;
    std::uint16_t local_net_id = 0xFFFF;
    if (game_mode() != GameMode::pvp || !relay.local_attached || !relay.remote_attached ||
        !matches(base + kInitializeRva, kInitializePattern) ||
        !matches(base + kTranslateRva, kTranslatePattern) || !matches(base + kApplyRva, kApplyPattern) ||
        !read(base + kWorldRva, world) || !world || !read(world + kLocalOffset, local) || !local ||
        !read(local, vtable) || vtable != base + kPlayerVtableRva ||
        !read(world + kSlotsOffset, slots) || !slots || !read(slots + kSlotStride, attacker) ||
        !attacker || attacker == local || !read(attacker, vtable) || vtable != base + kPlayerVtableRva ||
        !read(local + kModulesOffset, modules) || !modules ||
        !read(modules + kDamageModuleOffset, damage) || !damage ||
        !read(damage + kOwnerOffset, owner) || owner != local || !read(local + kNetIdOffset, local_net_id)) {
        g_rejected.fetch_add(records.size());
        return;
    }
    for (const Record& record : records) {
        if (apply_native(base, damage, attacker, record, local_net_id)) ++g_applied;
        else ++g_failed;
    }
}
Stats stats() noexcept { return {g_received.load(), g_applied.load(), g_rejected.load(), g_failed.load()}; }
}
