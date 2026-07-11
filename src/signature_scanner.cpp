#include "coop/signature_scanner.hpp"

#include <utility>

namespace coop {
namespace {

bool is_ascii_whitespace(char value) noexcept {
    return value == ' ' || value == '\t' || value == '\n' || value == '\r' ||
           value == '\f' || value == '\v';
}

int hex_value(char value) noexcept {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

}  // namespace

MaskedBytePattern::MaskedBytePattern(std::vector<std::byte> bytes,
                                     std::vector<std::uint8_t> constrained) noexcept
    : bytes_(std::move(bytes)), constrained_(std::move(constrained)) {}

std::optional<MaskedBytePattern> MaskedBytePattern::parse(std::string_view text) {
    std::vector<std::byte> bytes;
    std::vector<std::uint8_t> constrained;

    std::size_t cursor = 0;
    while (cursor < text.size()) {
        while (cursor < text.size() && is_ascii_whitespace(text[cursor])) ++cursor;
        if (cursor == text.size()) break;

        const std::size_t token_begin = cursor;
        while (cursor < text.size() && !is_ascii_whitespace(text[cursor])) ++cursor;
        const std::string_view token = text.substr(token_begin, cursor - token_begin);
        if (bytes.size() >= kMaxSignaturePatternBytes) return std::nullopt;

        if (token == "?" || token == "??") {
            bytes.push_back(std::byte{0});
            constrained.push_back(0U);
            continue;
        }
        if (token.size() != 2) return std::nullopt;

        const int high = hex_value(token[0]);
        const int low = hex_value(token[1]);
        if (high < 0 || low < 0) return std::nullopt;

        const auto value = static_cast<unsigned int>((high * 16) + low);
        bytes.push_back(static_cast<std::byte>(value));
        constrained.push_back(1U);
    }

    if (bytes.empty()) return std::nullopt;
    return MaskedBytePattern(std::move(bytes), std::move(constrained));
}

bool MaskedBytePattern::matches_at(std::span<const std::byte> bytes,
                                   std::size_t offset) const noexcept {
    for (std::size_t index = 0; index < bytes_.size(); ++index) {
        if (constrained_[index] != 0U && bytes[offset + index] != bytes_[index]) return false;
    }
    return true;
}

std::optional<SignatureOffsets> scan_signature(std::span<const std::byte> bytes,
                                               const MaskedBytePattern& pattern,
                                               std::size_t expected_match_count) {
    if (pattern.size() > bytes.size()) {
        if (expected_match_count == 0) return SignatureOffsets{};
        return std::nullopt;
    }

    const std::size_t candidate_count = bytes.size() - pattern.size() + 1;
    if (expected_match_count > candidate_count) return std::nullopt;

    SignatureOffsets offsets;
    for (std::size_t offset = 0; offset < candidate_count; ++offset) {
        if (!pattern.matches_at(bytes, offset)) continue;
        if (offsets.size() == expected_match_count) return std::nullopt;
        offsets.push_back(offset);
    }

    if (offsets.size() != expected_match_count) return std::nullopt;
    return offsets;
}

}  // namespace coop
