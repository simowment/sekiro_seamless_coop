#include "runtime_abi.hpp"
#include "sekiro_1_06_lifecycle_hook.hpp"
#include "sekiro_1_06_local_player_reader.hpp"
#include "sekiro_1_06_net_player_hook.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "game_thread_mailbox.hpp"

#if defined(COOP_HAS_GNS)
#include "coop/gns_transport.hpp"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include "coop/clock.hpp"
#include "coop/logger.hpp"
#include "coop/protocol.hpp"
#include "coop/random.hpp"
#include "coop/session.hpp"
#include "coop/udp_transport.hpp"

namespace {

// Worker tick interval — ~60 Hz
constexpr auto kWorkerTickInterval = std::chrono::milliseconds{16};

// Fixed build identifier for this project version
constexpr const char* kBuildId = "sekiro-1.6.0.0";
constexpr wchar_t kSupportedBuildsManifestName[] = L"sekiro_coop_supported_builds.txt";
constexpr std::string_view kSupportedBuildsManifestHeader =
    "sekiro-coop-supported-builds-v1";
constexpr std::size_t kSha256DigestSize = 32;
constexpr std::size_t kSha256HexSize = kSha256DigestSize * 2;
constexpr std::size_t kMaxSupportedBuildsManifestSize = 64 * 1024;
constexpr std::size_t kHashReadBufferSize = 64 * 1024;

// -----------------------------------------------------------------------
// Module-global state
// -----------------------------------------------------------------------

std::atomic_bool g_initialized{false};
std::atomic_bool g_worker_stop{false};
HMODULE          g_module{};
// ponytail: process-lifetime allocation avoids std::thread's terminating
// destructor when the host exits without calling the explicit shutdown ABI.
std::thread*     g_worker{};
std::mutex       g_mutex;          // protects session, cached status
std::mutex       g_lifecycle_mutex; // serializes initialize / shutdown

std::unique_ptr<coop::CoopSession> g_session;
std::unique_ptr<Sekiro106LocalPlayerReader> g_local_player_reader;
std::unique_ptr<Sekiro106NetPlayerHook> g_net_player_hook;
bool g_hook_installed = false;

// Net player hook installation state.
// g_hook_install_requested is a one-shot guard: the worker sets it to true
// when it first enqueues install_hook on the game thread. If install fails
// (no network modules found), it is reset to false so the worker can retry
// on a subsequent frame.
std::atomic<bool> g_hook_install_requested{false};
// Retry cooldown for install_hook — prevents log flooding at 60fps when
// no network modules are found. Counts ticks since last attempt.
std::atomic<int> g_hook_retry_cooldown{0};
constexpr int kHookRetryIntervalTicks = 60;  // ~1 second at 60Hz

// Cached status fields copied from session under g_mutex so query_status
// can read them without touching the session object.
std::uint32_t g_status_initialized{};
std::uint32_t g_status_session_state{};
std::uint16_t g_status_bound_port{};
std::uint64_t g_status_sent_packets{};
std::uint64_t g_status_received_packets{};
std::uint64_t g_status_remote_state_samples{};
std::uint64_t g_status_graceful_disconnects{};
std::uint32_t g_status_hook_installed{};
std::uint32_t g_status_hook_thread_id{};
std::uint64_t g_status_hook_calls{};

// -----------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------

void reset_status() {
    g_status_initialized = 0;
    g_status_session_state = 0;
    g_status_bound_port = 0;
    g_status_sent_packets = 0;
    g_status_received_packets = 0;
    g_status_remote_state_samples = 0;
    g_status_graceful_disconnects = 0;
    g_status_hook_installed = 0;
    g_status_hook_thread_id = 0;
    g_status_hook_calls = 0;
}

bool is_upper_hex_sha256(std::string_view value) noexcept {
    if (value.size() != kSha256HexSize) return false;
    for (const char character : value) {
        const bool digit = character >= '0' && character <= '9';
        const bool upper_hex = character >= 'A' && character <= 'F';
        if (!digit && !upper_hex) return false;
    }
    return true;
}

bool is_profile_id(std::string_view value) noexcept {
    if (value.empty() || value.size() > 64) return false;
    for (const char character : value) {
        const bool alphanumeric = (character >= 'a' && character <= 'z') ||
                                  (character >= 'A' && character <= 'Z') ||
                                  (character >= '0' && character <= '9');
        if (!alphanumeric && character != '-' && character != '_' && character != '.') {
            return false;
        }
    }
    return true;
}

bool hash_file_sha256(const std::filesystem::path& path, std::string& digest,
                    std::string& error) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING,
                                    FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "cannot open executable for hashing";
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    DWORD object_size{};
    DWORD property_size{};
    std::vector<UCHAR> hash_object;
    std::array<UCHAR, kSha256DigestSize> hash_bytes{};
    std::array<char, kHashReadBufferSize> buffer{};

