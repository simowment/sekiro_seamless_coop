// Windows x64 proxy DLL exporting DirectInput8Create.  Forwards to the real
// system %SystemRoot%\System32\dinput8.dll and lazily loads the cooperative
// runtime DLL after the first successful DirectInput call.
//
// Target: Windows 7+ (InitOnceExecuteOnce, LOAD_LIBRARY_SEARCH_SYSTEM32).

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>       // IUnknown, LPUNKNOWN, REFIID

#include <bit>        // std::bit_cast
#include <cstddef>    // std::ptrdiff_t, std::size_t
#include <cstdint>    // std::uint32_t
#include <cstring>    // std::memcpy, std::memset
#include <cwchar>     // std::wcslen
#include <iterator>   // std::size
#include <optional>   // std::optional, std::nullopt

// The ABI contract for the cooperative runtime loader.
#include "runtime_abi.hpp"

// -------------------------------------------------------------------
// Export declaration — C linkage suppresses name decoration so the
// exported name matches what the game's loader expects exactly.
// -------------------------------------------------------------------

extern "C" __declspec(dllexport) HRESULT WINAPI DirectInput8Create(
    HINSTANCE inst, DWORD version, REFIID riid, LPVOID* out, LPUNKNOWN outer
) noexcept;

// REFIID is already const IID& in C++ — do not qualify it again.

// -------------------------------------------------------------------
// Module-global state (all behind INIT_ONCE guards).
// -------------------------------------------------------------------

namespace {

HMODULE g_module = nullptr;

INIT_ONCE g_dinput_once  = INIT_ONCE_STATIC_INIT;
INIT_ONCE g_runtime_once = INIT_ONCE_STATIC_INIT;

using DICreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
DICreateFn g_real_dicreate   = nullptr;
DWORD      g_di_resolve_err  = 0;

// Mutex hook state
using CreateMutexWFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, BOOL, LPCWSTR);
using CreateMutexExWFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
using CreateMutexAFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
using CreateMutexExAFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, LPCSTR, DWORD, DWORD);

CreateMutexWFn g_original_create_mutex_w = nullptr;
CreateMutexExWFn g_original_create_mutex_ex_w = nullptr;
CreateMutexAFn g_original_create_mutex_a = nullptr;
CreateMutexExAFn g_original_create_mutex_ex_a = nullptr;

HANDLE WINAPI HookedCreateMutexW(
    LPSECURITY_ATTRIBUTES lpMutexAttributes,
    BOOL                  bInitialOwner,
    LPCWSTR               lpName
) {
    wchar_t name_buf[512] = {};
    if (lpName) {
        wcsncpy_s(name_buf, lpName, 400);
        if (wcsstr(name_buf, L"Sekiro") != nullptr || wcsstr(name_buf, L"elden") != nullptr || wcsstr(name_buf, L"DarkSouls") != nullptr) {
            wchar_t pid_suffix[32] = {};
            swprintf_s(pid_suffix, L"_%u", GetCurrentProcessId());
            wcscat_s(name_buf, pid_suffix);
            lpName = name_buf;
        }
    }
    return g_original_create_mutex_w(lpMutexAttributes, bInitialOwner, lpName);
}

HANDLE WINAPI HookedCreateMutexExW(
    LPSECURITY_ATTRIBUTES lpMutexAttributes,
    LPCWSTR               lpName,
    DWORD                 dwFlags,
    DWORD                 dwDesiredAccess
) {
    wchar_t name_buf[512] = {};
    if (lpName) {
        wcsncpy_s(name_buf, lpName, 400);
        if (wcsstr(name_buf, L"Sekiro") != nullptr || wcsstr(name_buf, L"elden") != nullptr || wcsstr(name_buf, L"DarkSouls") != nullptr) {
            wchar_t pid_suffix[32] = {};
            swprintf_s(pid_suffix, L"_%u", GetCurrentProcessId());
            wcscat_s(name_buf, pid_suffix);
            lpName = name_buf;
        }
    }
    return g_original_create_mutex_ex_w(lpMutexAttributes, lpName, dwFlags, dwDesiredAccess);
}

