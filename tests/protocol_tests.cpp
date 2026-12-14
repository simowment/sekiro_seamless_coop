#include "coop/delivery.hpp"
#include "coop/protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

coop::Packet packet_with(coop::PacketPayload payload, std::uint32_t sequence = 1) {
    coop::Packet packet;
    packet.session_id = 0x0102030405060708ULL;
    packet.sender_id = 2;
    packet.sequence = sequence;
    packet.tick = 123456;
    packet.payload = std::move(payload);
    packet.flags = coop::packet_flags(coop::packet_type(packet.payload));
    return packet;
}

coop::ReconnectToken sample_token() {
    coop::ReconnectToken token{};
    for (std::size_t index = 0; index < token.size(); ++index) {
        token[index] = static_cast<std::byte>(index + 1);
    }
    return token;
}

void round_trip(const coop::Packet& expected) {
    const auto bytes = coop::encode_packet(expected);
    CHECK(bytes.size() <= coop::kMaxDatagramSize);
    const auto decoded = coop::decode_packet(bytes);
    CHECK(decoded);
    if (decoded) CHECK(*decoded.packet == expected);
}

void test_clock_round_trips() {
    round_trip(packet_with(coop::ClockProbe{}, 100));
    round_trip(packet_with(coop::ClockReply{123456, 234567}, 101));
    round_trip(packet_with(coop::ClockReply{0, 0}, 102));
    round_trip(packet_with(coop::ClockReply{coop::kMaxSessionTickMs, coop::kMaxSessionTickMs}, 103));
}

void test_round_trips() {
    auto hello = packet_with(coop::Hello{0x1112131415161718ULL, coop::kDefaultCapabilities,
                                         "Wolf", "test-build"});
    hello.session_id = 0;
    hello.sender_id = 0;
    round_trip(hello);
    round_trip(packet_with(coop::Welcome{0x1112131415161718ULL, 2,
                                                coop::kDefaultCapabilities, sample_token(), false},
                                  2));
    auto rejection = packet_with(
        coop::Reject{0x1112131415161718ULL, coop::RejectReason::incompatible_build,
                     "peer build is incompatible"},
        3);
    rejection.session_id = 0;
    rejection.sender_id = 1;
    round_trip(rejection);
    round_trip(packet_with(coop::Reconnect{77, 2, sample_token()}, 4));
    round_trip(packet_with(coop::PlayerState{123456,
                                             {1.25F, -2.5F, 99.0F},
                                             3.14F,
                                             {-0.5F, 0.0F, 4.0F}},
                                  5));
    round_trip(packet_with(coop::Heartbeat{}, 6));
    round_trip(packet_with(coop::Goodbye{7}, 7));
}

void test_header_rejection() {
    const auto original = coop::encode_packet(packet_with(coop::Heartbeat{}, 9));

    auto invalid_magic = original;
    invalid_magic[0] = std::byte{'X'};
    CHECK(!coop::decode_packet(invalid_magic));

    auto invalid_major = original;
    invalid_major[4] = std::byte{0};
    invalid_major[5] = std::byte{1};
    CHECK(!coop::decode_packet(invalid_major));

    auto invalid_minor = original;
    invalid_minor[6] = std::byte{0};
    invalid_minor[7] = static_cast<std::byte>(coop::kProtocolMinor + 1U);
    CHECK(!coop::decode_packet(invalid_minor));

    auto unsupported_older_minor = original;
    unsupported_older_minor[6] = std::byte{0};
    unsupported_older_minor[7] = static_cast<std::byte>(coop::kProtocolMinor - 1U);
    CHECK(!coop::decode_packet(unsupported_older_minor));

    auto invalid_type = original;
    invalid_type[8] = std::byte{255};
    CHECK(!coop::decode_packet(invalid_type));

    auto invalid_flags = original;
    invalid_flags[9] = std::byte{128};
    CHECK(!coop::decode_packet(invalid_flags));

    auto invalid_header_size = original;
    invalid_header_size[11] = std::byte{39};
    CHECK(!coop::decode_packet(invalid_header_size));

    auto invalid_length = original;
    invalid_length[13] = std::byte{9};
    CHECK(!coop::decode_packet(invalid_length));

    auto invalid_reserved = original;
    invalid_reserved[15] = std::byte{1};
    CHECK(!coop::decode_packet(invalid_reserved));

    auto invalid_tick = original;
    for (std::size_t index = 32; index < 40; ++index) invalid_tick[index] = std::byte{255};
    CHECK(!coop::decode_packet(invalid_tick));

    auto trailing = original;
    trailing.push_back(std::byte{0});
    CHECK(!coop::decode_packet(trailing));

    for (std::size_t size = 0; size < original.size(); ++size) {
        CHECK(!coop::decode_packet(std::span<const std::byte>(original.data(), size)));
    }

    std::vector<std::byte> oversized(coop::kMaxDatagramSize + 1);
    CHECK(!coop::decode_packet(oversized));
}

