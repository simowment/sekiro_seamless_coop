#include "mod_runtime.hpp"

#include <atomic>

namespace {

std::atomic_bool initialized{false};

}  // namespace

std::uint32_t sekiro_coop_runtime_abi_version() noexcept { return kSekiroCoopRuntimeAbiVersion; }

int sekiro_coop_runtime_initialize(const SekiroCoopRuntimeConfig* config) noexcept {
    if (config == nullptr || config->struct_size < sizeof(SekiroCoopRuntimeConfig) ||
        config->abi_version != kSekiroCoopRuntimeAbiVersion) {
        return 1;
    }

    bool expected = false;
    if (!initialized.compare_exchange_strong(expected, true)) {
        return 2;
    }
    return 0;
}

int sekiro_coop_runtime_is_initialized() noexcept { return initialized.load() ? 1 : 0; }

void sekiro_coop_runtime_tick() noexcept {
    // The Phase 0 runtime is intentionally a no-op. Game memory is not touched
    // until executable fingerprinting and the game-thread command queue exist.
}

void sekiro_coop_runtime_shutdown() noexcept { initialized.store(false); }
