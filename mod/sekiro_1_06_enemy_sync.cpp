#include "sekiro_1_06_enemy_sync.hpp"
#include "gameplay_link.hpp"

#include "coop_rules.hpp"
#include "enemy_sync_model.hpp"
#include "sekiro_1_06_enemy_handover.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "world_state.hpp"

#include "game_memory.hpp"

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
constexpr std::uintptr_t kTeamTypeOffset = 0x74;            // in ChrIns (NETPLAY_FACTS 4f)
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
    std::uint32_t entity_id, generation;
    std::uint16_t net_id;
    std::uint8_t position[kPositionRecordSize];
    std::uint8_t action[kActionRecordSize];
    std::uint8_t move[kMoveRecordSize];
};
#pragma pack(pop)
constexpr std::size_t kMaxPayloadBytes = mod_messages::GameplayLink::kPayloadLimit;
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
struct RemoteControl {
    std::uintptr_t manipulator;
    std::uint32_t entity_id;
    unsigned long long expires;
};
std::unordered_map<std::uintptr_t, RemoteControl> g_remote_driven;
constexpr auto kRecordExpiryMs = 7 * kRecordsIntervalMs;
std::unordered_map<std::uint32_t, HostEnemyLedgerEntry> g_host_ledger;
std::unordered_map<std::uint32_t, ClientEnemyLedgerEntry> g_client_ledger;
world_sync::Snapshot g_campaign;
bool g_use_campaign = false;

// Live telemetry (read from HUD/diagnostics on any thread):
std::atomic<std::uint32_t> g_synced_enemies{0};
std::atomic<std::uint64_t> g_client_damage_applied{0};
std::atomic<std::uint64_t> g_deaths_synced{0};
std::atomic<std::uint64_t> g_poses_blended{0};
std::atomic<std::uint64_t> g_poses_snapped{0};
std::atomic<bool> g_idol_rest_detected{false};

