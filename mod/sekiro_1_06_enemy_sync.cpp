#include "sekiro_1_06_enemy_sync.hpp"

#include "coop_rules.hpp"
#include "enemy_sync_model.hpp"
#include "sekiro_1_06_enemy_handover.hpp"
#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace sekiro106::enemy_sync {
namespace {

constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kPlayerInsVtableRva = 0x2A2B338;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;         // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotArrayOffset = 0x48;     // in WorldChrMan
constexpr std::uintptr_t kPlayerSlotStride = 0x38;
constexpr std::uintptr_t kAvatarSlot = 1;                   // the created player (player_factory)
constexpr std::uintptr_t kChrSetTableOffset = 0x518;        // in WorldChrMan
constexpr int kChrSetCount = 0x23;
constexpr std::uintptr_t kChrSetEntriesOffset = 0x08;       // in ChrSet (i32 count at +0)
constexpr std::uintptr_t kChrSetStride = 0x38;
constexpr int kMaxChrSetEntries = 4096;
constexpr std::uintptr_t kEntityIdOffset = 0x08;            // in ChrIns
constexpr std::uintptr_t kModulesOffset = 0x1FF8;           // in ChrIns
constexpr std::uintptr_t kDataModuleOffset = 0x18;          // in the modules block
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;       // in the modules block
constexpr std::uintptr_t kPhysicsYawOffset = 0x74;          // in the physics module (f32)
constexpr std::uintptr_t kPhysicsPositionOffset = 0x80;     // in the physics module (3 x f32)
constexpr std::uintptr_t kHpOffset = 0x130;                 // in SprjChrDataModule
constexpr std::uintptr_t kPostureOffset = 0x148;
constexpr std::uintptr_t kManipulatorOffset = 0x58;         // in ChrIns: active manipulator
constexpr std::uintptr_t kNetIdOffset = 0x78;               // in EnemyIns: u16 net id, 0xFFFF = none
constexpr std::uintptr_t kComManipulatorOffset = 0x2000;    // in EnemyIns: local AI
constexpr std::uintptr_t kNetAiManipulatorOffset = 0x2008;  // in EnemyIns: remote-driven
constexpr std::uintptr_t kNetStoreOffset = 0x630;           // in WorldChrMan
constexpr std::uintptr_t kStoreBucketCountOffset = 0x08;    // in the net store; bucket = id >> 11
constexpr std::uintptr_t kStoreBucketsOffset = 0x10;
constexpr std::uintptr_t kBucketCountOffset = 0x10;         // in a bucket; index = id & 0x7FF
constexpr std::uintptr_t kBucketPositionsOffset = 0x20;
constexpr std::uintptr_t kBucketActionsOffset = 0x28;
constexpr std::uintptr_t kBucketFlagsOffset = 0x38;         // u16 per index
constexpr std::uintptr_t kBucketMovesOffset = 0x40;
constexpr std::size_t kPositionRecordSize = 0x1C;
constexpr std::size_t kActionRecordSize = 0x158;
constexpr std::size_t kMoveRecordSize = 0x30;
constexpr std::uint16_t kRecordFlags = 0x01 | 0x04 | 0x40;  // "new data" for the three records
constexpr unsigned long long kVitalsIntervalMs = 125;       // 8 Hz responsive combat vitals
constexpr unsigned long long kPosesIntervalMs = 66;         // ~15 Hz smooth drift-gated poses
constexpr unsigned long long kRecordsIntervalMs = 100;
constexpr float kSyncRadius = 60.0f;                        // metres from either player

#pragma pack(push, 1)
struct Records {
    std::uint16_t net_id;
    std::uint8_t position[kPositionRecordSize];
    std::uint8_t action[kActionRecordSize];
    std::uint8_t move[kMoveRecordSize];
};
#pragma pack(pop)
constexpr std::size_t kMaxPayloadBytes = state_relay::kMaxStatePacketSize - 1;  // 1-byte type prefix
constexpr std::size_t kRecordsPerPacket = kMaxPayloadBytes / sizeof(Records);
constexpr std::size_t kMaxHostStatesPerPacket = kMaxPayloadBytes / sizeof(HostEnemyState);
constexpr std::size_t kMaxClientDamagesPerPacket = kMaxPayloadBytes / sizeof(ClientEnemyDamage);
constexpr std::size_t kMaxPosesPerPacket = kMaxPayloadBytes / sizeof(EnemyPose);
static_assert(kRecordsPerPacket >= 1);
static_assert(kMaxHostStatesPerPacket >= 1);
static_assert(kMaxClientDamagesPerPacket >= 1);
static_assert(kMaxPosesPerPacket >= 1);

std::mutex g_mutex;
std::unordered_map<std::uint32_t, HostEnemyState> g_inbound_states;
bool g_have_inbound_states = false;
std::unordered_map<std::uint32_t, ClientEnemyDamage> g_inbound_damage;  // host: latest cumulative per entity
std::unordered_map<std::uint16_t, Records> g_inbound_records;           // client: latest per net id
std::unordered_map<std::uint32_t, EnemyPose> g_inbound_poses;           // client: latest pose per entity

unsigned long long g_next_tick_ms = 0;
unsigned long long g_next_poses_ms = 0;
unsigned long long g_next_records_ms = 0;

// Game-thread state:
std::vector<std::uintptr_t> g_remote_driven;
std::unordered_map<std::uint32_t, HostEnemyLedgerEntry> g_host_ledger;
std::unordered_map<std::uint32_t, ClientEnemyLedgerEntry> g_client_ledger;

// Live telemetry (read from HUD/diagnostics on any thread):
std::atomic<std::uint32_t> g_synced_enemies{0};
std::atomic<std::uint64_t> g_client_damage_applied{0};
std::atomic<std::uint64_t> g_deaths_synced{0};
std::atomic<std::uint64_t> g_poses_blended{0};
std::atomic<std::uint64_t> g_poses_snapped{0};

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

std::uintptr_t data_module(std::uintptr_t chr) noexcept {
    std::uintptr_t modules = 0, data = 0;
    return read_value(chr + kModulesOffset, modules) && modules != 0 &&
                   read_value(modules + kDataModuleOffset, data)
               ? data
               : 0;
}

bool read_pose(std::uintptr_t chr, std::uint32_t entity_id, EnemyPose& out) noexcept {
    std::uintptr_t modules = 0, physics = 0;
    float xyz[3] = {};
    float yaw = 0.0f;
    if (!read_value(chr + kModulesOffset, modules) || modules == 0 ||
        !read_value(modules + kPhysicsModuleOffset, physics) || physics == 0 ||
        !read_value(physics + kPhysicsPositionOffset, xyz) ||
        !read_value(physics + kPhysicsYawOffset, yaw)) {
        return false;
    }
    out = {entity_id, xyz[0], xyz[1], xyz[2], yaw};
    return is_pose_finite(out);
}

bool read_position(std::uintptr_t chr, float (&position)[3]) noexcept {
    std::uintptr_t modules = 0, physics = 0;
    return read_value(chr + kModulesOffset, modules) && modules != 0 &&
           read_value(modules + kPhysicsModuleOffset, physics) && physics != 0 &&
           read_value(physics + kPhysicsPositionOffset, position);
}

bool is_enemy_alive(std::uintptr_t chr) noexcept {
    const std::uintptr_t data = data_module(chr);
    std::int32_t hp = 0;
    return data != 0 && read_value(data + kHpOffset, hp) && hp > 0;
}

PoseAction apply_pose(std::uintptr_t chr, const EnemyPose& host_pose) noexcept {
    if (!is_pose_finite(host_pose) || !is_enemy_alive(chr)) return PoseAction::none;
    EnemyPose current{};
    if (!read_pose(chr, host_pose.entity_id, current)) return PoseAction::none;
    EnemyPose corrected{};
    const PoseAction action = compute_pose_correction(current, host_pose, corrected);
    if (action == PoseAction::none) return PoseAction::none;

    std::uintptr_t modules = 0, physics = 0;
    if (!read_value(chr + kModulesOffset, modules) || modules == 0 ||
        !read_value(modules + kPhysicsModuleOffset, physics) || physics == 0) {
        return PoseAction::none;
    }
    const float xyz[3] = {corrected.x, corrected.y, corrected.z};
    if (!write_bytes(physics + kPhysicsPositionOffset, xyz, sizeof(xyz))) return PoseAction::none;
    write_value(physics + kPhysicsYawOffset, corrected.yaw);
    if (action == PoseAction::blend) {
        g_poses_blended.fetch_add(1);
    } else if (action == PoseAction::snap) {
        g_poses_snapped.fetch_add(1);
    }
    return action;
}

float distance_sq(const float (&a)[3], const float (&b)[3]) noexcept {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

template <typename T>
void send_chunked(std::uint8_t type, const std::vector<T>& items, std::size_t per_packet) noexcept {
    for (std::size_t first = 0; first < items.size(); first += per_packet) {
        const std::size_t count = std::min(per_packet, items.size() - first);
        state_relay::StatePacket packet;
        packet.type = type;
        packet.size = static_cast<std::uint32_t>(count * sizeof(T));
        std::memcpy(packet.bytes.data(), items.data() + first, packet.size);
        state_relay::push_outbound(packet);
    }
}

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
        !read_value(store + kStoreBucketsOffset + static_cast<std::uintptr_t>(bucket_index) * 8,
                    bucket) ||
        !read_value(bucket + kBucketCountOffset, count) ||
        static_cast<std::int32_t>(index) >= count) {
        return false;
    }
    if (!read_value(bucket + kBucketPositionsOffset, base) || base == 0) return false;
    slot.position = base + static_cast<std::uintptr_t>(index) * kPositionRecordSize;
    if (!read_value(bucket + kBucketActionsOffset, base) || base == 0) return false;
    slot.action = base + static_cast<std::uintptr_t>(index) * kActionRecordSize;
    if (!read_value(bucket + kBucketMovesOffset, base) || base == 0) return false;
    slot.move = base + static_cast<std::uintptr_t>(index) * kMoveRecordSize;
    if (!read_value(bucket + kBucketFlagsOffset, base) || base == 0) return false;
    slot.flags = base + static_cast<std::uintptr_t>(index) * 2;
    return true;
}

