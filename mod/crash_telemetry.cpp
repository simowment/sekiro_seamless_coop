#include "crash_telemetry.hpp"
#include "module_directory.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

static_assert(sizeof(void*) == 8, "crash_telemetry unwinds x64 frames");

namespace crash_telemetry {
namespace {

constexpr std::size_t kRecentFaultCapacity = 16;
constexpr int kMaxStackFrames = 32;
constexpr std::size_t kAddressTextSize = 320;

struct FaultRecord {
    DWORD code = 0;
    DWORD thread_id = 0;
    std::uint64_t instruction = 0;
    std::uint64_t fault_address = 0;
};

wchar_t g_log_path[MAX_PATH];
wchar_t g_dump_path[MAX_PATH];
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;
PVOID g_fault_recorder = nullptr;
HMODULE g_dbghelp = nullptr;

using MiniDumpWriteDumpFn =
    BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                  PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn g_write_dump = nullptr;

std::atomic<bool> g_installed{false};
std::atomic<bool> g_reporting{false};
std::array<FaultRecord, kRecentFaultCapacity> g_recent_faults{};
std::atomic<std::uint32_t> g_recent_fault_count{0};

bool is_fatal_code(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_STACK_OVERFLOW:
            return true;
        default:
            return false;
    }
}

const char* exception_name(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR: return "IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "INT_DIVIDE_BY_ZERO";
        case EXCEPTION_PRIV_INSTRUCTION: return "PRIV_INSTRUCTION";
        case EXCEPTION_STACK_OVERFLOW: return "STACK_OVERFLOW";
        default: return "OTHER";
    }
}

const char* access_kind(ULONG_PTR kind) noexcept {
    switch (kind) {
        case 0: return "read";
        case 1: return "write";
        case 8: return "execute";
        default: return "unknown";
    }
}

// Formats "module.dll+0xRVA" for an address inside a loaded module.
void describe_address(std::uint64_t address, char* out, std::size_t out_size) noexcept {
    HMODULE module = nullptr;
    const auto probe = reinterpret_cast<LPCWSTR>(static_cast<std::uintptr_t>(address));
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (GetModuleHandleExW(flags, probe, &module) && module != nullptr) {
        wchar_t path[MAX_PATH];
        const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
        const wchar_t* name = path;
        for (DWORD i = 0; i < length; ++i) {
            if (path[i] == L'\\') name = path + i + 1;
        }
        char narrow[MAX_PATH];
        if (WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow), nullptr,
                                nullptr) == 0) {
            narrow[0] = '\0';
        }
        const auto base = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(module));
        std::snprintf(out, out_size, "%s+0x%llX", narrow,
                      static_cast<unsigned long long>(address - base));
    } else {
        std::snprintf(out, out_size, "0x%llX (no module)",
                      static_cast<unsigned long long>(address));
    }
}

// Bounded read that fails cleanly instead of faulting inside the crash filter.
bool read_pointer(std::uint64_t address, std::uint64_t* value) noexcept {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(),
                             reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(address)),
                             value, sizeof(*value), &read) != 0 &&
           read == sizeof(*value);
}

class ReportFile {
public:
    explicit ReportFile(const wchar_t* path) noexcept
        : handle_(CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ReportFile(const ReportFile&) = delete;
    ReportFile& operator=(const ReportFile&) = delete;
    ~ReportFile() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(handle_);
            CloseHandle(handle_);
        }
    }

    [[nodiscard]] bool is_open() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }

    void line(const char* format, ...) noexcept {
        if (!is_open()) return;
        char buffer[640];
        va_list arguments;
        va_start(arguments, format);
        const int length = std::vsnprintf(buffer, sizeof(buffer) - 1, format, arguments);
        va_end(arguments);
        if (length <= 0) return;
        const DWORD size = length < static_cast<int>(sizeof(buffer) - 1)
                               ? static_cast<DWORD>(length)
                               : static_cast<DWORD>(sizeof(buffer) - 1);
        buffer[size] = '\n';
        DWORD written = 0;
        WriteFile(handle_, buffer, size + 1, &written, nullptr);
    }

private:
    HANDLE handle_;
};

