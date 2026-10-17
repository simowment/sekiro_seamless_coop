#include "coop/protocol.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace coop {
namespace {

class Writer {
public:
    void u8(std::uint8_t value) { bytes_.push_back(static_cast<std::byte>(value)); }

    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
        u8(static_cast<std::uint8_t>(value & 0xFFU));
    }

    void u32(std::uint32_t value) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
        }
    }

    void u64(std::uint64_t value) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
        }
    }

    void f32(float value) { u32(std::bit_cast<std::uint32_t>(value)); }

    void raw(std::span<const std::byte> bytes) {
        bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    }

    void text(const std::string& value) {
        for (const char character : value) {
            u8(static_cast<std::uint8_t>(static_cast<unsigned char>(character)));
        }
    }

    std::vector<std::byte> take() { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : bytes_(bytes) {}

    bool u8(std::uint8_t& value) {
        if (remaining() < 1) return false;
        value = std::to_integer<std::uint8_t>(bytes_[position_++]);
        return true;
    }

    bool u16(std::uint16_t& value) {
        std::uint8_t high{};
        std::uint8_t low{};
        if (!u8(high) || !u8(low)) return false;
        value = static_cast<std::uint16_t>((static_cast<std::uint16_t>(high) << 8U) | low);
        return true;
    }

    bool u32(std::uint32_t& value) {
        value = 0;
        for (int index = 0; index < 4; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) return false;
            value = (value << 8U) | byte;
        }
        return true;
    }

    bool u64(std::uint64_t& value) {
        value = 0;
        for (int index = 0; index < 8; ++index) {
            std::uint8_t byte{};
            if (!u8(byte)) return false;
            value = (value << 8U) | byte;
        }
        return true;
    }

    bool f32(float& value) {
        std::uint32_t bits{};
        if (!u32(bits)) return false;
        value = std::bit_cast<float>(bits);
        return true;
    }

    bool blob(std::size_t length, std::vector<std::byte>& value) {
        if (remaining() < length) return false;
        const auto begin = bytes_.begin() + static_cast<std::ptrdiff_t>(position_);
        value.assign(begin, begin + static_cast<std::ptrdiff_t>(length));
        position_ += length;
        return true;
    }

    bool text(std::size_t length, std::string& value) {
        if (remaining() < length) return false;
        value.clear();
        value.reserve(length);
        for (std::size_t index = 0; index < length; ++index) {
            value.push_back(static_cast<char>(std::to_integer<unsigned char>(bytes_[position_++])));
        }
        return true;
    }

    template <std::size_t Size>
    bool fixed(std::array<std::byte, Size>& value) {
        if (remaining() < Size) return false;
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(position_), Size, value.begin());
        position_ += Size;
        return true;
    }

    [[nodiscard]] std::size_t remaining() const { return bytes_.size() - position_; }

private:
    std::span<const std::byte> bytes_;
    std::size_t position_{};
};

bool finite_vec3(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool bounded_vec3(const Vec3& value, float absolute_limit) {
    return std::abs(value.x) <= absolute_limit && std::abs(value.y) <= absolute_limit &&
           std::abs(value.z) <= absolute_limit;
}

bool valid_state(const PlayerState& state) {
    constexpr float maximum_position = 1'000'000.0F;
    constexpr float maximum_velocity = 100'000.0F;
    return finite_vec3(state.position) && finite_vec3(state.velocity) && std::isfinite(state.yaw) &&
           bounded_vec3(state.position, maximum_position) &&
           bounded_vec3(state.velocity, maximum_velocity) && std::abs(state.yaw) <= 10'000.0F &&
           state.sample_time_ms <= kMaxSessionTickMs;
}

bool valid_text(std::string_view value) {
    return std::none_of(value.begin(), value.end(), [](char character) {
        const auto byte = static_cast<unsigned char>(character);
        return byte == 0 || byte < 0x20U || byte == 0x7FU;
    });
}

void write_vec3(Writer& writer, const Vec3& value) {
    writer.f32(value.x);
    writer.f32(value.y);
    writer.f32(value.z);
}

bool read_vec3(Reader& reader, Vec3& value) {
    return reader.f32(value.x) && reader.f32(value.y) && reader.f32(value.z);
}

DecodeResult failure(std::string message) {
    return {.packet = std::nullopt, .error = std::move(message)};
}

void validate_payload_for_encoding(const PacketPayload& payload) {
    std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, Hello>) {
                if (!is_valid_player_name(value.player_name)) {
                    throw std::invalid_argument("invalid player name");
                }
                if (!is_valid_build_id(value.build_id)) {
                    throw std::invalid_argument("invalid build identifier");
                }
            } else if constexpr (std::is_same_v<T, Reject>) {
                if (value.message.size() > kMaxRejectMessageLength || !valid_text(value.message)) {
                    throw std::invalid_argument("invalid rejection message");
                }
            } else if constexpr (std::is_same_v<T, PlayerState>) {
                if (!valid_state(value)) throw std::invalid_argument("player state is outside protocol ranges");
            } else if constexpr (std::is_same_v<T, ClockReply>) {
                if (value.originate_tick > kMaxSessionTickMs ||
                    value.receive_tick > kMaxSessionTickMs) {
                    throw std::invalid_argument("clock reply tick is outside protocol range");
                }
            } else if constexpr (std::is_same_v<T, NativeState>) {
                if (value.bytes.empty() || value.bytes.size() > kMaxNativeStateSize) {
                    throw std::invalid_argument("native state size is outside protocol limits");
                }
            }
        },
        payload);
}

}  // namespace

