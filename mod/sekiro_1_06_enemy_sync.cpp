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
constexpr std::uintptr_t kManipulatorOffset = 0x58;      // in ChrIns: active manipulator
constexpr std::uintptr_t kNetIdOffset = 0x78;             // in EnemyIns: u16 net id, 0xFFFF = none
constexpr std::uintptr_t kComManipulatorOffset = 0x2000;  // in EnemyIns: local AI
constexpr std::uintptr_t kNetAiManipulatorOffset = 0x2008;  // in EnemyIns: remote-driven
constexpr std::uintptr_t kNetStoreOffset = 0x630;         // in WorldChrMan
constexpr std::uintptr_t kStoreBucketCountOffset = 0x08;  // in the net store; bucket = id >> 11
constexpr std::uintptr_t kStoreBucketsOffset = 0x10;
constexpr std::uintptr_t kBucketCountOffset = 0x10;       // in a bucket; index = id & 0x7FF
constexpr std::uintptr_t kBucketPositionsOffset = 0x20;
constexpr std::uintptr_t kBucketActionsOffset = 0x28;
constexpr std::uintptr_t kBucketFlagsOffset = 0x38;       // u16 per index
constexpr std::uintptr_t kBucketMovesOffset = 0x40;
constexpr std::size_t kPositionRecordSize = 0x1C;
constexpr std::size_t kActionRecordSize = 0x158;
constexpr std::size_t kMoveRecordSize = 0x30;
constexpr std::uint16_t kRecordFlags = 0x01 | 0x04 | 0x40;  // "new data" for the three records
constexpr unsigned long long kIntervalMs = 250;
constexpr unsigned long long kRecordsIntervalMs = 100;
constexpr float kSyncRadius = 60.0f;                      // metres from either player

#pragma pack(push, 1)
struct Records {
    std::uint16_t net_id;
    std::uint8_t position[kPositionRecordSize];
    std::uint8_t action[kActionRecordSize];
    std::uint8_t move[kMoveRecordSize];
};
#pragma pack(pop)
constexpr std::size_t kRecordsPerPacket = state_relay::kMaxStatePacketSize / sizeof(Records);
static_assert(kRecordsPerPacket >= 1);

struct State {
    std::uint32_t entity_id;
    std::int32_t hp;
    std::int32_t posture;
};
static_assert(sizeof(State) == 12);

constexpr std::size_t kMaxStates = state_relay::kMaxStatePacketSize / sizeof(State);

std::atomic<bool> g_enabled{false};
std::atomic<bool> g_ai_enabled{false};
std::mutex g_mutex;
std::vector<State> g_inbound_states;   // client: latest host update, not yet applied
bool g_have_inbound_states = false;
std::vector<State> g_inbound_damage;   // host: deltas from the client, not yet applied
std::unordered_map<std::uint16_t, Records> g_inbound_records;  // client: latest per net id
unsigned long long g_next_tick_ms = 0;
unsigned long long g_next_records_ms = 0;
// Client, game thread: enemies switched to their NetAIManipulator.
std::vector<std::uintptr_t> g_remote_driven;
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

// The three net-store records of `net_id`, or false when the store has no slot for it.
struct StoreSlot {
    std::uintptr_t position = 0, action = 0, move = 0, flags = 0;
};

bool store_slot(std::uintptr_t world, std::uint16_t net_id, StoreSlot& slot) noexcept {
    std::uintptr_t store = 0, bucket = 0, base = 0;
    std::int32_t bucket_count = 0, count = 0;
    const std::uint32_t bucket_index = net_id >> 11, index = net_id & 0x7FF;
    if (net_id == 0xFFFF || !read_value(world + kNetStoreOffset, store) ||
        !read_value(store + kStoreBucketCountOffset, bucket_count) ||
        static_cast<std::int32_t>(bucket_index) >= bucket_count ||
        !read_value(store + kStoreBucketsOffset + bucket_index * 8, bucket) ||
        !read_value(bucket + kBucketCountOffset, count) ||
        static_cast<std::int32_t>(index) >= count) {
        return false;
    }
    if (!read_value(bucket + kBucketPositionsOffset, base) || base == 0) return false;
    slot.position = base + index * kPositionRecordSize;
    if (!read_value(bucket + kBucketActionsOffset, base) || base == 0) return false;
    slot.action = base + index * kActionRecordSize;
    if (!read_value(bucket + kBucketMovesOffset, base) || base == 0) return false;
    slot.move = base + index * kMoveRecordSize;
    if (!read_value(bucket + kBucketFlagsOffset, base) || base == 0) return false;
    slot.flags = base + index * 2;
    return true;
}

bool read_bytes(std::uintptr_t address, void* out, std::size_t size) noexcept {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), out, size,
                             &read) != 0 &&
           read == size;
}

bool write_bytes(std::uintptr_t address, const void* data, std::size_t size) noexcept {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(address), data, size,
                              &written) != 0 &&
           written == size;
}

