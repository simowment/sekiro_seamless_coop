cmake_minimum_required(VERSION 3.20)
project(sekiro_coop_prototype VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

find_package(Threads REQUIRED)

enable_testing()

if(WIN32 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Sekiro co-op Windows targets require a 64-bit toolchain")
endif()

option(COOP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(COOP_ENABLE_GNS "Build the GameNetworkingSockets direct-IP backend" OFF)
option(COOP_ENABLE_STEAM "Build the Steamworks SDK backend" ON)
add_library(coop_project_warnings INTERFACE)
if(MSVC)
    target_compile_options(coop_project_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus)
    if(COOP_WARNINGS_AS_ERRORS)
        target_compile_options(coop_project_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(coop_project_warnings INTERFACE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
    if(COOP_WARNINGS_AS_ERRORS)
        target_compile_options(coop_project_warnings INTERFACE -Werror)
    endif()
endif()

function(coop_enable_warnings target_name)
    target_link_libraries(${target_name} PRIVATE coop_project_warnings)
endfunction()

add_library(coop_core STATIC
    src/clock_offset_estimator.cpp
    src/protocol.cpp
    src/random.cpp
    src/signature_scanner.cpp
    src/interpolation.cpp
    src/udp_transport.cpp
    src/session.cpp
)
target_include_directories(coop_core PUBLIC include)
target_link_libraries(coop_core PUBLIC Threads::Threads)
coop_enable_warnings(coop_core)
set_target_properties(coop_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_executable(state_hp_tests tests/state_hp_tests.cpp)
coop_enable_warnings(state_hp_tests)
add_test(NAME state_hp_tests COMMAND state_hp_tests)
if(WIN32)
    add_executable(pvp_hits_tests tests/pvp_hits_tests.cpp mod/pvp_hits.cpp
                   mod/sekiro_1_06_state_relay.cpp mod/game_mode.cpp mod/coop_rules.cpp)
    target_compile_features(pvp_hits_tests PRIVATE cxx_std_20)
    coop_enable_warnings(pvp_hits_tests)
    add_test(NAME pvp_hits_tests COMMAND pvp_hits_tests)
    add_executable(coop_rules_tests tests/coop_rules_tests.cpp mod/coop_rules.cpp mod/game_mode.cpp)
    target_compile_features(coop_rules_tests PRIVATE cxx_std_20)
    coop_enable_warnings(coop_rules_tests)
    add_test(NAME coop_rules_tests COMMAND coop_rules_tests)
    add_executable(coop_partner_tests tests/coop_partner_tests.cpp mod/coop_partner.cpp
                   mod/coop_rules.cpp mod/game_mode.cpp mod/sekiro_1_06_avatar_vitals.cpp
                   mod/sekiro_1_06_peer_name.cpp mod/sekiro_1_06_peer_position.cpp
                   mod/sekiro_1_06_state_relay.cpp)
    target_include_directories(coop_partner_tests PRIVATE include mod)
    target_compile_features(coop_partner_tests PRIVATE cxx_std_20)
    coop_enable_warnings(coop_partner_tests)
    add_test(NAME coop_partner_tests COMMAND coop_partner_tests)
    target_link_libraries(coop_core PUBLIC ws2_32 bcrypt)
endif()

if(COOP_ENABLE_GNS)
    if(NOT WIN32 OR NOT MSVC)
        message(FATAL_ERROR "The first GameNetworkingSockets integration requires Windows MSVC x64")
    endif()
    find_package(OpenSSL CONFIG REQUIRED)
    find_package(GameNetworkingSockets CONFIG REQUIRED)
    if(NOT TARGET GameNetworkingSockets::shared)
        message(FATAL_ERROR "The GNS lab build requires the shared GameNetworkingSockets target")
    endif()
    set(COOP_GNS_LINK_TARGET GameNetworkingSockets::shared)

    add_library(coop_gns_transport STATIC src/gns_transport.cpp)
    target_include_directories(coop_gns_transport PUBLIC include)
    target_link_libraries(coop_gns_transport PUBLIC coop_core PRIVATE ${COOP_GNS_LINK_TARGET})
    coop_enable_warnings(coop_gns_transport)
endif()

if(COOP_ENABLE_STEAM)
    if(NOT WIN32 OR NOT MSVC)
        message(FATAL_ERROR "The Steamworks integration requires Windows MSVC x64")
    endif()

    set(STEAMWORKS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/steamworks")
    if(NOT EXISTS "${STEAMWORKS_ROOT}/public/steam/steam_api.h")
        message(FATAL_ERROR "Steamworks SDK headers not found. Run tools/setup_steamworks.ps1 first.")
    endif()

    add_library(coop_steam_transport STATIC 
        src/steam_transport.cpp
        src/steam_lobby_manager.cpp
    )
    target_include_directories(coop_steam_transport PUBLIC 
        include
        "${STEAMWORKS_ROOT}/public"
        "${STEAMWORKS_ROOT}/public/steam"
    )
    target_compile_definitions(coop_steam_transport PUBLIC
        _CRT_SECURE_NO_WARNINGS
    )
    target_link_libraries(coop_steam_transport PUBLIC 
        coop_core 
    )
    coop_enable_warnings(coop_steam_transport)
endif()

# Deterministic network impairment and in-memory delivery are test instruments,
# not production runtime behavior. Keep them out of the injected DLL.
add_library(coop_net_test_support STATIC
    src/loopback_transport.cpp
    src/fault_injecting_transport.cpp
)
target_include_directories(coop_net_test_support PUBLIC include)
target_link_libraries(coop_net_test_support PUBLIC coop_core)
coop_enable_warnings(coop_net_test_support)

add_library(coop_lab_support STATIC src/mock_game_adapter.cpp)
target_include_directories(coop_lab_support PUBLIC include)
target_link_libraries(coop_lab_support PUBLIC coop_core)
coop_enable_warnings(coop_lab_support)

add_executable(coop_lab apps/coop_lab.cpp)
target_link_libraries(coop_lab PRIVATE coop_lab_support)
if(COOP_ENABLE_GNS)
    target_link_libraries(coop_lab PRIVATE coop_gns_transport)
    target_compile_definitions(coop_lab PRIVATE COOP_HAS_GNS=1)
endif()
if(COOP_ENABLE_STEAM)
    target_link_libraries(coop_lab PRIVATE coop_steam_transport)
    target_compile_definitions(coop_lab PRIVATE COOP_HAS_STEAM=1)
endif()
coop_enable_warnings(coop_lab)

add_executable(packet_inspect tools/packet_inspect.cpp)
target_link_libraries(packet_inspect PRIVATE coop_core)
coop_enable_warnings(packet_inspect)

# Dear ImGui (vendored, MIT) for the in-game overlay; DX11 + Win32 backends only.
add_library(coop_imgui STATIC
    thirdparty/imgui/imgui.cpp
    thirdparty/imgui/imgui_draw.cpp
    thirdparty/imgui/imgui_tables.cpp
    thirdparty/imgui/imgui_widgets.cpp
    thirdparty/imgui/backends/imgui_impl_dx11.cpp
    thirdparty/imgui/backends/imgui_impl_win32.cpp
)
target_include_directories(coop_imgui PUBLIC thirdparty/imgui)
target_link_libraries(coop_imgui PUBLIC d3d11 dxgi d3dcompiler)

add_library(sekiro_coop SHARED
    mod/game_thread_mailbox.cpp
    mod/mod_runtime.cpp
    mod/crash_telemetry.cpp
    mod/sekiro_1_06_lifecycle_hook.cpp
    mod/sekiro_1_06_local_player_reader.cpp
    mod/sekiro_1_06_peer_position.cpp
    mod/sekiro_1_06_player_factory.cpp
    mod/sekiro_1_06_player_factory_triggers.cpp
    mod/sekiro_1_06_state_relay.cpp
    mod/supported_build_check.cpp
    mod/coop_partner.cpp
    mod/coop_rules.cpp
    mod/game_mode.cpp
    mod/game_overlay.cpp
    mod/iat_patch.cpp
    mod/duel_bot.cpp
    mod/pvp_hits.cpp
    mod/mod_messages.cpp
    mod/gameplay_link.cpp
    mod/sekiro_1_06_world_sync.cpp
    mod/sekiro_1_06_item_sync.cpp
    mod/sekiro_1_06_idol_warp.cpp
    mod/sekiro_1_06_bullet_sync.cpp
    mod/sekiro_1_06_avatar_vitals.cpp
    mod/sekiro_1_06_enemy_sync.cpp
    mod/sekiro_1_06_enemy_handover.cpp
    mod/sekiro_1_06_peer_name.cpp
    mod/sekiro_1_06_ui_overlay.cpp
    mod/ui_prefs.cpp
    mod/auto_updater.cpp
)
target_link_libraries(sekiro_coop PRIVATE coop_core coop_imgui winhttp)
target_include_directories(sekiro_coop PRIVATE mod)
target_compile_definitions(sekiro_coop PRIVATE SEKIRO_COOP_EXPORTS)
if(COOP_ENABLE_GNS)
    target_link_libraries(sekiro_coop PRIVATE coop_gns_transport)
    target_compile_definitions(sekiro_coop PRIVATE COOP_HAS_GNS=1)
endif()
if(COOP_ENABLE_STEAM)
    target_link_libraries(sekiro_coop PRIVATE coop_steam_transport)
    target_compile_definitions(sekiro_coop PRIVATE COOP_HAS_STEAM=1)
endif()
set_target_properties(sekiro_coop PROPERTIES OUTPUT_NAME sekiro_coop_prototype PREFIX "")
coop_enable_warnings(sekiro_coop)
if(COOP_ENABLE_STEAM)
    add_custom_command(TARGET sekiro_coop POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${STEAMWORKS_ROOT}/redistributable_bin/steam_api64.dll"
        $<TARGET_FILE_DIR:sekiro_coop>/steam_api64.dll
    )
endif()

add_library(sekiro_coop_test_runtime SHARED
    mod/game_thread_mailbox.cpp
    mod/mod_runtime.cpp
    mod/crash_telemetry.cpp
    mod/sekiro_1_06_lifecycle_hook.cpp
    mod/sekiro_1_06_local_player_reader.cpp
    mod/sekiro_1_06_peer_position.cpp
    mod/sekiro_1_06_player_factory.cpp
    mod/sekiro_1_06_player_factory_triggers.cpp
    mod/sekiro_1_06_state_relay.cpp
    mod/supported_build_check.cpp
    mod/coop_partner.cpp
    mod/coop_rules.cpp
    mod/game_mode.cpp
    mod/game_overlay.cpp
    mod/iat_patch.cpp
    mod/duel_bot.cpp
    mod/pvp_hits.cpp
    mod/mod_messages.cpp
    mod/gameplay_link.cpp
    mod/sekiro_1_06_world_sync.cpp
    mod/sekiro_1_06_item_sync.cpp
    mod/sekiro_1_06_idol_warp.cpp
    mod/sekiro_1_06_bullet_sync.cpp
    mod/sekiro_1_06_avatar_vitals.cpp
    mod/sekiro_1_06_enemy_sync.cpp
    mod/sekiro_1_06_enemy_handover.cpp
    mod/sekiro_1_06_peer_name.cpp
    mod/sekiro_1_06_ui_overlay.cpp
    mod/ui_prefs.cpp
    mod/auto_updater.cpp
)
target_link_libraries(sekiro_coop_test_runtime PRIVATE coop_core coop_imgui winhttp)
target_include_directories(sekiro_coop_test_runtime PRIVATE mod)
target_compile_definitions(sekiro_coop_test_runtime PRIVATE
    SEKIRO_COOP_EXPORTS
    SEKIRO_COOP_TEST_BUILD
)
if(COOP_ENABLE_GNS)
    target_link_libraries(sekiro_coop_test_runtime PRIVATE coop_gns_transport)
    target_compile_definitions(sekiro_coop_test_runtime PRIVATE COOP_HAS_GNS=1)
endif()
if(COOP_ENABLE_STEAM)
    target_link_libraries(sekiro_coop_test_runtime PRIVATE coop_steam_transport)
    target_compile_definitions(sekiro_coop_test_runtime PRIVATE COOP_HAS_STEAM=1)
endif()
set_target_properties(sekiro_coop_test_runtime PROPERTIES
    OUTPUT_NAME sekiro_coop_test_runtime
    PREFIX ""
)
coop_enable_warnings(sekiro_coop_test_runtime)
if(COOP_ENABLE_STEAM)
    add_custom_command(TARGET sekiro_coop_test_runtime POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${STEAMWORKS_ROOT}/redistributable_bin/steam_api64.dll"
        $<TARGET_FILE_DIR:sekiro_coop_test_runtime>/steam_api64.dll
    )
endif()

if(WIN32)
    add_library(sekiro_coop_dinput8_proxy SHARED mod/dinput8_proxy.cpp)
    target_include_directories(sekiro_coop_dinput8_proxy PRIVATE mod)
    set_target_properties(sekiro_coop_dinput8_proxy PROPERTIES
        OUTPUT_NAME dinput8
        PREFIX ""
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    coop_enable_warnings(sekiro_coop_dinput8_proxy)

    # ------------------------------------------------------------------
    # Proxy integration test (C++)
    # ------------------------------------------------------------------
    add_executable(dinput8_proxy_test tests/dinput8_proxy_test.cpp)
    target_include_directories(dinput8_proxy_test PRIVATE mod)
    target_link_libraries(dinput8_proxy_test PRIVATE dxguid)
    coop_enable_warnings(dinput8_proxy_test)

    # When loading the proxy DLL with restricted search flags
    # (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32),
    # MinGW runtime DLLs must be colocated with the proxy so they are found.
    if(MINGW)
        get_filename_component(_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        foreach(_dll libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll)
            if(EXISTS "${_mingw_bin}/${_dll}")
                configure_file("${_mingw_bin}/${_dll}"
                    "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${_dll}" COPYONLY)
            endif()
        endforeach()
        unset(_mingw_bin)
        unset(_dll)
    endif()

    add_test(
        NAME dinput8_proxy_integration
        COMMAND dinput8_proxy_test
                "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                "$<TARGET_FILE:sekiro_coop>"
    )
    set_tests_properties(dinput8_proxy_integration PROPERTIES
        LABELS "integration;loader"
        TIMEOUT 15
    )
endif()

add_executable(protocol_tests tests/protocol_tests.cpp)
if(WIN32)
    add_library(ordinal_import_fixture SHARED tests/ordinal_import_fixture.cpp tests/ordinal_import_fixture.def)
    set_target_properties(ordinal_import_fixture PROPERTIES PREFIX "")
    add_executable(iat_ordinal_tests tests/iat_ordinal_tests.cpp mod/iat_patch.cpp)
    target_link_libraries(iat_ordinal_tests PRIVATE ordinal_import_fixture)
    target_compile_features(iat_ordinal_tests PRIVATE cxx_std_20)
    coop_enable_warnings(iat_ordinal_tests)
    add_test(NAME iat_ordinal_tests COMMAND iat_ordinal_tests)
    add_executable(duel_bot_policy_tests tests/duel_bot_policy_tests.cpp)
    target_compile_features(duel_bot_policy_tests PRIVATE cxx_std_20)
    coop_enable_warnings(duel_bot_policy_tests)
    add_test(NAME duel_bot_policy_tests COMMAND duel_bot_policy_tests)
    add_executable(enemy_sync_tests tests/enemy_sync_tests.cpp mod/sekiro_1_06_state_relay.cpp
                   mod/sekiro_1_06_enemy_handover.cpp mod/coop_rules.cpp mod/game_mode.cpp)
    target_include_directories(enemy_sync_tests PRIVATE include)
    target_compile_features(enemy_sync_tests PRIVATE cxx_std_20)
    coop_enable_warnings(enemy_sync_tests)
    add_test(NAME enemy_sync_tests COMMAND enemy_sync_tests)
    add_executable(item_sync_tests tests/item_sync_tests.cpp)
    target_include_directories(item_sync_tests PRIVATE mod)
    target_compile_features(item_sync_tests PRIVATE cxx_std_20)
    coop_enable_warnings(item_sync_tests)
    add_test(NAME item_sync_tests COMMAND item_sync_tests)
    add_executable(idol_warp_tests tests/idol_warp_tests.cpp)
    target_include_directories(idol_warp_tests PRIVATE mod)
    target_compile_features(idol_warp_tests PRIVATE cxx_std_20)
    coop_enable_warnings(idol_warp_tests)
    add_test(NAME idol_warp_tests COMMAND idol_warp_tests)
    add_executable(bullet_sync_tests tests/bullet_sync_tests.cpp)
    target_include_directories(bullet_sync_tests PRIVATE mod)
    target_compile_features(bullet_sync_tests PRIVATE cxx_std_20)
    coop_enable_warnings(bullet_sync_tests)
    add_test(NAME bullet_sync_tests COMMAND bullet_sync_tests)
    add_executable(auto_update_tests tests/auto_update_tests.cpp mod/ui_prefs.cpp)
    target_include_directories(auto_update_tests PRIVATE mod)
    target_compile_features(auto_update_tests PRIVATE cxx_std_20)
    coop_enable_warnings(auto_update_tests)
    add_test(NAME auto_update_tests COMMAND auto_update_tests)
endif()
target_link_libraries(protocol_tests PRIVATE coop_core)
coop_enable_warnings(protocol_tests)
add_test(NAME protocol_tests COMMAND protocol_tests)

add_executable(session_tests tests/session_tests.cpp)
target_link_libraries(session_tests PRIVATE coop_net_test_support)
coop_enable_warnings(session_tests)
add_test(NAME session_tests COMMAND session_tests)

add_executable(gameplay_link_tests tests/gameplay_link_tests.cpp mod/gameplay_link.cpp)
target_link_libraries(gameplay_link_tests PRIVATE coop_core)
target_include_directories(gameplay_link_tests PRIVATE mod)
coop_enable_warnings(gameplay_link_tests)
add_test(NAME gameplay_link_tests COMMAND gameplay_link_tests)

add_executable(session_clock_tests tests/session_clock_tests.cpp)
target_link_libraries(session_clock_tests PRIVATE coop_net_test_support)
coop_enable_warnings(session_clock_tests)
add_test(NAME session_clock_tests COMMAND session_clock_tests)

add_executable(fault_injecting_transport_tests tests/fault_injecting_transport_tests.cpp)
target_link_libraries(fault_injecting_transport_tests PRIVATE coop_net_test_support)
coop_enable_warnings(fault_injecting_transport_tests)
add_test(NAME fault_injecting_transport_tests COMMAND fault_injecting_transport_tests)

add_executable(network_soak_tests tests/network_soak_tests.cpp)
target_link_libraries(network_soak_tests PRIVATE coop_net_test_support)
coop_enable_warnings(network_soak_tests)
add_test(NAME network_soak_tests COMMAND network_soak_tests)
set_tests_properties(network_soak_tests PROPERTIES LABELS "soak" TIMEOUT 30)

add_executable(clock_offset_estimator_tests tests/clock_offset_estimator_tests.cpp)
target_link_libraries(clock_offset_estimator_tests PRIVATE coop_core)
coop_enable_warnings(clock_offset_estimator_tests)
add_test(NAME clock_offset_estimator_tests COMMAND clock_offset_estimator_tests)

add_executable(interpolation_tests tests/interpolation_tests.cpp)
target_link_libraries(interpolation_tests PRIVATE coop_core)
coop_enable_warnings(interpolation_tests)
add_test(NAME interpolation_tests COMMAND interpolation_tests)

add_executable(signature_scanner_tests tests/signature_scanner_tests.cpp)
target_link_libraries(signature_scanner_tests PRIVATE coop_core)
coop_enable_warnings(signature_scanner_tests)
add_test(NAME signature_scanner_tests COMMAND signature_scanner_tests)

add_executable(mock_game_adapter_tests tests/mock_game_adapter_tests.cpp)
target_link_libraries(mock_game_adapter_tests PRIVATE coop_lab_support)
coop_enable_warnings(mock_game_adapter_tests)
add_test(NAME mock_game_adapter_tests COMMAND mock_game_adapter_tests)

add_executable(game_thread_mailbox_tests tests/game_thread_mailbox_tests.cpp mod/game_thread_mailbox.cpp)
target_include_directories(game_thread_mailbox_tests PRIVATE mod)
target_link_libraries(game_thread_mailbox_tests PRIVATE coop_core)
coop_enable_warnings(game_thread_mailbox_tests)
add_test(NAME game_thread_mailbox_tests COMMAND game_thread_mailbox_tests)

add_executable(crash_telemetry_tests tests/crash_telemetry_tests.cpp mod/crash_telemetry.cpp)
target_include_directories(crash_telemetry_tests PRIVATE mod)
coop_enable_warnings(crash_telemetry_tests)
add_test(NAME crash_telemetry_tests COMMAND crash_telemetry_tests)
set_tests_properties(crash_telemetry_tests PROPERTIES LABELS "integration;crash" TIMEOUT 90)

add_test(NAME packet_inspect_rejects_malformed COMMAND packet_inspect --hex 00)
set_tests_properties(packet_inspect_rejects_malformed PROPERTIES WILL_FAIL TRUE)

add_test(NAME two_peer_self_test COMMAND coop_lab self-test)

add_executable(mod_smoke_test tests/mod_smoke_test.cpp)
target_include_directories(mod_smoke_test PRIVATE mod)
target_link_libraries(mod_smoke_test PRIVATE sekiro_coop)
coop_enable_warnings(mod_smoke_test)
add_test(NAME mod_smoke_test COMMAND mod_smoke_test)

if(COOP_ENABLE_GNS)
    add_executable(gns_transport_tests tests/gns_transport_tests.cpp)
    target_link_libraries(gns_transport_tests PRIVATE coop_gns_transport ${COOP_GNS_LINK_TARGET})
    coop_enable_warnings(gns_transport_tests)
    add_test(NAME gns_transport_tests COMMAND gns_transport_tests)
    set_tests_properties(gns_transport_tests PROPERTIES LABELS "integration;network;gns" TIMEOUT 30)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME inventory_tool_tests
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/inventory_tool_test.py" -v
    )
    add_test(
        NAME sekiro_transform_probe_tests
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/sekiro_transform_probe_test.py" -v
    )
    add_test(
        NAME find_spawn_function_tests
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/find_spawn_function_test.py" -v
    )
    add_test(
        NAME sekiro_spawn_probe_tests
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/sekiro_spawn_probe_test.py" -v
    )
    add_test(
        NAME separate_process_network_test
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/separate_process_network_test.py"
                "$<TARGET_FILE:coop_lab>"
    )
    set_tests_properties(separate_process_network_test PROPERTIES TIMEOUT 20)
    if(COOP_ENABLE_GNS)
        add_test(
            NAME separate_process_gns_network_test
            COMMAND "${Python3_EXECUTABLE}" -B
                    "${CMAKE_SOURCE_DIR}/tests/separate_process_network_test.py"
                    "$<TARGET_FILE:coop_lab>" gns
        )
        set_tests_properties(
            separate_process_gns_network_test
            PROPERTIES TIMEOUT 20 LABELS "integration;network;two-process;gns" PROCESSORS 2
        )
    endif()
endif()

if(WIN32)
    find_program(COOP_POWERSHELL_EXECUTABLE powershell)
    if(COOP_POWERSHELL_EXECUTABLE)
        add_test(
            NAME sekiro_probe_tests
            COMMAND "${COOP_POWERSHELL_EXECUTABLE}" -NoProfile -File
                    "${CMAKE_SOURCE_DIR}/tests/sekiro_probe_test.ps1"
                    -ProbeScript "${CMAKE_SOURCE_DIR}/tools/sekiro_probe.ps1"
        )
    endif()
endif()

# Dev-tool PowerShell wrapper, proxy repeat, and missing-runtime tests (Python, Windows-only).
if(WIN32 AND Python3_Interpreter_FOUND)
    add_test(
        NAME sekiro_dev_test
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/sekiro_dev_test.py" -v
    )
    add_test(
        NAME dinput8_proxy_repeat
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/repeated_proxy_process_test.py"
                --cycles 50
                --harness "$<TARGET_FILE:dinput8_proxy_test>"
                --proxy "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                --runtime "$<TARGET_FILE:sekiro_coop>"
    )
    set_tests_properties(dinput8_proxy_repeat PROPERTIES
        LABELS "integration;loader"
        TIMEOUT 120
    )

    add_test(
        NAME dinput8_proxy_missing_runtime
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/repeated_proxy_process_test.py"
                --missing-runtime
                --harness "$<TARGET_FILE:dinput8_proxy_test>"
                --proxy "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                --runtime "$<TARGET_FILE:sekiro_coop>"
    )
    set_tests_properties(dinput8_proxy_missing_runtime PROPERTIES
        LABELS "integration;loader"
        TIMEOUT 15
    )

    foreach(manifest_case IN ITEMS missing corrupt unsupported malformed duplicate lowercase)
        add_test(
            NAME "dinput8_proxy_manifest_${manifest_case}"
            COMMAND "${Python3_EXECUTABLE}" -B
                    "${CMAKE_SOURCE_DIR}/tests/repeated_proxy_process_test.py"
                    --manifest-case "${manifest_case}"
                    --harness "$<TARGET_FILE:dinput8_proxy_test>"
                    --proxy "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                    --runtime "$<TARGET_FILE:sekiro_coop>"
        )
        set_tests_properties("dinput8_proxy_manifest_${manifest_case}" PROPERTIES
            LABELS "integration;loader;compatibility"
            TIMEOUT 15
        )
    endforeach()

    add_test(
        NAME dinput8_proxy_two_peer_session
        COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_SOURCE_DIR}/tests/repeated_proxy_process_test.py"
                --two-peer
                --harness "$<TARGET_FILE:dinput8_proxy_test>"
                --proxy "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                --runtime "$<TARGET_FILE:sekiro_coop_test_runtime>"
    )
    set_tests_properties(dinput8_proxy_two_peer_session PROPERTIES
        LABELS "integration;loader;network;two-process"
        TIMEOUT 30
    )

    if(COOP_ENABLE_GNS)
        add_test(
            NAME dinput8_proxy_two_peer_gns_session
            COMMAND "${Python3_EXECUTABLE}" -B
                    "${CMAKE_SOURCE_DIR}/tests/repeated_proxy_process_test.py"
                    --two-peer
                    --gns
                    --harness "$<TARGET_FILE:dinput8_proxy_test>"
                    --proxy "$<TARGET_FILE:sekiro_coop_dinput8_proxy>"
                    --runtime "$<TARGET_FILE:sekiro_coop_test_runtime>"
        )
        set_tests_properties(dinput8_proxy_two_peer_gns_session PROPERTIES
            LABELS "integration;loader;network;gns;two-process"
            TIMEOUT 30
        )
    endif()
endif()

# --------------------------------------------------------------------------
# Install rules — frozen four-file payload only: proxy DLL, runtime DLL,
# configuration, and supported-build manifest. No tests, docs, PDBs,
# Ghidra/reference artifacts, GNS DLLs, or MinGW runtime DLLs.
# --------------------------------------------------------------------------
if(MSVC AND NOT COOP_ENABLE_GNS)
    install(TARGETS sekiro_coop_dinput8_proxy sekiro_coop
            RUNTIME DESTINATION .)
    install(FILES
        "${CMAKE_SOURCE_DIR}/config/sekiro_coop.ini"
        "${CMAKE_SOURCE_DIR}/config/sekiro_coop_supported_builds.txt"
        DESTINATION .
    )
endif()

# --------------------------------------------------------------------------
# CPack ZIP package — file name: sekiro-seamless-coop-<version>-windows-x64
# --------------------------------------------------------------------------
if(MSVC AND NOT COOP_ENABLE_GNS)
    set(CPACK_GENERATOR ZIP)
    set(CPACK_ARCHIVE_FILE_NAME
        "sekiro-seamless-coop-${PROJECT_VERSION}-windows-x64")
    set(CPACK_INSTALL_PREFIX "")
    set(CPACK_PACKAGE_FILE_NAME "")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/README.md")
    set(CPACK_RESOURCE_FILE_README  "${CMAKE_SOURCE_DIR}/README.md")
    include(CPack)
endif()
