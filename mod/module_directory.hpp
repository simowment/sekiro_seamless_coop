#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>

// Directory of the module (DLL or EXE) that contains `address_in_module`, written to
// `out` without a trailing separator. Returns false when the module cannot be
// resolved or the path does not fit. Allocation-free, so it is safe on a crash path.
inline bool module_directory(const void* address_in_module, wchar_t* out,
                             std::size_t capacity) noexcept {
    HMODULE module = nullptr;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (!GetModuleHandleExW(flags, static_cast<LPCWSTR>(address_in_module), &module)) {
        return false;
    }
    const DWORD length = GetModuleFileNameW(module, out, static_cast<DWORD>(capacity));
    if (length == 0 || length >= capacity) return false;
    DWORD last_separator = 0;
    for (DWORD i = 0; i < length; ++i) {
        if (out[i] == L'\\') last_separator = i;
    }
    out[last_separator] = L'\0';
    return last_separator != 0;
}
