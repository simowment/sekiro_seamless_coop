#include "coop/protocol.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

int hex_nibble(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

bool parse_hex(std::string_view text, std::vector<std::byte>& bytes, std::string& error) {
    int high = -1;
    for (const char character : text) {
        if (std::isspace(static_cast<unsigned char>(character)) != 0 || character == ':' ||
            character == '-') {
            continue;
        }
        const int nibble = hex_nibble(character);
        if (nibble < 0) {
            error = "hex input contains an invalid character";
            return false;
        }
        if (high < 0) {
            high = nibble;
        } else {
            bytes.push_back(static_cast<std::byte>((high << 4) | nibble));
            high = -1;
        }
    }
    if (high >= 0) {
        error = "hex input contains an incomplete byte";
        return false;
    }
    if (bytes.size() > coop::kMaxDatagramSize) {
        error = "input exceeds the protocol datagram limit";
        return false;
    }
    return true;
}

bool read_file(const char* path, std::vector<std::byte>& bytes, std::string& error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = "cannot open packet file";
        return false;
    }
    std::vector<char> raw((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (!stream.eof() || raw.size() > coop::kMaxDatagramSize) {
        error = raw.size() > coop::kMaxDatagramSize ? "packet file exceeds the protocol limit"
                                                    : "cannot read packet file";
        return false;
    }
    bytes.reserve(raw.size());
    for (const char value : raw) {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
    }
    return true;
}

const char* type_name(coop::PacketType type) {
    switch (type) {
        case coop::PacketType::hello: return "hello";
        case coop::PacketType::welcome: return "welcome";
        case coop::PacketType::reject: return "reject";
        case coop::PacketType::reconnect: return "reconnect";
        case coop::PacketType::player_state: return "player_state";
        case coop::PacketType::heartbeat: return "heartbeat";
        case coop::PacketType::goodbye: return "goodbye";
        case coop::PacketType::clock_probe: return "clock_probe";
        case coop::PacketType::clock_reply: return "clock_reply";
        case coop::PacketType::native_state: return "native_state";
    }
    return "unknown";
}

void print_payload(const coop::PacketPayload& payload) {
    std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, coop::Hello>) {
                std::cout << "nonce=" << value.nonce << "\ncapabilities=0x" << std::hex
                          << value.capabilities << std::dec << "\nplayer_name=<redacted:"
                          << value.player_name.size() << " bytes>\nbuild_id=" << value.build_id << '\n';
            } else if constexpr (std::is_same_v<T, coop::Welcome>) {
                std::cout << "client_nonce=" << value.client_nonce << "\npeer_id=" << value.peer_id
                          << "\ncapabilities=0x" << std::hex << value.capabilities << std::dec
                          << "\nreconnect_token=<redacted>\nresumed="
                          << (value.resumed ? "true" : "false") << '\n';
            } else if constexpr (std::is_same_v<T, coop::Reject>) {
                std::cout << "client_nonce=" << value.client_nonce
                          << "\nreason=" << static_cast<unsigned int>(value.reason)
                          << "\nmessage=" << value.message << '\n';
            } else if constexpr (std::is_same_v<T, coop::Reconnect>) {
                std::cout << "nonce=" << value.nonce << "\npeer_id=" << value.peer_id
                          << "\ntoken=<redacted>\n";
            } else if constexpr (std::is_same_v<T, coop::PlayerState>) {
                std::cout << "sample_time_ms=" << value.sample_time_ms << "\nposition="
                          << value.position.x << ',' << value.position.y << ',' << value.position.z
                          << "\nyaw=" << value.yaw << "\nvelocity=" << value.velocity.x << ','
                          << value.velocity.y << ',' << value.velocity.z << '\n';
            } else if constexpr (std::is_same_v<T, coop::Heartbeat>) {
                std::cout << "heartbeat=true\n";
            } else if constexpr (std::is_same_v<T, coop::Goodbye>) {
                std::cout << "reason=" << static_cast<unsigned int>(value.reason) << '\n';
            } else if constexpr (std::is_same_v<T, coop::ClockProbe>) {
                std::cout << "clock_probe=true\n";
            } else if constexpr (std::is_same_v<T, coop::ClockReply>) {
                std::cout << "originate_tick=" << value.originate_tick
                          << "\nreceive_tick=" << value.receive_tick << '\n';
            } else if constexpr (std::is_same_v<T, coop::NativeState>) {
                std::cout << "bytes=" << value.bytes.size() << "\n";
            }
        },
        payload);
}

void usage(const char* executable) {
    std::cerr << "usage: " << executable << " <packet.bin>\n       " << executable
              << " --hex <hex-bytes>\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::byte> bytes;
    std::string error;
    if (argc == 2) {
        if (!read_file(argv[1], bytes, error)) {
            std::cerr << error << '\n';
            return 2;
        }
    } else if (argc == 3 && std::string_view(argv[1]) == "--hex") {
        if (!parse_hex(argv[2], bytes, error)) {
            std::cerr << error << '\n';
            return 2;
        }
    } else {
        usage(argv[0]);
        return 2;
    }

    const auto decoded = coop::decode_packet(bytes);
    if (!decoded) {
        std::cerr << "decode failed: " << decoded.error << '\n';
        return 1;
    }
    const auto& packet = *decoded.packet;
    std::cout << "protocol=" << coop::kProtocolMajor << '.' << packet.protocol_minor
              << "\ntype=" << type_name(coop::packet_type(packet.payload)) << "\nflags=0x" << std::hex
              << static_cast<unsigned int>(packet.flags) << "\nsession_id=0x" << packet.session_id
              << std::dec << "\nsender_id=" << packet.sender_id << "\nsequence=" << packet.sequence
              << "\ntick=" << packet.tick << '\n';
    print_payload(packet.payload);
    return 0;
}