// Puts every enemy this client drives back on its own AI (only those still loaded).
void release_remote_driven() noexcept {
    if (g_remote_driven.empty()) return;
    const std::vector<std::uintptr_t> loaded = list_characters();
    for (const std::uintptr_t chr : g_remote_driven) {
        std::uintptr_t local_ai = 0;
        if (std::find(loaded.begin(), loaded.end(), chr) != loaded.end() &&
            read_value(chr + kComManipulatorOffset, local_ai) && local_ai != 0) {
            write_value(chr + kManipulatorOffset, local_ai);
        }
    }
    g_remote_driven.clear();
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

// Enemies within kSyncRadius of either player.
template <typename Visit>
void for_each_enemy_near_players(std::uintptr_t world,
                                 const std::unordered_map<std::uint32_t, std::uintptr_t>& enemies,
                                 Visit visit) noexcept {
    float local[3] = {}, avatar[3] = {};
    std::uintptr_t local_player = 0, slots = 0, avatar_player = 0;
    if (!read_value(world + kLocalPlayerOffset, local_player) || !read_position(local_player, local)) {
        return;
    }
    const bool have_avatar = read_value(world + kPlayerSlotArrayOffset, slots) &&
                             read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar_player) &&
                             read_position(avatar_player, avatar);
    const float radius_sq = kSyncRadius * kSyncRadius;
    for (const auto& [entity_id, chr] : enemies) {
        float position[3] = {};
        if (read_position(chr, position) &&
            (distance_sq(position, local) <= radius_sq ||
             (have_avatar && distance_sq(position, avatar) <= radius_sq))) {
            visit(entity_id, chr);
        }
    }
}

void send_records(std::uintptr_t world,
                  const std::unordered_map<std::uint32_t, std::uintptr_t>& enemies) noexcept {
    std::vector<Records> records;
    for_each_enemy_near_players(world, enemies, [&](std::uint32_t, std::uintptr_t chr) {
        Records record{};
        StoreSlot slot;
        if (read_value(chr + kNetIdOffset, record.net_id) && store_slot(world, record.net_id, slot) &&
            read_bytes(slot.position, record.position, kPositionRecordSize) &&
            read_bytes(slot.action, record.action, kActionRecordSize) &&
            read_bytes(slot.move, record.move, kMoveRecordSize)) {
            records.push_back(record);
        }
    });
    for (std::size_t first = 0; first < records.size(); first += kRecordsPerPacket) {
        const std::size_t count = std::min(kRecordsPerPacket, records.size() - first);
        state_relay::StatePacket packet;
        packet.type = kRecordsMessageType;
        packet.size = static_cast<std::uint32_t>(count * sizeof(Records));
        std::memcpy(packet.bytes.data(), records.data() + first, packet.size);
        state_relay::push_outbound(packet);
    }
}

// Client, every frame: write the host's records into the local store and hand each enemy to its
// NetAIManipulator, which replays them.
void apply_records(std::uintptr_t base, std::uintptr_t world) noexcept {
    std::unordered_map<std::uint16_t, Records> records;
    {
        std::lock_guard lock(g_mutex);
        if (g_inbound_records.empty()) return;
        records.swap(g_inbound_records);
    }
    for (const std::uintptr_t chr : list_characters()) {
        std::uintptr_t vtable = 0, remote_ai = 0, active = 0;
        std::uint16_t net_id = 0xFFFF;
        if (!read_value(chr, vtable) || vtable == base + kPlayerInsVtableRva ||
            !read_value(chr + kNetIdOffset, net_id)) {
            continue;
        }
        const auto found = records.find(net_id);
        StoreSlot slot;
        std::uint16_t flags = 0;
        if (found == records.end() || !store_slot(world, net_id, slot) ||
            !read_value(chr + kNetAiManipulatorOffset, remote_ai) || remote_ai == 0 ||
            !read_value(chr + kManipulatorOffset, active)) {
            continue;
        }
        write_bytes(slot.position, found->second.position, kPositionRecordSize);
        write_bytes(slot.action, found->second.action, kActionRecordSize);
        write_bytes(slot.move, found->second.move, kMoveRecordSize);
        if (read_value(slot.flags, flags)) {
            write_value(slot.flags, static_cast<std::uint16_t>(flags | kRecordFlags));
        }
        if (active != remote_ai) {
            write_value(chr + kManipulatorOffset, remote_ai);
            g_remote_driven.push_back(chr);
        }
    }
}

void tick_host(std::uintptr_t base, std::uintptr_t world) noexcept {
    std::vector<State> damage;
    {
        std::lock_guard lock(g_mutex);
        damage.swap(g_inbound_damage);
    }
    const auto enemies = enemies_by_id(base);
    const unsigned long long now = GetTickCount64();
    if (g_ai_enabled.load() && now >= g_next_records_ms) {
        g_next_records_ms = now + kRecordsIntervalMs;
        send_records(world, enemies);
    }
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + kIntervalMs;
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

    std::vector<State> states;
    for_each_enemy_near_players(world, enemies, [&](std::uint32_t entity_id, std::uintptr_t chr) {
        const std::uintptr_t data = data_module(chr);
        State state{entity_id, 0, 0};
        if (data != 0 && read_value(data + kHpOffset, state.hp) &&
            read_value(data + kPostureOffset, state.posture)) {
            states.push_back(state);
        }
    });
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
bool ai_enabled() noexcept { return g_ai_enabled.load(); }
void set_ai_enabled(bool enabled) noexcept { g_ai_enabled.store(enabled); }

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
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    const bool active = g_enabled.load() && state_relay::stats().local_attached &&
                        read_value(base + kWorldChrManGlobalRva, world) && world != 0;
    // Any exit from driving enemies (sync off, host role, session or world gone) hands them back
    // to their own AI.
    if (!active || is_host || !g_ai_enabled.load()) release_remote_driven();
    if (!active) {
        g_written.clear();
        return;
    }
    if (is_host) {
        tick_host(base, world);
        return;
    }
    if (g_ai_enabled.load()) apply_records(base, world);
    const unsigned long long now = GetTickCount64();
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + kIntervalMs;
    tick_client(base);
}

void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr) return;
    if (type == kRecordsMessageType) {
        if (size % sizeof(Records) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(Records)) {
            Records records;
            std::memcpy(&records, data + offset, sizeof(Records));
            g_inbound_records[records.net_id] = records;
        }
        return;
    }
    if (size % sizeof(State) != 0) return;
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