void release_remote_driven() noexcept {
    if (g_remote_driven.empty()) return;
    const std::vector<std::uintptr_t> loaded = list_characters();
    std::vector<std::uintptr_t> pending;
    for (const std::uintptr_t chr : g_remote_driven) {
        std::uintptr_t local_ai = 0;
        if (std::find(loaded.begin(), loaded.end(), chr) != loaded.end() &&
            read_value(chr + kComManipulatorOffset, local_ai) && local_ai != 0) {
            if (!handover_enemy(chr, false)) pending.push_back(chr);
        }
    }
    g_remote_driven.swap(pending);
}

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

template <typename Visit>
void for_each_enemy_near_players(std::uintptr_t world,
                                 const std::unordered_map<std::uint32_t, std::uintptr_t>& enemies,
                                 Visit visit) noexcept {
    float local[3] = {}, avatar[3] = {};
    std::uintptr_t local_player = 0, slots = 0, avatar_player = 0;
    if (!read_value(world + kLocalPlayerOffset, local_player) ||
        !read_position(local_player, local)) {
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
    send_chunked(kRecordsMessageType, records, kRecordsPerPacket);
}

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
        if (!write_bytes(slot.position, found->second.position, kPositionRecordSize) ||
            !write_bytes(slot.action, found->second.action, kActionRecordSize) ||
            !write_bytes(slot.move, found->second.move, kMoveRecordSize) ||
            !read_value(slot.flags, flags) ||
            !write_value(slot.flags, static_cast<std::uint16_t>(flags | kRecordFlags))) {
            continue;
        }
        if (handover_enemy(chr, true) && active != remote_ai) {
            g_remote_driven.push_back(chr);
        }
    }
}

