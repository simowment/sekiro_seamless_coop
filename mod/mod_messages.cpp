#include "mod_messages.hpp"
#include "coop_partner.hpp"
#include "coop_rules.hpp"
#include "coop_session_events.hpp"
#include "gameplay_link.hpp"
#include "coop/session.hpp"
#include "pvp_hits.hpp"

#include "sekiro_1_06_avatar_vitals.hpp"
#include "sekiro_1_06_bullet_sync.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_idol_warp.hpp"
#include "sekiro_1_06_item_sync.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "sekiro_1_06_world_sync.hpp"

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
#include <vector>

namespace mod_messages {
namespace {

constexpr unsigned long long kSettingsIntervalMs = 2000;

std::atomic<bool> g_is_host{true};
unsigned long long g_next_settings_ms = 0;
coop_rules::CoopSettings g_last_settings{};
bool g_host_rules_received = false;
constexpr std::size_t kBatchLimit = 128;
std::mutex g_exchange;
struct Frame {
    std::uint64_t time_ms;
    std::vector<std::byte> bytes;
};
std::deque<Frame> g_inbound, g_outbound;
std::uint64_t g_worker_session = 0, g_session_change = 0;
std::atomic<bool> g_ready{false};
std::uint64_t g_game_session = 0;
GameplayLink g_link;
sekiro106::coop_events::PlayerLifeTracker g_life_tracker;

void send(std::uint8_t type, const void* payload, std::size_t size) noexcept {
    sekiro106::state_relay::StatePacket packet;
    if (size > packet.bytes.size()) return;
    packet.type = type;
    packet.size = static_cast<std::uint32_t>(size);
    std::memcpy(packet.bytes.data(), payload, size);
    sekiro106::state_relay::push_outbound(packet);
}

}  // namespace

void set_is_host(bool is_host) noexcept { g_is_host.store(is_host); }

bool ready() noexcept { return g_ready.load(); }
const GameplayLink& gameplay_link() noexcept { return g_link; }

bool exchange(coop::CoopSession* session) {
    std::deque<Frame> outbound;
    {
        std::lock_guard lock(g_exchange);
        const auto id = session ? session->session_id() : 0;
        if (g_worker_session != id) {
            g_worker_session = id;
            ++g_session_change;
            g_inbound.clear();
            g_outbound.clear();
            g_ready.store(false);
        }
        if (!session) return false;
        outbound.swap(g_outbound);
        const auto now = GetTickCount64();
        std::vector<std::byte> bytes;
        while (session->pop_remote_native_state(bytes)) {
            if (g_inbound.size() == kBatchLimit) g_inbound.pop_front();
            g_inbound.push_back({now, std::move(bytes)});
        }
    }
    const auto now = GetTickCount64();
    for (const auto& frame : outbound) {
        if (now < frame.time_ms + sekiro106::state_relay::kPacketLifetimeMs)
            session->queue_native_state(frame.bytes);
    }
    return ready();
}

namespace {

bool dispatch(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
    if (type == sekiro106::world_sync::kMessageType) {
        if (coop_rules::current().mode == GameMode::coop)
            sekiro106::world_sync::receive(g_link.peer_area(), data, size);
        return true;
    }
    if (type == sekiro106::state_relay::kHitMessageType) {
        pvp_hits::receive(data, size);
        return true;
    }
    if (type == sekiro106::avatar_vitals::kMessageType) {
        sekiro106::avatar_vitals::receive(data, size);
        return true;
    }
    if (type == sekiro106::player_factory::kAppearanceMessageType) {
        sekiro106::player_factory::receive_appearance(data, size);
        return true;
    }
    if (type == sekiro106::enemy_sync::kStatesMessageType ||
        type == sekiro106::enemy_sync::kDamageMessageType ||
        type == sekiro106::enemy_sync::kRecordsMessageType ||
        type == sekiro106::enemy_sync::kPositionsMessageType) {
        const auto rules = coop_rules::current();
        const bool from_client = type == sekiro106::enemy_sync::kDamageMessageType;
        if (from_client != g_is_host.load() || !coop_rules::is_enemy_sync_active(rules)) return true;
        if (type == sekiro106::enemy_sync::kPositionsMessageType &&
            !coop_rules::is_enemy_position_sync_active(rules)) return true;
        if (type == sekiro106::enemy_sync::kRecordsMessageType &&
            !coop_rules::is_enemy_ai_sync_active(rules)) return true;
        sekiro106::enemy_sync::receive(type, data, size);
        return true;
    }
    if (type == sekiro106::peer_name::kMessageType) {
        sekiro106::peer_name::receive(data, size);
        return true;
    }
    if (type == sekiro106::coop_partner::kPingMessageType) {
        sekiro106::coop_partner::receive_ping(data, size);
        return true;
    }
    if (type == sekiro106::coop_events::kSessionEventMessageType) {
        sekiro106::coop_events::SessionEvent ev{};
        if (sekiro106::coop_events::decode_session_event(data, size, ev)) {
            const std::string peer = sekiro106::peer_name::peer_name();
            const std::string label = peer.empty() ? "Partner" : peer;
            sekiro106::coop_partner::post_event(
                label + " " + sekiro106::coop_events::session_event_toast(ev.kind));
            if (ev.kind == sekiro106::coop_events::SessionEventKind::idol_rest &&
                !g_is_host.load()) {
                sekiro106::enemy_sync::notify_idol_rest();
            }
        }
        return true;
    }
    if (type == sekiro106::item_sync::kMessageType ||
        type == sekiro106::idol_warp::kMessageType) {
        return true;  // Already dispatched above (cross-area capable).
    }
    if (type == sekiro106::bullet_sync::kMessageType) {
        if (coop_rules::is_projectile_sync_active(coop_rules::current())) {
            sekiro106::bullet_sync::receive(data, size);
        }
        return true;
    }
    return false;
}

void send_settings(unsigned long long now, const coop_rules::CoopSettings& rules) {
    if (now >= g_next_settings_ms || rules != g_last_settings) {
        g_last_settings = rules;
        g_next_settings_ms = now + kSettingsIntervalMs;
        std::array<std::uint8_t, coop_rules::kWireSettingsSize> wire{};
        coop_rules::encode_wire_settings(rules, wire);
        send(kSettingsType, wire.data(), wire.size());
    }
}

void clear_peer() noexcept {
    sekiro106::player_factory::set_remote_avatar_shown(false);
    sekiro106::state_relay::detach_all();
    sekiro106::enemy_sync::tick(g_is_host.load(), {});
    sekiro106::avatar_vitals::reset_remote();
    sekiro106::avatar_vitals::resend();
    sekiro106::player_factory::reset_appearance();
    sekiro106::peer_name::reset_session();
    sekiro106::world_sync::reset();
    sekiro106::bullet_sync::reset();
    g_next_settings_ms = 0;
    g_host_rules_received = false;
    g_ready.store(false);
}

}  // namespace

void tick() noexcept {
    using namespace sekiro106;
    const auto local = avatar_vitals::sample_local();
    std::deque<Frame> inbound;
    bool connected, changed;
    {
        std::lock_guard lock(g_exchange);
        inbound.swap(g_inbound);
        connected = g_worker_session != 0;
        changed = g_game_session != g_session_change;
        g_game_session = g_session_change;
    }
    const auto now = GetTickCount64();
    coop_partner::set_connected(connected);
    const bool is_host = g_is_host.load();
    const auto rules = coop_rules::current();
    // In-flight attacks and enemy snapshots belong to the previous ruleset.
    if (is_host && g_ready.load() && rules != g_last_settings) changed = true;
    if (changed) {
        g_link.restart();
        g_life_tracker.reset();
        item_sync::reset_session();
        idol_warp::reset_session();
        clear_peer();
    }
    if (!connected) {
        // The offline loopback probe also uses the relay. Do not detach it every frame.
        coop_partner::tick(false, false);
        return;
    }
    const auto scene = world_sync::in_cutscene();
    const auto area = local && scene.has_value() ? world_sync::current_area() : 0;
    const auto local_vitals_now = avatar_vitals::local_vitals();
    const auto life_event =
        g_life_tracker.observe(local, local_vitals_now.valid, local_vitals_now.hp,
                               local_vitals_now.max_hp);
    bool barrier = g_link.set_world(local, area, local_vitals_now.is_alive(),
                                    scene.value_or(false));
    std::vector<state_relay::StatePacket> received;
    if (g_link.expire_peer(now)) barrier = true;
    for (const auto& frame : inbound) {
        if (now >= frame.time_ms + state_relay::kPacketLifetimeMs) continue;
        const auto previous = g_link.peer_world();
        auto packet = g_link.receive(frame.bytes, frame.time_ms);
        if (previous != g_link.peer_world()) {
            barrier = true;
            received.clear();
        }
        if (packet) received.push_back(std::move(*packet));
    }
    if (barrier && !changed) clear_peer();
    if (g_link.ready() && !is_host) {
        for (const auto& packet : received) {
            if (packet.type != kSettingsType) continue;
            coop_rules::CoopSettings parsed{};
            if (coop_rules::decode_wire_settings(packet.bytes.data(), packet.size, parsed)) {
                coop_rules::set_current(parsed);
                g_host_rules_received = true;
            }
        }
    }
    const auto effective_rules = coop_rules::current();
    // Cross-area session messages (0x8B shared items, 0x8C host Idol travel) are always
    // dispatched while connected so items and warps are never lost across map loads.
    for (const auto& packet : received) {
        if (packet.type == item_sync::kMessageType) {
            if (coop_rules::is_item_share_active(effective_rules)) {
                item_sync::receive(packet.bytes.data(), packet.size);
            }
        } else if (packet.type == idol_warp::kMessageType) {
            if (!is_host && effective_rules.mode == GameMode::coop) {
                idol_warp::receive(packet.bytes.data(), packet.size);
            }
        }
    }
    const bool active = g_link.ready() && (is_host || g_host_rules_received);
    if (active) {
        if (is_host) send_settings(now, effective_rules);
        for (auto& packet : received) {
            if (packet.type == kSettingsType) continue;
            if (dispatch(static_cast<std::uint8_t>(packet.type), packet.bytes.data(), packet.size) ||
                !state_relay::is_relayed_type(packet.type)) continue;
            state_relay::push_inbound(packet);
        }
        player_factory::set_remote_avatar_shown(state_relay::stats().remote_attached);
        avatar_vitals::tick();
        pvp_hits::tick();
        peer_name::tick();
        bullet_sync::tick(true, coop_rules::is_projectile_sync_active(effective_rules));
        if (life_event.has_value()) {
            const coop_events::SessionEvent ev{*life_event, 0, 0, area};
            std::array<std::uint8_t, coop_events::kSessionEventWireSize> wire{};
            if (coop_events::encode_session_event(ev, wire)) {
                send(coop_events::kSessionEventMessageType, wire.data(), wire.size());
            }
        }
    } else {
        bullet_sync::tick(false, false);
    }
    item_sync::tick(connected, coop_rules::is_item_share_active(effective_rules), local != 0,
                    scene.value_or(false), is_host);
    idol_warp::tick(connected, effective_rules.mode == GameMode::coop, is_host,
                    coop_rules::is_follow_host_warp_active(effective_rules), local != 0,
                    scene.value_or(false));
    world_sync::FlagSyncPolicy flag_policy{};
    flag_policy.enabled = coop_rules::is_world_flag_sync_active(effective_rules);
    world_sync::tick(area, g_link.peer_area(), active && game_mode() == GameMode::coop, is_host,
                     scene.value_or(false), g_link.peer_in_cutscene(), flag_policy);
    const auto campaign = world_sync::snapshot();
    if (active) {
        enemy_sync::tick(is_host, campaign);
        if (is_host && enemy_sync::consume_idol_rest_detected()) {
            const coop_events::SessionEvent ev{coop_events::SessionEventKind::idol_rest, 0, 0,
                                               area};
            std::array<std::uint8_t, coop_events::kSessionEventWireSize> wire{};
            if (coop_events::encode_session_event(ev, wire)) {
                send(coop_events::kSessionEventMessageType, wire.data(), wire.size());
            }
            coop_partner::post_event("Sculptor's Idol rest synced to partner");
        }
    }
    coop_partner::tick(active, campaign.can_regroup());
    state_relay::StatePacket packet;
    while (state_relay::pop_outbound(packet)) g_link.queue(packet, now);
    auto outgoing = g_link.flush(now);
    std::lock_guard lock(g_exchange);
    if (g_game_session != g_session_change) return;
    if (barrier || changed) g_outbound.clear();
    g_ready.store(active);
    for (auto& bytes : outgoing) {
        if (g_outbound.size() == kBatchLimit) g_outbound.pop_front();
        g_outbound.push_back({now, std::move(bytes)});
    }
}

}  // namespace mod_messages
