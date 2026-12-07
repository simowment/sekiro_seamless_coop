#include "mod_messages.hpp"
#include "coop_partner.hpp"
#include "coop_rules.hpp"
#include "pvp_hits.hpp"

#include "sekiro_1_06_avatar_vitals.hpp"
#include "sekiro_1_06_enemy_sync.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <atomic>
#include <cstring>

namespace mod_messages {
namespace {

constexpr unsigned long long kSettingsIntervalMs = 2000;

std::atomic<bool> g_is_host{true};
unsigned long long g_next_settings_ms = 0;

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

bool dispatch(std::uint8_t type, const std::uint8_t* data, std::size_t size) noexcept {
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
    if (type == kSettingsType) {
        // The host decides; a host ignores the client's view.
        if (!g_is_host.load()) {
            coop_rules::CoopSettings parsed{};
            if (coop_rules::decode_wire_settings(data, size, parsed)) {
                coop_rules::set_current(parsed);
            }
        }
        return true;
    }
    return false;
}

void tick() noexcept {
    pvp_hits::tick();
    sekiro106::avatar_vitals::tick();
    sekiro106::enemy_sync::tick(g_is_host.load());
    sekiro106::peer_name::tick();
    sekiro106::coop_partner::tick();
    const unsigned long long now = GetTickCount64();
    if (g_is_host.load() && now >= g_next_settings_ms) {
        g_next_settings_ms = now + kSettingsIntervalMs;
        std::array<std::uint8_t, coop_rules::kWireSettingsSize> wire{};
        coop_rules::encode_wire_settings(coop_rules::current(), wire);
        send(kSettingsType, wire.data(), wire.size());
    }
}

}  // namespace mod_messages