void tick_host(std::uintptr_t base, std::uintptr_t world, bool ai_sync) noexcept {
    const auto enemies = enemies_by_id(base);
    const unsigned long long now = GetTickCount64();
    if (ai_sync && now >= g_next_records_ms) {
        g_next_records_ms = now + kRecordsIntervalMs;
        send_records(world, enemies);
    }
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + kVitalsIntervalMs;

    std::unordered_map<std::uint32_t, ClientEnemyDamage> inbound_damage;
    {
        std::lock_guard lock(g_mutex);
        inbound_damage.swap(g_inbound_damage);
    }

    for (const auto& [entity_id, msg] : inbound_damage) {
        const auto found = enemies.find(entity_id);
        const std::uintptr_t data = found == enemies.end() ? 0 : data_module(found->second);
        std::int32_t current_hp = 0, current_posture = 0;
        if (data == 0 || !read_value(data + kHpOffset, current_hp) ||
            !read_value(data + kPostureOffset, current_posture)) {
            continue;
        }
        auto& ledger = g_host_ledger[entity_id];
        observe_host_vitals(ledger, current_hp);
        const HostDamageDelta delta = consume_client_damage(ledger, msg);
        if (delta.hp_delta > 0) {
            const std::int32_t next_hp = std::max(0, current_hp - delta.hp_delta);
            write_value(data + kHpOffset, next_hp);
            g_client_damage_applied.fetch_add(1);
            if (current_hp > 0 && next_hp == 0) g_deaths_synced.fetch_add(1);
        }
        if (delta.posture_delta > 0) {
            write_value(data + kPostureOffset, std::max(0, current_posture - delta.posture_delta));
        }
    }

    std::vector<HostEnemyState> states;
    for_each_enemy_near_players(world, enemies, [&](std::uint32_t entity_id, std::uintptr_t chr) {
        const std::uintptr_t data = data_module(chr);
        std::int32_t hp = 0, posture = 0;
        if (data != 0 && read_value(data + kHpOffset, hp) &&
            read_value(data + kPostureOffset, posture)) {
            auto& ledger = g_host_ledger[entity_id];
            observe_host_vitals(ledger, hp);
            states.push_back({entity_id, hp, posture, ledger.applied_hp_damage,
                              ledger.applied_posture_damage, ledger.generation});
        }
    });
    g_synced_enemies.store(static_cast<std::uint32_t>(states.size()));
    send_chunked(kStatesMessageType, states, kMaxHostStatesPerPacket);
}

