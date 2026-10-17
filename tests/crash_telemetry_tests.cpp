// Real-path test for crash_telemetry: a child copy of this executable installs
// the telemetry and then faults for real; the parent inspects what was written.
// Mocks cannot prove a crash filter, so nothing here is simulated.

#include "crash_telemetry.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {

namespace fs = std::filesystem;

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

constexpr const wchar_t* kChainMarkerFileName = L"chained.marker";
constexpr DWORD kChildTimeoutMs = 30000;

fs::path g_chain_marker_path;

LONG WINAPI previous_filter_for_chain_test(EXCEPTION_POINTERS*) {
    std::ofstream(g_chain_marker_path) << "previous filter ran\n";
    return EXCEPTION_EXECUTE_HANDLER;  // end the child quietly, no error dialog
}

LONG WINAPI sentinel_filter(EXCEPTION_POINTERS*) { return EXCEPTION_CONTINUE_SEARCH; }

// Not inlined, so the faulting frame is a distinct entry in the reported stack.
__declspec(noinline) void fault_by_writing_to_address_0x10() {
    volatile int* const unmapped = reinterpret_cast<volatile int*>(0x10);
    *unmapped = 42;
}

int run_child(const fs::path& directory, bool chain) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    if (chain) {
        g_chain_marker_path = directory / kChainMarkerFileName;
        SetUnhandledExceptionFilter(previous_filter_for_chain_test);
    }
    if (!crash_telemetry::install(directory.c_str())) return 2;
    fault_by_writing_to_address_0x10();
    return 3;  // unreachable: the fault above terminates the process
}

fs::path make_unique_directory() {
    const fs::path directory =
        fs::temp_directory_path() / ("crash_telemetry_" + std::to_string(GetCurrentProcessId()) +
                                     "_" + std::to_string(GetTickCount64()));
    fs::create_directories(directory);
    return directory;
}

DWORD run_child_process(const fs::path& directory, bool chain) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" --crash \"" + directory.wstring() + L"\"";
    if (chain) command += L" --chain";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                        &process)) {
        std::cerr << "CreateProcessW failed: " << GetLastError() << '\n';
        return 0xFFFFFFFF;
    }
    DWORD exit_code = 0xFFFFFFFF;
    if (WaitForSingleObject(process.hProcess, kChildTimeoutMs) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &exit_code);
    } else {
        TerminateProcess(process.hProcess, 1);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exit_code;
}

std::string read_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

bool contains(const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
}

void test_real_crash_writes_report_and_dump() {
    const fs::path directory = make_unique_directory();
    const DWORD exit_code = run_child_process(directory, /*chain=*/false);
    CHECK(exit_code == EXCEPTION_ACCESS_VIOLATION);

    const fs::path log_path = directory / crash_telemetry::kCrashLogFileName;
    CHECK(fs::exists(log_path));
    const std::string log = read_file(log_path);
    std::cerr << "--- crash report produced by the child ---\n" << log << "--- end ---\n";
    CHECK(contains(log, "sekiro_coop crash report"));
    CHECK(contains(log, "0xC0000005 ACCESS_VIOLATION"));
    CHECK(contains(log, "write of address 0x10"));
    CHECK(contains(log, "fault instruction: crash_telemetry_tests.exe+0x"));
    CHECK(contains(log, "RAX="));
    CHECK(contains(log, "stack (module+RVA):"));
    CHECK(contains(log, "#0 crash_telemetry_tests.exe+0x"));
    CHECK(contains(log, "#1 crash_telemetry_tests.exe+0x"));
    CHECK(contains(log, "recent first-chance faults (1 total"));

    const fs::path dump_path = directory / crash_telemetry::kCrashDumpFileName;
    CHECK(fs::exists(dump_path));
    const std::string dump_head = read_file(dump_path).substr(0, 4);
    CHECK(dump_head == "MDMP");

    std::error_code ignored;
    fs::remove_all(directory, ignored);
}

void test_previous_filter_is_chained() {
    const fs::path directory = make_unique_directory();
    const DWORD exit_code = run_child_process(directory, /*chain=*/true);
    CHECK(exit_code == EXCEPTION_ACCESS_VIOLATION);
    CHECK(fs::exists(directory / crash_telemetry::kCrashLogFileName));
    CHECK(fs::exists(directory / kChainMarkerFileName));

    std::error_code ignored;
    fs::remove_all(directory, ignored);
}

void test_install_is_idempotent_and_remove_restores_previous_filter() {
    const fs::path directory = make_unique_directory();
    SetUnhandledExceptionFilter(sentinel_filter);

    CHECK(crash_telemetry::install(directory.c_str()));
    CHECK(crash_telemetry::install(directory.c_str()));
    crash_telemetry::remove();
    crash_telemetry::remove();

    CHECK(SetUnhandledExceptionFilter(nullptr) == sentinel_filter);

    std::error_code ignored;
    fs::remove_all(directory, ignored);
}

void test_install_rejects_overlong_directory() {
    const std::wstring too_long(MAX_PATH, L'a');
    CHECK(!crash_telemetry::install(too_long.c_str()));
    crash_telemetry::remove();  // nothing was installed; must be a no-op
}

}  // namespace

int main() {
    int argc = 0;
    wchar_t** const argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) return 2;

    if (argc >= 3 && std::wcscmp(argv[1], L"--crash") == 0) {
        const int code =
            run_child(fs::path(argv[2]), argc >= 4 && std::wcscmp(argv[3], L"--chain") == 0);
        LocalFree(argv);
        return code;
    }
    LocalFree(argv);

    test_real_crash_writes_report_and_dump();
    test_previous_filter_is_chained();
    test_install_is_idempotent_and_remove_restores_previous_filter();
    test_install_rejects_overlong_directory();

    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "crash_telemetry_tests: all checks passed\n";
    return 0;
}
