#include "coop_partner.hpp"

#include "sekiro_1_06_avatar_vitals.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <deque>
#include <mutex>

namespace sekiro106::coop_partner {
namespace {

// Exact-build facts: sekiro.exe 1.6.0.0, SHA-256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
// Provenance: SEKIRO_1_06_NETPLAY_FACTS.md section 4d-4e (PlayerIns::SetTransform).
constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kPlayerInsVtableRva = 0x2A2B338;
constexpr std::uintptr_t kSetTransformRva = 0xA2C040;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;
constexpr std::uintptr_t kModulesOffset = 0x1FF8;
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;
constexpr std::uintptr_t kPhysicsYawOffset = 0x74;
constexpr std::uintptr_t kPhysicsPositionOffset = 0x80;
constexpr std::uintptr_t kTransformCommitFlagOffset = 0x1AF5;
constexpr std::array<std::uint8_t, 16> kSetTransformPrologue = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57};

using SetTransformFn = void (*)(std::uintptr_t player, const float* position,
                                const float* rotation, std::uint8_t flag);

constexpr std::size_t kMaxEvents = 6;

std::mutex g_mutex;
PartnerHudState g_hud{};
std::deque<EventToast> g_events;
std::atomic<bool> g_connected{false};
std::atomic<bool> g_warp_requested{false};
std::atomic<std::uint8_t> g_ping_requested{0};
unsigned long long g_warp_cooldown_until_ms = 0;

// Game-thread change tracking for automatic Co-op event notifications:
bool g_last_peer_downed = false;
bool g_have_last_peer_downed = false;
bool g_peer_had_posture = false;
GameMode g_last_mode = GameMode::coop;
bool g_have_last_mode = false;

template <typename T>
bool read_value(std::uintptr_t address, T& out) noexcept {
    SIZE_T read = 0;
    return address != 0 &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &out,
                             sizeof(T), &read) != 0 &&
           read == sizeof(T);
}

bool read_local_transform(std::uintptr_t& out_local, float (&out_xyz)[3], float& out_yaw) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t world = 0, local = 0, vtable = 0, modules = 0, physics = 0;
    if (!read_value(base + kWorldChrManGlobalRva, world) || world == 0 ||
        !read_value(world + kLocalPlayerOffset, local) || local == 0 ||
        !read_value(local, vtable) || vtable != base + kPlayerInsVtableRva ||
        !read_value(local + kModulesOffset, modules) || modules == 0 ||
        !read_value(modules + kPhysicsModuleOffset, physics) || physics == 0 ||
        !read_value(physics + kPhysicsPositionOffset, out_xyz) ||
        !read_value(physics + kPhysicsYawOffset, out_yaw)) {
        return false;
    }
    out_local = local;
    return std::isfinite(out_xyz[0]) && std::isfinite(out_xyz[1]) && std::isfinite(out_xyz[2]) &&
           std::isfinite(out_yaw);
}