void tick_client(std::uintptr_t base) noexcept {
    std::unordered_map<std::uint32_t, HostEnemyState> states;
    {
        std::lock_guard lock(g_mutex);
        if (!g_have_inbound_states) return;
        states.swap(g_inbound_states);
        g_have_inbound_states = false;
    }
    const auto enemies = enemies_by_id(base);
    std::vector<ClientEnemyDamage> outbound_damage;
    std::uint32_t synced = 0;
    for (const auto& [entity_id, host] : states) {
        const auto found = enemies.find(entity_id);
        const std::uintptr_t data = found == enemies.end() ? 0 : data_module(found->second);
        std::int32_t current_hp = 0, current_posture = 0;
        if (data == 0 || !read_value(data + kHpOffset, current_hp) ||
            !read_value(data + kPostureOffset, current_posture)) {
            continue;
        }
        ++synced;
        auto& ledger = g_client_ledger[entity_id];
        const bool was_alive = current_hp > 0;
        const ClientReconcileResult reconciled =
            reconcile_client_enemy(ledger, host, current_hp, current_posture);
        write_value(data + kHpOffset, reconciled.target_hp);
        write_value(data + kPostureOffset, reconciled.target_posture);
        if (was_alive && reconciled.death_latched) g_deaths_synced.fetch_add(1);
        if (reconciled.send_damage) outbound_damage.push_back(reconciled.outbound_damage);
    }
    g_synced_enemies.store(synced);
    send_chunked(kDamageMessageType, outbound_damage, kMaxClientDamagesPerPacket);
}

void tick_poses(std::uintptr_t base, std::uintptr_t world, bool is_host) noexcept {
    const auto enemies = enemies_by_id(base);
    if (is_host) {
        const auto now = GetTickCount64();
        if (now < g_next_poses_ms) return;
        g_next_poses_ms = now + kPosesIntervalMs;
        std::vector<EnemyPose> poses;
        for_each_enemy_near_players(world, enemies, [&](std::uint32_t id, std::uintptr_t chr) {
            if (!is_enemy_alive(chr)) return;
            EnemyPose pose{};
            if (read_pose(chr, id, pose)) poses.push_back(pose);
        });
        send_chunked(kPositionsMessageType, poses, kMaxPosesPerPacket);
    } else {
        std::unordered_map<std::uint32_t, EnemyPose> poses;
        {
            std::lock_guard lock(g_mutex);
            poses.swap(g_inbound_poses);
        }
        for (const auto& [id, pose] : poses) {
            const auto found = enemies.find(id);
            if (found != enemies.end()) apply_pose(found->second, pose);
        }
    }
}

}  // namespace

bool enabled() noexcept { return coop_rules::is_enemy_sync_active(coop_rules::current()); }

void set_enabled(bool value) noexcept {
    auto s = coop_rules::current();
    s.enemy_sync = value;
    if (value && !s.enemy_ai_sync) s.enemy_position_sync = true;
    coop_rules::set_current(s);
}

bool position_sync_enabled() noexcept {
    return coop_rules::is_enemy_position_sync_active(coop_rules::current());
}

void set_position_sync_enabled(bool value) noexcept {
    auto s = coop_rules::current();
    s.enemy_position_sync = value;
    coop_rules::set_current(s);
}