    auto cleanup = [&]() noexcept {
        if (hash != nullptr) BCryptDestroyHash(hash);
        if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
    };

    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size),
                          &property_size, 0) != 0 ||
        object_size == 0) {
        cleanup();
        error = "cannot initialize SHA-256 provider";
        return false;
    }

    hash_object.resize(object_size);
    if (BCryptCreateHash(algorithm, &hash, hash_object.data(), object_size,
                         nullptr, 0, 0) != 0) {
        cleanup();
        error = "cannot create SHA-256 hash";
        return false;
    }

    while (true) {
        DWORD count{};
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                      &count, nullptr)) {
            cleanup();
            error = "cannot read executable for hashing";
            return false;
        }
        if (count == 0) break;
        if (
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()),
                           count, 0) != 0) {
            cleanup();
            error = "cannot update executable SHA-256";
            return false;
        }
    }
    if (BCryptFinishHash(hash, hash_bytes.data(),
                         static_cast<ULONG>(hash_bytes.size()), 0) != 0) {
        cleanup();
        error = "cannot finish executable SHA-256";
        return false;
    }
    cleanup();

    constexpr char kHexDigits[] = "0123456789ABCDEF";
    digest.resize(kSha256HexSize);
    for (std::size_t index = 0; index < hash_bytes.size(); ++index) {
        const auto byte = hash_bytes[index];
        digest[index * 2] = kHexDigits[byte >> 4U];
        digest[index * 2 + 1] = kHexDigits[byte & 0x0FU];
    }
    return true;
}