HANDLE WINAPI HookedCreateMutexA(
    LPSECURITY_ATTRIBUTES lpMutexAttributes,
    BOOL                  bInitialOwner,
    LPCSTR                lpName
) {
    char name_buf[512] = {};
    if (lpName) {
        strncpy_s(name_buf, lpName, 400);
        if (strstr(name_buf, "Sekiro") != nullptr || strstr(name_buf, "elden") != nullptr || strstr(name_buf, "DarkSouls") != nullptr) {
            char pid_suffix[32] = {};
            sprintf_s(pid_suffix, "_%u", GetCurrentProcessId());
            strcat_s(name_buf, pid_suffix);
            lpName = name_buf;
        }
    }
    return g_original_create_mutex_a(lpMutexAttributes, bInitialOwner, lpName);
}

HANDLE WINAPI HookedCreateMutexExA(
    LPSECURITY_ATTRIBUTES lpMutexAttributes,
    LPCSTR                lpName,
    DWORD                 dwFlags,
    DWORD                 dwDesiredAccess
) {
    char name_buf[512] = {};
    if (lpName) {
        strncpy_s(name_buf, lpName, 400);
        if (strstr(name_buf, "Sekiro") != nullptr || strstr(name_buf, "elden") != nullptr || strstr(name_buf, "DarkSouls") != nullptr) {
            char pid_suffix[32] = {};
            sprintf_s(pid_suffix, "_%u", GetCurrentProcessId());
            strcat_s(name_buf, pid_suffix);
            lpName = name_buf;
        }
    }
    return g_original_create_mutex_ex_a(lpMutexAttributes, lpName, dwFlags, dwDesiredAccess);
}

void hook_iat(HMODULE target_module, const char* func_name, PROC new_func, PROC* old_func) {
    auto dos_header = (PIMAGE_DOS_HEADER)target_module;
    if (dos_header->e_magic != IMAGE_DOS_SIGNATURE) return;

    auto nt_headers = (PIMAGE_NT_HEADERS)((BYTE*)target_module + dos_header->e_lfanew);
    if (nt_headers->Signature != IMAGE_NT_SIGNATURE) return;

    auto import_entry = nt_headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (import_entry.VirtualAddress == 0) return;

    auto import_desc = (PIMAGE_IMPORT_DESCRIPTOR)((BYTE*)target_module + import_entry.VirtualAddress);

    while (import_desc->Name) {
        const char* name = (const char*)((BYTE*)target_module + import_desc->Name);
        if (_stricmp(name, "kernel32.dll") == 0 ||
            _strnicmp(name, "api-ms-win-core-synch-", 22) == 0) {
            
            auto thunk = (PIMAGE_THUNK_DATA)((BYTE*)target_module + import_desc->FirstThunk);
            auto original_thunk = (PIMAGE_THUNK_DATA)((BYTE*)target_module + import_desc->OriginalFirstThunk);
            while (thunk->u1.Function) {
                const char* import_name = nullptr;
                if (original_thunk && !(original_thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG)) {
                    auto import_by_name = (PIMAGE_IMPORT_BY_NAME)((BYTE*)target_module + original_thunk->u1.AddressOfData);
                    import_name = (const char*)import_by_name->Name;
                }
                
                if (import_name && strcmp(import_name, func_name) == 0) {
                    DWORD old_protect;
                    VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), PAGE_READWRITE, &old_protect);
                    if (old_func && !*old_func) {
                        *old_func = (PROC)thunk->u1.Function;
                    }
                    thunk->u1.Function = (ULONGLONG)new_func;
                    VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), old_protect, &old_protect);
                }
                thunk++;
                if (original_thunk) original_thunk++;
            }
        }
        import_desc++;
    }
}

void apply_multi_instance_hooks() noexcept {
    HMODULE main_mod = GetModuleHandleW(nullptr);
    if (!main_mod) return;
    hook_iat(main_mod, "CreateMutexW", (PROC)HookedCreateMutexW, (PROC*)&g_original_create_mutex_w);
    hook_iat(main_mod, "CreateMutexExW", (PROC)HookedCreateMutexExW, (PROC*)&g_original_create_mutex_ex_w);
    hook_iat(main_mod, "CreateMutexA", (PROC)HookedCreateMutexA, (PROC*)&g_original_create_mutex_a);
    hook_iat(main_mod, "CreateMutexExA", (PROC)HookedCreateMutexExA, (PROC*)&g_original_create_mutex_ex_a);
}

// -------------------------------------------------------------------
// INI parsing helper — copy a NUL-terminated wide string into a fixed
// char array, validating that every character is ASCII (0x00–0x7F).
// Returns false if any source character > 0x7F or if the string (with
// NUL) does not fit in dst_size bytes.
// -------------------------------------------------------------------

