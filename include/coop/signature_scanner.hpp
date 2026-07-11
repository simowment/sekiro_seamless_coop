#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace coop {

inline constexpr std::size_t kMaxSignaturePatternBytes = 4'096;

using SignatureOffsets = std::vector<std::size_t>;

class MaskedBytePattern final {
public:
    // Tokens are separated by ASCII whitespace. Each token must be exactly two
    // hexadecimal digits or a wildcard written as "?" or "??".
    [[nodiscard]] static std::optional<MaskedBytePattern> parse(std::string_view text);

    [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }

private:
    friend std::optional<SignatureOffsets> scan_signature(
        std::span<const std::byte> bytes,
        const MaskedBytePattern& pattern,
        std::size_t expected_match_count);

    MaskedBytePattern(std::vector<std::byte> bytes,
                      std::vector<std::uint8_t> constrained) noexcept;

    [[nodiscard]] bool matches_at(std::span<const std::byte> bytes,
                                  std::size_t offset) const noexcept;

    std::vector<std::byte> bytes_;
    std::vector<std::uint8_t> constrained_;
};

// Offsets are relative to the beginning of bytes. Overlapping matches count.
// A result is returned only when the number of matches is exactly
// expected_match_count; absence and unexpected duplicates therefore fail closed.
[[nodiscard]] std::optional<SignatureOffsets> scan_signature(
    std::span<const std::byte> bytes,
    const MaskedBytePattern& pattern,
    std::size_t expected_match_count);

}  // namespace coop
