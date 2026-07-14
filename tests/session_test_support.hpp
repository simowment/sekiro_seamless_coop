#pragma once

#include "coop/delivery.hpp"
#include "coop/protocol.hpp"
#include "coop/transport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace coop::test {

class RecordingTransport final : public ITransport {
public:
    explicit RecordingTransport(std::unique_ptr<ITransport> inner) : inner_(std::move(inner)) {}

    bool open(std::uint16_t local_port, std::string& error) override {
        sent_.clear();
        return inner_->open(local_port, error);
    }
    void close() noexcept override { inner_->close(); }
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override {
        return inner_->supports(delivery);
    }
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes, std::string& error) override {
        sent_.push_back({endpoint, delivery,
                         std::vector<std::byte>(bytes.begin(), bytes.end())});
        return inner_->send_to(endpoint, delivery, bytes, error);
    }
    std::optional<Datagram> receive(std::string& error) override {
        return inner_->receive(error);
    }
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override {
        return inner_->canonicalize(endpoint, canonical, error);
    }
    bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept override {
        return inner_->flush(timeout, error);
    }
    void disconnect_peer() noexcept override { inner_->disconnect_peer(); }
    bool take_peer_disconnect() noexcept override {
        return inner_->take_peer_disconnect();
    }
    [[nodiscard]] bool is_open() const noexcept override { return inner_->is_open(); }
    [[nodiscard]] std::uint16_t local_port() const noexcept override { return inner_->local_port(); }

    bool replay_last(std::string& error) {
        if (sent_.empty()) {
            error = "no captured datagram";
            return false;
        }
        return inner_->send_to(sent_.back().endpoint, sent_.back().delivery,
                               sent_.back().bytes, error);
    }

    bool replay_last_of_type(PacketType type, std::string& error) {
        for (auto entry = sent_.rbegin(); entry != sent_.rend(); ++entry) {
            const auto decoded = decode_packet(entry->bytes);
            if (decoded && packet_type(decoded.packet->payload) == type) {
                return inner_->send_to(entry->endpoint, entry->delivery, entry->bytes, error);
            }
        }
        error = "no captured datagram of the requested type";
        return false;
    }

    [[nodiscard]] std::optional<DeliveryClass> delivery_for(PacketType type) const {
        for (auto entry = sent_.rbegin(); entry != sent_.rend(); ++entry) {
            const auto decoded = decode_packet(entry->bytes);
            if (decoded && packet_type(decoded.packet->payload) == type) {
                return entry->delivery;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] bool all_deliveries_match_protocol() const {
        for (const auto& entry : sent_) {
            const auto decoded = decode_packet(entry.bytes);
            if (!decoded || entry.delivery !=
                                delivery_class(packet_type(decoded.packet->payload))) {
                return false;
            }
        }
        return true;
    }

    bool inject_from_last(
        PacketPayload payload, std::uint32_t sequence, std::string& error,
        DeliveryClass delivered_as = DeliveryClass::unknown) {
        for (auto entry = sent_.rbegin(); entry != sent_.rend(); ++entry) {
            const auto decoded = decode_packet(entry->bytes);
            if (!decoded || decoded.packet->session_id == 0 || decoded.packet->sender_id == 0) {
                continue;
            }
            auto packet = *decoded.packet;
            packet.sequence = sequence;
            packet.payload = std::move(payload);
            const auto type = packet_type(packet.payload);
            packet.flags = packet_flags(type);
            const auto bytes = encode_packet(packet);
            if (delivered_as == DeliveryClass::unknown) {
                delivered_as = delivery_class(type);
            }
            return inner_->send_to(entry->endpoint, delivered_as, bytes, error);
        }
        error = "no captured in-session datagram";
        return false;
    }

private:
    struct SentDatagram {
        Endpoint endpoint;
        DeliveryClass delivery{DeliveryClass::unknown};
        std::vector<std::byte> bytes;
    };

    std::unique_ptr<ITransport> inner_;
    std::vector<SentDatagram> sent_;
};

inline SessionConfig configuration(SessionRole role) {
    using namespace std::chrono_literals;
    SessionConfig config;
    config.role = role;
    config.local_port = 0;
    config.remote_host = "loopback";
    config.hello_interval = 5ms;
    config.state_interval = 5ms;
    config.heartbeat_interval = 20ms;
    config.peer_timeout = 100ms;
    config.display_name = role == SessionRole::host ? "Host" : "Guest";
    config.require_reliable_transport = true;
    return config;
}

inline PlayerState player_state(float x) {
    PlayerState state;
    state.sample_time_ms = static_cast<std::uint64_t>(x * 10.0F);
    state.position.x = x;
    return state;
}

}  // namespace coop::test