void test_payload_validation() {
    bool threw = false;
    try {
        static_cast<void>(coop::encode_packet(packet_with(coop::Hello{
            1, coop::kDefaultCapabilities, std::string(coop::kMaxPlayerNameLength + 1, 'x'), "build"})));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        static_cast<void>(coop::encode_packet(
            packet_with(coop::Hello{1, coop::kDefaultCapabilities, "Wolf", "bad\nbuild"})));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        coop::PlayerState state;
        state.position.x = std::numeric_limits<float>::quiet_NaN();
        static_cast<void>(coop::encode_packet(packet_with(state)));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

}

void test_delivery_mapping_and_flags() {
    struct ExpectedDelivery {
        coop::PacketType type;
        coop::DeliveryClass delivery;
    };
    constexpr std::array expected{
        ExpectedDelivery{coop::PacketType::hello, coop::DeliveryClass::reliable_ordered},
        ExpectedDelivery{coop::PacketType::welcome, coop::DeliveryClass::reliable_ordered},
        ExpectedDelivery{coop::PacketType::reject, coop::DeliveryClass::reliable_ordered},
        ExpectedDelivery{coop::PacketType::reconnect, coop::DeliveryClass::reliable_ordered},
        ExpectedDelivery{coop::PacketType::player_state,
                         coop::DeliveryClass::unreliable},
        ExpectedDelivery{coop::PacketType::heartbeat,
                         coop::DeliveryClass::unreliable},
        ExpectedDelivery{coop::PacketType::goodbye, coop::DeliveryClass::reliable_ordered},
        ExpectedDelivery{coop::PacketType::clock_probe,
                         coop::DeliveryClass::unreliable},
        ExpectedDelivery{coop::PacketType::clock_reply,
                         coop::DeliveryClass::unreliable},
        ExpectedDelivery{coop::PacketType::native_state,
                         coop::DeliveryClass::unreliable},
    };

    for (const auto& entry : expected) {
        CHECK(coop::delivery_class(entry.type) == entry.delivery);
        const bool is_reliable = entry.delivery == coop::DeliveryClass::reliable_ordered;
        CHECK(coop::packet_flags(entry.type) ==
              (is_reliable ? coop::kPacketFlagReliableOrdered : 0U));
    }
    CHECK(coop::delivery_class(static_cast<coop::PacketType>(255)) ==
          coop::DeliveryClass::unknown);
}

void test_delivery_flag_validation() {
    auto unreliable = packet_with(coop::Heartbeat{});
    auto unreliable_bytes = coop::encode_packet(unreliable);
    unreliable_bytes[9] = static_cast<std::byte>(coop::kPacketFlagReliableOrdered);
    CHECK(!coop::decode_packet(unreliable_bytes));

    auto reliable = packet_with(
        coop::Hello{1, coop::kDefaultCapabilities, "Wolf", "test-build"});
    reliable.session_id = 0;
    reliable.sender_id = 0;
    auto reliable_bytes = coop::encode_packet(reliable);
    reliable_bytes[9] = std::byte{0};
    CHECK(!coop::decode_packet(reliable_bytes));

    bool threw = false;
    try {
        unreliable.flags = coop::kPacketFlagReliableOrdered;
        static_cast<void>(coop::encode_packet(unreliable));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_sequence_arithmetic() {
    CHECK(coop::is_sequence_newer(11, 10));
    CHECK(!coop::is_sequence_newer(10, 10));
    CHECK(!coop::is_sequence_newer(9, 10));
    CHECK(coop::is_sequence_newer(0, std::numeric_limits<std::uint32_t>::max()));
    CHECK(!coop::is_sequence_newer(std::numeric_limits<std::uint32_t>::max(), 0));
    CHECK(!coop::is_sequence_newer(0x80000000U, 0));
}

void test_decoder_smoke_fuzz() {
    std::mt19937 generator(0x534B4350U);
    std::uniform_int_distribution<std::size_t> length_distribution(0, coop::kMaxDatagramSize + 64);
    std::uniform_int_distribution<unsigned int> byte_distribution(0, 255);

    for (int iteration = 0; iteration < 10'000; ++iteration) {
        std::vector<std::byte> bytes(length_distribution(generator));
        for (auto& value : bytes) value = static_cast<std::byte>(byte_distribution(generator));
        try {
            const auto result = coop::decode_packet(bytes);
            if (result) {
                CHECK(coop::encode_packet(*result.packet).size() <= coop::kMaxDatagramSize);
            }
        } catch (const std::exception& exception) {
            std::cerr << "decoder threw on random input: " << exception.what() << '\n';
            ++failures;
            return;
        }
    }
}

void test_decoder_mutation_corpus() {
    auto hello = packet_with(
        coop::Hello{7, coop::kDefaultCapabilities, "Wolf", "test-build"}, 1);
    hello.session_id = 0;
    hello.sender_id = 0;
    auto rejection = packet_with(
        coop::Reject{7, coop::RejectReason::session_unavailable, "unavailable"}, 3);
    rejection.session_id = 0;
    rejection.sender_id = 1;
    const std::vector<coop::Packet> corpus{
        hello,
        packet_with(coop::Welcome{7, 2, coop::kDefaultCapabilities, sample_token(), false}, 2),
        rejection,
        packet_with(coop::Reconnect{9, 2, sample_token()}, 4),
        packet_with(coop::PlayerState{500, {1.0F, 2.0F, 3.0F}, 0.5F,
                                             {4.0F, 5.0F, 6.0F}},
                    5),
        packet_with(coop::Heartbeat{}, 6),
        packet_with(coop::Goodbye{0}, 7),
    };
    constexpr std::array<unsigned int, 3> masks{0x01U, 0x80U, 0xFFU};

    std::size_t exercised_mutations = 0;
    for (const auto& packet : corpus) {
        const auto encoded = coop::encode_packet(packet);
        for (std::size_t offset = 0; offset < encoded.size(); ++offset) {
            for (const auto mask : masks) {
                auto mutated = encoded;
                mutated[offset] ^= static_cast<std::byte>(mask);
                try {
                    const auto decoded = coop::decode_packet(mutated);
                    if (decoded) static_cast<void>(coop::encode_packet(*decoded.packet));
                } catch (const std::exception& exception) {
                    std::cerr << "decoder threw on corpus mutation: " << exception.what() << '\n';
                    ++failures;
                    return;
                }
                ++exercised_mutations;
            }
        }
        for (std::size_t length = 0; length < encoded.size(); ++length) {
            CHECK(!coop::decode_packet(std::span<const std::byte>(encoded.data(), length)));
        }
    }
    CHECK(exercised_mutations > 1'000);
}

void test_clock_malformed_decode() {
    // Build a valid ClockReply.
    auto reply = packet_with(coop::ClockReply{1000, 2000}, 200);
    const auto encoded = coop::encode_packet(reply);

    // Truncated: drop the last u64 (receive_tick).
    CHECK(!coop::decode_packet(
        std::span<const std::byte>(encoded.data(), encoded.size() - 8)));

    // Extra trailing byte after a ClockReply.
    auto trailing = encoded;
    trailing.push_back(std::byte{0});
    CHECK(!coop::decode_packet(trailing));

    // Extra trailing byte after a ClockProbe (zero payload, so header only + extra).
    auto probe = coop::encode_packet(packet_with(coop::ClockProbe{}, 300));
    trailing = probe;
    trailing.push_back(std::byte{0});
    CHECK(!coop::decode_packet(trailing));
}

void test_clock_encode_rejects_out_of_range_ticks() {
    // originate_tick exceeds kMaxSessionTickMs.
    {
        bool threw = false;
        try {
            static_cast<void>(coop::encode_packet(
                packet_with(coop::ClockReply{coop::kMaxSessionTickMs + 1, 0}, 400)));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }

    // receive_tick exceeds kMaxSessionTickMs.
    {
        bool threw = false;
        try {
            static_cast<void>(coop::encode_packet(
                packet_with(coop::ClockReply{0, coop::kMaxSessionTickMs + 1}, 401)));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
}

void test_clock_decode_rejects_out_of_range_ticks() {
    // Build valid ClockReply then patch the payload bytes to exceed the range.
    auto reply = packet_with(coop::ClockReply{1000, 2000}, 500);
    auto encoded = coop::encode_packet(reply);

    // The ClockReply payload is two u64s (16 bytes) starting after the header.
    const auto payload_offset = coop::kHeaderSize;

    // Set originate_tick (first u64) bytes to 0xFF to exceed kMaxSessionTickMs.
    auto patched = encoded;
    for (std::size_t i = 0; i < 8; ++i) {
        patched[payload_offset + i] = std::byte{0xFF};
    }
    CHECK(!coop::decode_packet(patched));

    // Same for receive_tick (second u64).
    patched = encoded;
    for (std::size_t i = 0; i < 8; ++i) {
        patched[payload_offset + 8 + i] = std::byte{0xFF};
    }
    CHECK(!coop::decode_packet(patched));
}

void test_native_state_round_trips() {
    for (const std::size_t size : {std::size_t{1}, std::size_t{76}, coop::kMaxNativeStateSize}) {
        coop::NativeState state;
        state.bytes.resize(size);
        for (std::size_t index = 0; index < size; ++index) {
            state.bytes[index] = static_cast<std::byte>(index & 0xFFU);
        }
        const auto packet = packet_with(state, 200);
        round_trip(packet);
        CHECK(coop::encode_packet(packet).size() == coop::kHeaderSize + 2 + size);
    }
}

void test_native_state_rejection() {
    for (const std::size_t size : {std::size_t{0}, coop::kMaxNativeStateSize + 1}) {
        bool threw = false;
        try {
            coop::NativeState state;
            state.bytes.assign(size, std::byte{1});
            static_cast<void>(coop::encode_packet(packet_with(state)));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }

    coop::NativeState state;
    state.bytes.assign(76, std::byte{0x5A});
    const auto original = coop::encode_packet(packet_with(state, 201));
    constexpr std::size_t length_offset = coop::kHeaderSize;

    auto zero_length = original;
    zero_length[length_offset] = std::byte{0};
    zero_length[length_offset + 1] = std::byte{0};
    CHECK(!coop::decode_packet(zero_length));

    auto oversized_length = original;
    constexpr auto oversized = coop::kMaxNativeStateSize + 1;
    oversized_length[length_offset] = static_cast<std::byte>(oversized >> 8);
    oversized_length[length_offset + 1] = static_cast<std::byte>(oversized & 0xFF);
    CHECK(!coop::decode_packet(oversized_length));

    auto shorter_declared_length = original;
    shorter_declared_length[length_offset + 1] = std::byte{75};
    CHECK(!coop::decode_packet(shorter_declared_length));

    auto longer_declared_length = original;
    longer_declared_length[length_offset + 1] = std::byte{77};
    CHECK(!coop::decode_packet(longer_declared_length));

    for (std::size_t size = 0; size < original.size(); ++size) {
        CHECK(!coop::decode_packet(std::span<const std::byte>(original.data(), size)));
    }

    auto trailing = original;
    trailing.push_back(std::byte{0});
    CHECK(!coop::decode_packet(trailing));
}

void test_native_state_capability_membership() {
    CHECK((coop::kDefaultCapabilities & coop::kCapabilityNativeState) != 0);
    CHECK((coop::kRequiredCapabilities & coop::kCapabilityNativeState) == 0);
}

}  // namespace

int main() {
    test_round_trips();
    test_header_rejection();
    test_payload_validation();
    test_delivery_mapping_and_flags();
    test_delivery_flag_validation();
    test_sequence_arithmetic();
    test_clock_round_trips();
    test_clock_malformed_decode();
    test_clock_encode_rejects_out_of_range_ticks();
    test_clock_decode_rejects_out_of_range_ticks();
    test_decoder_smoke_fuzz();
    test_decoder_mutation_corpus();
    test_native_state_round_trips();
    test_native_state_rejection();
    test_native_state_capability_membership();

    if (failures != 0) {
        std::cerr << failures << " protocol test(s) failed\n";
        return 1;
    }
    std::cout << "protocol tests passed\n";
    return 0;
}
