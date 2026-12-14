#include "sekiro_1_06_bullet_sync.hpp"

#include "game_memory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>

namespace sekiro106::bullet_sync {
namespace {

// Sekiro 1.6.0.0 (SHA-256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90).
// Verified from sekiro_1_06.gpr; see SEKIRO_1_06_NETPLAY_FACTS.md.
constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;
constexpr std::uintptr_t kPlayerSlotArrayOffset = 0x48;
constexpr std::uintptr_t kPlayerSlotStride = 0x38;
constexpr std::uintptr_t kAvatarSlot = 1;
constexpr std::uintptr_t kEntityIdOffset = 0x08;

constexpr std::uintptr_t kBulletManagerGlobalRva = 0x3D84F70;
constexpr std::uintptr_t kActiveEmitterHeadOffset = 0x28;   // linked list of active SprjBulletEmitter
constexpr std::uintptr_t kEmitterIdOffset = 0x00;           // u32 unique emitter handle
constexpr std::uintptr_t kEmitterActiveOffset = 0x198;      // u8 active
constexpr std::uintptr_t kEmitterParamOffset = 0x1A0;       // embedded BulletCreateParam
constexpr std::uintptr_t kEmitterNextOffset = 0x858;        // intrusive next pointer

// Offsets inside BulletCreateParam (at emitter + 0x1A0), verified from FUN_140b079c0:
constexpr std::uintptr_t kParamField0Offset = 0x00;
constexpr std::uintptr_t kParamBulletIdOffset = 0x04;
constexpr std::uintptr_t kParamDummyPolyOffset = 0x08;
constexpr std::uintptr_t kParamOwnerEntityOffset = 0x0C;
constexpr std::uintptr_t kParamTargetEntityOffset = 0x14;
constexpr std::uintptr_t kParamField6Offset = 0x18;
constexpr std::uintptr_t kParamField7Offset = 0x1C;
constexpr std::uintptr_t kParamField6cOffset = 0x1B0;
constexpr std::uintptr_t kParamTransformOffset = 0x610;  // 96 bytes (24 floats)

constexpr std::uintptr_t kInitBulletRequestRva = 0x7D2C40;
constexpr std::array<std::uint8_t, 16> kInitBulletRequestPrologue{
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xEC, 0x20, 0x48, 0xC7, 0x01, 0xFF, 0xFF, 0xFF};

constexpr std::uintptr_t kCreateBulletRva = 0xB1AD20;
constexpr std::array<std::uint8_t, 16> kCreateBulletPrologue{
    0x40, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57,
    0x48, 0x8D, 0xAC, 0x24, 0xF0, 0xF7, 0xFF, 0xFF};

constexpr std::size_t kMaxEmitterWalk = 96;
constexpr std::size_t kMaxInboundQueue = 16;

std::mutex g_mutex;
BulletSyncModel g_model;
std::deque<BulletSpawnMsg> g_inbound;

std::atomic<std::uint64_t> g_sent{0};
std::atomic<std::uint64_t> g_received{0};
std::atomic<std::uint64_t> g_spawned{0};
std::atomic<std::uint64_t> g_failed{0};
std::atomic<std::uint64_t> g_rejected{0};
std::atomic<std::int32_t> g_last_bullet_id{-1};

bool read_player_entity_ids(std::uintptr_t base, std::uint32_t& local_id,
                            std::uint32_t& avatar_id) noexcept {
    local_id = 0;
    avatar_id = 0;
    std::uintptr_t world = 0, local = 0, slots = 0, avatar = 0;
    if (!base || !read_value(base + kWorldChrManGlobalRva, world) || !world ||
        !read_value(world + kLocalPlayerOffset, local) || !local ||
        !read_value(local + kEntityIdOffset, local_id) || local_id == 0) {
        return false;
    }
    if (read_value(world + kPlayerSlotArrayOffset, slots) && slots &&
        read_value(slots + kAvatarSlot * kPlayerSlotStride, avatar) && avatar) {
        read_value(avatar + kEntityIdOffset, avatar_id);
    }
    return true;
}

#if defined(_MSC_VER)
bool call_spawn_bullet_seh(std::uintptr_t base, std::uintptr_t bullet_mgr,
                           std::uint32_t avatar_entity_id, std::uint32_t local_entity_id,
                           const BulletSpawnMsg& msg, std::uint32_t& out_handle) noexcept {
    using InitReqFn = void (*)(void*);
    using CreateBulletFn = std::uint32_t* (*)(std::uintptr_t, std::uint32_t*, const void*);

    alignas(16) std::uint8_t req[0x100]{};
    out_handle = 0xFFFFFFFFu;
    __try {
        reinterpret_cast<InitReqFn>(base + kInitBulletRequestRva)(req);
        // Populate exact 0xB8-byte request struct verified from FUN_140b079c0 / FUN_140b1ad20:
        std::memcpy(req + 0x00, &avatar_entity_id, 4);
        std::memcpy(req + 0x04, &msg.field0, 4);
        const std::int32_t resolved_target =
            (msg.flags & kFlagTargetIsPeer) != 0 ? static_cast<std::int32_t>(local_entity_id)
                                                 : msg.target_entity_id;
        std::memcpy(req + 0x08, &resolved_target, 4);
        std::memcpy(req + 0x0C, &msg.field6, 4);
        std::memcpy(req + 0x10, &msg.bullet_param_id, 4);
        std::memcpy(req + 0x14, &msg.field7, 4);
        std::memcpy(req + 0x18, &msg.dummy_poly_id, 4);
        std::memcpy(req + 0x38, &msg.field6c, 4);
        // Leave bit 3 (0x08) clear at +0x3C so native net queue never re-broadcasts.
        std::uint32_t flags3c = 0;
        std::memcpy(req + 0x3C, &flags3c, 4);
        std::memcpy(req + 0x40, msg.transform.data(), kTransformFloatCount * sizeof(float));

        reinterpret_cast<CreateBulletFn>(base + kCreateBulletRva)(bullet_mgr, &out_handle, req);
        return out_handle != 0xFFFFFFFFu;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_handle = 0xFFFFFFFFu;
        return false;
    }
}
#endif

bool spawn_remote_bullet_native(std::uintptr_t base, std::uintptr_t bullet_mgr,
                                std::uint32_t avatar_entity_id, std::uint32_t local_entity_id,
                                const BulletSpawnMsg& msg) noexcept {
#if !defined(_MSC_VER)
    (void)base;
    (void)bullet_mgr;
    (void)avatar_entity_id;
    (void)local_entity_id;
    (void)msg;
    return false;
#else
    if (!base || !bullet_mgr || avatar_entity_id == 0) return false;
    std::array<std::uint8_t, 16> init_code{}, create_code{};
    if (!read_value(base + kInitBulletRequestRva, init_code) ||
        init_code != kInitBulletRequestPrologue ||
        !read_value(base + kCreateBulletRva, create_code) ||
        create_code != kCreateBulletPrologue) {
        return false;
    }
    std::uint32_t handle = 0xFFFFFFFFu;
    return call_spawn_bullet_seh(base, bullet_mgr, avatar_entity_id, local_entity_id, msg, handle);
#endif
}

void push_wire(const BulletSpawnMsg& msg) noexcept {
    std::array<std::uint8_t, kWireSize> wire{};
    if (!encode_bullet_spawn(msg, wire)) return;
    state_relay::StatePacket packet;
    packet.type = kMessageType;
    packet.size = static_cast<std::uint32_t>(wire.size());
    std::memcpy(packet.bytes.data(), wire.data(), wire.size());
    state_relay::push_outbound(packet);
}

}  // namespace

Stats stats() noexcept {
    return {g_sent.load(), g_received.load(), g_spawned.load(), g_failed.load(),
            g_rejected.load(), g_last_bullet_id.load()};
}

void reset() noexcept {
    std::lock_guard lock(g_mutex);
    g_model.reset();
    g_inbound.clear();
}

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    BulletSpawnMsg msg{};
    if (!decode_bullet_spawn(data, size, msg)) {
        g_rejected.fetch_add(1);
        return;
    }
    std::lock_guard lock(g_mutex);
    if (g_inbound.size() >= kMaxInboundQueue) g_inbound.pop_front();
    g_inbound.push_back(msg);
    g_received.fetch_add(1);
}

