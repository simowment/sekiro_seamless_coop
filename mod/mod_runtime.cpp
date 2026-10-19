#include "crash_telemetry.hpp"
#include "runtime_abi.hpp"
#include "sekiro_1_06_lifecycle_hook.hpp"
#include "sekiro_1_06_local_player_reader.hpp"
#include "mod_messages.hpp"
#include "sekiro_1_06_avatar_vitals.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "sekiro_1_06_ui_overlay.hpp"
#include "game_thread_mailbox.hpp"
#include "supported_build_check.hpp"

#if defined(COOP_HAS_GNS)
#include "coop/gns_transport.hpp"
#endif

#if defined(COOP_HAS_STEAM)
#include "coop/steam_transport.hpp"
#include "coop/steam_lobby_manager.hpp"
#include "coop/steam_api_dynamic.hpp"
#include <steam_api.h>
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

#include "coop/clock.hpp"
#include "coop/logger.hpp"
#include "coop/protocol.hpp"
#include "coop/random.hpp"
#include "coop/session.hpp"
#include "coop/udp_transport.hpp"

namespace {

void debug_log(const std::string& msg) noexcept {
    OutputDebugStringA((msg + "\n").c_str());
    std::ofstream f("sekiro_coop_debug.log",
                    std::ios::app);
    if (f) {
        f << msg << "\n";
    }
}

// Worker tick interval — ~60 Hz
constexpr auto kWorkerTickInterval = std::chrono::milliseconds{16};

// Fixed build identifier for this project version
constexpr const char* kBuildId = "sekiro-1.6.0.0";

// -----------------------------------------------------------------------
// Module-global state
// -----------------------------------------------------------------------

std::atomic_bool g_initialized{false};
std::atomic_bool g_worker_stop{false};
std::atomic<std::uint32_t> g_role{kSekiroCoopRoleDisabled};
HMODULE          g_module{};
// ponytail: process-lifetime allocation avoids std::thread's terminating
// destructor when the host exits without calling the explicit shutdown ABI.
std::thread*     g_worker{};
std::mutex       g_mutex;          // protects session, cached status
std::mutex       g_lifecycle_mutex; // serializes initialize / shutdown

std::unique_ptr<coop::CoopSession> g_session;
#if defined(COOP_HAS_STEAM)
std::unique_ptr<coop::SteamLobbyManager> g_lobby_manager;
#endif
std::unique_ptr<Sekiro106LocalPlayerReader> g_local_player_reader;
bool g_hook_installed = false;

// Remote avatar: while a peer is connected the worker asks the game thread every
// kAvatarRetryIntervalTicks to make sure it exists; the game thread recreates it after a reload.
std::atomic<bool> g_avatar_request_pending{false};
std::uint32_t g_avatar_retry_cooldown = 0;
constexpr std::uint32_t kAvatarRetryIntervalTicks = 60;  // ~1 second at 60 Hz

// Moves the engine's state messages between the relay and the session. Worker thread, g_mutex held.
void pump_native_state(coop::CoopSession& session) {
    // Wire blob: one byte of engine message type, then the message.
    sekiro106::state_relay::StatePacket packet;
    std::vector<std::byte> blob;
    while (sekiro106::state_relay::pop_outbound(packet)) {
        if (packet.size + 1 > coop::kMaxNativeStateSize) continue;
        blob.resize(packet.size + 1);
        blob[0] = static_cast<std::byte>(packet.type);
        std::memcpy(blob.data() + 1, packet.bytes.data(), packet.size);
        session.queue_native_state(blob);
    }
    while (session.pop_remote_native_state(blob)) {
        if (blob.size() < 2 || blob.size() - 1 > packet.bytes.size()) continue;
        packet.type = static_cast<std::uint32_t>(blob[0]);
        if (mod_messages::dispatch(static_cast<std::uint8_t>(blob[0]),
                                   reinterpret_cast<const std::uint8_t*>(blob.data() + 1),
                                   blob.size() - 1)) {
            continue;
        }
        if (!sekiro106::state_relay::is_relayed_type(packet.type)) continue;
        packet.size = static_cast<std::uint32_t>(blob.size() - 1);
        std::memcpy(packet.bytes.data(), blob.data() + 1, packet.size);
        if (packet.type == sekiro106::state_relay::kStateMessageType) {
            sekiro106::avatar_vitals::scale_state_hp(packet.bytes.data(), packet.size);
        }
        sekiro106::state_relay::push_inbound(packet);
    }
}

void request_remote_avatar() {
    if (g_avatar_request_pending.load()) return;
    if (g_avatar_retry_cooldown > 0) {
        --g_avatar_retry_cooldown;
        return;
    }
    g_avatar_retry_cooldown = kAvatarRetryIntervalTicks;
    g_avatar_request_pending.store(true);
    GameThreadMailbox::instance().enqueue([]() noexcept {
        sekiro106::player_factory::ensure_remote_avatar();
        g_avatar_request_pending.store(false);
    });
}

SekiroCoopRuntimeConfig g_cached_config{};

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
                std::optional<coop::PlayerState> state;
#if defined(SEKIRO_COOP_TEST_BUILD)
                coop::PlayerState placeholder{};
                placeholder.sample_time_ms = clamped;
                state = placeholder;
#else
                if (g_local_player_reader) state = g_local_player_reader->read();
#endif
#if defined(COOP_HAS_STEAM) && !defined(SEKIRO_COOP_TEST_BUILD)
                if (g_lobby_manager) {
                    const std::uint32_t current_role = g_role.load();

                    // Auto-create lobby on host after ~2s (one-time) for B testing.
                    static bool s_auto_lobby_done = false;
                    static std::uint64_t s_auto_lobby_tick = 0;
                    if (current_role == kSekiroCoopRoleHost && !s_auto_lobby_done) {
                        if (++s_auto_lobby_tick > 120) {  // ~2s at 60Hz
                            s_auto_lobby_done = true;
                            if (!g_lobby_manager->is_in_lobby()) {
                                debug_log("[sekiro_coop] Auto-creating Steam lobby (host)...");
                                Sekiro106UiOverlay::set_status("Creating lobby...");
                                g_lobby_manager->create_lobby();
                            }
                        }
                    }

                    // F6 — Lobby action (host: create, client: join first).
                    if (g_lobby_action_requested.exchange(false)) {
                        if (current_role == kSekiroCoopRoleHost &&
                            !g_lobby_manager->is_in_lobby()) {
                            debug_log("[sekiro_coop] F6: Creating Steam lobby...");
                            Sekiro106UiOverlay::set_status("Creating lobby...");
                            g_lobby_manager->create_lobby();
                        } else if (current_role == kSekiroCoopRoleClient &&
                                   !g_lobby_manager->is_in_lobby()) {
                            const auto lobbies = g_lobby_manager->discovered_lobbies();
                            if (!lobbies.empty()) {
                                debug_log("[sekiro_coop] F6: Joining lobby " +
                                          std::to_string(lobbies[0].id) + ": " + lobbies[0].name);
                                Sekiro106UiOverlay::set_status("Joining lobby...");
                                g_lobby_manager->join_lobby(lobbies[0].id);
                            } else {
                                debug_log("[sekiro_coop] F6: No lobbies found");
                                Sekiro106UiOverlay::set_status("No lobbies found — press F7 to search");
                            }
                        }
                    }

                    // Co-op menu: join the chosen lobby.
                    if (const int join_index = g_lobby_join_index.exchange(-1);
                        join_index >= 0 && !g_lobby_manager->is_in_lobby()) {
                        const auto lobbies = g_lobby_manager->discovered_lobbies();
                        if (join_index < static_cast<int>(lobbies.size())) {
                            const auto& lobby = lobbies[static_cast<std::size_t>(join_index)];
                            debug_log("[sekiro_coop] Menu: joining lobby " +
                                      std::to_string(lobby.id) + ": " + lobby.name);
                            Sekiro106UiOverlay::set_status("Joining lobby...");
                            g_lobby_manager->join_lobby(lobby.id);
                        }
                    }

                    // F7 — Refresh lobby list (client).
                    if (g_lobby_refresh_requested.exchange(false) &&
                        current_role == kSekiroCoopRoleClient) {
                        debug_log("[sekiro_coop] F7: Refreshing lobby list...");
                        Sekiro106UiOverlay::set_status("Searching for lobbies...");
                        g_lobby_manager->request_lobby_list();
                    }

                    // F8 — Manual spawn attempt.
                    if (g_spawn_requested.exchange(false)) {
                        const bool is_host = (current_role == kSekiroCoopRoleHost);
                        Sekiro106UiOverlay::set_status("Attempting spawn...");
                        GameThreadMailbox::instance().enqueue([is_host]() noexcept {
                            Sekiro106LifecycleHook::attempt_auto_spawn({16777217u}, is_host);
                        });
                    }

                    // Auto-start session when in lobby (needed for connection).
                    if (current_role == kSekiroCoopRoleClient &&
                        g_lobby_manager->is_in_lobby() && !g_session) {
                        const std::uint64_t host_id = g_lobby_manager->host_steam_id();
                        if (host_id != 0) {
                            debug_log("[sekiro_coop] Client starting session to Host SteamID: " +
                                      std::to_string(host_id));
                            coop::SessionConfig session_config;
                            session_config.role = coop::SessionRole::client;
                            session_config.local_port = 0;
                            session_config.remote_host = std::to_string(host_id);
                            session_config.remote_port = 27050;
                            session_config.display_name = g_cached_config.display_name;
                            session_config.build_id = kBuildId;
                            auto transport = std::make_unique<coop::SteamTransport>();
                            auto session = std::make_unique<coop::CoopSession>(
                                std::move(transport),
                                std::make_unique<coop::SteadyClock>(),
                                std::make_unique<coop::NullLogger>());
                            std::string error;
                            if (session->start(session_config, error)) {
                                g_session = std::move(session);
                                debug_log("[sekiro_coop] Client session started!");
                                Sekiro106UiOverlay::set_status("Session connected");
                            } else {
                                debug_log("[sekiro_coop] error: session start failed: " + error);
                                Sekiro106UiOverlay::set_status("Session failed");
                            }
                        }
                    }

                    // Update UI overlay with lobby state.
                    if (g_lobby_manager->is_in_lobby()) {
                        Sekiro106UiOverlay::set_lobby_info("In lobby");
                    } else {
                        Sekiro106UiOverlay::set_lobby_info("Not in lobby");
                    }
                    const auto lobbies = g_lobby_manager->discovered_lobbies();
                    std::vector<std::string> lobby_names;
                    lobby_names.reserve(lobbies.size());
                    for (const auto& lobby : lobbies) {
                        lobby_names.push_back(lobby.name);
                    }
                    Sekiro106UiOverlay::set_lobby_list(lobby_names);
                }
#endif
                if (g_session) {
                    g_session->tick(state);
                    publish_session_status();
                    const auto current_state = g_session->state();

                    // Update UI overlay with session state.
                    {
                        const char* state_str = "Unknown";
                        switch (current_state) {
                            case coop::SessionState::stopped:    state_str = "Stopped"; break;
                            case coop::SessionState::listening:  state_str = "Listening"; break;
                            case coop::SessionState::connecting: state_str = "Connecting"; break;
                            case coop::SessionState::connected:  state_str = "Connected"; break;
                            case coop::SessionState::failed:     state_str = "Failed"; break;
                        }
                        Sekiro106UiOverlay::set_session_state(state_str);
                    }

#if !defined(SEKIRO_COOP_TEST_BUILD)
                    if (current_state == coop::SessionState::connected) {
                        if (auto remote_state = g_session->latest_remote_state()) {
                            // Update peer info in UI overlay.
                            char peer_buf[256];
                            std::snprintf(peer_buf, sizeof(peer_buf),
                                          "pos=(%.1f, %.1f, %.1f) yaw=%.2f",
                                          remote_state->position.x, remote_state->position.y,
                                          remote_state->position.z, remote_state->yaw);
                            Sekiro106UiOverlay::set_peer_info(peer_buf);

                            // Publish latest peer state to the cross-thread
                            // bridge so the lifecycle canary can drive the
                            // spawned phantom's transform on the game thread.
                            sekiro106::peer_position::set_latest(*remote_state);

                        } else {
                            Sekiro106UiOverlay::set_peer_info("No peer data");
                        }
                        request_remote_avatar();
                        sekiro106::player_factory::set_remote_avatar_shown(true);
                        pump_native_state(*g_session);
                    } else {
                        sekiro106::peer_position::set_latest(std::nullopt);
                        Sekiro106UiOverlay::set_peer_info("None");
                        // The peer left (or has not joined yet): hide its avatar.
                        sekiro106::player_factory::set_remote_avatar_shown(false);
                    }
#endif

                    // Auto-spawn DISABLED — the vtable+0x98 function pointer
                    // resolves to garbage in single-player. Spawning is
                    // gated behind the manual F5 key in the lifecycle hook
                    // until the correct engine function is identified.
                    // GameThreadMailbox::instance().enqueue(...)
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

        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_cached_config = *config;
        }

