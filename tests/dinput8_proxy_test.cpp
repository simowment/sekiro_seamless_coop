// Windows x64 integration test for the dinput8 proxy DLL.
// Validates that the proxy correctly forwards DirectInput8Create to the system
// implementation and, when the runtime DLL is present, that the proxy's lazy
// bootstrap initialises the cooperative runtime.
//
// Usage (normal):
//   dinput8_proxy_test.exe <proxy_dll_path> <runtime_dll_path> [--wait-session] [--wait-peer-leave]
//
// Usage (missing-runtime — proves fail-open for the game):
//   dinput8_proxy_test.exe <proxy_dll_path> --missing-runtime

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

#include "runtime_abi.hpp"

namespace {

using DICreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

}  // anonymous namespace

// Use main() + CommandLineToArgvW for wide-argument portability across MSVC and
// MinGW (MinGW does not support wmain without -municode).

int main() {
    int    argc       = 0;
    wchar_t** const argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        std::fprintf(stderr, "FAIL CommandLineToArgvW failed\n");
        return 1;
    }

    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %ls <proxy_dll> <runtime_dll> [--wait-session] [--wait-peer-leave]\n"
                     "   or: %ls <proxy_dll> --missing-runtime\n",
                     argv[0], argv[0]);
        LocalFree(argv);
        return 2;
    }

    wchar_t const* const proxy_path     = argv[1];
    bool                missing_runtime  = false;
    bool                expect_runtime_rejected = false;
    bool                wait_session     = false;
    bool                wait_peer_leave  = false;
    wchar_t const*      runtime_path     = nullptr;

    // Parse remaining arguments.  Positional runtime_path may appear before
    // or interleaved with flags; unknown flags are rejected.
    for (int i = 2; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--missing-runtime") == 0) {
            missing_runtime = true;
        } else if (std::wcscmp(argv[i], L"--expect-runtime-rejected") == 0) {
            expect_runtime_rejected = true;
        } else if (std::wcscmp(argv[i], L"--wait-session") == 0) {
            wait_session = true;
        } else if (std::wcscmp(argv[i], L"--wait-peer-leave") == 0) {
            wait_peer_leave = true;
        } else if (runtime_path == nullptr && argv[i][0] != L'-') {
            runtime_path = argv[i];
        } else {
            std::fprintf(stderr, "FAIL unknown or misplaced argument: %ls\n", argv[i]);
            LocalFree(argv);
            return 2;
        }
    }

    if (missing_runtime) {
        if (runtime_path != nullptr || wait_session || wait_peer_leave ||
            expect_runtime_rejected) {
            std::fprintf(stderr,
                         "FAIL --missing-runtime cannot be combined with other arguments\n");
            LocalFree(argv);
            return 2;
        }
    } else if (runtime_path == nullptr) {
        std::fprintf(stderr,
                     "usage: %ls <proxy_dll> <runtime_dll> [--wait-session] [--wait-peer-leave]\n"
                     "   or: %ls <proxy_dll> --missing-runtime\n",
                     argv[0], argv[0]);
        LocalFree(argv);
        return 2;
    }

    if (wait_peer_leave && !wait_session) {
        std::fprintf(stderr,
                     "FAIL --wait-peer-leave requires --wait-session\n");
        LocalFree(argv);
        return 2;
    }
    if (expect_runtime_rejected && (wait_session || wait_peer_leave)) {
        std::fprintf(stderr,
                     "FAIL --expect-runtime-rejected cannot wait for a session\n");
        LocalFree(argv);
        return 2;
    }

    // Keep argv live until we are done with proxy_path / runtime_path.
    // ---- Step 1: Load the proxy DLL ----
    HMODULE const proxy_mod = LoadLibraryExW(
        proxy_path, nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (proxy_mod == nullptr) {
        DWORD const err = GetLastError();
        std::fprintf(stderr, "FAIL [1] LoadLibraryExW(%ls): error %lu\n",
                     proxy_path, static_cast<unsigned long>(err));
        return 1;
    }

    // ---- Step 2: Resolve DirectInput8Create via std::bit_cast ----
    FARPROC const proc = GetProcAddress(proxy_mod, "DirectInput8Create");
    if (proc == nullptr) {
        std::fprintf(stderr, "FAIL [2] DirectInput8Create not found in %ls\n",
                     proxy_path);
        return 1;
    }
    auto const dicreate = std::bit_cast<DICreateFn>(proc);

    // ---- Step 3: Call the genuine forwarded API ----
    void* di_raw = nullptr;
    HRESULT const hr = dicreate(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION,
                                IID_IDirectInput8W, &di_raw, nullptr);
    if (FAILED(hr)) {
        std::fprintf(stderr, "FAIL [3] DirectInput8Create returned 0x%08lx\n",
                     static_cast<unsigned long>(hr));
        return 1;
    }
    if (di_raw == nullptr) {
        std::fprintf(stderr,
                     "FAIL [3] DirectInput8Create returned S_OK with null interface\n");
        return 1;
    }

    std::bit_cast<IDirectInput8W*>(di_raw)->Release();

    // ---- Step 4 (normal mode): verify runtime lazy bootstrap ----
    if (!missing_runtime) {
        HMODULE const runtime_mod = LoadLibraryExW(
            runtime_path, nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (runtime_mod == nullptr) {
            DWORD const err = GetLastError();
            std::fprintf(stderr, "FAIL [4] LoadLibraryExW(%ls): error %lu\n",
                         runtime_path, static_cast<unsigned long>(err));
            return 1;
        }

        // Resolve is_initialized
        FARPROC const is_init_proc =
            GetProcAddress(runtime_mod, "sekiro_coop_runtime_is_initialized");
        if (is_init_proc == nullptr) {
            std::fprintf(stderr,
                         "FAIL [4] sekiro_coop_runtime_is_initialized not found in %ls\n",
                         runtime_path);
            return 1;
        }
        auto const is_init_fn =
            std::bit_cast<int (*)() noexcept>(is_init_proc);

        // Resolve query_status
        FARPROC const query_proc =
            GetProcAddress(runtime_mod, "sekiro_coop_runtime_query_status");
        if (query_proc == nullptr) {
            std::fprintf(stderr,
                         "FAIL [4] sekiro_coop_runtime_query_status not found in %ls\n",
                         runtime_path);
            return 1;
        }
        auto const query_fn =
            std::bit_cast<int (*)(SekiroCoopRuntimeStatus*) noexcept>(query_proc);

        // Resolve shutdown
        FARPROC const shutdown_proc =
            GetProcAddress(runtime_mod, "sekiro_coop_runtime_shutdown");
        if (shutdown_proc == nullptr) {
            std::fprintf(stderr,
                         "FAIL [4] sekiro_coop_runtime_shutdown not found in %ls\n",
                         runtime_path);
            return 1;
        }
        auto const shutdown_fn =
            std::bit_cast<void (*)() noexcept>(shutdown_proc);

        // Verify the proxy bootstrapped the runtime
        {
            int const val = is_init_fn();
            const int expected = expect_runtime_rejected ? 0 : 1;
            if (val != expected) {
                std::fprintf(stderr,
                             "FAIL [4] runtime is_initialized == %d (expected %d)\n",
                             val, expected);
                return 1;
            }
        }

        if (expect_runtime_rejected) {
            FARPROC const init_proc =
                GetProcAddress(runtime_mod, "sekiro_coop_runtime_initialize");
            if (init_proc == nullptr) {
                std::fprintf(stderr,
                             "FAIL [4] sekiro_coop_runtime_initialize not found\n");
                return 1;
            }
            auto const init_fn = std::bit_cast<
                int (*)(const SekiroCoopRuntimeConfig*) noexcept>(init_proc);
            SekiroCoopRuntimeConfig active_config{};
            active_config.struct_size = sizeof(active_config);
            active_config.abi_version = kSekiroCoopRuntimeAbiVersion;
            active_config.role = kSekiroCoopRoleHost;
            if (init_fn(&active_config) != kSekiroCoopRuntimeUnsupportedBuild) {
                std::fprintf(stderr,
                             "FAIL [4] active runtime did not return unsupported-build\n");
                return 1;
            }
            FreeLibrary(runtime_mod);
            LocalFree(argv);
            std::fprintf(stdout, "PASS\n");
            return 0;
        }

        // --wait-session: poll until connected with bidirectional traffic.
        // The host role may transition back to listening (state 1) after the
        // remote peer disconnects, so we accept connected (3) OR listening with
        // proof of prior traffic.
        if (wait_session) {
            bool connected = false;
            SekiroCoopRuntimeStatus poll_st{};
            poll_st.struct_size = sizeof(poll_st);

            for (int i = 0; i < 100; ++i) {
                Sleep(100);
                poll_st.struct_size = sizeof(poll_st);
                if (query_fn(&poll_st) != 0) {
                    continue;
                }
                if (poll_st.sent_packets > 0 &&
                    poll_st.received_packets > 0 &&
                    poll_st.remote_state_samples > 0 &&
                    (poll_st.session_state == kSekiroCoopSessionConnected ||
                     (poll_st.session_state == kSekiroCoopSessionListening && i > 0)))
                {
                    connected = true;
                    break;
                }
            }

            if (!connected) {
                std::fprintf(stderr,
                             "FAIL [4] --wait-session timeout; "
                             "session_state=%u sent=%llu recv=%llu samples=%llu\n",
                             static_cast<unsigned>(poll_st.session_state),
                             static_cast<unsigned long long>(poll_st.sent_packets),
                             static_cast<unsigned long long>(poll_st.received_packets),
                             static_cast<unsigned long long>(poll_st.remote_state_samples));
                return 1;
            }

            // --wait-peer-leave: poll until the remote peer has gracefully
            // disconnected (graceful_disconnects > 0) and the session has
            // returned to listening.
            if (wait_peer_leave) {
                bool left = false;
                for (int i = 0; i < 100; ++i) {
                    Sleep(100);
                    poll_st.struct_size = sizeof(poll_st);
                    if (query_fn(&poll_st) != 0) {
                        continue;
                    }
                    if (poll_st.graceful_disconnects > 0 &&
                        poll_st.session_state == kSekiroCoopSessionListening) {
                        left = true;
                        break;
                    }
                }

                if (!left) {
                    std::fprintf(stderr,
                                 "FAIL [4] --wait-peer-leave timeout; "
                                 "graceful_disconnects=%llu session_state=%u "
                                 "sent=%llu recv=%llu samples=%llu\n",
                                 static_cast<unsigned long long>(poll_st.graceful_disconnects),
                                 static_cast<unsigned>(poll_st.session_state),
                                 static_cast<unsigned long long>(poll_st.sent_packets),
                                 static_cast<unsigned long long>(poll_st.received_packets),
                                 static_cast<unsigned long long>(poll_st.remote_state_samples));
                    return 1;
                }
            }
        }

        // Shutdown the runtime and verify post-shutdown state
        shutdown_fn();

        {
            int const after = is_init_fn();
            if (after != 0) {
                std::fprintf(stderr,
                             "FAIL [4] is_initialized == %d after shutdown (expected 0)\n",
                             after);
                return 1;
            }
        }

        {
            SekiroCoopRuntimeStatus st{};
            st.struct_size = sizeof(st);
            int const qr = query_fn(&st);
            if (qr != 0) {
                std::fprintf(stderr,
                             "FAIL [4] query_status returned %d after shutdown\n",
                             qr);
                return 1;
            }
            if (st.initialized != 0) {
                std::fprintf(stderr,
                             "FAIL [4] query_status.initialized == %u after shutdown"
                             " (expected 0)\n",
                             static_cast<unsigned>(st.initialized));
                return 1;
            }
        }

        // Release the test's extra module reference; the proxy and OS keep
        // the runtime resident.
        FreeLibrary(runtime_mod);
    }

    // Missing-runtime mode: DirectInput success above already proves that the
    // proxy is fail-open when the runtime DLL is absent.  Nothing more to do.

    LocalFree(argv);

    std::fprintf(stdout, "PASS\n");
    return 0;
}