bool verify_supported_build(std::string& profile_id, std::string& error) {
    profile_id.clear();
    std::array<wchar_t, 32'768> executable_path{};
    const DWORD executable_length = GetModuleFileNameW(
        nullptr, executable_path.data(), static_cast<DWORD>(executable_path.size()));
    if (executable_length == 0 ||
        executable_length >= static_cast<DWORD>(executable_path.size())) {
        error = "cannot locate the host executable";
        return false;
    }

    std::array<wchar_t, 32'768> runtime_path{};
    const DWORD runtime_length = GetModuleFileNameW(
        g_module, runtime_path.data(), static_cast<DWORD>(runtime_path.size()));
    if (runtime_length == 0 ||
        runtime_length >= static_cast<DWORD>(runtime_path.size())) {
        error = "cannot locate the runtime module";
        return false;
    }

    const std::filesystem::path manifest_path =
        std::filesystem::path(runtime_path.data()).parent_path() /
        kSupportedBuildsManifestName;
    std::error_code size_error;
    const auto manifest_size = std::filesystem::file_size(manifest_path, size_error);
    if (size_error) {
        error = "supported-build manifest is missing or unreadable";
        return false;
    }
    if (manifest_size == 0 || manifest_size > kMaxSupportedBuildsManifestSize) {
        error = "supported-build manifest size is invalid";
        return false;
    }

    std::ifstream manifest(manifest_path, std::ios::binary);
    if (!manifest) {
        error = "supported-build manifest is unreadable";
        return false;
    }

    std::string executable_hash;
    if (!hash_file_sha256(executable_path.data(), executable_hash, error)) return false;

    std::string line;
    if (!std::getline(manifest, line)) {
        error = "supported-build manifest is empty";
        return false;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kSupportedBuildsManifestHeader) {
        error = "supported-build manifest header is invalid";
        return false;
    }

    std::vector<std::string> profiles;
    std::vector<std::string> hashes;
    bool supported = false;
    std::size_t parsed_size = line.size() + 1;
    while (std::getline(manifest, line)) {
        parsed_size += line.size() + 1;
        if (parsed_size > kMaxSupportedBuildsManifestSize) {
            error = "supported-build manifest exceeds the size limit";
            return false;
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto separator = line.find(' ');
        if (separator == std::string::npos || line.find(' ', separator + 1) != std::string::npos) {
            error = "supported-build manifest record is malformed";
            return false;
        }
        const std::string profile = line.substr(0, separator);
        const std::string hash_text = line.substr(separator + 1);
        if (!is_profile_id(profile) || !is_upper_hex_sha256(hash_text)) {
            error = "supported-build manifest record is invalid";
            return false;
        }
        for (std::size_t index = 0; index < profiles.size(); ++index) {
            if (profiles[index] == profile || hashes[index] == hash_text) {
                error = "supported-build manifest contains a duplicate";
                return false;
            }
        }
        profiles.push_back(profile);
        hashes.push_back(hash_text);
        if (hash_text == executable_hash) {
            supported = true;
            profile_id = profile;
        }
    }
    if (!manifest.eof()) {
        error = "supported-build manifest read failed";
        return false;
    }
    if (profiles.empty()) {
        error = "supported-build manifest has no records";
        return false;
    }
    if (!supported) {
        error = "host executable is not in the supported-build manifest";
        return false;
    }
    return true;
}

#if defined(COOP_HAS_GNS)
bool is_gns_transport_configured() {
    std::array<wchar_t, 32'768> runtime_path{};
    const DWORD runtime_length = GetModuleFileNameW(
        g_module, runtime_path.data(), static_cast<DWORD>(runtime_path.size()));
    if (runtime_length == 0 || runtime_length >= runtime_path.size()) {
        return false;
    }
    const std::filesystem::path ini_path =
        std::filesystem::path(runtime_path.data()).parent_path() /
        L"sekiro_coop.ini";

    std::array<wchar_t, 64> transport_buf{};
    GetPrivateProfileStringW(L"network", L"transport", L"udp",
                             transport_buf.data(), static_cast<DWORD>(transport_buf.size()),
                             ini_path.c_str());
    return wcscmp(transport_buf.data(), L"gns") == 0;
}
#endif

std::uint32_t runtime_session_state(coop::SessionState state) noexcept {
    switch (state) {
        case coop::SessionState::stopped: return kSekiroCoopSessionStopped;
        case coop::SessionState::listening: return kSekiroCoopSessionListening;
        case coop::SessionState::connecting: return kSekiroCoopSessionConnecting;
        case coop::SessionState::connected: return kSekiroCoopSessionConnected;
        case coop::SessionState::failed: return kSekiroCoopSessionFailed;
    }
    return kSekiroCoopSessionFailed;
}

void publish_session_status() {
    if (g_session) {
        g_status_initialized = 1;
        g_status_session_state = runtime_session_state(g_session->state());
        g_status_bound_port = g_session->bound_port();
        const auto& stats = g_session->stats();
        g_status_sent_packets = stats.sent_packets;
        g_status_received_packets = stats.received_packets;
        g_status_remote_state_samples = stats.remote_state_samples;
        g_status_graceful_disconnects = stats.graceful_disconnects;
    } else {
        reset_status();
    }
}

// -----------------------------------------------------------------------
// Worker thread — sole caller of session->tick()
// -----------------------------------------------------------------------

void worker_main() {
    bool exception_exit = false;
    try {
        coop::SteadyClock clock;
#if defined(SEKIRO_COOP_TEST_BUILD)
        const auto origin = clock.now();
#endif

        while (!g_worker_stop.load()) {
            const auto tick_start = clock.now();

#if defined(SEKIRO_COOP_TEST_BUILD)
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    tick_start - origin).count();
            const auto clamped = (elapsed < 0) ? std::uint64_t{0}
                 : (static_cast<std::uint64_t>(elapsed) > coop::kMaxSessionTickMs)
                       ? coop::kMaxSessionTickMs
                       : static_cast<std::uint64_t>(elapsed);
#endif

            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (g_session) {
                    std::optional<coop::PlayerState> state;
#if defined(SEKIRO_COOP_TEST_BUILD)
                    coop::PlayerState placeholder{};
                    placeholder.sample_time_ms = clamped;
                    state = placeholder;
#else
                    if (g_local_player_reader) state = g_local_player_reader->read();
#endif
                    g_session->tick(state);
                    publish_session_status();
                    const auto current_state = g_session->state();

#if !defined(SEKIRO_COOP_TEST_BUILD)
                    if (current_state == coop::SessionState::connected) {
                        if (auto remote_state = g_session->latest_remote_state()) {
                            // Publish latest peer state to the cross-thread
                            // bridge so the lifecycle canary can drive the
                            // spawned phantom's transform on the game thread.
                            sekiro106::peer_position::set_latest(*remote_state);

                            // Update the remote state for the callback.
                            // This is thread-safe: set_remote_state uses an
                            // atomic pointer to a static buffer.
                            if (g_net_player_hook) {
                                g_net_player_hook->set_remote_state(*remote_state);

                                // Install the vtable hook on the game thread.
                                // The hook patches an existing character's
                                // network module vtable, replacing the
                                // per-frame state callback with our own.
                                // Retry with cooldown to prevent log flooding.
                                // First attempt is immediate; subsequent
                                // attempts wait kHookRetryIntervalTicks.
                                if (g_hook_retry_cooldown.load(
                                        std::memory_order_relaxed) > 0) {
                                    g_hook_retry_cooldown.fetch_sub(1,
                                        std::memory_order_relaxed);
                                } else if (!g_hook_install_requested.exchange(true)) {
                                    GameThreadMailbox::instance().enqueue(
                                        []() noexcept {
                                            if (g_net_player_hook &&
                                                !g_net_player_hook->is_hooked()) {
                                                if (!g_net_player_hook->install_hook()) {
                                                    // No network modules found yet —
                                                    // arm cooldown and reset.
                                                    g_hook_install_requested
                                                        .store(false);
                                                    g_hook_retry_cooldown.store(
                                                        kHookRetryIntervalTicks,
                                                        std::memory_order_relaxed);
                                                }
                                            }
                                        });
                                }
                            }
                        } else {
                            // No remote state — clear the callback data.
                            if (g_net_player_hook) {
                                g_net_player_hook->clear_remote_state();
                            }
                        }
                    } else {
                        sekiro106::peer_position::set_latest(std::nullopt);
                        if (g_net_player_hook) {
                            g_net_player_hook->clear_remote_state();
                        }
                    }
#endif

                    // Auto-spawn on first transition to connected. We arm
                    // the spawn attempt on the game thread via the mailbox
                    // so FUN_140a4c910 / FUN_1408e6b50 only run from the
                    // verified game-thread context. Cooldown inside the
                    // hook prevents log flooding.
                    static coop::SessionState s_previous_state = coop::SessionState::stopped;
                    if (s_previous_state != current_state &&
                        current_state == coop::SessionState::connected) {
                        GameThreadMailbox::instance().enqueue([]() noexcept {
                            Sekiro106LifecycleHook::attempt_auto_spawn(
                                {11000500u, 11000100u, 11000200u, 10000u, 10000000u});
                        });
                    }
                    s_previous_state = current_state;
                }
            }

            // Sleep for the remainder of the tick interval
            const auto tick_elapsed = clock.now() - tick_start;
            if (tick_elapsed < kWorkerTickInterval) {
                std::this_thread::sleep_for(kWorkerTickInterval - tick_elapsed);
            } else {
                std::this_thread::yield();
            }
        }
    } catch (const std::exception& e) {
        exception_exit = true;
        OutputDebugStringA(("[sekiro_coop] runtime worker exception: " +
                            std::string(e.what()) + "\n").c_str());
    } catch (...) {
        exception_exit = true;
        OutputDebugStringA("[sekiro_coop] runtime worker unknown exception\n");
    }

    // On exception-driven exit, publish failed status under the mutex
    // so query_status reflects a known state rather than stale data.
    // On requested shutdown, shutdown() resets status after join.
    if (exception_exit) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_status_initialized = 1;
        g_status_session_state = kSekiroCoopSessionFailed;
    }
}

}  // anonymous namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) noexcept {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