bool ai_enabled() noexcept { return coop_rules::is_enemy_ai_sync_active(coop_rules::current()); }

void set_ai_enabled(bool value) noexcept {
    auto s = coop_rules::current();
    s.enemy_ai_sync = value;
    coop_rules::set_current(s);
}

Stats stats() noexcept {
    return {g_synced_enemies.load(), g_client_damage_applied.load(), g_deaths_synced.load(),
            g_poses_blended.load(), g_poses_snapped.load()};
}

std::vector<std::uintptr_t> list_characters() noexcept {
    std::vector<std::uintptr_t> result;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) || world == 0) return result;
    for (int index = 0; index < kChrSetCount; ++index) {
        std::uintptr_t set = 0, array = 0;
        std::int32_t count = 0;
        if (!read_value(world + kChrSetTableOffset + static_cast<std::uintptr_t>(index) * 8, set) ||
            set == 0 || !read_value(set, count) || count <= 0 || count > kMaxChrSetEntries ||
            !read_value(set + kChrSetEntriesOffset, array) || array == 0) {
            continue;
        }
        for (std::int32_t slot = 0; slot < count; ++slot) {
            std::uintptr_t chr = 0;
            if (read_value(array + static_cast<std::uintptr_t>(slot) * kChrSetStride, chr) &&
                chr != 0) {
                result.push_back(chr);
            }
        }
    }
    return result;
}

void tick(bool is_host) noexcept {
    const auto rules = coop_rules::current();
    const bool sync_on = coop_rules::is_enemy_sync_active(rules);
    const bool pos_on = coop_rules::is_enemy_position_sync_active(rules);
    const bool ai_on = coop_rules::is_enemy_ai_sync_active(rules);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    const bool active = sync_on && state_relay::stats().local_attached &&
                        read_value(base + kWorldChrManGlobalRva, world) && world != 0;

    if (!active || is_host || !ai_on) release_remote_driven();
    if (!active) {
        g_host_ledger.clear();
        g_client_ledger.clear();
        g_synced_enemies.store(0);
        std::lock_guard lock(g_mutex);
        g_inbound_states.clear();
        g_inbound_damage.clear();
        g_inbound_records.clear();
        g_inbound_poses.clear();
        g_have_inbound_states = false;
        return;
    }

    if (pos_on) tick_poses(base, world, is_host);
    if (is_host) {
        tick_host(base, world, ai_on);
        return;
    }
    if (ai_on) apply_records(base, world);
    const unsigned long long now = GetTickCount64();
    if (now < g_next_tick_ms) return;
    g_next_tick_ms = now + kVitalsIntervalMs;
    tick_client(base);
}

void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size == 0) return;
    if (type == kPositionsMessageType) {
        if (size % sizeof(EnemyPose) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(EnemyPose)) {
            EnemyPose pose{};
            std::memcpy(&pose, data + offset, sizeof(pose));
            if (is_pose_finite(pose)) g_inbound_poses[pose.entity_id] = pose;
        }
        return;
    }
    if (type == kRecordsMessageType) {
        if (size % sizeof(Records) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(Records)) {
            Records records{};
            std::memcpy(&records, data + offset, sizeof(records));
            g_inbound_records[records.net_id] = records;
        }
        return;
    }
    if (type == kStatesMessageType) {
        if (size % sizeof(HostEnemyState) != 0) return;
        std::lock_guard lock(g_mutex);
        if (!g_have_inbound_states) g_inbound_states.clear();
        for (std::size_t offset = 0; offset < size; offset += sizeof(HostEnemyState)) {
            HostEnemyState state{};
            std::memcpy(&state, data + offset, sizeof(state));
            g_inbound_states[state.entity_id] = state;
        }
        g_have_inbound_states = true;
        return;
    }
    if (type == kDamageMessageType) {
        if (size % sizeof(ClientEnemyDamage) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(ClientEnemyDamage)) {
            ClientEnemyDamage msg{};
            std::memcpy(&msg, data + offset, sizeof(msg));
            auto& slot = g_inbound_damage[msg.entity_id];
            if (slot.entity_id == 0 || msg.generation != slot.generation) {
                slot = msg;
            } else {
                slot.total_hp_damage = std::max(slot.total_hp_damage, msg.total_hp_damage);
                slot.total_posture_damage =
                    std::max(slot.total_posture_damage, msg.total_posture_damage);
            }
        }
    }
}

}  // namespace sekiro106::enemy_sync