        GameThreadMailbox::instance().clear();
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
        if (!verify_supported_build(g_module, build_profile, compatibility_error)) {
            return kSekiroCoopRuntimeUnsupportedBuild;
        }

        // Arm crash reporting before any hook so a fault during setup is captured.
        // Disarmed on every failure return below; kept on success until shutdown.
        crash_telemetry::install(nullptr);
        struct CrashTelemetryGuard {
            bool armed = true;
            ~CrashTelemetryGuard() {
                if (armed) crash_telemetry::remove();
            }
        } crash_telemetry_guard;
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
        if (!Sekiro106UiOverlay::init()) {
            debug_log("[sekiro_coop] in-game overlay unavailable");
        }
        Sekiro106UiOverlay::set_role(role == kSekiroCoopRoleHost ? "Host" : "Client");
        mod_messages::set_is_host(role == kSekiroCoopRoleHost);
#endif

#if defined(COOP_HAS_STEAM) && !defined(SEKIRO_COOP_TEST_BUILD)
        debug_log("[sekiro_coop] Initializing SteamAPI...");
        if (!LoadSteamAPIDynamically()) {
            debug_log("[sekiro_coop] error: failed to load steam_api64.dll dynamically!");
            return 9;
        }
        if (!Dyn_SteamAPI_Init()) {
            debug_log("[sekiro_coop] error: SteamAPI_Init failed! Ensure Steam is running.");
            return 8;
        }
        debug_log("[sekiro_coop] SteamAPI_Init: Success");