// -----------------------------------------------------------------------
// Exported ABI functions
// -----------------------------------------------------------------------

std::uint32_t sekiro_coop_runtime_abi_version() noexcept {
    return kSekiroCoopRuntimeAbiVersion;
}

int sekiro_coop_runtime_initialize(const SekiroCoopRuntimeConfig* config) noexcept {
    // Lifecycle mutex serializes initialize/shutdown so they never race.
    // We do NOT hold it across the worker thread lifetime (only setup/teardown).
    std::lock_guard<std::mutex> life_lock(g_lifecycle_mutex);

    try {
        // --- Parameter validation ---
        if (config == nullptr) {
            return 1;
        }
        if (config->struct_size < sizeof(SekiroCoopRuntimeConfig) ||
            config->abi_version != kSekiroCoopRuntimeAbiVersion) {
            return 1;
        }

        if (g_initialized.load()) {
            return 2;   // already initialised
        }

        GameThreadMailbox::instance().clear();
        g_hook_install_requested.store(false);
        g_hook_retry_cooldown.store(0);

        const std::uint32_t role = config->role;

        // Disabled role — publish initialized=1 with stopped session state
        // so query_status agrees with is_initialized.
        if (role == kSekiroCoopRoleDisabled) {
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                reset_status();
                g_status_initialized = 1;
            }
            g_initialized.store(true);
            return 0;
        }

        // Unknown role
        if (role != kSekiroCoopRoleHost && role != kSekiroCoopRoleClient) {
            return 1;
        }

        // Validate fixed arrays are NUL-terminated within bounds
        auto fixed_array_valid = [](const char* arr, std::size_t max_size) -> bool {
            for (std::size_t i = 0; i < max_size; ++i) {
                if (arr[i] == '\0') return true;
            }
            return false;   // no NUL found
        };

        if (!fixed_array_valid(config->remote_host, sizeof(config->remote_host)) ||
            !fixed_array_valid(config->display_name, sizeof(config->display_name))) {
            return 1;
        }

        std::string build_profile;
        std::string compatibility_error;
        if (!verify_supported_build(build_profile, compatibility_error)) {
            return kSekiroCoopRuntimeUnsupportedBuild;
        }
#if defined(SEKIRO_COOP_TEST_BUILD)
        if (build_profile != "test-harness") {
            return kSekiroCoopRuntimeUnsupportedBuild;
        }
#else
        if (build_profile != "sekiro-1.6.0.0") {
            return kSekiroCoopRuntimeUnsupportedBuild;
        }
        auto local_player_reader = Sekiro106LocalPlayerReader::create(compatibility_error);
        if (!local_player_reader) {
            return 6;
        }

        // Install the lifecycle hook canary. This is a no-op pass-through that
        // only counts calls and records the thread ID. It is required before any
        // remote avatar logic can safely run on the game thread.
        std::uint32_t hook_error = 0;
        if (!Sekiro106LifecycleHook::install(hook_error)) {
            return 7;
        }
        g_hook_installed = true;
#endif

        // --- Build SessionConfig ---
        coop::SessionConfig session_config;
        session_config.role = (role == kSekiroCoopRoleHost)
                                  ? coop::SessionRole::host
                                  : coop::SessionRole::client;
        session_config.local_port = config->local_port;
        session_config.remote_port = config->remote_port;
        session_config.remote_host = config->remote_host;
        session_config.display_name = config->display_name;
        session_config.build_id = kBuildId;

#if defined(COOP_HAS_GNS)
        const bool use_gns = is_gns_transport_configured();
        session_config.require_reliable_transport = use_gns;
#endif

        // --- Create session with default dependencies ---
        std::unique_ptr<coop::CoopSession> session;
#if defined(COOP_HAS_GNS)
        if (use_gns) {
            const auto gns_mode = (session_config.role == coop::SessionRole::host)
                                      ? coop::GnsMode::listener
                                      : coop::GnsMode::connector;
            session = std::make_unique<coop::CoopSession>(
                std::make_unique<coop::GnsTransport>(gns_mode),
                std::make_unique<coop::SteadyClock>(),
                std::make_unique<coop::NullLogger>()
            );
        } else {
            session = std::make_unique<coop::CoopSession>();
        }
#else
        session = std::make_unique<coop::CoopSession>();
#endif

        std::string error;
        if (!session->start(session_config, error)) {
            session.reset();
            OutputDebugStringA(("[sekiro_coop] runtime: session start failed: " +
                                error + "\n").c_str());
            return 4;
        }

        // --- Store session, publish status, start worker ---
        // g_initialized is set ONLY after worker + session are fully set up.
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_session = std::move(session);
#if !defined(SEKIRO_COOP_TEST_BUILD)
            g_local_player_reader = std::make_unique<Sekiro106LocalPlayerReader>(
                std::move(*local_player_reader));
            // Create the net player hook. The actual vtable patch happens
            // later on the game thread when a remote player connects.
            auto net_hook = Sekiro106NetPlayerHook::create(compatibility_error);
            if (net_hook) {
                g_net_player_hook = std::make_unique<Sekiro106NetPlayerHook>(
                    std::move(*net_hook));
            } else {
                OutputDebugStringA(("[sekiro_coop] net player hook create failed: " +
                                    compatibility_error + "\n").c_str());
            }
#endif
            publish_session_status();
        }

        // Publish hook status after session is ready.
        if (g_hook_installed) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_status_hook_installed = 1;
            g_status_hook_thread_id = Sekiro106LifecycleHook::thread_id();
            g_status_hook_calls = Sekiro106LifecycleHook::call_count();
        }

        g_worker_stop.store(false);
        g_worker = new std::thread(worker_main);

        g_initialized.store(true);
        return 0;

    } catch (const std::exception& e) {
        OutputDebugStringA(("[sekiro_coop] runtime initialize exception: " +
                            std::string(e.what()) + "\n").c_str());
        // Partial-state cleanup
        g_worker_stop.store(true);
        if (g_worker != nullptr) {
            if (g_worker->joinable()) g_worker->join();
            delete g_worker;
            g_worker = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_session.reset();
            g_local_player_reader.reset();
            reset_status();
        }
        g_initialized.store(false);
        return 3;
    } catch (...) {
        OutputDebugStringA("[sekiro_coop] runtime initialize unknown exception\n");
        g_worker_stop.store(true);
        if (g_worker != nullptr) {
            if (g_worker->joinable()) g_worker->join();
            delete g_worker;
            g_worker = nullptr;
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_session.reset();
            g_local_player_reader.reset();
            reset_status();
        }
        g_initialized.store(false);
        return 3;
    }
}

