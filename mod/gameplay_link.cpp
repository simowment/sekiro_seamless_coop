#include "gameplay_link.hpp"

#include "coop_partner.hpp"
#include "idol_warp_model.hpp"
#include "item_sync_model.hpp"
#include "mod_messages.hpp"
#include "sekiro_1_06_peer_name.hpp"
#include "sekiro_1_06_player_factory.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <utility>

namespace mod_messages {
namespace {

using sekiro106::state_relay::StatePacket;
constexpr std::size_t kWindow = 48;
constexpr std::uint64_t kRetryMs = 65;
constexpr std::uint64_t kHeartbeatMs = 250;
constexpr std::uint64_t kPeerTimeoutMs = 5 * kHeartbeatMs;
static_assert(std::endian::native == std::endian::little);
static_assert(GameplayLink::kHeaderSize + GameplayLink::kPayloadLimit <= coop::kMaxNativeStateSize);

bool ordered_event(std::uint32_t type) noexcept {
    return type == sekiro106::state_relay::kHitMessageType ||
           type == sekiro106::state_relay::kBehaviorMessageType ||
           type == sekiro106::coop_partner::kPingMessageType ||
           type == sekiro106::player_factory::kAppearanceMessageType ||
           type == sekiro106::peer_name::kMessageType || type == kSettingsType;
}

bool cross_area_event(std::uint32_t type) noexcept {
    return type == sekiro106::item_sync::kMessageType ||
           type == sekiro106::idol_warp::kMessageType;
}

}  // namespace

void GameplayLink::reset_window() {
    pending_.clear();
    outgoing_.clear();
    sent_ = received_ = retired_ = 0;
    heartbeat_ = peer_deadline_ = 0;
    ack_due_ = echoed_ = false;
}

void GameplayLink::restart() {
    // Transport reconnect may preserve the session id. Never recycle the last world
    // number, even if neither game has replaced its player since the interruption.
    world_ += 2;
    peer_world_ = peer_area_ = 0;
    stats_ = {};
    reset_window();
}

bool GameplayLink::expire_peer(std::uint64_t now) {
    if (!peer_deadline_ || now < peer_deadline_) return false;
    ++stats_.stalls;
    world_ += 2;
    reset_window();
    return true;
}

bool GameplayLink::set_world(std::uintptr_t identity, std::uint32_t area, bool alive,
                             bool cutscene) {
    if (!area) identity = 0;
    if (!identity) area = 0;
    const bool playing = identity && !cutscene;
    const bool revived = identity && alive && !alive_;
    alive_ = identity && alive;
    if (world_ && !revived && identity == identity_ && area == area_ &&
        playing == ((world_ & 1u) != 0)) return false;
    identity_ = identity;
    area_ = area;
    // Odd generations play. Even + no map means loading; even + a map means a cutscene.
    ++world_;
    if ((world_ % 2 != 0) != playing) ++world_;
    reset_window();
    return true;
}

bool GameplayLink::different_area() const noexcept {
    return area_ != peer_area_;
}

bool GameplayLink::ready() const noexcept {
    return echoed_ && (world_ & peer_world_ & 1u) && !different_area();
}

void GameplayLink::encode(std::uint32_t sequence, const StatePacket* packet) {
    const std::array words{world_, peer_world_, sequence, received_, retired_, area_};
    static_assert(sizeof(words) + 1 == kHeaderSize);
    auto& bytes = outgoing_.emplace_back(kHeaderSize + (packet ? packet->size : 0));
    std::memcpy(bytes.data(), words.data(), sizeof(words));
    if (packet) {
        bytes[sizeof(words)] = static_cast<std::byte>(packet->type);
        std::memcpy(bytes.data() + kHeaderSize, packet->bytes.data(), packet->size);
    }
}

void GameplayLink::queue(const StatePacket& packet, std::uint64_t now) {
    const bool can_send = cross_area_event(packet.type) ? (world_ != 0 && echoed_) : ready();
    if (!can_send || packet.size == 0 || packet.size > kPayloadLimit ||
        packet.type == 0 || packet.type > 255) {
        ++stats_.dropped;
        return;
    }
    if (!ordered_event(packet.type)) {
        encode(0, &packet);
        return;
    }
    if (pending_.size() == kWindow) {
        retired_ = pending_.front().sequence;
        pending_.pop_front();
        ++stats_.dropped;
    }
    pending_.push_back({packet, ++sent_, now + sekiro106::state_relay::kPacketLifetimeMs, 0});
}

std::optional<StatePacket> GameplayLink::receive(std::span<const std::byte> bytes,
                                                 std::uint64_t arrival_ms) {
    if (!world_ || bytes.size() < kHeaderSize || bytes.size() > kHeaderSize + kPayloadLimit) {
        ++stats_.rejected;
        return {};
    }
    std::array<std::uint32_t, 6> words;
    std::memcpy(words.data(), bytes.data(), sizeof(words));
    const auto [world, echo, sequence, ack, retired, area] = words;
    const auto type = static_cast<std::uint8_t>(bytes[sizeof(words)]);
    if (!world || world < peer_world_ || echo > world_ ||
        (world == peer_world_ && area != peer_area_) ||
        area > UINT16_MAX || ((world & 1u) && !area) ||
        ((type == 0) != (bytes.size() == kHeaderSize)) ||
        (ordered_event(type) != (sequence != 0)) ||
        (sequence && (sequence <= retired || sequence - retired > kWindow))) {
        ++stats_.rejected;
        return {};
    }
    if (peer_world_ != world) {
        peer_world_ = world;
        peer_area_ = area;
        reset_window();
    }
    if (echo != world_) {
        heartbeat_ = 0;
        if (type) ++stats_.rejected;
        return {};
    }
    // Acknowledge only events actually sent in this pair of generations.
    if (ack > sent_) {
        ++stats_.rejected;
        return {};
    }
    echoed_ = true;
    peer_deadline_ = arrival_ms + kPeerTimeoutMs;
    if (!ready()) {
        if (!cross_area_event(type)) return {};
        StatePacket packet;
        packet.type = type;
        packet.size = static_cast<std::uint32_t>(bytes.size() - kHeaderSize);
        std::memcpy(packet.bytes.data(), bytes.data() + kHeaderSize, packet.size);
        return packet;
    }
    while (!pending_.empty() && pending_.front().sequence <= ack) pending_.pop_front();
    retired_ = std::max(retired_, ack);
    received_ = std::max(received_, retired);
    if (type == 0) return {};
    if (sequence) {
        ack_due_ = true;
        if (sequence <= received_) {
            ++stats_.duplicate;
            return {};
        }
        // The sender retransmits the missing prefix and all unacknowledged successors.
        if (sequence != received_ + 1) return {};
        received_ = sequence;
        ++stats_.delivered;
    }
    StatePacket packet;
    packet.type = type;
    packet.size = static_cast<std::uint32_t>(bytes.size() - kHeaderSize);
    std::memcpy(packet.bytes.data(), bytes.data() + kHeaderSize, packet.size);
    return packet;
}

std::vector<std::vector<std::byte>> GameplayLink::flush(std::uint64_t now) {
    if (!world_) return {};
    while (!pending_.empty() && pending_.front().expires <= now) {
        retired_ = pending_.front().sequence;
        pending_.pop_front();
        ++stats_.expired;
        ack_due_ = true;
    }
    for (auto& event : pending_) {
        if (now < event.retry) continue;
        if (event.retry) ++stats_.retried;
        encode(event.sequence, &event.packet);
        event.retry = now + kRetryMs;
    }
    if (outgoing_.empty() && (ack_due_ || now >= heartbeat_)) encode(0, nullptr);
    if (!outgoing_.empty()) {
        heartbeat_ = now + kHeartbeatMs;
        ack_due_ = false;
    }
    return std::exchange(outgoing_, {});
}

}  // namespace mod_messages