bool client_actor_matches(std::uintptr_t chr, std::uint32_t id, std::uint32_t generation) noexcept {
    const auto entry = g_client_ledger.find(id);
    std::uint16_t net_id = UINT16_MAX;
    std::int32_t team{};
    return entry != g_client_ledger.end() && read_value(chr + kNetIdOffset, net_id) &&
           read_value(chr + kTeamTypeOffset, team) &&
           can_drive_actor(entry->second, chr, generation, net_id, team);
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

// Exact Sekiro 1.6.0.0, SHA-256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90,
// compiler unknown (dist_win64_vc2015). See NETPLAY_FACTS §4h and the
// same two contiguous pairs in avatar_vitals and the live diagnostics.
bool read_enemy(std::uintptr_t chr, std::uintptr_t data, HostEnemyState& sample) noexcept {
    struct Bar { std::int32_t value, maximum; };
    Bar hp{}, posture{};
    std::int32_t team = 0;
    if (!data || !read_value(chr + kEntityIdOffset, sample.entity_id) ||
        !read_value(chr + kNetIdOffset, sample.net_id) ||
        !read_value(chr + kTeamTypeOffset, team) || !is_combatant_team(team) ||
        !read_value(data + kHpOffset, hp) || !read_value(data + kPostureOffset, posture))
        return false;
    sample.team = static_cast<std::uint16_t>(team);
    sample.max_hp = hp.maximum;
    sample.max_posture = posture.maximum;
    sample.hp = std::max(0, hp.value);
    sample.posture = std::max(0, posture.value);
    return is_valid_state(sample);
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
    return is_valid_pose(out);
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
    if (!is_enemy_alive(chr)) return PoseAction::none;
    EnemyPose current{};
    if (!read_pose(chr, host_pose.entity_id, current)) return PoseAction::none;
    current.generation = host_pose.generation;
    EnemyPose corrected{};
    const PoseAction action = compute_pose_correction(current, host_pose, corrected);
    if (action == PoseAction::none) return PoseAction::none;

    std::uintptr_t modules = 0, physics = 0;
    if (!read_value(chr + kModulesOffset, modules) || modules == 0 ||
        !read_value(modules + kPhysicsModuleOffset, physics) || physics == 0) {
        return PoseAction::none;
    }
    if (corrected.x != current.x || corrected.y != current.y || corrected.z != current.z) {
        const float xyz[3] = {corrected.x, corrected.y, corrected.z};
        if (!write_bytes(physics + kPhysicsPositionOffset, xyz, sizeof(xyz))) return PoseAction::none;
    }
    if (corrected.yaw != current.yaw && !write_value(physics + kPhysicsYawOffset, corrected.yaw)) {
        return PoseAction::none;
    }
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

void release_remote_driven(bool all) noexcept {
    if (g_remote_driven.empty()) return;
    const auto now = GetTickCount64();
    if (!all && std::none_of(g_remote_driven.begin(), g_remote_driven.end(),
                            [now](const auto& entry) { return entry.second.expires <= now; })) return;
    const std::vector<std::uintptr_t> loaded = list_characters();
    std::erase_if(g_remote_driven, [&](const auto& entry) {
        const auto& [chr, control] = entry;
        if (!all && now < control.expires) return false;
        std::uintptr_t local_ai = 0, active = 0;
        std::uint32_t entity_id = 0;
        if (std::find(loaded.begin(), loaded.end(), chr) == loaded.end() ||
            !read_value(chr + kEntityIdOffset, entity_id) || entity_id != control.entity_id ||
            !read_value(chr + kManipulatorOffset, active) || active != control.manipulator)
            return true;
        return read_value(chr + kComManipulatorOffset, local_ai) && local_ai &&
               handover_enemy(chr, false);
    });
}

std::unordered_map<std::uint32_t, std::uintptr_t> enemies_by_id(std::uintptr_t base) noexcept {
    std::unordered_map<std::uint32_t, std::uintptr_t> result;
    for (const std::uintptr_t chr : list_characters()) {
        std::uintptr_t vtable = 0;
        std::uint32_t entity_id = 0;
        std::uint16_t net_id = UINT16_MAX;
        std::int32_t team = 0;
        if (read_value(chr, vtable) && vtable && vtable != base + kPlayerInsVtableRva &&
            read_value(chr + kTeamTypeOffset, team) && is_combatant_team(team) &&
            read_value(chr + kNetIdOffset, net_id) && net_id != UINT16_MAX &&
            (!g_use_campaign || g_campaign.can_share_enemy(net_id)) &&
            read_value(chr + kEntityIdOffset, entity_id) && entity_id && entity_id != UINT32_MAX) {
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
    for_each_enemy_near_players(world, enemies, [&](std::uint32_t id, std::uintptr_t chr) {
        const auto entry = g_host_ledger.find(id);
        if (entry == g_host_ledger.end() || entry->second.actor != chr || entry->second.was_dead) return;
        Records record{};
        record.entity_id = id;
        record.generation = entry->second.generation;
        StoreSlot slot;
        if (read_value(chr + kNetIdOffset, record.net_id) && record.net_id == entry->second.net_id &&
            store_slot(world, record.net_id, slot) &&
            read_bytes(slot.position, record.position, kPositionRecordSize) &&
            read_bytes(slot.action, record.action, kActionRecordSize) &&
            read_bytes(slot.move, record.move, kMoveRecordSize) &&
            is_valid_netai_record(record.position, kPositionRecordSize, record.action,
                                  kActionRecordSize)) {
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
    for (const auto& [id, chr] : enemies_by_id(base)) {
        std::uintptr_t remote_ai = 0, active = 0;
        std::uint16_t net_id = 0xFFFF;
        if (!read_value(chr + kNetIdOffset, net_id)) {
            continue;
        }
        const auto found = records.find(net_id);
        StoreSlot slot;
        std::uint16_t flags = 0;
        if (found == records.end() || found->second.entity_id != id ||
            !client_actor_matches(chr, id, found->second.generation) || !is_enemy_alive(chr) ||
            !is_valid_netai_record(found->second.position, kPositionRecordSize,
                                   found->second.action, kActionRecordSize) ||
            !store_slot(world, net_id, slot) ||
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
        if (handover_enemy(chr, true) && (active != remote_ai || g_remote_driven.contains(chr))) {
            g_remote_driven[chr] = {remote_ai, id, GetTickCount64() + kRecordExpiryMs};
        }
    }
}

void tick_host(std::uintptr_t base, std::uintptr_t world, bool ai_sync) noexcept {
    const unsigned long long now = GetTickCount64();
    if (now < g_next_tick_ms && (!ai_sync || now < g_next_records_ms)) return;
    const auto enemies = enemies_by_id(base);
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

    std::vector<HostEnemyState> states;
    std::uint32_t respawned_this_tick = 0;
    for_each_enemy_near_players(world, enemies, [&](std::uint32_t entity_id, std::uintptr_t chr) {
        const std::uintptr_t data = data_module(chr);
        HostEnemyState sample{};
        if (read_enemy(chr, data, sample) && sample.entity_id == entity_id) {
            auto [entry, first_seen] = g_host_ledger.try_emplace(entity_id);
            auto& ledger = entry->second;
            const bool was_dead_before = !first_seen && ledger.was_dead;
            observe_host_actor(ledger, chr, sample);
            if (was_dead_before && !ledger.was_dead && sample.hp > 0) {
                ++respawned_this_tick;
            }
            const auto hit = inbound_damage.find(entity_id);
            if (!first_seen && sample.hp > 0 && hit != inbound_damage.end()) {
                // Acknowledge each field only after its write succeeded. Otherwise the next
                // cumulative report must retry that field without applying the other twice.
                auto pending = ledger;
                const auto delta = consume_client_damage(pending, hit->second);
                if (delta.hp_delta > 0) {
                    const auto remaining = std::max(0, sample.hp - delta.hp_delta);
                    if (write_value(data + kHpOffset, remaining)) {
                        ledger.applied_hp_damage = pending.applied_hp_damage;
                        sample.hp = remaining;
                        g_client_damage_applied.fetch_add(1);
                        if (sample.hp == 0) {
                            observe_host_vitals(ledger, sample.hp);
                            g_deaths_synced.fetch_add(1);
                        }
                    }
                }
                if (sample.hp > 0 && delta.posture_delta > 0) {
                    const auto remaining = std::max(0, sample.posture - delta.posture_delta);
                    if (remaining == sample.posture || write_value(data + kPostureOffset, remaining)) {
                        ledger.applied_posture_damage = pending.applied_posture_damage;
                        sample.posture = remaining;
                    }
                }
            }
            sample.ack_hp_damage = ledger.applied_hp_damage;
            sample.ack_posture_damage = ledger.applied_posture_damage;
            sample.generation = ledger.generation;
            states.push_back(sample);
        }
    });
    if (respawned_this_tick >= 2) {
        g_idol_rest_detected.store(true, std::memory_order_release);
    }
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
        HostEnemyState local{};
        if (!data || !read_enemy(found->second, data, local) ||
            local.entity_id != entity_id || local.team != host.team || local.net_id != host.net_id ||
            (local.max_posture > 0) != (host.max_posture > 0)) {
            continue;
        }
        auto& ledger = g_client_ledger[entity_id];
        if (ledger.initialized && is_stale_state(ledger, host)) continue;
        if (ledger.actor != found->second || ledger.net_id != local.net_id || ledger.team != local.team) {
            ledger = {};
            ledger.actor = found->second;
            ledger.net_id = local.net_id;
            ledger.team = local.team;
        }
        const auto current_hp = scale_vital(local.hp, local.max_hp, host.max_hp);
        const auto current_posture = scale_vital(local.posture, local.max_posture, host.max_posture);
        const ClientReconcileResult reconciled =
            reconcile_client_enemy(ledger, host, current_hp, current_posture);
        const auto hp = scale_vital(reconciled.target_hp, host.max_hp, local.max_hp);
        const auto posture = scale_vital(reconciled.target_posture, host.max_posture, local.max_posture);
        const bool hp_ok = local.hp == hp || write_value(data + kHpOffset, hp);
        const bool posture_ok = local.posture == posture || write_value(data + kPostureOffset, posture);
        // A failed correction must not be interpreted as a fresh hit next tick.
        if (!hp_ok) ledger.last_written_hp = std::max(0, current_hp);
        if (!posture_ok) ledger.last_written_posture = std::max(0, current_posture);
        if (hp_ok && posture_ok) ++synced;
        if (hp_ok && current_hp > 0 && reconciled.death_latched) {
            g_deaths_synced.fetch_add(1);
        }
        if (reconciled.send_damage) outbound_damage.push_back(reconciled.outbound_damage);
    }
    g_synced_enemies.store(synced);
    send_chunked(kDamageMessageType, outbound_damage, kMaxClientDamagesPerPacket);
}

void tick_poses(std::uintptr_t base, std::uintptr_t world, bool is_host) noexcept {
    if (is_host) {
        const auto now = GetTickCount64();
        if (now < g_next_poses_ms) return;
        g_next_poses_ms = now + kPosesIntervalMs;
        const auto enemies = enemies_by_id(base);
        std::vector<EnemyPose> poses;
        for_each_enemy_near_players(world, enemies, [&](std::uint32_t id, std::uintptr_t chr) {
            const auto entry = g_host_ledger.find(id);
            if (entry == g_host_ledger.end() || entry->second.actor != chr ||
                entry->second.was_dead || !is_enemy_alive(chr)) return;
            EnemyPose pose{};
            if (read_pose(chr, id, pose)) {
                pose.generation = entry->second.generation;
                poses.push_back(pose);
            }
        });
        send_chunked(kPositionsMessageType, poses, kMaxPosesPerPacket);
    } else {
        std::unordered_map<std::uint32_t, EnemyPose> poses;
        {
            std::lock_guard lock(g_mutex);
            poses.swap(g_inbound_poses);
        }
        if (poses.empty()) return;
        const auto enemies = enemies_by_id(base);
        for (const auto& [id, pose] : poses) {
            const auto found = enemies.find(id);
            if (found != enemies.end() && client_actor_matches(found->second, id, pose.generation))
                apply_pose(found->second, pose);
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

void tick(bool is_host, const world_sync::Snapshot& campaign) noexcept {
    const auto rules = coop_rules::current();
    const bool sync_on = coop_rules::is_enemy_sync_active(rules);
    const bool pos_on = coop_rules::is_enemy_position_sync_active(rules);
    const bool ai_on = coop_rules::is_enemy_ai_sync_active(rules);

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0;
    const auto relay = state_relay::stats();
    g_use_campaign = rules.mode == GameMode::coop;
    const bool scene_changed = g_use_campaign && campaign.local_valid &&
        (campaign.local.active != g_campaign.local.active ||
         campaign.local.phases != g_campaign.local.phases);
    g_campaign = campaign;
    const bool aligned = !g_use_campaign || campaign.same_encounter();
    if (scene_changed && is_host) {
        // A new bar can belong to the same actor without an observed zero HP frame.
        // Invalidate reports still in flight before allowing the new scene to run.
        for (auto& pair : g_host_ledger) {
            auto& ledger = pair.second;
            const auto generation = ledger.generation + 1;
            ledger = {};
            ledger.generation = generation;
        }
    }
    const bool active = sync_on && aligned && !scene_changed &&
                        relay.local_attached && relay.remote_attached &&
                        read_value(base + kWorldChrManGlobalRva, world) && world != 0;

    release_remote_driven(!active || is_host || !ai_on);
    if (!active) {
        // A zone reload may briefly remove the avatar without ending the session. Do not
        // acknowledge the same client's cumulative damage all over again on its return.
        if (!relay.local_attached || !is_host) g_host_ledger.clear();
        g_client_ledger.clear();
        g_next_tick_ms = g_next_poses_ms = g_next_records_ms = 0;
        g_synced_enemies.store(0);
        std::lock_guard lock(g_mutex);
        g_inbound_states.clear();
        g_inbound_damage.clear();
        g_inbound_records.clear();
        g_inbound_poses.clear();
        g_have_inbound_states = false;
        return;
    }

    if (!is_host && (!pos_on || !ai_on)) {
        std::lock_guard lock(g_mutex);
        if (!pos_on) g_inbound_poses.clear();
        if (!ai_on) g_inbound_records.clear();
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

bool consume_idol_rest_detected() noexcept {
    return g_idol_rest_detected.exchange(false, std::memory_order_acq_rel);
}

void notify_idol_rest() noexcept {
    release_remote_driven(true);
    g_client_ledger.clear();
    std::lock_guard lock(g_mutex);
    g_inbound_states.clear();
    g_inbound_poses.clear();
    g_inbound_records.clear();
    g_have_inbound_states = false;
}

void receive(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size == 0 || size > kMaxPayloadBytes) return;
    if (type == kPositionsMessageType) {
        if (size % sizeof(EnemyPose) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(EnemyPose)) {
            EnemyPose pose{};
            std::memcpy(&pose, data + offset, sizeof(pose));
            if (!is_valid_pose(pose)) continue;
            auto& newest = g_inbound_poses[pose.entity_id];
            if (pose.generation >= newest.generation) newest = pose;
        }
        return;
    }
    if (type == kRecordsMessageType) {
        if (size % sizeof(Records) != 0) return;
        std::lock_guard lock(g_mutex);
        for (std::size_t offset = 0; offset < size; offset += sizeof(Records)) {
            Records records{};
            std::memcpy(&records, data + offset, sizeof(records));
            if (!records.entity_id || records.entity_id == UINT32_MAX || records.net_id == UINT16_MAX)
                continue;
            auto& newest = g_inbound_records[records.net_id];
            if (records.generation >= newest.generation) newest = records;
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
            if (!is_valid_state(state)) continue;
            auto [it, inserted] = g_inbound_states.try_emplace(state.entity_id, state);
            if (!inserted && !is_stale_state(it->second, state) &&
                (state.generation != it->second.generation || it->second.hp > 0)) {
                it->second = state;
            }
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
            if (!msg.entity_id || msg.entity_id == UINT32_MAX) continue;
            auto [it, inserted] = g_inbound_damage.try_emplace(msg.entity_id, msg);
            if (inserted) continue;
            auto& slot = it->second;
            if (msg.generation > slot.generation) {
                slot = msg;
            } else if (msg.generation == slot.generation) {
                slot.total_hp_damage = std::max(slot.total_hp_damage, msg.total_hp_damage);
                slot.total_posture_damage =
                    std::max(slot.total_posture_damage, msg.total_posture_damage);
            }
        }
    }
}

}  // namespace sekiro106::enemy_sync