bool wchar_to_ascii_fixed(const wchar_t* src, char* dst,
                       std::size_t dst_size) noexcept {
    if (dst_size == 0) return false;
    std::size_t i = 0;
    for (; i < dst_size - 1 && src[i] != L'\0'; ++i) {
        if (static_cast<unsigned long>(src[i]) > 0x7FUL) {
            dst[0] = '\0';
            return false;
        }
        dst[i] = static_cast<char>(src[i]);
    }
    dst[i] = '\0';
    // Succeed only if the entire source string was consumed
    return src[i] == L'\0';
}

// -------------------------------------------------------------------
// Callback 1 — resolve the real dinput8.dll from %SystemRoot%\System32.
// -------------------------------------------------------------------

BOOL CALLBACK resolve_dinput8_impl(PINIT_ONCE, PVOID, PVOID*) noexcept {
    WCHAR dll_path[MAX_PATH];
    UINT const len = GetSystemDirectoryW(dll_path,
                                         static_cast<UINT>(std::size(dll_path)));
    if (len == 0 || len + 12 >= static_cast<UINT>(std::size(dll_path))) {
        g_di_resolve_err = len == 0 ? GetLastError() : DWORD{ERROR_BUFFER_OVERFLOW};
        return TRUE;
    }
    dll_path[len] = L'\\';
    // std::memcpy covers 12 wchar_t (d i n p u t 8 . d l l \0) = 24 bytes.
    std::memcpy(dll_path + len + 1, L"dinput8.dll", sizeof(L"dinput8.dll"));

    HMODULE const sys_dll = LoadLibraryExW(dll_path, nullptr,
                                           LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (sys_dll == nullptr) {
        DWORD const error = GetLastError();
        g_di_resolve_err = error == ERROR_SUCCESS ? DWORD{ERROR_MOD_NOT_FOUND} : error;
        return TRUE;
    }

    FARPROC const proc = GetProcAddress(sys_dll, "DirectInput8Create");
    if (proc == nullptr) {
        g_di_resolve_err = ERROR_PROC_NOT_FOUND;
        FreeLibrary(sys_dll);
        return TRUE;
    }

    g_real_dicreate   = std::bit_cast<DICreateFn>(proc);
    g_di_resolve_err  = 0;
    return TRUE;
}

// -------------------------------------------------------------------
// Callback 2 — locate and initialise sekiro_coop_prototype.dll.
// -------------------------------------------------------------------

BOOL CALLBACK load_runtime_impl(PINIT_ONCE, PVOID, PVOID*) noexcept {
    WCHAR proxy_path[MAX_PATH];
    DWORD const nch = GetModuleFileNameW(g_module, proxy_path,
                                         static_cast<DWORD>(std::size(proxy_path)));
    if (nch == 0 || nch >= static_cast<DWORD>(std::size(proxy_path))) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: cannot locate runtime");
        return TRUE;
    }

    // Find the final backslash (absolute path from GetModuleFileNameW always
    // contains at least one for a loaded image).
    WCHAR* sep = nullptr;
    for (WCHAR* p = proxy_path; *p != L'\0'; ++p) {
        if (*p == L'\\') sep = p;
    }
    if (sep == nullptr) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: cannot locate runtime");
        return TRUE;
    }

    // ------------------------------------------------------------------
    // Build path to optional sekiro_coop.ini (beside the proxy DLL).
    // We do this before clobbering proxy_path with the runtime DLL name.
    // ------------------------------------------------------------------
    WCHAR ini_path[MAX_PATH];
    static constexpr WCHAR kIniName[] = L"sekiro_coop.ini";
    ptrdiff_t const dir_len = (sep + 1) - proxy_path;   // includes trailing backslash
    if (dir_len + static_cast<ptrdiff_t>(std::size(kIniName)) <= MAX_PATH) {
        std::memcpy(ini_path, proxy_path, static_cast<std::size_t>(dir_len) * sizeof(WCHAR));
        std::memcpy(ini_path + dir_len, kIniName, sizeof(kIniName));
    } else {
        ini_path[0] = L'\0';   // too long — GetPrivateProfileStringW will use defaults
    }

    // ------------------------------------------------------------------
    // Apply any staged auto-update files (*.pending) BEFORE loading the
    // sibling runtime DLL so updated binaries take effect cleanly.
    // ------------------------------------------------------------------
    {
        auto build_sibling = [&](const WCHAR* suffix, WCHAR (&out)[MAX_PATH]) -> bool {
            std::size_t const slen = std::wcslen(suffix) + 1;
            if (static_cast<std::size_t>(dir_len) + slen > MAX_PATH) return false;
            std::memcpy(out, proxy_path, static_cast<std::size_t>(dir_len) * sizeof(WCHAR));
            std::memcpy(out + dir_len, suffix, slen * sizeof(WCHAR));
            return true;
        };
        WCHAR old_proxy[MAX_PATH]{};
        if (build_sibling(L"dinput8.dll.old", old_proxy)) {
            DeleteFileW(old_proxy);
        }
        auto swap_pending = [&](const WCHAR* live_name, const WCHAR* pending_name,
                                bool is_self) {
            WCHAR live_p[MAX_PATH]{}, pend_p[MAX_PATH]{};
            if (!build_sibling(live_name, live_p) || !build_sibling(pending_name, pend_p)) return;
            if (GetFileAttributesW(pend_p) == INVALID_FILE_ATTRIBUTES) return;
            if (is_self) {
                if (old_proxy[0] == L'\0') return;
                if (!MoveFileExW(live_p, old_proxy, MOVEFILE_REPLACE_EXISTING)) return;
            }
            if (MoveFileExW(pend_p, live_p, MOVEFILE_REPLACE_EXISTING)) {
                OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: applied staged update");
            }
        };
        swap_pending(L"sekiro_coop_prototype.dll", L"sekiro_coop_prototype.dll.pending", false);
        swap_pending(L"sekiro_coop_supported_builds.txt",
                     L"sekiro_coop_supported_builds.txt.pending", false);
        swap_pending(L"dinput8.dll", L"dinput8.dll.pending", true);
    }

    // ------------------------------------------------------------------
    // Build the absolute path to the sibling runtime DLL in-place.
    // ------------------------------------------------------------------
    static constexpr WCHAR runtime_dll_name[] = L"sekiro_coop_prototype.dll";
    static constexpr std::size_t kNameElems = std::size(runtime_dll_name);

    ptrdiff_t const remaining = (proxy_path + std::size(proxy_path)) - (sep + 1);
    if (remaining < static_cast<ptrdiff_t>(kNameElems)) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: runtime path is too long");
        return TRUE;
    }
    std::memcpy(sep + 1, runtime_dll_name, sizeof(runtime_dll_name));

    HMODULE const runtime_mod = LoadLibraryExW(
        proxy_path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (runtime_mod == nullptr) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: runtime DLL not loaded");
        return TRUE;
    }

    // Resolve the ABI-version query function.
    using AbiVersionFn = std::uint32_t() noexcept;
    auto const abi_fn = std::bit_cast<AbiVersionFn*>(
        GetProcAddress(runtime_mod, "sekiro_coop_runtime_abi_version"));
    if (abi_fn == nullptr || abi_fn() != kSekiroCoopRuntimeAbiVersion) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                           L"runtime ABI version mismatch or missing export");
        FreeLibrary(runtime_mod);
        return TRUE;
    }

    // Resolve the initialise function.
    using InitFn = int(const SekiroCoopRuntimeConfig*) noexcept;
    auto const init_fn = std::bit_cast<InitFn*>(
        GetProcAddress(runtime_mod, "sekiro_coop_runtime_initialize"));
    if (init_fn == nullptr) {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                           L"runtime initialize export not found");
        FreeLibrary(runtime_mod);
        return TRUE;
    }

    // ------------------------------------------------------------------
    // Build config from optional sekiro_coop.ini
    // ------------------------------------------------------------------
    SekiroCoopRuntimeConfig config{};
    config.struct_size = sizeof(config);
    config.abi_version = kSekiroCoopRuntimeAbiVersion;
    config.role        = kSekiroCoopRoleDisabled;   // safe default

    // Default ports: host binds 27050, client/disabled use 0 (ephemeral).
    // An explicitly valid INI value overrides the default.
    config.local_port  = 0;
    config.remote_port = 27050;

    // Default remote_host (set below via INI read / fallback)
    static constexpr char kDefaultHost[] = "127.0.0.1";
    std::memcpy(config.remote_host, kDefaultHost, sizeof(kDefaultHost));

    // Default display_name
    static constexpr char kDefaultName[] = "Wolf";
    std::memcpy(config.display_name, kDefaultName, sizeof(kDefaultName));

    // ------------------------------------------------------------------
    // Strict decimal uint16 parser: non-empty digits only, full
    // consumption, 0–65535.  Rejects malformed/truncated/out-of-range.
    // ------------------------------------------------------------------
        auto parse_uint16_strict = [](const wchar_t* s) -> std::optional<std::uint16_t> {
            if (s == nullptr || s[0] == L'\0') return std::nullopt;
            unsigned long long val = 0;
            for (std::size_t i = 0; s[i] != L'\0'; ++i) {
                if (s[i] < L'0' || s[i] > L'9') return std::nullopt;
                val = val * 10ULL + static_cast<unsigned long long>(s[i] - L'0');
                if (val > 65535ULL) return std::nullopt;
            }
            return static_cast<std::uint16_t>(val);
        };

    // ------------------------------------------------------------------
    // If ini_path is empty (path too long), emit one diagnostic and
    // stay disabled — do not call profile APIs with an empty path.
    // ------------------------------------------------------------------
    if (ini_path[0] != L'\0') {
        bool config_valid = true;

        // Read role string
        WCHAR role_buf[16] = {};
        GetPrivateProfileStringW(L"network", L"role", L"disabled",
                                 role_buf, static_cast<DWORD>(std::size(role_buf)),
                                 ini_path);

        std::uint32_t parsed_role = kSekiroCoopRoleDisabled;
        if (wcscmp(role_buf, L"host") == 0) {
            parsed_role = kSekiroCoopRoleHost;
        } else if (wcscmp(role_buf, L"client") == 0) {
            parsed_role = kSekiroCoopRoleClient;
        } else if (wcscmp(role_buf, L"disabled") != 0) {
            config_valid = false;
            OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                               L"invalid network role in ini");
        }

        if (config_valid && parsed_role != kSekiroCoopRoleDisabled) {
            // Default local_port: 27050 for host, 0 for client.
            if (parsed_role == kSekiroCoopRoleHost) {
                config.local_port = 27050;
            }

            // Read local_port as string, parse strictly
            {
                // 5 max digits + NUL + truncation sentinel
                WCHAR buf[7] = {};
                DWORD const nch_local = GetPrivateProfileStringW(
                    L"network", L"local_port", L"",
                    buf, static_cast<DWORD>(std::size(buf)), ini_path);
                if (nch_local >= 6) {
                    config_valid = false;
                    OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                       L"local_port value too long");
                } else if (nch_local > 0) {
                    auto parsed = parse_uint16_strict(buf);
                    if (parsed.has_value()) {
                        config.local_port = *parsed;
                    } else {
                        config_valid = false;
                        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                           L"local_port is malformed or out of range");
                    }
                }
            }

            // Read remote_port as string, parse strictly
            {
                // 5 max digits + NUL + truncation sentinel
                WCHAR buf[7] = {};
                DWORD const nch_remote = GetPrivateProfileStringW(
                    L"network", L"remote_port", L"",
                    buf, static_cast<DWORD>(std::size(buf)), ini_path);
                if (nch_remote >= 6) {
                    config_valid = false;
                    OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                       L"remote_port value too long");
                } else if (nch_remote > 0) {
                    auto parsed = parse_uint16_strict(buf);
                    if (parsed.has_value()) {
                        config.remote_port = *parsed;
                    } else {
                        config_valid = false;
                        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                           L"remote_port is malformed or out of range");
                    }
                }
            }

            // Read remote_host
            // 255 max chars + NUL + truncation sentinel
            WCHAR host_buf[257] = {};
            DWORD const host_length = GetPrivateProfileStringW(
                L"network", L"remote_host", L"127.0.0.1", host_buf,
                static_cast<DWORD>(std::size(host_buf)), ini_path);

            // Read display_name
            // 32 max chars + NUL + truncation sentinel
            WCHAR name_buf[34] = {};
            DWORD const name_length = GetPrivateProfileStringW(
                L"network", L"display_name", L"Wolf", name_buf,
                static_cast<DWORD>(std::size(name_buf)), ini_path);

            // nSize=257 for host (truncation >=256), nSize=34 for name (truncation >=33)
            if (host_length >= 256 || name_length >= 33) {
                config_valid = false;
                OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                   L"remote_host or display_name is too long");
            }

            if (config_valid) {
                char host_ascii[sizeof(config.remote_host)]{};
                if (!wchar_to_ascii_fixed(host_buf, host_ascii, sizeof(host_ascii))) {
                    config_valid = false;
                    OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                       L"remote_host contains non-ASCII or is too long");
                } else {
                    // Validate non-empty printable ASCII
                    bool host_ok = false;
                    for (std::size_t i = 0; host_ascii[i] != '\0'; ++i) {
                        if (static_cast<unsigned char>(host_ascii[i]) < 0x20U ||
                            static_cast<unsigned char>(host_ascii[i]) > 0x7EU) {
                            host_ok = false;
                            break;
                        }
                        host_ok = true;
                    }
                    if (!host_ok || host_ascii[0] == '\0') {
                        config_valid = false;
                        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                           L"remote_host is empty or contains non-printable ASCII");
                    } else {
                        std::memcpy(config.remote_host, host_ascii, sizeof(config.remote_host));
                    }
                }
            }

            if (config_valid) {
                char name_ascii[sizeof(config.display_name)]{};
                if (!wchar_to_ascii_fixed(name_buf, name_ascii, sizeof(name_ascii))) {
                    config_valid = false;
                    OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                       L"display_name contains non-ASCII or is too long");
                } else {
                    // Validate non-empty printable ASCII
                    bool name_ok = false;
                    for (std::size_t i = 0; name_ascii[i] != '\0'; ++i) {
                        if (static_cast<unsigned char>(name_ascii[i]) < 0x20U ||
                            static_cast<unsigned char>(name_ascii[i]) > 0x7EU) {
                            name_ok = false;
                            break;
                        }
                        name_ok = true;
                    }
                    if (!name_ok || name_ascii[0] == '\0') {
                        config_valid = false;
                        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                           L"display_name is empty or contains non-printable ASCII");
                    } else {
                        std::memcpy(config.display_name, name_ascii, sizeof(config.display_name));
                    }
                }
            }

            // Client role requires a nonzero remote_port
            if (config_valid && parsed_role == kSekiroCoopRoleClient && config.remote_port == 0) {
                config_valid = false;
                OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                                   L"client role requires a nonzero remote_port");
            }

            if (config_valid) {
                config.role = parsed_role;
            }
        }
    } else {
        OutputDebugStringW(L"[sekiro_coop] dinput8 proxy: "
                           L"ini path too long — staying disabled");
    }

    // ------------------------------------------------------------------
    // If config was rejected, role stays disabled — no networking started.
    // ------------------------------------------------------------------
    int const rc = init_fn(&config);
    if (rc != 0) {
        OutputDebugStringW(
            rc == kSekiroCoopRuntimeUnsupportedBuild
                ? L"[sekiro_coop] dinput8 proxy: active runtime rejected this build"
                : L"[sekiro_coop] dinput8 proxy: runtime initialize failed");
        // Fall through — DirectInput must still work regardless.
    }

    return TRUE;
}

}  // anonymous namespace

