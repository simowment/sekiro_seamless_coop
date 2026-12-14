#include "auto_updater.hpp"

#include "coop_partner.hpp"
#include "module_directory.hpp"
#include "ui_prefs.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace auto_update {
namespace {

std::mutex g_status_mutex;
UpdateStatus g_status{};
std::mutex g_thread_mutex;
std::thread g_worker;
std::atomic<bool> g_running{false};
std::atomic<bool> g_cancel{false};

void set_status(UpdatePhase phase, std::string msg, std::string latest = {},
                std::string url = {}) {
    std::lock_guard lock(g_status_mutex);
    g_status.phase = phase;
    g_status.message = std::move(msg);
    if (!latest.empty()) g_status.latest_version = std::move(latest);
    if (!url.empty()) g_status.release_url = std::move(url);
}

bool compute_sha256_hex(std::span<const std::uint8_t> bytes, std::string& out_hex) noexcept {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hash_len = 0, cb_data = 0;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    bool ok = false;
    if (BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_len),
                          sizeof(hash_len), &cb_data, 0) == 0 &&
        hash_len == 32 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::array<std::uint8_t, 32> digest{};
        const NTSTATUS h1 =
            bytes.empty()
                ? 0
                : BCryptHashData(hash, const_cast<PUCHAR>(bytes.data()),
                                 static_cast<ULONG>(bytes.size()), 0);
        if (h1 == 0 && BCryptFinishHash(hash, digest.data(), hash_len, 0) == 0) {
            static constexpr char kHex[] = "0123456789abcdef";
            out_hex.clear();
            out_hex.reserve(64);
            for (std::uint8_t b : digest) {
                out_hex.push_back(kHex[(b >> 4) & 0x0Fu]);
                out_hex.push_back(kHex[b & 0x0Fu]);
            }
            ok = true;
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool file_sha256_hex(const std::filesystem::path& path, std::string& out_hex) noexcept {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<std::uint8_t> buf((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
    return compute_sha256_hex(buf, out_hex);
}

bool https_get_bytes(std::string_view url, std::vector<std::uint8_t>& out,
                     std::string& error_out) {
    out.clear();
    if (!is_trusted_release_url(url)) {
        error_out = "Untrusted update URL rejected";
        return false;
    }

    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc) ||
        uc.nScheme != INTERNET_SCHEME_HTTPS) {
        error_out = "Invalid HTTPS URL";
        return false;
    }

    HINTERNET session = WinHttpOpen(L"SekiroSeamlessCoop/0.2.0",
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        error_out = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 15000);
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));

    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET request = nullptr;
    bool ok = false;
    if (connect) {
        request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (request) {
            const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
            if (WinHttpSendRequest(request, headers, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA,
                                   0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr)) {
                DWORD status_code = 0;
                DWORD status_size = sizeof(status_code);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
                                    WINHTTP_NO_HEADER_INDEX);
                if (status_code == 200) {
                    std::array<std::uint8_t, 16384> chunk{};
                    while (!g_cancel.load()) {
                        DWORD available = 0;
                        if (!WinHttpQueryDataAvailable(request, &available)) {
                            error_out = "Network read interrupted";
                            break;
                        }
                        if (available == 0) {
                            ok = true;
                            break;
                        }
                        const DWORD to_read =
                            static_cast<DWORD>(std::min<std::size_t>(available, chunk.size()));
                        DWORD read_now = 0;
                        if (!WinHttpReadData(request, chunk.data(), to_read, &read_now)) {
                            error_out = "Network read failed";
                            break;
                        }
                        if (read_now == 0) {
                            ok = true;
                            break;
                        }
                        if (out.size() + read_now > kMaxDownloadBytes) {
                            error_out = "Update asset exceeds 32 MiB safety limit";
                            break;
                        }
                        out.insert(out.end(), chunk.begin(), chunk.begin() + read_now);
                    }
                } else if (status_code == 404) {
                    error_out = "No GitHub release published yet";
                } else {
                    error_out = "GitHub HTTP " + std::to_string(status_code);
                }
            } else {
                error_out = "Could not reach GitHub";
            }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok && !g_cancel.load();
}

void run_update_worker(bool allow_download) {
    struct Guard {
        ~Guard() { g_running.store(false); }
    } guard;

    set_status(UpdatePhase::checking, "Checking GitHub Releases...");

    const std::string api_url = std::string("https://api.github.com/repos/") + kGitHubOwner + "/" +
                                kGitHubRepo + "/releases/latest";
    std::vector<std::uint8_t> body;
    std::string err;
    if (!https_get_bytes(api_url, body, err)) {
        set_status(UpdatePhase::error, err);
        return;
    }
    const std::string_view json(reinterpret_cast<const char*>(body.data()), body.size());
    const auto release = parse_github_latest_release_json(json);
    if (!release) {
        set_status(UpdatePhase::error, "Malformed release metadata");
        return;
    }

    if (!is_newer_version(kCurrentVersion, release->tag_name)) {
        set_status(UpdatePhase::up_to_date, "Up to date (v" + std::string(kCurrentVersion) + ")",
                   release->tag_name, release->html_url);
        return;
    }

    if (!allow_download) {
        set_status(UpdatePhase::update_available,
                   "Update " + release->tag_name + " available on GitHub", release->tag_name,
                   release->html_url);
        sekiro106::coop_partner::post_event("Update " + release->tag_name +
                                            " available (open [Insert] menu)");
        return;
    }

    const ReleaseAsset* sums_asset = release->find_asset("SHA256SUMS.txt");
    if (!sums_asset) {
        set_status(UpdatePhase::update_available,
                   "Update " + release->tag_name + " found (missing SHA256SUMS.txt — manual update)",
                   release->tag_name, release->html_url);
        return;
    }

    set_status(UpdatePhase::downloading, "Downloading " + release->tag_name + " checksums...",
               release->tag_name, release->html_url);
    std::vector<std::uint8_t> sums_bytes;
    if (!https_get_bytes(sums_asset->download_url, sums_bytes, err)) {
        set_status(UpdatePhase::error, "Checksum download failed: " + err, release->tag_name,
                   release->html_url);
        return;
    }
    const auto sums = parse_sha256_sums(
        std::string_view(reinterpret_cast<const char*>(sums_bytes.data()), sums_bytes.size()));

    wchar_t dir_buf[MAX_PATH] = {};
    if (!module_directory(reinterpret_cast<const void*>(&run_update_worker), dir_buf, MAX_PATH)) {
        set_status(UpdatePhase::error, "Could not resolve mod directory", release->tag_name,
                   release->html_url);
        return;
    }
    const std::filesystem::path mod_dir(dir_buf);

    constexpr std::array<std::pair<const char*, bool>, 3> kManagedFiles{{
        {"sekiro_coop_prototype.dll", true},
        {"dinput8.dll", true},
        {"sekiro_coop_supported_builds.txt", false},
    }};

    std::size_t staged_count = 0;
    for (const auto& [fname, is_pe] : kManagedFiles) {
        const ReleaseAsset* asset = release->find_asset(fname);
        const auto sum_it = sums.find(fname);
        if (!asset || sum_it == sums.end()) continue;

        const std::filesystem::path live_path = mod_dir / fname;
        std::string current_hash;
        if (file_sha256_hex(live_path, current_hash) && current_hash == sum_it->second) {
            continue;  // Already identical on disk.
        }

        set_status(UpdatePhase::downloading,
                   "Downloading " + std::string(fname) + " (" + release->tag_name + ")...",
                   release->tag_name, release->html_url);
        std::vector<std::uint8_t> file_bytes;
        if (!https_get_bytes(asset->download_url, file_bytes, err)) {
            set_status(UpdatePhase::error, "Download failed: " + err, release->tag_name,
                       release->html_url);
            return;
        }
        std::string actual_hash;
        if (!compute_sha256_hex(file_bytes, actual_hash) || actual_hash != sum_it->second) {
            set_status(UpdatePhase::error, "SHA-256 mismatch for " + std::string(fname),
                       release->tag_name, release->html_url);
            return;
        }
        if (is_pe && !is_valid_x64_pe_header(file_bytes)) {
            set_status(UpdatePhase::error, "Invalid x64 PE header in " + std::string(fname),
                       release->tag_name, release->html_url);
            return;
        }

        const std::filesystem::path tmp_path = mod_dir / (std::string(fname) + ".tmp");
        const std::filesystem::path pending_path = mod_dir / (std::string(fname) + ".pending");
        {
            std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
            if (!out) {
                set_status(UpdatePhase::error,
                           "Update " + release->tag_name +
                               " found (game folder read-only — run as admin or update manually)",
                           release->tag_name, release->html_url);
                return;
            }
            out.write(reinterpret_cast<const char*>(file_bytes.data()),
                      static_cast<std::streamsize>(file_bytes.size()));
            if (!out.good()) {
                std::error_code ec;
                std::filesystem::remove(tmp_path, ec);
                set_status(UpdatePhase::error, "Failed writing staged update file",
                           release->tag_name, release->html_url);
                return;
            }
        }
        if (!MoveFileExW(tmp_path.c_str(), pending_path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            std::error_code ec;
            std::filesystem::remove(tmp_path, ec);
            set_status(UpdatePhase::error, "Could not stage " + std::string(fname),
                       release->tag_name, release->html_url);
            return;
        }
        ++staged_count;
    }

    if (staged_count == 0) {
        set_status(UpdatePhase::up_to_date, "Files already match " + release->tag_name,
                   release->tag_name, release->html_url);
        return;
    }

    set_status(UpdatePhase::update_staged,
               "Update " + release->tag_name + " ready — restart Sekiro to apply!",
               release->tag_name, release->html_url);
    sekiro106::coop_partner::post_event("Update " + release->tag_name +
                                        " downloaded! Restart game to apply.");
}

}  // namespace

void start_background_check_if_enabled() noexcept {
#if defined(SEKIRO_COOP_TEST_BUILD)
    return;
#else
    char headless_buf[8]{};
    char force_buf[8]{};
    const bool headless =
        GetEnvironmentVariableA("SEKIRO_COOP_HEADLESS", headless_buf, sizeof(headless_buf)) == 1 &&
        headless_buf[0] == '1';
    const bool force_test =
        GetEnvironmentVariableA("SEKIRO_COOP_TEST_AUTO_UPDATE", force_buf, sizeof(force_buf)) == 1 &&
        force_buf[0] == '1';
    if (headless && !force_test) return;

    const auto prefs = ui_prefs::current();
    if (!prefs.auto_update && !force_test) return;
    trigger_check(prefs.auto_download);
#endif
}

void trigger_check(bool allow_download) noexcept {
#if defined(SEKIRO_COOP_TEST_BUILD)
    (void)allow_download;
    return;
#else
    if (g_running.exchange(true)) return;
    g_cancel.store(false);
    try {
        std::lock_guard lock(g_thread_mutex);
        if (g_worker.joinable()) g_worker.join();
        g_worker = std::thread(run_update_worker, allow_download);
    } catch (...) {
        g_running.store(false);
    }
#endif
}

void shutdown() noexcept {
    g_cancel.store(true);
    std::lock_guard lock(g_thread_mutex);
    if (g_worker.joinable()) g_worker.join();
}

UpdateStatus status() noexcept {
    std::lock_guard lock(g_status_mutex);
    return g_status;
}

}  // namespace auto_update
