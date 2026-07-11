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

// This header is the narrow loader/runtime boundary. Keep it C-compatible:
// loaders may be written in a different language or built with another compiler.
inline constexpr std::uint32_t kSekiroCoopRuntimeAbiVersion = 1;

struct SekiroCoopRuntimeConfig {
    std::uint32_t struct_size;
    std::uint32_t abi_version;
};

extern "C" {

SEKIRO_COOP_API std::uint32_t sekiro_coop_runtime_abi_version() noexcept;
SEKIRO_COOP_API int sekiro_coop_runtime_initialize(const SekiroCoopRuntimeConfig* config) noexcept;
SEKIRO_COOP_API int sekiro_coop_runtime_is_initialized() noexcept;
SEKIRO_COOP_API void sekiro_coop_runtime_tick() noexcept;
SEKIRO_COOP_API void sekiro_coop_runtime_shutdown() noexcept;

}