void write_stack(ReportFile& report, const CONTEXT& crash_context) noexcept {
    CONTEXT context = crash_context;
    report.line("stack (module+RVA):");
    for (int frame = 0; frame < kMaxStackFrames && context.Rip != 0; ++frame) {
        char where[kAddressTextSize];
        describe_address(context.Rip, where, sizeof(where));
        report.line("  #%d %s", frame, where);

        DWORD64 image_base = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image_base, nullptr);
        if (function != nullptr) {
            PVOID handler_data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context.Rip, function, &context,
                             &handler_data, &establisher, nullptr);
        } else {
            std::uint64_t return_address = 0;
            if (!read_pointer(context.Rsp, &return_address)) break;
            context.Rip = return_address;
            context.Rsp += sizeof(std::uint64_t);
        }
    }
}

void write_registers(ReportFile& report, const CONTEXT& c) noexcept {
    const auto hex = [](DWORD64 value) { return static_cast<unsigned long long>(value); };
    report.line("registers:");
    report.line("  RAX=%016llX RBX=%016llX RCX=%016llX RDX=%016llX", hex(c.Rax), hex(c.Rbx),
                hex(c.Rcx), hex(c.Rdx));
    report.line("  RSI=%016llX RDI=%016llX RBP=%016llX RSP=%016llX", hex(c.Rsi), hex(c.Rdi),
                hex(c.Rbp), hex(c.Rsp));
    report.line("  R8 =%016llX R9 =%016llX R10=%016llX R11=%016llX", hex(c.R8), hex(c.R9),
                hex(c.R10), hex(c.R11));
    report.line("  R12=%016llX R13=%016llX R14=%016llX R15=%016llX", hex(c.R12), hex(c.R13),
                hex(c.R14), hex(c.R15));
    report.line("  RIP=%016llX EFLAGS=%08lX", hex(c.Rip), static_cast<unsigned long>(c.EFlags));
}

void write_recent_faults(ReportFile& report) noexcept {
    const std::uint32_t total = g_recent_fault_count.load();
    const std::uint32_t shown = total < kRecentFaultCapacity
                                    ? total
                                    : static_cast<std::uint32_t>(kRecentFaultCapacity);
    report.line("recent first-chance faults (%u total, newest first; may have been handled):",
                total);
    for (std::uint32_t i = 0; i < shown; ++i) {
        const FaultRecord& record = g_recent_faults[(total - 1 - i) % kRecentFaultCapacity];
        char where[kAddressTextSize];
        describe_address(record.instruction, where, sizeof(where));
        report.line("  0x%08lX %s at %s, fault address 0x%llX, thread %lu",
                    static_cast<unsigned long>(record.code), exception_name(record.code), where,
                    static_cast<unsigned long long>(record.fault_address),
                    static_cast<unsigned long>(record.thread_id));
    }
}

void write_text_report(const EXCEPTION_POINTERS& info) noexcept {
    ReportFile report(g_log_path);
    if (!report.is_open()) return;

    const EXCEPTION_RECORD& record = *info.ExceptionRecord;
    SYSTEMTIME now{};
    GetSystemTime(&now);
    report.line("sekiro_coop crash report");
    report.line("time (UTC): %04d-%02d-%02d %02d:%02d:%02d", now.wYear, now.wMonth, now.wDay,
                now.wHour, now.wMinute, now.wSecond);
    report.line("process id: %lu  thread id: %lu", static_cast<unsigned long>(GetCurrentProcessId()),
                static_cast<unsigned long>(GetCurrentThreadId()));

    // Load addresses let a reader turn any module+RVA below back into a VA.
    const auto main_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    char exe[kAddressTextSize];
    describe_address(main_base, exe, sizeof(exe));
    if (char* offset = std::strrchr(exe, '+')) *offset = '\0';
    report.line("main module: %s loaded at 0x%llX", exe,
                static_cast<unsigned long long>(main_base));

    report.line("exception: 0x%08lX %s", static_cast<unsigned long>(record.ExceptionCode),
                exception_name(record.ExceptionCode));
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
        report.line("  %s of address 0x%llX", access_kind(record.ExceptionInformation[0]),
                    static_cast<unsigned long long>(record.ExceptionInformation[1]));
    }
    char where[kAddressTextSize];
    describe_address(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(record.ExceptionAddress)),
                     where, sizeof(where));
    report.line("fault instruction: %s", where);

    write_registers(report, *info.ContextRecord);
    write_stack(report, *info.ContextRecord);
    write_recent_faults(report);
}