// -------------------------------------------------------------------
// DllMain — process attach stores the module handle and disables
// per-thread notifications; detach is passive (runtime stays resident,
// system dinput8 is system-owned).
// -------------------------------------------------------------------

BOOL WINAPI DllMain(HINSTANCE const inst, DWORD const reason,
                    LPVOID const) noexcept {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
        apply_multi_instance_hooks();
    }
    return TRUE;
}

// -------------------------------------------------------------------
// Public export — proxy entry point matching real dinput8.dll exactly.
// -------------------------------------------------------------------

HRESULT WINAPI DirectInput8Create(
    HINSTANCE const inst, DWORD const version, REFIID riid,
    LPVOID* const out, LPUNKNOWN const outer
) noexcept {
    if (!InitOnceExecuteOnce(&g_dinput_once,
                             resolve_dinput8_impl, nullptr, nullptr)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (g_real_dicreate == nullptr) {
        DWORD const error =
            g_di_resolve_err == ERROR_SUCCESS ? DWORD{ERROR_PROC_NOT_FOUND} : g_di_resolve_err;
        return HRESULT_FROM_WIN32(error);
    }

    HRESULT const hr = g_real_dicreate(inst, version, riid, out, outer);
    if (SUCCEEDED(hr)) {
        InitOnceExecuteOnce(&g_runtime_once,
                            load_runtime_impl, nullptr, nullptr);
    }
    return hr;
}
