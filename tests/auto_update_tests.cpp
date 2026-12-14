#include "auto_update_model.hpp"
#include "ui_prefs.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <filesystem>
#include <iostream>
#include <vector>

namespace {

int failures = 0;
#define CHECK(expr)                                                     \
    do {                                                                \
        if (!(expr)) {                                                  \
            std::cerr << __LINE__ << ": FAIL: " #expr "\n";             \
            ++failures;                                                 \
        }                                                               \
    } while (false)

}  // namespace

int main() {
    using namespace auto_update;

    // 1. SemVer parsing & ordering.
    const auto v020 = parse_semver("v0.2.0");
    const auto v021 = parse_semver("0.2.1");
    const auto v100 = parse_semver("v1.0.0-rc1");
    CHECK(v020.has_value() && v020->major == 0 && v020->minor == 2 && v020->patch == 0);
    CHECK(v021.has_value() && *v021 > *v020);
    CHECK(v100.has_value() && *v100 > *v021);
    CHECK(is_newer_version("0.2.0", "v0.2.1"));
    CHECK(is_newer_version("v0.2.0", "v1.0.0"));
    CHECK(!is_newer_version("0.2.0", "v0.2.0"));
    CHECK(!is_newer_version("0.2.1", "v0.2.0"));
    CHECK(!parse_semver("not-a-version").has_value());
    CHECK(!parse_semver("1.2").has_value());

    // 2. Trusted HTTPS host validation.
    CHECK(is_trusted_release_url("https://api.github.com/repos/simowment/sekiro_seamless_coop/releases/latest"));
    CHECK(is_trusted_release_url("https://github.com/simowment/sekiro_seamless_coop/releases/download/v0.2.1/sekiro_coop_prototype.dll"));
    CHECK(is_trusted_release_url("https://objects.githubusercontent.com/github-production-release-asset-123/foo"));
    CHECK(is_trusted_release_url("https://release-assets.githubusercontent.com/foo"));
    CHECK(!is_trusted_release_url("http://github.com/simowment/sekiro_seamless_coop/releases"));
    CHECK(!is_trusted_release_url("https://evil.example.com/sekiro_coop_prototype.dll"));
    CHECK(!is_trusted_release_url("https://github.com@evil.example.com/file"));

    // 3. GitHub /releases/latest JSON parser (including escaped characters & untrusted asset rejection).
    constexpr std::string_view kSampleJson = R"({
      "html_url": "https://github.com/simowment/sekiro_seamless_coop/releases/tag/v0.3.0",
      "tag_name": "v0.3.0",
      "assets": [
        {
          "name": "sekiro_coop_prototype.dll",
          "browser_download_url": "https://github.com/simowment/sekiro_seamless_coop/releases/download/v0.3.0/sekiro_coop_prototype.dll"
        },
        {
          "name": "SHA256SUMS.txt",
          "browser_download_url": "https://github.com/simowment/sekiro_seamless_coop/releases/download/v0.3.0/SHA256SUMS.txt"
        },
        {
          "name": "evil.dll",
          "browser_download_url": "https://evil.example.com/evil.dll"
        }
      ]
    })";
    const auto rel = parse_github_latest_release_json(kSampleJson);
    CHECK(rel.has_value());
    CHECK(rel->tag_name == "v0.3.0");
    CHECK(rel->assets.size() == 2);  // untrusted host filtered out
    CHECK(rel->find_asset("sekiro_coop_prototype.dll") != nullptr);
    CHECK(rel->find_asset("SHA256SUMS.txt") != nullptr);
    CHECK(rel->find_asset("evil.dll") == nullptr);
    CHECK(!parse_github_latest_release_json("{}").has_value());

    // 4. SHA256SUMS.txt parser (case normalization & path traversal rejection).
    constexpr std::string_view kSampleSums =
        "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  sekiro_coop_prototype.dll\r\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef *dinput8.dll\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  ../escape.dll\n"
        "short_bad_hash  sekiro_coop_supported_builds.txt\n";
    const auto sums = parse_sha256_sums(kSampleSums);
    CHECK(sums.size() == 2);
    CHECK(sums.at("sekiro_coop_prototype.dll") ==
          "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
    CHECK(sums.at("dinput8.dll") ==
          "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

    // 5. x64 PE header sanity check.
    std::vector<std::uint8_t> fake_pe(0x200, 0);
    fake_pe[0] = 'M';
    fake_pe[1] = 'Z';
    const std::uint32_t pe_off = 0x80;
    std::memcpy(fake_pe.data() + 0x3C, &pe_off, 4);
    fake_pe[pe_off + 0] = 'P';
    fake_pe[pe_off + 1] = 'E';
    const std::uint16_t amd64 = 0x8664;
    std::memcpy(fake_pe.data() + pe_off + 4, &amd64, 2);
    CHECK(is_valid_x64_pe_header(fake_pe));

    const std::uint16_t x86 = 0x014C;
    std::memcpy(fake_pe.data() + pe_off + 4, &x86, 2);
    CHECK(!is_valid_x64_pe_header(fake_pe));

    std::vector<std::uint8_t> html(0x200, ' ');
    std::memcpy(html.data(), "<html>404</html>", 16);
    CHECK(!is_valid_x64_pe_header(html));

    // 6. UI & Updater preferences INI round-trip.
    const std::filesystem::path temp_ini =
        std::filesystem::temp_directory_path() /
        ("sekiro_coop_ui_prefs_test_" + std::to_string(GetCurrentProcessId()) + ".ini");
    std::error_code ec;
    std::filesystem::remove(temp_ini, ec);

    ui_prefs::UiPrefs custom{};
    custom.show_hud = false;
    custom.fromsoft_party_hud = true;
    custom.show_status_strip = true;
    custom.phantom_appearance = true;
    custom.auto_update = false;
    custom.auto_download = false;
    CHECK(ui_prefs::save_to_ini(temp_ini.c_str(), custom));
    const auto loaded = ui_prefs::load_from_ini(temp_ini.c_str());
    CHECK(loaded == custom);
    std::filesystem::remove(temp_ini, ec);

    std::cout << failures << " failures\n";
    return failures != 0;
}