void write_minidump(EXCEPTION_POINTERS* info) noexcept {
    if (g_write_dump == nullptr) return;
    const HANDLE file = CreateFileW(g_dump_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION exception{};
    exception.ThreadId = GetCurrentThreadId();
    exception.ExceptionPointers = info;
    exception.ClientPointers = FALSE;
    const auto type = static_cast<MINIDUMP_TYPE>(
        MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory |
        MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    g_write_dump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr,
                 nullptr);
    CloseHandle(file);
}

LONG CALLBACK record_first_chance_fault(EXCEPTION_POINTERS* info) {
    const EXCEPTION_RECORD& record = *info->ExceptionRecord;
    if (is_fatal_code(record.ExceptionCode)) {
        const std::uint32_t slot = g_recent_fault_count.fetch_add(1) % kRecentFaultCapacity;
        FaultRecord& entry = g_recent_faults[slot];
        entry.code = record.ExceptionCode;
        entry.thread_id = GetCurrentThreadId();
        entry.instruction =
            static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(record.ExceptionAddress));
        entry.fault_address = record.NumberParameters >= 2 ? record.ExceptionInformation[1] : 0;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI write_crash_report(EXCEPTION_POINTERS* info) {
    // A second fault while reporting must not recurse; chain onward instead.
    if (!g_reporting.exchange(true)) {
        write_text_report(*info);
        write_minidump(info);
    }
    return g_previous_filter != nullptr ? g_previous_filter(info) : EXCEPTION_CONTINUE_SEARCH;
}

bool join_path(wchar_t* out, const wchar_t* directory, const wchar_t* file_name) noexcept {
    const int written = std::swprintf(out, MAX_PATH, L"%ls\\%ls", directory, file_name);
    return written > 0 && written < MAX_PATH;
}

}  // namespace

bool install(const wchar_t* directory) noexcept {
    if (g_installed.exchange(true)) return true;

    wchar_t resolved[MAX_PATH];
    if (directory != nullptr) {
        const std::size_t length = std::wcslen(directory);
        if (length == 0 || length >= MAX_PATH) {
            g_installed.store(false);
            return false;
        }
        std::wmemcpy(resolved, directory, length + 1);
    } else if (!module_directory(reinterpret_cast<const void*>(&install), resolved, MAX_PATH)) {
        g_installed.store(false);
        return false;
    }
    if (!join_path(g_log_path, resolved, kCrashLogFileName) ||
        !join_path(g_dump_path, resolved, kCrashDumpFileName)) {
        g_installed.store(false);
        return false;
    }

    g_dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_dbghelp != nullptr) {
        g_write_dump = reinterpret_cast<MiniDumpWriteDumpFn>(
            reinterpret_cast<void*>(GetProcAddress(g_dbghelp, "MiniDumpWriteDump")));
    }

    g_reporting.store(false);
    g_recent_fault_count.store(0);
    g_fault_recorder = AddVectoredExceptionHandler(1, record_first_chance_fault);
    g_previous_filter = SetUnhandledExceptionFilter(write_crash_report);
    return true;
}

void remove() noexcept {
    if (!g_installed.exchange(false)) return;

    if (g_fault_recorder != nullptr) {
        RemoveVectoredExceptionHandler(g_fault_recorder);
        g_fault_recorder = nullptr;
    }
    // If someone replaced our filter after us, put theirs back untouched.
    const LPTOP_LEVEL_EXCEPTION_FILTER current = SetUnhandledExceptionFilter(g_previous_filter);
    if (current != write_crash_report) SetUnhandledExceptionFilter(current);
    g_previous_filter = nullptr;

    g_write_dump = nullptr;
    if (g_dbghelp != nullptr) {
        FreeLibrary(g_dbghelp);
        g_dbghelp = nullptr;
    }
}

}  // namespace crash_telemetry
