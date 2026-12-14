#pragma once

// Pure deterministic model for GitHub Releases auto-update parsing, version comparison,
// HTTPS host allowlisting, SHA256SUMS verification, and x64 PE validation.

#include <algorithm>
#include <array>
#include <cctype>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace auto_update {

inline constexpr char kCurrentVersion[] = "0.2.0";
inline constexpr char kGitHubOwner[] = "simowment";
inline constexpr char kGitHubRepo[] = "sekiro_seamless_coop";
inline constexpr std::size_t kMaxDownloadBytes = 32u * 1024u * 1024u;  // 32 MiB hard ceiling

struct SemVer {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;

    auto operator<=>(const SemVer&) const = default;
};

[[nodiscard]] inline std::optional<SemVer> parse_semver(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
    const std::size_t suffix = text.find_first_of("-+ \t\r\n");
    if (suffix != std::string_view::npos) text = text.substr(0, suffix);

    std::array<std::uint32_t, 3> parts{};
    std::size_t pos = 0;
    for (std::size_t idx = 0; idx < 3; ++idx) {
        if (pos >= text.size()) return std::nullopt;
        const std::size_t dot = text.find('.', pos);
        const std::string_view seg =
            (idx < 2) ? (dot == std::string_view::npos ? std::string_view{} : text.substr(pos, dot - pos))
                      : text.substr(pos);
        if (seg.empty() || seg.size() > 9) return std::nullopt;
        std::uint64_t val = 0;
        for (char c : seg) {
            if (c < '0' || c > '9') return std::nullopt;
            val = val * 10u + static_cast<std::uint64_t>(c - '0');
        }
        parts[idx] = static_cast<std::uint32_t>(val);
        if (idx < 2) {
            if (dot == std::string_view::npos) return std::nullopt;
            pos = dot + 1;
        }
    }
    return SemVer{parts[0], parts[1], parts[2]};
}

[[nodiscard]] inline bool is_newer_version(std::string_view current,
                                           std::string_view candidate) noexcept {
    const auto cur = parse_semver(current);
    const auto cand = parse_semver(candidate);
    return cur.has_value() && cand.has_value() && (*cand > *cur);
}

[[nodiscard]] inline bool is_trusted_release_url(std::string_view url) noexcept {
    constexpr std::string_view kHttps = "https://";
    if (!url.starts_with(kHttps)) return false;
    const std::string_view rest = url.substr(kHttps.size());
    const std::size_t end = rest.find_first_of("/:?#");
    const std::string_view host =
        (end == std::string_view::npos) ? rest : rest.substr(0, end);
    if (host.empty() || host.find('@') != std::string_view::npos) return false;
    return host == "github.com" || host == "api.github.com" ||
           host == "objects.githubusercontent.com" ||
           host == "release-assets.githubusercontent.com" ||
           host == "github-releases.githubusercontent.com";
}

struct ReleaseAsset {
    std::string name;
    std::string download_url;
};

struct ReleaseInfo {
    std::string tag_name;
    std::string html_url;
    std::vector<ReleaseAsset> assets;

    [[nodiscard]] const ReleaseAsset* find_asset(std::string_view asset_name) const noexcept {
        for (const auto& a : assets) {
            if (a.name == asset_name) return &a;
        }
        return nullptr;
    }
};

