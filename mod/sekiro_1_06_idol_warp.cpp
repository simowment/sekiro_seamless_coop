#include "sekiro_1_06_idol_warp.hpp"

#include "coop_partner.hpp"
#include "game_memory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace sekiro106::idol_warp {
namespace {

// Sekiro 1.6.0.0 (SHA-256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90).
// Verified from sekiro_1_06.gpr; see SEKIRO_1_06_NETPLAY_FACTS.md.
constexpr std::uintptr_t kWarpNextStageBonfireRva = 0x68E870;
constexpr std::uintptr_t kFindBonfireWarpParamRva = 0x10CC2B0;
constexpr std::uintptr_t kSetNextMapRva = 0x832BE0;
constexpr std::uintptr_t kSetSpawnPointRva = 0x832BB0;
constexpr std::uintptr_t kSetWarpBonfireRva = 0x832BC0;
constexpr std::uintptr_t kSetOverrideBonfireRva = 0x832790;
constexpr std::uintptr_t kWarpNextStageKickRva = 0x6D7070;

constexpr std::uintptr_t kSoloParamRepoGlobalRva = 0x3D978B0;
constexpr std::uintptr_t kGameManGlobalRva = 0x3D5C0D0;
constexpr std::uintptr_t kGameDataManGlobalRva = 0x3D5AAC0;
constexpr std::uintptr_t kBonfireWarpParamIndex = 0x86;

constexpr std::uintptr_t kGameManNextMapOffset = 0x14;
constexpr std::uintptr_t kGameManSpawnPointOffset = 0x1C;
constexpr std::uintptr_t kGameManWarpBonfireOffset = 0x20;
constexpr std::uintptr_t kGameManLastBonfireOffset = 0xB4C;
constexpr std::uintptr_t kGameManOverrideBonfireOffset = 0xB50;

constexpr std::array<std::uint8_t, 16> kBonfireWarpPrologue{
    0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0xC7,
    0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF, 0x48};
constexpr std::array<std::uint8_t, 16> kSetNextMapPrologue{
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x83, 0x39,
    0xFF, 0x48, 0x8B, 0xD9, 0x74, 0x59, 0xE8, 0xBD};
constexpr std::array<std::uint8_t, 16> kSetWarpBonfirePrologue{
    0x48, 0x8B, 0x05, 0x09, 0x95, 0x52, 0x03, 0x89,
    0x48, 0x20, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr std::array<std::uint8_t, 16> kSetSpawnPointPrologue{
    0x48, 0x8B, 0x05, 0x19, 0x95, 0x52, 0x03, 0x89,
    0x48, 0x1C, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr std::array<std::uint8_t, 16> kSetOverrideBonfirePrologue{
    0x48, 0x8B, 0x05, 0x39, 0x99, 0x52, 0x03, 0x89,
    0x88, 0x50, 0x0B, 0x00, 0x00, 0xC3, 0xCC, 0xCC};
constexpr std::array<std::uint8_t, 16> kWarpKickPrologue{
    0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83,
    0xEC, 0x20, 0xB1, 0x01, 0xE8, 0x5F, 0xBE, 0x15};

std::mutex g_mutex;
IdolWarpModel g_model;
std::atomic<bool> g_manual_follow_requested{false};
std::atomic<std::uint64_t> g_warps_sent{0};
std::atomic<std::uint64_t> g_warps_received{0};
std::atomic<std::uint64_t> g_warps_executed{0};
std::atomic<std::uint64_t> g_warp_failures{0};
std::atomic<bool> g_pending_follow{false};
std::atomic<std::uint32_t> g_pending_map{0};
std::atomic<std::uint32_t> g_pending_bonfire{0};

#if defined(_MSC_VER)
bool call_find_bonfire_param_seh(std::uintptr_t fn_addr, std::uint32_t row_id,
                                 std::uintptr_t& out_row) noexcept {
    using FindFn = void (*)(std::uintptr_t*, std::uint32_t);
    out_row = 0;
    __try {
        reinterpret_cast<FindFn>(fn_addr)(&out_row, row_id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_row = 0;
        return false;
    }
}

bool call_warp_bonfire_seh(std::uintptr_t fn_addr, std::int32_t entity_id,
                           std::uint32_t row_id) noexcept {
    using WarpFn = void (*)(std::uintptr_t, std::int32_t, std::uint32_t);
    __try {
        reinterpret_cast<WarpFn>(fn_addr)(0, entity_id, row_id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_direct_warp_seh(std::uintptr_t base, const HostIdolWarp& warp) noexcept {
    using SetMapFn = void (*)(const std::uint32_t*);
    using SetU32Fn = void (*)(std::uint32_t);
    using KickFn = std::uint64_t (*)();
    __try {
        std::uint32_t map_copy = warp.map_id;
        reinterpret_cast<SetMapFn>(base + kSetNextMapRva)(&map_copy);
        if (warp.spawn_entity_id != 0) {
            reinterpret_cast<SetU32Fn>(base + kSetSpawnPointRva)(warp.spawn_entity_id);
            reinterpret_cast<SetU32Fn>(base + kSetOverrideBonfireRva)(warp.bonfire_entity_id);
        } else {
            reinterpret_cast<SetU32Fn>(base + kSetWarpBonfireRva)(warp.bonfire_entity_id);
        }
        reinterpret_cast<KickFn>(base + kWarpNextStageKickRva)();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
#endif

bool execute_host_warp_native(std::uintptr_t base, const HostIdolWarp& warp) noexcept {
#if !defined(_MSC_VER)
    (void)base;
    (void)warp;
    return false;
#else
    if (!base || !is_valid_host_warp(warp)) return false;
    std::array<std::uint8_t, 16> map_code{}, bonfire_code{}, spawn_code{}, ovr_code{}, kick_code{};
    std::uintptr_t game_man = 0, game_data = 0;
    if (!read_value(base + kSetNextMapRva, map_code) || map_code != kSetNextMapPrologue ||
        !read_value(base + kSetWarpBonfireRva, bonfire_code) ||
        bonfire_code != kSetWarpBonfirePrologue ||
        !read_value(base + kSetSpawnPointRva, spawn_code) ||
        spawn_code != kSetSpawnPointPrologue ||
        !read_value(base + kSetOverrideBonfireRva, ovr_code) ||
        ovr_code != kSetOverrideBonfirePrologue ||
        !read_value(base + kWarpNextStageKickRva, kick_code) || kick_code != kWarpKickPrologue ||
        !read_value(base + kGameManGlobalRva, game_man) || !game_man ||
        !read_value(base + kGameDataManGlobalRva, game_data) || !game_data) {
        return false;
    }
    return call_direct_warp_seh(base, warp);
#endif
}

void push_wire(const HostIdolWarp& msg) noexcept {
    std::array<std::uint8_t, kWireSize> wire{};
    if (!encode_host_idol_warp(msg, wire)) return;
    state_relay::StatePacket packet;
    packet.type = kMessageType;
    packet.size = static_cast<std::uint32_t>(wire.size());
    std::memcpy(packet.bytes.data(), wire.data(), wire.size());
    state_relay::push_outbound(packet);
}

void sync_pending_atomics() noexcept {
    const auto p = g_model.pending_warp();
    g_pending_follow.store(p.has_value());
    g_pending_map.store(p ? p->map_id : 0u);
    g_pending_bonfire.store(p ? p->bonfire_entity_id : 0u);
}

}  // namespace

Stats stats() noexcept {
    return {g_warps_sent.load(), g_warps_received.load(), g_warps_executed.load(),
            g_warp_failures.load(), g_pending_follow.load(), g_pending_map.load(),
            g_pending_bonfire.load()};
}

void request_follow_now() noexcept { g_manual_follow_requested.store(true); }

void reset_session() noexcept {
    std::lock_guard lock(g_mutex);
    g_model.reset_session();
    g_manual_follow_requested.store(false);
    sync_pending_atomics();
}

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    HostIdolWarp msg{};
    if (!decode_host_idol_warp(data, size, msg)) return;
    bool accepted = false;
    {
        std::lock_guard lock(g_mutex);
        accepted = g_model.receive_host_warp(msg);
        sync_pending_atomics();
    }
    if (accepted) {
        g_warps_received.fetch_add(1);
    }
}

void tick(bool connected, bool coop_mode, bool is_host, bool auto_follow, bool in_world,
          bool cutscene) noexcept {
    if (!connected || !coop_mode) return;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto now = GetTickCount64();

    if (is_host) {
        std::uintptr_t game_man = 0;
        if (base && read_value(base + kGameManGlobalRva, game_man) && game_man) {
            HostWarpObservation obs{};
            read_value(game_man + kGameManNextMapOffset, obs.next_map_id);
            read_value(game_man + kGameManSpawnPointOffset, obs.spawn_entity_id);
            read_value(game_man + kGameManWarpBonfireOffset, obs.warp_bonfire_id);
            read_value(game_man + kGameManLastBonfireOffset, obs.last_bonfire_id);
            read_value(game_man + kGameManOverrideBonfireOffset, obs.override_bonfire_id);
            std::optional<HostIdolWarp> fresh;
            {
                std::lock_guard lock(g_mutex);
                fresh = g_model.observe_host(obs, now);
            }
            if (fresh) {
                g_warps_sent.fetch_add(1);
                push_wire(*fresh);
            }
        }
        std::optional<HostIdolWarp> rebroadcast;
        {
            std::lock_guard lock(g_mutex);
            rebroadcast = g_model.poll_host_rebroadcast(now);
        }
        if (rebroadcast) push_wire(*rebroadcast);
        return;
    }

    // Client: execute follow warp when auto_follow is ON or user pressed [F8] / menu button.
    const bool manual = g_manual_follow_requested.exchange(false);
    std::optional<HostIdolWarp> due;
    {
        std::lock_guard lock(g_mutex);
        due = g_model.consume_client_warp(in_world, cutscene, auto_follow, manual, now);
        sync_pending_atomics();
    }
    if (due) {
        if (execute_host_warp_native(base, *due)) {
            g_warps_executed.fetch_add(1);
            coop_partner::post_event("Following host to Sculptor's Idol...");
        } else {
            g_warp_failures.fetch_add(1);
        }
    }
}

bool execute_debug_warp_spec(const char* spec) noexcept {
#if !defined(_MSC_VER)
    (void)spec;
    return false;
#else
    if (!spec || spec[0] == '\0') return false;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::array<std::uint8_t, 16> warp_code{}, find_code{};
    std::uintptr_t param_repo = 0, game_man = 0, game_data = 0;
    if (!base || !read_value(base + kWarpNextStageBonfireRva, warp_code) ||
        warp_code != kBonfireWarpPrologue ||
        !read_value(base + kFindBonfireWarpParamRva, find_code) ||
        find_code != kBonfireWarpPrologue ||
        !read_value(base + kSoloParamRepoGlobalRva, param_repo) || !param_repo ||
        !read_value(base + kGameManGlobalRva, game_man) || !game_man ||
        !read_value(base + kGameDataManGlobalRva, game_data) || !game_data) {
        return false;
    }

    unsigned int direct_bonfire_id = 0;
    if (sscanf_s(spec, "bonfire:%u", &direct_bonfire_id) == 1 && direct_bonfire_id >= 1000000u) {
        return call_warp_bonfire_seh(base + kWarpNextStageBonfireRva,
                                     static_cast<std::int32_t>(direct_bonfire_id), 0xFFFFFFFFu);
    }

    std::uint32_t target_row_id = 0;
    unsigned int want_map = 0, want_block = 0, want_nth = 0;
    const bool by_map = (sscanf_s(spec, "m%u_%u:%u", &want_map, &want_block, &want_nth) == 3);
    const std::uint32_t want_map_id = want_map * 1000000u + want_block * 10000u;

    if (by_map) {
        std::uint32_t table_count = 0;
        std::uintptr_t res_cap = 0, holder = 0, hdr = 0;
        std::uint16_t row_count = 0;
        std::int32_t neg10 = 0;
        if (read_value(param_repo + 0x70 + kBonfireWarpParamIndex * 0x48, table_count) &&
            table_count > 0 &&
            read_value(param_repo + 0x78 + kBonfireWarpParamIndex * 0x48, res_cap) && res_cap &&
            read_value(res_cap + 0x70, holder) && holder && read_value(holder + 0x70, hdr) &&
            hdr && read_value(hdr + 10, row_count) && row_count > 0 && row_count <= 2048 &&
            read_value(hdr - 0x10, neg10) && neg10 >= 0 && neg10 <= 0x200000) {
            const std::uintptr_t id_table =
                hdr + (static_cast<std::uintptr_t>(neg10 + 0xF) & ~std::uintptr_t{0xF});
            unsigned int matched = 0;
            for (std::uint16_t i = 0; i < row_count; ++i) {
                std::uint32_t row_id = 0;
                if (!read_value(id_table + static_cast<std::uintptr_t>(i) * 8, row_id)) break;
                std::uintptr_t row_ptr = 0;
                if (!call_find_bonfire_param_seh(base + kFindBonfireWarpParamRva, row_id,
                                                 row_ptr) ||
                    !row_ptr) {
                    continue;
                }
                std::uint32_t map_id = 0;
                if (read_value(row_ptr + 4, map_id) && map_id == want_map_id) {
                    if (matched == want_nth) {
                        target_row_id = row_id;
                        break;
                    }
                    ++matched;
                }
            }
        }
    } else {
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(spec, &end, 10);
        if (end && *end == '\0' && parsed > 0) target_row_id = static_cast<std::uint32_t>(parsed);
    }
    if (target_row_id == 0) return false;

    std::uintptr_t verify_row = 0;
    std::uint32_t verify_map = 0, verify_bonfire = 0;
    if (!call_find_bonfire_param_seh(base + kFindBonfireWarpParamRva, target_row_id, verify_row) ||
        !verify_row || !read_value(verify_row + 4, verify_map) ||
        !read_value(verify_row + 8, verify_bonfire) || verify_map == 0 || verify_bonfire == 0) {
        return false;
    }
    return call_warp_bonfire_seh(base + kWarpNextStageBonfireRva, 0, target_row_id);
#endif
}

}  // namespace sekiro106::idol_warp