bool is_valid_player_name(std::string_view value) noexcept {
    return !value.empty() && value.size() <= kMaxPlayerNameLength && valid_text(value);
}

bool is_valid_build_id(std::string_view value) noexcept {
    return !value.empty() && value.size() <= kMaxBuildIdLength && valid_text(value);
}

PacketType packet_type(const PacketPayload& payload) {
    if (std::holds_alternative<Hello>(payload)) return PacketType::hello;
    if (std::holds_alternative<Welcome>(payload)) return PacketType::welcome;
    if (std::holds_alternative<Reject>(payload)) return PacketType::reject;
    if (std::holds_alternative<Reconnect>(payload)) return PacketType::reconnect;
    if (std::holds_alternative<PlayerState>(payload)) return PacketType::player_state;
    if (std::holds_alternative<Heartbeat>(payload)) return PacketType::heartbeat;
    if (std::holds_alternative<ClockProbe>(payload)) return PacketType::clock_probe;
    if (std::holds_alternative<ClockReply>(payload)) return PacketType::clock_reply;
    if (std::holds_alternative<NativeState>(payload)) return PacketType::native_state;
    return PacketType::goodbye;
}

std::vector<std::byte> encode_packet(const Packet& packet) {
    if (packet.protocol_minor != kProtocolMinor) {
        throw std::invalid_argument("unsupported protocol minor version");
    }
    if ((packet.flags & static_cast<std::uint8_t>(~kKnownPacketFlags)) != 0) {
        throw std::invalid_argument("packet contains unknown flags");
    }
    if (packet.tick > kMaxSessionTickMs) {
        throw std::invalid_argument("packet tick exceeds the session limit");
    }
    const PacketType type = packet_type(packet.payload);
    if (packet.flags != packet_flags(type)) {
        throw std::invalid_argument("packet flags do not match its delivery class");
    }
    validate_payload_for_encoding(packet.payload);

    Writer payload_writer;
    std::visit(
        [&payload_writer](const auto& payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, Hello>) {
                payload_writer.u64(payload.nonce);
                payload_writer.u64(payload.capabilities);
                payload_writer.u8(static_cast<std::uint8_t>(payload.player_name.size()));
                payload_writer.u8(static_cast<std::uint8_t>(payload.build_id.size()));
                payload_writer.text(payload.player_name);
                payload_writer.text(payload.build_id);
            } else if constexpr (std::is_same_v<T, Welcome>) {
                payload_writer.u64(payload.client_nonce);
                payload_writer.u32(payload.peer_id);
                payload_writer.u64(payload.capabilities);
                payload_writer.raw(std::span<const std::byte>(payload.reconnect_token));
                payload_writer.u8(payload.resumed ? 1U : 0U);
            } else if constexpr (std::is_same_v<T, Reject>) {
                payload_writer.u64(payload.client_nonce);
                payload_writer.u8(static_cast<std::uint8_t>(payload.reason));
                payload_writer.u8(static_cast<std::uint8_t>(payload.message.size()));
                payload_writer.text(payload.message);
            } else if constexpr (std::is_same_v<T, Reconnect>) {
                payload_writer.u64(payload.nonce);
                payload_writer.u32(payload.peer_id);
                payload_writer.raw(std::span<const std::byte>(payload.token));
            } else if constexpr (std::is_same_v<T, PlayerState>) {
                payload_writer.u64(payload.sample_time_ms);
                write_vec3(payload_writer, payload.position);
                payload_writer.f32(payload.yaw);
                write_vec3(payload_writer, payload.velocity);
            } else if constexpr (std::is_same_v<T, Heartbeat>) {
                // Liveness uses the sender-relative tick in the fixed header.
            } else if constexpr (std::is_same_v<T, Goodbye>) {
                payload_writer.u8(payload.reason);
            } else if constexpr (std::is_same_v<T, ClockProbe>) {
                // Zero-payload probe.
            } else if constexpr (std::is_same_v<T, ClockReply>) {
                payload_writer.u64(payload.originate_tick);
                payload_writer.u64(payload.receive_tick);
            } else if constexpr (std::is_same_v<T, NativeState>) {
                payload_writer.u16(static_cast<std::uint16_t>(payload.bytes.size()));
                payload_writer.raw(payload.bytes);
            }
        },
        packet.payload);

    const auto payload_bytes = payload_writer.take();
    if (kHeaderSize + payload_bytes.size() > kMaxDatagramSize ||
        payload_bytes.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("packet exceeds datagram limit");
    }

    Writer writer;
    writer.u8('S');
    writer.u8('K');
    writer.u8('C');
    writer.u8('P');
    writer.u16(kProtocolMajor);
    writer.u16(packet.protocol_minor);
    writer.u8(static_cast<std::uint8_t>(type));
    writer.u8(packet.flags);
    writer.u16(static_cast<std::uint16_t>(kHeaderSize));
    writer.u16(static_cast<std::uint16_t>(payload_bytes.size()));
    writer.u16(0);
    writer.u64(packet.session_id);
    writer.u32(packet.sender_id);
    writer.u32(packet.sequence);
    writer.u64(packet.tick);
    writer.raw(payload_bytes);
    return writer.take();
}

