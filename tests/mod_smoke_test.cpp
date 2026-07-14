#include "runtime_abi.hpp"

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

    SekiroCoopRuntimeConfig invalid{};
    invalid.struct_size = sizeof(invalid);
    invalid.abi_version = kSekiroCoopRuntimeAbiVersion + 1;
    if (sekiro_coop_runtime_initialize(&invalid) == 0 ||
        sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime accepted an incompatible loader ABI\n";
        return 1;
    }

    SekiroCoopRuntimeConfig bad_role{};
    bad_role.struct_size = sizeof(bad_role);
    bad_role.abi_version = kSekiroCoopRuntimeAbiVersion;
    bad_role.role = 3;
    if (sekiro_coop_runtime_initialize(&bad_role) == 0 ||
        sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime accepted an invalid role\n";
        return 1;
    }

    SekiroCoopRuntimeConfig unsupported_active{};
    unsupported_active.struct_size = sizeof(unsupported_active);
    unsupported_active.abi_version = kSekiroCoopRuntimeAbiVersion;
    unsupported_active.role = kSekiroCoopRoleHost;
    if (sekiro_coop_runtime_initialize(&unsupported_active) !=
            kSekiroCoopRuntimeUnsupportedBuild ||
        sekiro_coop_runtime_is_initialized() != 0) {
        std::cerr << "runtime did not fail closed without a supported-build manifest\n";
        return 1;
    }

    SekiroCoopRuntimeConfig config{};
    config.struct_size = sizeof(config);
    config.abi_version = kSekiroCoopRuntimeAbiVersion;
    if (sekiro_coop_runtime_initialize(&config) != 0 ||
        sekiro_coop_runtime_is_initialized() != 1) {
        std::cerr << "runtime initialization failed\n";
        return 1;
    }

    SekiroCoopRuntimeStatus status{};
    status.struct_size = sizeof(status);
    if (sekiro_coop_runtime_query_status(&status) != 0 || status.initialized != 1 ||
        status.session_state != kSekiroCoopSessionStopped || status.bound_port != 0 ||
        status.hook_installed != 0 || status.hook_thread_id != 0 ||
        status.hook_calls != 0) {
        std::cerr << "disabled runtime status is invalid\n";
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

    status = {};
    status.struct_size = sizeof(status);
    if (sekiro_coop_runtime_query_status(&status) != 0 || status.initialized != 0) {
        std::cerr << "shutdown runtime status is invalid\n";
        return 1;
    }

    std::cout << "runtime ABI smoke test passed\n";
    return 0;
}