namespace detail {

inline void skip_ws(std::string_view s, std::size_t& pos) noexcept {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

inline bool read_json_string(std::string_view s, std::size_t& pos, std::string& out) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        const char ch = s[pos++];
        if (ch == '"') return true;
        if (ch == '\\') {
            if (pos >= s.size()) return false;
            const char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return false;
}

inline bool find_json_key_string(std::string_view obj, std::string_view key, std::string& out) {
    const std::string needle = "\"" + std::string(key) + "\"";
    std::size_t search = 0;
    while (search < obj.size()) {
        const std::size_t hit = obj.find(needle, search);
        if (hit == std::string_view::npos) return false;
        std::size_t pos = hit + needle.size();
        skip_ws(obj, pos);
        if (pos < obj.size() && obj[pos] == ':') {
            ++pos;
            return read_json_string(obj, pos, out);
        }
        search = hit + needle.size();
    }
    return false;
}

}  // namespace detail

// Parses the subset of GitHub's GET /repos/{owner}/{repo}/releases/latest JSON needed for updates.
[[nodiscard]] inline std::optional<ReleaseInfo> parse_github_latest_release_json(
    std::string_view json) {
    ReleaseInfo info{};
    if (!detail::find_json_key_string(json, "tag_name", info.tag_name) || info.tag_name.empty()) {
        return std::nullopt;
    }
    detail::find_json_key_string(json, "html_url", info.html_url);

    const std::size_t assets_key = json.find("\"assets\"");
    if (assets_key != std::string_view::npos) {
        std::size_t pos = assets_key + 8;
        detail::skip_ws(json, pos);
        if (pos < json.size() && json[pos] == ':') {
            ++pos;
            detail::skip_ws(json, pos);
            if (pos < json.size() && json[pos] == '[') {
                ++pos;
                int depth = 0;
                std::size_t obj_start = std::string_view::npos;
                bool in_str = false;
                for (; pos < json.size(); ++pos) {
                    const char c = json[pos];
                    if (in_str) {
                        if (c == '\\' && pos + 1 < json.size()) {
                            ++pos;
                        } else if (c == '"') {
                            in_str = false;
                        }
                        continue;
                    }
                    if (c == '"') {
                        in_str = true;
                    } else if (c == '{') {
                        if (depth == 0) obj_start = pos;
                        ++depth;
                    } else if (c == '}') {
                        if (depth > 0) --depth;
                        if (depth == 0 && obj_start != std::string_view::npos) {
                            const std::string_view obj = json.substr(obj_start, pos - obj_start + 1);
                            ReleaseAsset asset{};
                            if (detail::find_json_key_string(obj, "name", asset.name) &&
                                detail::find_json_key_string(obj, "browser_download_url",
                                                             asset.download_url) &&
                                !asset.name.empty() &&
                                is_trusted_release_url(asset.download_url)) {
                                info.assets.push_back(std::move(asset));
                            }
                            obj_start = std::string_view::npos;
                        }
                    } else if (c == ']' && depth == 0) {
                        break;
                    }
                }
            }
        }
    }
    return info;
}

// Parses standard SHA256SUMS.txt lines ("<64-hex>  <filename>" or "<64-hex> *<filename>").
[[nodiscard]] inline std::unordered_map<std::string, std::string> parse_sha256_sums(
    std::string_view text) {
    std::unordered_map<std::string, std::string> result;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = (eol < text.size()) ? (eol + 1) : text.size();
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        if (line.size() < 66) continue;
        std::string hash;
        hash.reserve(64);
        bool hex_ok = true;
        for (std::size_t i = 0; i < 64; ++i) {
            const auto ch = static_cast<unsigned char>(line[i]);
            if (!std::isxdigit(ch)) {
                hex_ok = false;
                break;
            }
            hash.push_back(static_cast<char>(std::tolower(ch)));
        }
        if (!hex_ok || (line[64] != ' ' && line[64] != '\t')) continue;
        std::string_view name = line.substr(64);
        while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
            name.remove_prefix(1);
        }
        if (!name.empty() && name.front() == '*') name.remove_prefix(1);
        if (name.empty() || name.find('/') != std::string_view::npos ||
            name.find('\\') != std::string_view::npos || name.find("..") != std::string_view::npos) {
            continue;
        }
        result.emplace(std::string(name), std::move(hash));
    }
    return result;
}

// Verifies a downloaded DLL buffer starts with a valid Windows x64 PE header.
[[nodiscard]] inline bool is_valid_x64_pe_header(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < 0x100 || bytes[0] != 'M' || bytes[1] != 'Z') return false;
    std::uint32_t pe_offset = 0;
    std::memcpy(&pe_offset, bytes.data() + 0x3C, 4);
    if (pe_offset < 0x40 || static_cast<std::size_t>(pe_offset) + 6u > bytes.size()) return false;
    if (bytes[pe_offset] != 'P' || bytes[pe_offset + 1] != 'E' ||
        bytes[pe_offset + 2] != 0 || bytes[pe_offset + 3] != 0) {
        return false;
    }
    std::uint16_t machine = 0;
    std::memcpy(&machine, bytes.data() + pe_offset + 4, 2);
    return machine == 0x8664u;
}

}  // namespace auto_update