DecodeResult decode_packet(std::span<const std::byte> bytes) {
    if (bytes.size() < kHeaderSize) return failure("datagram is shorter than the header");
    if (bytes.size() > kMaxDatagramSize) return failure("datagram exceeds the protocol limit");

    Reader reader(bytes);
    std::uint8_t magic[4]{};
    for (auto& byte : magic) {
        if (!reader.u8(byte)) return failure("truncated magic");
    }
    if (magic[0] != 'S' || magic[1] != 'K' || magic[2] != 'C' || magic[3] != 'P') {
        return failure("invalid protocol magic");
    }

    std::uint16_t major{};
    std::uint8_t raw_type{};
    std::uint16_t header_size{};
    std::uint16_t payload_size{};
    std::uint16_t reserved{};
    Packet packet;
    if (!reader.u16(major) || !reader.u16(packet.protocol_minor) || !reader.u8(raw_type) ||
        !reader.u8(packet.flags) || !reader.u16(header_size) || !reader.u16(payload_size) ||
        !reader.u16(reserved) || !reader.u64(packet.session_id) || !reader.u32(packet.sender_id) ||
        !reader.u32(packet.sequence) || !reader.u64(packet.tick)) {
        return failure("truncated header");
    }
    if (major != kProtocolMajor) return failure("unsupported protocol major version");
    if (packet.protocol_minor != kProtocolMinor) return failure("unsupported protocol minor version");
    if (packet.tick > kMaxSessionTickMs) return failure("packet tick exceeds the session limit");
    if (header_size != kHeaderSize) return failure("unsupported header size");
    if (reserved != 0) return failure("reserved header field is non-zero");
    if ((packet.flags & static_cast<std::uint8_t>(~kKnownPacketFlags)) != 0) {
        return failure("packet contains unknown flags");
    }
    if (payload_size != reader.remaining()) return failure("payload length does not match datagram");

    const auto type = static_cast<PacketType>(raw_type);
    if (delivery_class(type) == DeliveryClass::unknown) return failure("unknown packet type");
    if (packet.flags != packet_flags(type)) {
        return failure("packet flags do not match its delivery class");
    }

    switch (type) {
        case PacketType::hello: {
            Hello payload;
            std::uint8_t name_length{};
            std::uint8_t build_length{};
            if (!reader.u64(payload.nonce) || !reader.u64(payload.capabilities) ||
                !reader.u8(name_length) || !reader.u8(build_length)) {
                return failure("truncated hello packet");
            }
            if (name_length == 0 || name_length > kMaxPlayerNameLength) {
                return failure("hello name is outside protocol limits");
            }
            if (build_length == 0 || build_length > kMaxBuildIdLength) {
                return failure("hello build identifier is outside protocol limits");
            }
            if (!reader.text(name_length, payload.player_name) ||
                !reader.text(build_length, payload.build_id)) {
                return failure("truncated hello text");
            }
            if (!valid_text(payload.player_name) || !valid_text(payload.build_id)) {
                return failure("hello contains invalid text");
            }
            packet.payload = std::move(payload);
            break;
        }
        case PacketType::welcome: {
            Welcome payload;
            std::uint8_t resumed{};
            if (!reader.u64(payload.client_nonce) || !reader.u32(payload.peer_id) ||
                !reader.u64(payload.capabilities) || !reader.fixed(payload.reconnect_token) ||
                !reader.u8(resumed)) {
                return failure("truncated welcome packet");
            }
            if (resumed > 1) return failure("welcome resumed flag is invalid");
            payload.resumed = resumed != 0;
            packet.payload = payload;
            break;
        }
        case PacketType::reject: {
            Reject payload;
            std::uint8_t raw_reason{};
            std::uint8_t message_length{};
            if (!reader.u64(payload.client_nonce) || !reader.u8(raw_reason) ||
                !reader.u8(message_length)) {
                return failure("truncated rejection packet");
            }
            if (raw_reason < static_cast<std::uint8_t>(RejectReason::incompatible_build) ||
                raw_reason > static_cast<std::uint8_t>(RejectReason::malformed_handshake)) {
                return failure("unknown rejection reason");
            }
            if (message_length > kMaxRejectMessageLength ||
                !reader.text(message_length, payload.message)) {
                return failure("invalid rejection message length");
            }
            if (!valid_text(payload.message)) return failure("rejection contains invalid text");
            payload.reason = static_cast<RejectReason>(raw_reason);
            packet.payload = std::move(payload);
            break;
        }
        case PacketType::reconnect: {
            Reconnect payload;
            if (!reader.u64(payload.nonce) || !reader.u32(payload.peer_id) ||
                !reader.fixed(payload.token)) {
                return failure("truncated reconnect packet");
            }
            packet.payload = payload;
            break;
        }
        case PacketType::player_state: {
            PlayerState payload;
            if (!reader.u64(payload.sample_time_ms) || !read_vec3(reader, payload.position) ||
                !reader.f32(payload.yaw) || !read_vec3(reader, payload.velocity)) {
                return failure("truncated player-state packet");
            }
            if (!valid_state(payload)) return failure("player state is outside protocol ranges");
            packet.payload = payload;
            break;
        }
        case PacketType::heartbeat: {
            Heartbeat payload;
            packet.payload = payload;
            break;
        }
        case PacketType::goodbye: {
            Goodbye payload;
            if (!reader.u8(payload.reason)) return failure("truncated goodbye packet");
            packet.payload = payload;
            break;
        }
        case PacketType::clock_probe: {
            ClockProbe payload;
            packet.payload = payload;
            break;
        }
        case PacketType::clock_reply: {
            ClockReply payload;
            if (!reader.u64(payload.originate_tick) || !reader.u64(payload.receive_tick)) {
                return failure("truncated clock reply packet");
            }
            if (payload.originate_tick > kMaxSessionTickMs ||
                payload.receive_tick > kMaxSessionTickMs) {
                return failure("clock reply tick is outside protocol range");
            }
            packet.payload = payload;
            break;
        }
        case PacketType::native_state: {
            NativeState payload;
            std::uint16_t length{};
            if (!reader.u16(length)) return failure("truncated native-state packet");
            if (length == 0 || length > kMaxNativeStateSize) {
                return failure("native state length is outside protocol limits");
            }
            if (!reader.blob(length, payload.bytes)) return failure("truncated native-state bytes");
            packet.payload = std::move(payload);
            break;
        }
        default: return failure("unknown packet type");
    }

    if (reader.remaining() != 0) return failure("packet has trailing payload bytes");
    return {.packet = std::move(packet), .error = {}};
}

bool is_sequence_newer(std::uint32_t candidate, std::uint32_t previous) noexcept {
    return candidate != previous && static_cast<std::uint32_t>(candidate - previous) < 0x80000000U;
}

}  // namespace coop