int sekiro_coop_runtime_is_initialized() noexcept {
    return g_initialized.load() ? 1 : 0;
}

void sekiro_coop_runtime_tick() noexcept {
    // Worker owns ticking when a session is active.
    // This export is intentionally a no-op to avoid races.
}

int sekiro_coop_runtime_query_status(SekiroCoopRuntimeStatus* status) noexcept {
    try {
        if (status == nullptr ||
            status->struct_size < sizeof(SekiroCoopRuntimeStatus)) {
            return 1;
        }

        std::lock_guard<std::mutex> lock(g_mutex);
        status->initialized          = g_status_initialized;
        status->session_state        = g_status_session_state;
        status->bound_port           = g_status_bound_port;
        status->sent_packets         = g_status_sent_packets;
        status->received_packets     = g_status_received_packets;
        status->remote_state_samples = g_status_remote_state_samples;
        status->graceful_disconnects = g_status_graceful_disconnects;
        status->hook_installed       = g_status_hook_installed;
        status->hook_thread_id       = g_status_hook_thread_id;
        status->hook_calls           = g_status_hook_calls;
        return 0;

    } catch (const std::exception& e) {
        OutputDebugStringA(("[sekiro_coop] runtime query_status exception: " +
                            std::string(e.what()) + "\n").c_str());
        return 2;
    } catch (...) {
        OutputDebugStringA("[sekiro_coop] runtime query_status unknown exception\n");
        return 2;
    }
}

