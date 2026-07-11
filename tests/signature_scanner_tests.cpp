#include "coop/signature_scanner.hpp"

#include <array>
#include <cstddef>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

void test_wildcards_and_hex_case() {
    const std::array bytes{
        std::byte{0x10}, std::byte{0x2A}, std::byte{0x30}, std::byte{0x40},
        std::byte{0x2A}, std::byte{0xFF}, std::byte{0x40},
    };
    const auto pattern = coop::MaskedBytePattern::parse("  2a\t? 40\n");
    CHECK(pattern.has_value());
    if (!pattern) return;

    const auto offsets = coop::scan_signature(bytes, *pattern, 2);
    CHECK(offsets.has_value());
    if (offsets) {
        CHECK(offsets->size() == 2);
        CHECK((*offsets)[0] == 1);
        CHECK((*offsets)[1] == 4);
    }

    const auto double_wildcard = coop::MaskedBytePattern::parse("2A ?? 40");
    CHECK(double_wildcard.has_value());
    if (double_wildcard) {
        CHECK(coop::scan_signature(bytes, *double_wildcard, 2).has_value());
    }
}

void test_malformed_patterns_are_rejected() {
    constexpr std::array<std::string_view, 10> malformed{
        "", " \t\r\n", "A", "AAA", "GG", "A?", "?A", "0xAA", "AA,BB", "???",
    };
    for (const std::string_view text : malformed) {
        CHECK(!coop::MaskedBytePattern::parse(text).has_value());
    }

    std::string oversized;
    oversized.reserve((coop::kMaxSignaturePatternBytes + 1) * 3);
    for (std::size_t index = 0; index <= coop::kMaxSignaturePatternBytes; ++index) {
        oversized += "AA ";
    }
    CHECK(!coop::MaskedBytePattern::parse(oversized).has_value());
}

void test_overlapping_matches_are_reported() {
    const std::array bytes{std::byte{0xAA}, std::byte{0xAA}, std::byte{0xAA}};
    const auto pattern = coop::MaskedBytePattern::parse("AA AA");
    CHECK(pattern.has_value());
    if (!pattern) return;

    const auto offsets = coop::scan_signature(bytes, *pattern, 2);
    CHECK(offsets.has_value());
    if (offsets) {
        CHECK(offsets->size() == 2);
        CHECK((*offsets)[0] == 0);
        CHECK((*offsets)[1] == 1);
    }
}

void test_span_edges_and_relative_offsets() {
    const std::array bytes{
        std::byte{0xDE}, std::byte{0xAA}, std::byte{0xBB}, std::byte{0xCC}, std::byte{0xAD},
    };
    const auto whole_pattern = coop::MaskedBytePattern::parse("DE AA BB CC AD");
    const auto inner_pattern = coop::MaskedBytePattern::parse("BB CC");
    const auto too_long = coop::MaskedBytePattern::parse("AA BB CC AD 00");
    CHECK(whole_pattern.has_value());
    CHECK(inner_pattern.has_value());
    CHECK(too_long.has_value());

    if (whole_pattern) {
        const auto offsets = coop::scan_signature(bytes, *whole_pattern, 1);
        CHECK(offsets.has_value());
        if (offsets) CHECK(offsets->size() == 1 && offsets->front() == 0);
    }
    if (inner_pattern) {
        const std::span<const std::byte> bounded(bytes.data() + 1, 3);
        const auto offsets = coop::scan_signature(bounded, *inner_pattern, 1);
        CHECK(offsets.has_value());
        if (offsets) CHECK(offsets->size() == 1 && offsets->front() == 1);
    }
    if (too_long) {
        CHECK(!coop::scan_signature(std::span<const std::byte>{}, *too_long, 1).has_value());
        const auto absent = coop::scan_signature(std::span<const std::byte>{}, *too_long, 0);
        CHECK(absent.has_value());
        if (absent) CHECK(absent->empty());
    }
}

void test_expected_match_count_fails_closed() {
    const std::array bytes{std::byte{0xAA}, std::byte{0xBB}, std::byte{0xAA}};
    const auto present = coop::MaskedBytePattern::parse("AA");
    const auto missing = coop::MaskedBytePattern::parse("CC");
    CHECK(present.has_value());
    CHECK(missing.has_value());
    if (!present || !missing) return;

    CHECK(!coop::scan_signature(bytes, *present, 1).has_value());
    CHECK(!coop::scan_signature(bytes, *missing, 1).has_value());

    const auto two = coop::scan_signature(bytes, *present, 2);
    CHECK(two.has_value());
    if (two) CHECK(two->size() == 2 && (*two)[0] == 0 && (*two)[1] == 2);

    const auto zero_absent = coop::scan_signature(bytes, *missing, 0);
    CHECK(zero_absent.has_value());
    if (zero_absent) CHECK(zero_absent->empty());
    CHECK(!coop::scan_signature(bytes, *present, 0).has_value());

    CHECK(!coop::scan_signature(bytes, *present, bytes.size() + 1).has_value());
    CHECK(!coop::scan_signature(bytes, *present,
                                std::numeric_limits<std::size_t>::max())
               .has_value());
}

}  // namespace

int main() {
    test_wildcards_and_hex_case();
    test_malformed_patterns_are_rejected();
    test_overlapping_matches_are_reported();
    test_span_edges_and_relative_offsets();
    test_expected_match_count_fails_closed();

    if (failures != 0) {
        std::cerr << failures << " signature scanner test(s) failed\n";
        return 1;
    }
    std::cout << "signature scanner tests passed\n";
    return 0;
}