void tick(bool active, bool enabled) noexcept {
    if (!active || !enabled) {
        std::lock_guard lock(g_mutex);
        g_inbound.clear();
        return;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uint32_t local_id = 0, avatar_id = 0;
    std::uintptr_t bullet_mgr = 0;
    if (!read_player_entity_ids(base, local_id, avatar_id) ||
        !read_value(base + kBulletManagerGlobalRva, bullet_mgr) || !bullet_mgr) {
        return;
    }

    // 1. Walk active SprjBulletEmitter list and emit newly spawned local-player projectiles.
    std::uintptr_t emitter = 0;
    if (read_value(bullet_mgr + kActiveEmitterHeadOffset, emitter)) {
        std::lock_guard lock(g_mutex);
        g_model.begin_frame();
        for (std::size_t step = 0; emitter != 0 && step < kMaxEmitterWalk; ++step) {
            std::uint32_t emitter_id = 0, owner_id = 0;
            std::uint8_t is_active = 0;
            std::uintptr_t next = 0;
            if (!read_value(emitter + kEmitterIdOffset, emitter_id) ||
                !read_value(emitter + kEmitterActiveOffset, is_active) ||
                !read_value(emitter + kEmitterNextOffset, next)) {
                break;
            }
            const std::uintptr_t param = emitter + kEmitterParamOffset;
            const bool have_owner = read_value(param + kParamOwnerEntityOffset, owner_id);
            const bool is_local = is_active != 0 && have_owner && owner_id == local_id;
            if (g_model.observe_active_emitter(emitter_id, is_local)) {
                BulletSpawnMsg msg{};
                if (read_value(param + kParamBulletIdOffset, msg.bullet_param_id) &&
                    read_value(param + kParamField0Offset, msg.field0) &&
                    read_value(param + kParamDummyPolyOffset, msg.dummy_poly_id) &&
                    read_value(param + kParamTargetEntityOffset, msg.target_entity_id) &&
                    read_value(param + kParamField6Offset, msg.field6) &&
                    read_value(param + kParamField7Offset, msg.field7) &&
                    read_value(param + kParamField6cOffset, msg.field6c) &&
                    read_value(param + kParamTransformOffset, msg.transform)) {
                    if (avatar_id != 0 &&
                        msg.target_entity_id == static_cast<std::int32_t>(avatar_id)) {
                        msg.flags |= kFlagTargetIsPeer;
                        msg.target_entity_id = -1;
                    }
                    if (is_valid_bullet_spawn(msg)) {
                        push_wire(msg);
                        g_sent.fetch_add(1);
                        g_last_bullet_id.store(msg.bullet_param_id);
                    }
                }
            }
            emitter = next;
        }
        g_model.end_frame();
    }

    // 2. Spawn queued inbound peer projectiles owned by created_player (avatar_id).
    if (avatar_id == 0) return;
    std::deque<BulletSpawnMsg> pending;
    {
        std::lock_guard lock(g_mutex);
        pending.swap(g_inbound);
    }
    const auto now = GetTickCount64();
    for (const auto& msg : pending) {
        bool allowed = false;
        {
            std::lock_guard lock(g_mutex);
            allowed = g_model.allow_inbound_spawn(now);
        }
        if (!allowed) {
            g_rejected.fetch_add(1);
            continue;
        }
        if (spawn_remote_bullet_native(base, bullet_mgr, avatar_id, local_id, msg)) {
            g_spawned.fetch_add(1);
            g_last_bullet_id.store(msg.bullet_param_id);
        } else {
            g_failed.fetch_add(1);
        }
    }
}

}  // namespace sekiro106::bullet_sync
