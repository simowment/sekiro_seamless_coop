#pragma once

#include <cstdint>

#if defined(_WIN32)
#if defined(SEKIRO_COOP_EXPORTS)
#define SEKIRO_COOP_API __declspec(dllexport)
#else
#define SEKIRO_COOP_API __declspec(dllimport)
#endif
#else
#define SEKIRO_COOP_API __attribute__((visibility("default")))
#endif

// This header defines the binary-stable C-linkage ABI boundary between the
// proxy DLL and the cooperative runtime DLL. Both are C++ implementations;
// the extern "C" exports guarantee ABI stability across toolchains. This is
// NOT a C-compatible header — C++11 features (inline constexpr) are used.
inline constexpr std::uint32_t kSekiroCoopRuntimeAbiVersion = 3;

// Runtime role constants
inline constexpr std::uint32_t kSekiroCoopRoleDisabled = 0;
inline constexpr std::uint32_t kSekiroCoopRoleHost    = 1;
inline constexpr std::uint32_t kSekiroCoopRoleClient  = 2;

inline constexpr std::uint32_t kSekiroCoopSessionStopped    = 0;
inline constexpr std::uint32_t kSekiroCoopSessionListening  = 1;
inline constexpr std::uint32_t kSekiroCoopSessionConnecting = 2;
inline constexpr std::uint32_t kSekiroCoopSessionConnected  = 3;
inline constexpr std::uint32_t kSekiroCoopSessionFailed     = 4;
inline constexpr int kSekiroCoopRuntimeUnsupportedBuild = 5;

struct SekiroCoopRuntimeConfig {
    std::uint32_t struct_size;
    std::uint32_t abi_version;
    std::uint32_t role;
    std::uint16_t local_port;
    std::uint16_t remote_port;
    char          remote_host[256];
    char          display_name[33];
    std::uint8_t  reserved[7];   // explicit padding for deterministic layout
};

struct SekiroCoopRuntimeStatus {
    std::uint32_t struct_size;
    std::uint32_t initialized;
    std::uint32_t session_state;   // 0=stopped 1=listening 2=connecting 3=connected 4=failed
    std::uint16_t bound_port;
    std::uint8_t  pad0[2];         // explicit padding for uint64_t alignment
    std::uint64_t sent_packets;
    std::uint64_t received_packets;
    std::uint64_t remote_state_samples;
    std::uint64_t graceful_disconnects;
    std::uint32_t hook_installed;   // legacy ABI field; zero while no verified hook exists
    std::uint32_t hook_thread_id;   // legacy ABI field; zero while no verified hook exists
    std::uint64_t hook_calls;       // legacy ABI field; zero while no verified hook exists
};

static_assert(sizeof(SekiroCoopRuntimeConfig) == 312);
static_assert(sizeof(SekiroCoopRuntimeStatus) == 64);

extern "C" {

SEKIRO_COOP_API std::uint32_t sekiro_coop_runtime_abi_version() noexcept;
SEKIRO_COOP_API int sekiro_coop_runtime_initialize(const SekiroCoopRuntimeConfig* config) noexcept;
SEKIRO_COOP_API int sekiro_coop_runtime_is_initialized() noexcept;
SEKIRO_COOP_API void sekiro_coop_runtime_tick() noexcept;
SEKIRO_COOP_API int sekiro_coop_runtime_query_status(SekiroCoopRuntimeStatus* status) noexcept;
SEKIRO_COOP_API void sekiro_coop_runtime_shutdown() noexcept;

}
