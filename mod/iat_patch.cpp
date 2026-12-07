#include "iat_patch.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstring>

bool patch_import(const char* dll_name, const char* function_name, std::uintptr_t detour_address,
                  std::uintptr_t& original_address, std::uint16_t ordinal) noexcept {
    HMODULE base = GetModuleHandleW(nullptr);
    if (!base) return false;

    auto dos_header = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
    if (dos_header->e_magic != IMAGE_DOS_SIGNATURE) return false;

    auto nt_headers = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<std::uintptr_t>(base) + static_cast<std::uintptr_t>(dos_header->e_lfanew));
    if (nt_headers->Signature != IMAGE_NT_SIGNATURE) return false;

    IMAGE_DATA_DIRECTORY import_dir = nt_headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (import_dir.Size == 0) return false;

    auto import_descriptor = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(reinterpret_cast<std::uintptr_t>(base) + import_dir.VirtualAddress);

    for (; import_descriptor->Name != 0; ++import_descriptor) {
        const char* name = reinterpret_cast<const char*>(reinterpret_cast<std::uintptr_t>(base) + import_descriptor->Name);
        if (_stricmp(name, dll_name) == 0) {
            auto thunk = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<std::uintptr_t>(base) + import_descriptor->FirstThunk);
            auto original_thunk = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<std::uintptr_t>(base) + import_descriptor->OriginalFirstThunk);

            for (std::size_t i = 0; thunk[i].u1.Function != 0; ++i) {
                const char* func_name = nullptr;
                bool matched = false;
                if (IMAGE_SNAP_BY_ORDINAL(original_thunk[i].u1.Ordinal)) {
                    matched = ordinal != 0 && IMAGE_ORDINAL(original_thunk[i].u1.Ordinal) == ordinal;
                } else {
                    auto import_by_name = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(reinterpret_cast<std::uintptr_t>(base) + original_thunk[i].u1.AddressOfData);
                    func_name = import_by_name->Name;
                }

                if (matched || (func_name && function_name && strcmp(func_name, function_name) == 0)) {
                    DWORD old_protect = 0;
                    if (VirtualProtect(&thunk[i].u1.Function, sizeof(std::uintptr_t), PAGE_READWRITE, &old_protect)) {
                        original_address = thunk[i].u1.Function;
                        thunk[i].u1.Function = detour_address;
                        VirtualProtect(&thunk[i].u1.Function, sizeof(std::uintptr_t), old_protect, &old_protect);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
