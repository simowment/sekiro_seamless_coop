#include "mod_messages.hpp"

#include "game_mode.hpp"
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
        type == sekiro106::enemy_sync::kRecordsMessageType) {
        sekiro106::enemy_sync::receive(type, data, size);
        return true;
    }
    if (type == sekiro106::peer_name::kMessageType) {
        sekiro106::peer_name::receive(data, size);
        return true;
    }
    if (type == kSettingsType) {
        // The host decides; a host ignores the client's view. Payload: mode, enemy sync, enemy AI.
        if (size == 3 && !g_is_host.load()) {
            set_game_mode(data[0] == 1 ? GameMode::pvp : GameMode::coop);
            sekiro106::enemy_sync::set_enabled(data[1] != 0);
            sekiro106::enemy_sync::set_ai_enabled(data[2] != 0);
        }
        return true;
    }
    return false;
}

void tick() noexcept {
    sekiro106::avatar_vitals::tick();
    sekiro106::enemy_sync::tick(g_is_host.load());
    sekiro106::peer_name::tick();
    const unsigned long long now = GetTickCount64();
    if (g_is_host.load() && now >= g_next_settings_ms) {
        g_next_settings_ms = now + kSettingsIntervalMs;
        const std::uint8_t settings[3] = {
            static_cast<std::uint8_t>(game_mode() == GameMode::pvp ? 1 : 0),
            static_cast<std::uint8_t>(sekiro106::enemy_sync::enabled() ? 1 : 0),
            static_cast<std::uint8_t>(sekiro106::enemy_sync::ai_enabled() ? 1 : 0)};
        send(kSettingsType, settings, sizeof(settings));
    }
}

}  // namespace mod_messages