void sekiro_coop_runtime_shutdown() noexcept {
    // Lifecycle mutex serializes shutdown against concurrent initialize.
    std::lock_guard<std::mutex> life_lock(g_lifecycle_mutex);

    try {
        if (!g_initialized.load()) {
            return;   // safe to call repeatedly
        }

        // 1. Stop atomic — worker observes this and exits its loop
        g_worker_stop.store(true);

        // 2. Join worker — no more ticks after this point
        if (g_worker != nullptr) {
            if (g_worker->joinable()) g_worker->join();
            delete g_worker;
            g_worker = nullptr;
        }

        // 3. Session stop/reset (no worker running), then status reset
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            // Uninstall the net player hook before removing the lifecycle
            // hook. The uninstall writes to the game's vtable, which is
            // safe from any thread (single 8-byte pointer write under
            // VirtualProtect). If the game is mid-callback, the worst
            // case is one frame of stale data.
            if (g_net_player_hook) {
                g_net_player_hook->uninstall_hook();
                g_net_player_hook->clear_remote_state();
                g_net_player_hook.reset();
            }
            g_hook_install_requested.store(false);
            g_hook_retry_cooldown.store(0);
            g_session.reset();       // calls CoopSession::stop() in destructor
            g_local_player_reader.reset();
            if (g_hook_installed) {
                Sekiro106LifecycleHook::uninstall();
                g_hook_installed = false;
            }
            GameThreadMailbox::instance().clear();
            reset_status();
        }

        // 4. initialized = false last
        g_initialized.store(false);

    } catch (const std::exception& e) {
        OutputDebugStringA(("[sekiro_coop] runtime shutdown exception: " +
                            std::string(e.what()) + "\n").c_str());
        g_initialized.store(false);
    } catch (...) {
        OutputDebugStringA("[sekiro_coop] runtime shutdown unknown exception\n");
        g_initialized.store(false);
    }
}
