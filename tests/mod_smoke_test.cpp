#include "mod_runtime.hpp"

#include <cstdint>
#include <iostream>

int main() {
    if (sekiro_coop_runtime_abi_version() != kSekiroCoopRuntimeAbiVersion) {
        std::cerr << "runtime ABI version mismatch\n";
        return 1;
    }

    sekiro_coop_runtime_shutdown();
    if (sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime should begin stopped\n";
        return 1;
    }

    const SekiroCoopRuntimeConfig invalid{sizeof(SekiroCoopRuntimeConfig),
                                          kSekiroCoopRuntimeAbiVersion + 1};
    if (sekiro_coop_runtime_initialize(&invalid) == 0 ||
        sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime accepted an incompatible loader ABI\n";
        return 1;
    }

    const SekiroCoopRuntimeConfig config{sizeof(SekiroCoopRuntimeConfig),
                                         kSekiroCoopRuntimeAbiVersion};
    if (sekiro_coop_runtime_initialize(&config) != 0 ||
        sekiro_coop_runtime_is_initialized() != 1) {
        std::cerr << "runtime initialization failed\n";
        return 1;
    }
    if (sekiro_coop_runtime_initialize(&config) == 0) {
        std::cerr << "runtime initialized twice\n";
        return 1;
    }

    sekiro_coop_runtime_tick();
    sekiro_coop_runtime_shutdown();
    if (sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime shutdown failed\n";
        return 1;
    }

    std::cout << "runtime ABI smoke test passed\n";
    return 0;
}
