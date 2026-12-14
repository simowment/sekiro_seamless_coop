#pragma once

#include "coop/delivery.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace coop {

inline constexpr std::uint16_t kProtocolMajor = 0;
inline constexpr std::uint16_t kProtocolMinor = 5;
inline constexpr std::size_t kHeaderSize = 40;
inline constexpr std::size_t kMaxDatagramSize = 1200;
inline constexpr std::size_t kMaxPlayerNameLength = 32;
inline constexpr std::size_t kMaxBuildIdLength = 64;
inline constexpr std::size_t kMaxRejectMessageLength = 128;
inline constexpr std::size_t kMaxNativeStateSize = kMaxDatagramSize - kHeaderSize - sizeof(std::uint16_t);
inline constexpr std::size_t kReconnectTokenSize = 16;
inline constexpr std::uint64_t kMaxSessionTickMs = 7ULL * 24ULL * 60ULL * 60ULL * 1000ULL;

inline constexpr std::uint8_t kPacketFlagReliableOrdered = 1U << 0U;
inline constexpr std::uint8_t kKnownPacketFlags = kPacketFlagReliableOrdered;

inline constexpr std::uint64_t kCapabilityPlayerState = 1ULL << 0U;
inline constexpr std::uint64_t kCapabilityReconnect = 1ULL << 1U;
inline constexpr std::uint64_t kCapabilityClockSync = 1ULL << 2U;
inline constexpr std::uint64_t kCapabilityNativeState = 1ULL << 3U;
inline constexpr std::uint64_t kRequiredCapabilities = kCapabilityPlayerState;
inline constexpr std::uint64_t kDefaultCapabilities =
    kCapabilityPlayerState | kCapabilityReconnect | kCapabilityClockSync | kCapabilityNativeState;

using ReconnectToken = std::array<std::byte, kReconnectTokenSize>;

struct Vec3 {
    float x{};
    float y{};
    float z{};

    bool operator==(const Vec3&) const = default;
};

enum class PacketType : std::uint8_t {
    hello = 1,
    welcome = 2,
    reject = 3,
    reconnect = 4,
    player_state = 10,
    heartbeat = 11,
    goodbye = 12,
    clock_probe = 20,
    clock_reply = 21,
    native_state = 13,
};

constexpr DeliveryClass delivery_class(PacketType type) noexcept {
    switch (type) {
        case PacketType::hello:
        case PacketType::welcome:
        case PacketType::reject:
        case PacketType::reconnect:
        case PacketType::goodbye:
            return DeliveryClass::reliable_ordered;
        case PacketType::player_state:
        case PacketType::heartbeat:
        case PacketType::clock_probe:
        case PacketType::clock_reply:
        case PacketType::native_state:
            return DeliveryClass::unreliable;
    }
    return DeliveryClass::unknown;
}

constexpr std::uint8_t packet_flags(PacketType type) noexcept {
    return delivery_class(type) == DeliveryClass::reliable_ordered
               ? kPacketFlagReliableOrdered
               : std::uint8_t{0};
}

enum class RejectReason : std::uint8_t {
    incompatible_build = 1,
    missing_capability = 2,
    session_unavailable = 3,
    malformed_handshake = 4,
};

struct Hello {
    std::uint64_t nonce{};
    std::uint64_t capabilities{kDefaultCapabilities};
    std::string player_name;
    std::string build_id;

    bool operator==(const Hello&) const = default;
};

struct Welcome {
    std::uint64_t client_nonce{};
    std::uint32_t peer_id{};
    std::uint64_t capabilities{};
    ReconnectToken reconnect_token{};
    bool resumed{};

    bool operator==(const Welcome&) const = default;
};

struct Reject {
    std::uint64_t client_nonce{};
    RejectReason reason{RejectReason::malformed_handshake};
    std::string message;

    bool operator==(const Reject&) const = default;
};

struct Reconnect {
    std::uint64_t nonce{};
    std::uint32_t peer_id{};
    ReconnectToken token{};

    bool operator==(const Reconnect&) const = default;
};

struct PlayerState {
    std::uint64_t sample_time_ms{};
    Vec3 position;
    float yaw{};
    Vec3 velocity;

    bool operator==(const PlayerState&) const = default;
};

struct Heartbeat {
    bool operator==(const Heartbeat&) const = default;
};

struct Goodbye {
    std::uint8_t reason{};

    bool operator==(const Goodbye&) const = default;
};

struct ClockProbe {
    bool operator==(const ClockProbe&) const = default;
};

struct ClockReply {
    std::uint64_t originate_tick{};
    std::uint64_t receive_tick{};

    bool operator==(const ClockReply&) const = default;
};

struct NativeState {
    std::vector<std::byte> bytes;

    bool operator==(const NativeState&) const = default;
};

using PacketPayload = std::variant<Hello, Welcome, Reject, Reconnect, PlayerState, Heartbeat,
                                   Goodbye, ClockProbe, ClockReply, NativeState>;

struct Packet {
    std::uint16_t protocol_minor{kProtocolMinor};
    std::uint64_t session_id{};
    std::uint32_t sender_id{};
    std::uint32_t sequence{};
    std::uint64_t tick{};
    std::uint8_t flags{};
    PacketPayload payload{Heartbeat{}};

    bool operator==(const Packet&) const = default;
};

struct DecodeResult {
    std::optional<Packet> packet;
    std::string error;

    explicit operator bool() const noexcept { return packet.has_value(); }
};

PacketType packet_type(const PacketPayload& payload);
std::vector<std::byte> encode_packet(const Packet& packet);
DecodeResult decode_packet(std::span<const std::byte> bytes);
bool is_sequence_newer(std::uint32_t candidate, std::uint32_t previous) noexcept;
bool is_valid_player_name(std::string_view value) noexcept;
bool is_valid_build_id(std::string_view value) noexcept;

}  // namespace coop
