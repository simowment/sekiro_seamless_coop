#include "sekiro_1_06_enemy_sync.hpp"

#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace sekiro106::enemy_sync {
namespace {

constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kPlayerInsVtableRva = 0x2A2B338;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;       // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotArrayOffset = 0x48;   // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotStride = 0x38;
constexpr std::uintptr_t kAvatarSlot = 1;                 // the created player (player_factory)
constexpr std::uintptr_t kChrSetTableOffset = 0x518;      // in WorldChrMan
constexpr int kChrSetCount = 0x23;
constexpr std::uintptr_t kChrSetEntriesOffset = 0x08;     // in ChrSet (i32 count at +0)
constexpr std::uintptr_t kChrSetStride = 0x38;
constexpr int kMaxChrSetEntries = 4096;
constexpr std::uintptr_t kEntityIdOffset = 0x08;          // in ChrIns
constexpr std::uintptr_t kModulesOffset = 0x1FF8;         // in ChrIns
constexpr std::uintptr_t kDataModuleOffset = 0x18;        // in the modules block
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;     // in the modules block
constexpr std::uintptr_t kPhysicsPositionOffset = 0x80;   // in the physics module (3 x f32)
constexpr std::uintptr_t kHpOffset = 0x130;               // in SprjChrDataModule
constexpr std::uintptr_t kPostureOffset = 0x148;
constexpr unsigned long long kIntervalMs = 250;
constexpr float kSyncRadius = 60.0f;                      // metres from either player

struct State {
    std::uint32_t entity_id;
    std::int32_t hp;
    std::int32_t posture;
};
static_assert(sizeof(State) == 12);

constexpr std::size_t kMaxStates = state_relay::kMaxStatePacketSize / sizeof(State);

std::atomic<bool> g_enabled{false};
std::mutex g_mutex;
std::vector<State> g_inbound_states;   // client: latest host update, not yet applied
bool g_have_inbound_states = false;
std::vector<State> g_inbound_damage;   // host: deltas from the client, not yet applied
unsigned long long g_next_tick_ms = 0;
// Client, game thread: the value last written per entity id, to measure local damage against.
std::unordered_map<std::uint32_t, State> g_written;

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

std::uintptr_t data_module(std::uintptr_t chr) noexcept {
    std::uintptr_t modules = 0, data = 0;
    return read_value(chr + kModulesOffset, modules) && read_value(modules + kDataModuleOffset, data)
               ? data
               : 0;
}

bool read_position(std::uintptr_t chr, float (&position)[3]) noexcept {
    std::uintptr_t modules = 0, physics = 0;
    return read_value(chr + kModulesOffset, modules) &&
           read_value(modules + kPhysicsModuleOffset, physics) &&
           read_value(physics + kPhysicsPositionOffset, position);
}

float distance_sq(const float (&a)[3], const float (&b)[3]) noexcept {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

void send(std::uint8_t type, const std::vector<State>& states) noexcept {
    for (std::size_t first = 0; first < states.size(); first += kMaxStates) {
        const std::size_t count = std::min(kMaxStates, states.size() - first);
        state_relay::StatePacket packet;
        packet.type = type;
        packet.size = static_cast<std::uint32_t>(count * sizeof(State));
        std::memcpy(packet.bytes.data(), states.data() + first, packet.size);
        state_relay::push_outbound(packet);
    }
}

// Non-player characters by entity id.
std::unordered_map<std::uint32_t, std::uintptr_t> enemies_by_id(std::uintptr_t base) noexcept {
    std::unordered_map<std::uint32_t, std::uintptr_t> result;
    for (const std::uintptr_t chr : list_characters()) {
        std::uintptr_t vtable = 0;
        std::uint32_t entity_id = 0;
        if (read_value(chr, vtable) && vtable != base + kPlayerInsVtableRva &&
            read_value(chr + kEntityIdOffset, entity_id)) {
            result.emplace(entity_id, chr);
        }
    }
    return result;
}

void tick_host(std::uintptr_t base, std::uintptr_t world) noexcept {
    std::vector<State> damage;
    {
        std::lock_guard lock(g_mutex);
        damage.swap(g_inbound_damage);
    }
    const auto enemies = enemies_by_id(base);
    for (const State& delta : damage) {
        const auto found = enemies.find(delta.entity_id);
        const std::uintptr_t data = found == enemies.end() ? 0 : data_module(found->second);
        State current{};
        if (data != 0 && read_value(data + kHpOffset, current.hp) &&
            read_value(data + kPostureOffset, current.posture)) {
            write_value(data + kHpOffset, std::max(0, current.hp + delta.hp));
            write_value(data + kPostureOffset, std::max(0, current.posture + delta.posture));
        }
    }

    float local[3] = {}, avatar[3] = {};
    std::uintptr_t local_player = 0, slots = 0, avatar_player = 0;
    if (!read_value(world + kLocalPlayerOffset, local_player) || !read_position(local_player, local)) {
        return;
    }
    const bool have_avatar = read_value(world + kPlayerSlotArrayOffset, slots) &&
                             read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar_player) &&
                             read_position(avatar_player, avatar);
    const float radius_sq = kSyncRadius * kSyncRadius;
    std::vector<State> states;
    for (const auto& [entity_id, chr] : enemies) {
        float position[3] = {};
        if (!read_position(chr, position) ||
            (distance_sq(position, local) > radius_sq &&
             (!have_avatar || distance_sq(position, avatar) > radius_sq))) {
            continue;
        }
        const std::uintptr_t data = data_module(chr);
        State state{entity_id, 0, 0};
        if (data != 0 && read_value(data + kHpOffset, state.hp) &&
            read_value(data + kPostureOffset, state.posture)) {
            states.push_back(state);
        }
    }
    send(kStatesMessageType, states);
}

void tick_client(std::uintptr_t base) noexcept {
    std::vector<State> states;
    {
        std::lock_guard lock(g_mutex);
        if (!g_have_inbound_states) return;
        states.swap(g_inbound_states);
        g_have_inbound_states = false;
    }
    const auto enemies = enemies_by_id(base);
    std::vector<State> damage;
    for (const State& host : states) {
        const auto found = enemies.find(host.entity_id);
        const std::uintptr_t data = found == enemies.end() ? 0 : data_module(found->second);
        State current{host.entity_id, 0, 0};
        if (data == 0 || !read_value(data + kHpOffset, current.hp) ||
            !read_value(data + kPostureOffset, current.posture)) {
            continue;
        }
        // Drops since our last write are our own hits: forward them (regeneration is not).
        const auto written = g_written.find(host.entity_id);
        if (written != g_written.end()) {
            const State delta{host.entity_id, std::min(0, current.hp - written->second.hp),
                              std::min(0, current.posture - written->second.posture)};
            if (delta.hp != 0 || delta.posture != 0) damage.push_back(delta);
        }
        write_value(data + kHpOffset, host.hp);
        write_value(data + kPostureOffset, host.posture);
        g_written[host.entity_id] = host;
    }
    send(kDamageMessageType, damage);
}

}  // namespace