bool call_set_transform_guarded(std::uintptr_t fn_addr, std::uintptr_t player,
                                const float* pos4, const float* rot4) noexcept {
#if defined(_MSC_VER)
    __try {
        reinterpret_cast<SetTransformFn>(fn_addr)(player, pos4, rot4, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    (void)fn_addr;
    (void)player;
    (void)pos4;
    (void)rot4;
    return false;
#endif
}

std::string partner_display_name() {
    const std::string name = peer_name::peer_name();
    return name.empty() ? "Partner" : name;
}

void push_event_locked(const std::string& text, unsigned long long now_ms) {
    if (text.empty()) return;
    g_events.push_back({text, now_ms + kEventLifetimeMs});
    while (g_events.size() > kMaxEvents) g_events.pop_front();
}

}  // namespace

void post_event(const std::string& message) noexcept {
    const unsigned long long now = GetTickCount64();
    std::lock_guard lock(g_mutex);
    push_event_locked(message, now);
}

void set_connected(bool connected) noexcept {
    const bool previous = g_connected.exchange(connected);
    if (previous == connected) return;
    if (!connected) {
        avatar_vitals::reset_remote();
        post_event(partner_display_name() + " disconnected.");
    } else {
        post_event("Partner connected!");
    }
}

void request_warp_to_partner() noexcept { g_warp_requested.store(true); }

void request_ping(PingKind kind) noexcept {
    g_ping_requested.store(static_cast<std::uint8_t>(kind));
}

void receive_ping(const std::uint8_t* data, std::size_t size) noexcept {
    PingMessage msg{};
    if (!decode_ping(data, size, msg)) return;
    std::string text = partner_display_name() + ": " + ping_label(msg.kind);

    std::uintptr_t local = 0;
    float local_xyz[3] = {};
    float local_yaw = 0.0f;
    if (read_local_transform(local, local_xyz, local_yaw)) {
        const float peer_xyz[3] = {msg.x, msg.y, msg.z};
        const PartnerBearing bearing = compute_partner_bearing(local_xyz, local_yaw, peer_xyz);
        if (bearing.valid) {
            char suffix[64] = {};
            std::snprintf(suffix, sizeof(suffix), " (%.0fm %s)",
                          static_cast<double>(bearing.distance_m), bearing.direction);
            text += suffix;
        }
    }
    post_event(text);
}

void tick(bool active, bool can_regroup) noexcept {
    const unsigned long long now = GetTickCount64();
    const bool connected = active && g_connected.load();
    const auto rules = coop_rules::current();

    // Detect gameplay mode switches and emit a clear notification.
    if (!g_have_last_mode) {
        g_have_last_mode = true;
        g_last_mode = rules.mode;
    } else if (rules.mode != g_last_mode) {
        g_last_mode = rules.mode;
        post_event(std::string("Mode changed to ") + coop_rules::mode_label(rules.mode));
    }

    if (!connected) {
        g_peer_had_posture = false;
        g_have_last_peer_downed = false;
        g_warp_requested.store(false);
        g_ping_requested.store(0);
        std::lock_guard lock(g_mutex);
        g_hud = {};
        g_hud.warp_block = WarpBlockReason::not_connected;
        return;
    }

    const auto local_v = avatar_vitals::local_vitals();
    const auto peer_v = avatar_vitals::peer_vitals();
    if (peer_v.valid) {
        const bool downed = peer_v.is_downed();
        if (g_peer_had_posture && !downed && peer_v.max_posture > 0 && !peer_v.posture) {
            post_event(partner_display_name() + ": posture depleted");
        }
        g_peer_had_posture = !downed && peer_v.posture > 0;
        if (!g_have_last_peer_downed) {
            g_have_last_peer_downed = true;
            g_last_peer_downed = downed;
        } else if (downed != g_last_peer_downed) {
            g_last_peer_downed = downed;
            post_event(downed ? (partner_display_name() + " is down!")
                              : (partner_display_name() + " is back in the fight!"));
        }
    } else {
        g_peer_had_posture = false;
    }

    std::uintptr_t local_player = 0;
    float local_xyz[3] = {};
    float local_yaw = 0.0f;
    const bool have_local = read_local_transform(local_player, local_xyz, local_yaw);

    float peer_xyz[3] = {};
    float peer_yaw = 0.0f;
    bool have_peer = false;
    if (const auto latest = peer_position::get_latest()) {
        peer_xyz[0] = latest->position.x;
        peer_xyz[1] = latest->position.y;
        peer_xyz[2] = latest->position.z;
        peer_yaw = latest->yaw;
        have_peer = true;
    } else if (state_relay::latest_inbound_position(peer_xyz)) {
        have_peer = true;
    }

    PartnerBearing bearing{};
    if (have_local && have_peer) {
        bearing = compute_partner_bearing(local_xyz, local_yaw, peer_xyz);
    }

    const bool local_alive = local_v.is_alive();
    const bool peer_alive = peer_v.is_alive();
    WarpBlockReason warp_block = evaluate_warp_eligibility(
        rules, connected, bearing.valid, bearing.distance_m, local_alive, peer_alive, now,
        g_warp_cooldown_until_ms);
    if (warp_block == WarpBlockReason::none && !can_regroup)
        warp_block = WarpBlockReason::world_unavailable;

    // Handle requested Co-op ping (0x88).
    if (const std::uint8_t raw_ping = g_ping_requested.exchange(0);
        raw_ping >= 1U && raw_ping <= 3U && have_local) {
        const PingMessage msg{static_cast<PingKind>(raw_ping), local_xyz[0], local_xyz[1],
                              local_xyz[2]};
        std::array<std::uint8_t, kPingWireSize> wire{};
        if (encode_ping(msg, wire)) {
            state_relay::StatePacket packet;
            packet.type = kPingMessageType;
            packet.size = static_cast<std::uint32_t>(wire.size());
            std::memcpy(packet.bytes.data(), wire.data(), wire.size());
            state_relay::push_outbound(packet);
            post_event(std::string("Sent ping: ") + ping_label(msg.kind));
        }
    }

    // Handle safe Regroup / Warp to Partner on the game thread.
    if (g_warp_requested.exchange(false)) {
        if (warp_block != WarpBlockReason::none) {
            post_event(std::string("Warp unavailable: ") + warp_block_message(warp_block));
        } else {
            const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
            std::array<std::uint8_t, 16> prologue{};
            if (read_value(base + kSetTransformRva, prologue) && prologue == kSetTransformPrologue) {
                float dest_xyz[3] = {};
                compute_warp_destination(peer_xyz, peer_yaw, dest_xyz);
                alignas(16) const float pos4[4] = {dest_xyz[0], dest_xyz[1], dest_xyz[2], 1.0f};
                alignas(16) const float rot4[4] = {0.0f, peer_yaw, 0.0f, 1.0f};
                if (call_set_transform_guarded(base + kSetTransformRva, local_player, pos4, rot4)) {
                    const std::uint16_t commit = 1;
                    SIZE_T written = 0;
                    WriteProcessMemory(GetCurrentProcess(),
                                       reinterpret_cast<LPVOID>(local_player + kTransformCommitFlagOffset),
                                       &commit, sizeof(commit), &written);
                    g_warp_cooldown_until_ms = now + kWarpCooldownMs;
                    post_event("Warped to " + partner_display_name() + "!");
                } else {
                    post_event("Warp aborted safely (engine guard).");
                }
            } else {
                post_event("Warp unavailable: SetTransform guard failed.");
            }
        }
    }

    // Publish HUD snapshot.
    PartnerHudState snapshot{};
    snapshot.connected = connected;
    snapshot.has_vitals = peer_v.valid;
    snapshot.hp = peer_v.hp;
    snapshot.max_hp = peer_v.max_hp;
    snapshot.posture = peer_v.posture;
    snapshot.max_posture = peer_v.max_posture;
    snapshot.downed = peer_v.is_downed();
    snapshot.bearing = bearing;
    snapshot.warp_block = warp_block;
    {
        std::lock_guard lock(g_mutex);
        g_hud = snapshot;
    }
}

PartnerHudState hud_state() noexcept {
    std::lock_guard lock(g_mutex);
    return g_hud;
}

std::vector<std::string> active_events() noexcept {
    const unsigned long long now = GetTickCount64();
    std::lock_guard lock(g_mutex);
    while (!g_events.empty() && g_events.front().expires_ms <= now) {
        g_events.pop_front();
    }
    std::vector<std::string> out;
    out.reserve(g_events.size());
    for (const auto& entry : g_events) out.push_back(entry.text);
    return out;
}

}  // namespace sekiro106::coop_partner
