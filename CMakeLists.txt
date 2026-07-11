cmake_minimum_required(VERSION 3.20)
project(sekiro_coop_prototype VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

find_package(Threads REQUIRED)

if(WIN32 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Sekiro co-op Windows targets require a 64-bit toolchain")
endif()

option(COOP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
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
if(WIN32)
    target_link_libraries(coop_core PUBLIC ws2_32 bcrypt)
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
coop_enable_warnings(coop_lab)

add_executable(packet_inspect tools/packet_inspect.cpp)
target_link_libraries(packet_inspect PRIVATE coop_core)
coop_enable_warnings(packet_inspect)

add_library(sekiro_coop SHARED mod/mod_runtime.cpp)
target_link_libraries(sekiro_coop PRIVATE coop_core)
target_include_directories(sekiro_coop PUBLIC mod)
target_compile_definitions(sekiro_coop PRIVATE SEKIRO_COOP_EXPORTS)
set_target_properties(sekiro_coop PROPERTIES OUTPUT_NAME sekiro_coop_prototype PREFIX "")
coop_enable_warnings(sekiro_coop)

enable_testing()
add_executable(protocol_tests tests/protocol_tests.cpp)
target_link_libraries(protocol_tests PRIVATE coop_core)
coop_enable_warnings(protocol_tests)
add_test(NAME protocol_tests COMMAND protocol_tests)

add_executable(session_tests tests/session_tests.cpp)
target_link_libraries(session_tests PRIVATE coop_net_test_support)
coop_enable_warnings(session_tests)
add_test(NAME session_tests COMMAND session_tests)

add_executable(fault_injecting_transport_tests tests/fault_injecting_transport_tests.cpp)
target_link_libraries(fault_injecting_transport_tests PRIVATE coop_net_test_support)
coop_enable_warnings(fault_injecting_transport_tests)
add_test(NAME fault_injecting_transport_tests COMMAND fault_injecting_transport_tests)

add_executable(network_soak_tests tests/network_soak_tests.cpp)
target_link_libraries(network_soak_tests PRIVATE coop_net_test_support)
coop_enable_warnings(network_soak_tests)
add_test(NAME network_soak_tests COMMAND network_soak_tests)
set_tests_properties(network_soak_tests PROPERTIES LABELS "soak" TIMEOUT 30)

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

add_test(NAME packet_inspect_rejects_malformed COMMAND packet_inspect --hex 00)
set_tests_properties(packet_inspect_rejects_malformed PROPERTIES WILL_FAIL TRUE)

add_test(NAME two_peer_self_test COMMAND coop_lab self-test)

add_executable(mod_smoke_test tests/mod_smoke_test.cpp)
target_link_libraries(mod_smoke_test PRIVATE sekiro_coop)
coop_enable_warnings(mod_smoke_test)
add_test(NAME mod_smoke_test COMMAND mod_smoke_test)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(
        NAME inventory_tool_tests
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/inventory_tool_test.py" -v
    )
endif()
