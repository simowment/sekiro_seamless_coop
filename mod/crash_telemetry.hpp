#pragma once

// Crash reporting for the injected runtime.
//
// install() registers a process-wide unhandled-exception filter. On a fatal
// fault it writes, next to the runtime DLL, a text report
// (kCrashLogFileName: exception, registers, module+RVA stack, recent
// first-chance faults) and a minidump (kCrashDumpFileName), then chains to the
// filter that was installed before it, so the game's own crash handling still
// runs. A vectored handler keeps a small ring of recent first-chance faults,
// which are often the real cause when the final crash is a secondary effect.
//
// Reads game state only through the crash context. Writes no game memory.
// Never call from DllMain: install() loads dbghelp.dll.
//
// Limitation: if the game later calls SetUnhandledExceptionFilter itself, the
// filter is replaced and no report is written.

namespace crash_telemetry {

inline constexpr const wchar_t* kCrashLogFileName = L"sekiro_coop_crash.log";
inline constexpr const wchar_t* kCrashDumpFileName = L"sekiro_coop_crash.dmp";

// Installs the filter and reports into `directory`, or into the directory of
// the module containing this code when `directory` is null. Idempotent.
// Returns false (and installs nothing) when the paths do not fit.
bool install(const wchar_t* directory) noexcept;

// Restores the previous filter and releases dbghelp.dll. Idempotent. Must run
// before the module that contains this code is unloaded.
void remove() noexcept;

}  // namespace crash_telemetry