bool enabled() noexcept { return g_enabled.load(); }
void set_enabled(bool enabled) noexcept { g_enabled.store(enabled); }

std::vector<std::uintptr_t> list_characters() noexcept {
    std::vector<std::uintptr_t> result;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) || world == 0) return result;
    for (int index = 0; index < kChrSetCount; ++index) {
        std::uintptr_t set = 0, array = 0;
        std::int32_t count = 0;
        if (!read_value(world + kChrSetTableOffset + index * 8, set) || set == 0 ||
            !read_value(set, count) || count <= 0 || count > kMaxChrSetEntries ||
            !read_value(set + kChrSetEntriesOffset, array) || array == 0) {
            continue;
        }
        for (std::int32_t slot = 0; slot < count; ++slot) {
            std::uintptr_t chr = 0;
            if (read_value(array + slot * kChrSetStride, chr) && chr != 0) result.push_back(chr);
        }
    }
    return result;
}

void tick(bool is_host) noexcept {
    if (!g_enabled.load() || !state_relay::stats().local_attached) {
        g_written.clear();
        return;
    }
    const unsigned long long now = GetTickCount64();
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + kIntervalMs;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) || world == 0) return;
    if (is_host) {
        tick_host(base, world);
    } else {
        tick_client(base);
    }
}

void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size % sizeof(State) != 0) return;
    std::vector<State> states(size / sizeof(State));
    std::memcpy(states.data(), data, size);
    std::lock_guard lock(g_mutex);
    if (type == kStatesMessageType) {
        // A host update can span several packets: keep collecting until the game thread applies.
        if (!g_have_inbound_states) g_inbound_states.clear();
        g_inbound_states.insert(g_inbound_states.end(), states.begin(), states.end());
        g_have_inbound_states = true;
    } else if (type == kDamageMessageType) {
        g_inbound_damage.insert(g_inbound_damage.end(), states.begin(), states.end());
    }
}

}  // namespace sekiro106::enemy_sync