        g_lobby_manager = std::make_unique<coop::SteamLobbyManager>();
        if (role == kSekiroCoopRoleHost) {
            debug_log("[sekiro_coop] Host role: Press F6 to create lobby");
            Sekiro106UiOverlay::set_status("Host: Press F6 to create lobby");
        } else if (role == kSekiroCoopRoleClient) {
            debug_log("[sekiro_coop] Client role: Press F7 to search, F6 to join");
            Sekiro106UiOverlay::set_status("Client: Press F7 to search, F6 to join");
            g_lobby_manager->request_lobby_list();
        }
        const char* role_str = "Disabled";
        if (role == kSekiroCoopRoleHost) role_str = "Host";
        else if (role == kSekiroCoopRoleClient) role_str = "Client";
        Sekiro106UiOverlay::set_role(role_str);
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
        bool client_delayed_start = false;

#if defined(COOP_HAS_STEAM) && !defined(SEKIRO_COOP_TEST_BUILD)
        if (role == kSekiroCoopRoleHost) {
            auto transport = std::make_unique<coop::SteamTransport>();
            session = std::make_unique<coop::CoopSession>(
                std::move(transport),
                std::make_unique<coop::SteadyClock>(),
                std::make_unique<coop::NullLogger>()
            );
        } else if (role == kSekiroCoopRoleClient) {
            client_delayed_start = true;
        }
#elif defined(COOP_HAS_GNS)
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

        if (!client_delayed_start) {
            std::string error;
            bool started = session->start(session_config, error);
#if !defined(COOP_HAS_STEAM) && !defined(COOP_HAS_GNS)
            // Two game instances on one PC share sekiro_coop.ini. When the host port is already
            // bound here, this instance joins the local host instead of failing.
            if (!started && session_config.role == coop::SessionRole::host &&
                session_config.local_port != 0) {
                OutputDebugStringA(("[sekiro_coop] runtime: host start failed (" + error +
                                    "); joining the local host instead\n").c_str());
                session_config.role = coop::SessionRole::client;
                session_config.remote_host = "127.0.0.1";
                session_config.remote_port = session_config.local_port;
                session_config.local_port = 0;
                session = std::make_unique<coop::CoopSession>();
                error.clear();
                started = session->start(session_config, error);
                Sekiro106UiOverlay::set_role("Client");
                mod_messages::set_is_host(false);
            }
#endif
            if (!started) {
                session.reset();
                OutputDebugStringA(("[sekiro_coop] runtime: session start failed: " +
                                    error + "\n").c_str());
                return 4;
            }
        }

        // --- Store session, publish status, start worker ---
        // g_initialized is set ONLY after worker + session are fully set up.
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!client_delayed_start) {
                g_session = std::move(session);
            }
#if !defined(SEKIRO_COOP_TEST_BUILD)
            g_local_player_reader = std::make_unique<Sekiro106LocalPlayerReader>(
                std::move(*local_player_reader));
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

        g_role.store(role);
        g_worker_stop.store(false);
        g_worker = new std::thread(worker_main);

        g_initialized.store(true);
        crash_telemetry_guard.armed = false;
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
            g_session.reset();       // calls CoopSession::stop() in destructor
#if defined(COOP_HAS_STEAM)
            g_lobby_manager.reset();
#endif
            g_local_player_reader.reset();
            if (g_hook_installed) {
                Sekiro106LifecycleHook::uninstall();
                g_hook_installed = false;
            }
            GameThreadMailbox::instance().clear();
            reset_status();
        }

#if defined(COOP_HAS_STEAM) && !defined(SEKIRO_COOP_TEST_BUILD)
        if (Dyn_SteamAPI_Shutdown) {
            Dyn_SteamAPI_Shutdown();
            debug_log("[sekiro_coop] SteamAPI_Shutdown complete");
        }
        Sekiro106UiOverlay::shutdown();
#endif

        crash_telemetry::remove();

        // 4. initialized = false last
        g_role.store(kSekiroCoopRoleDisabled);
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
