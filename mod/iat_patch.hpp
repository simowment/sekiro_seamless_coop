#pragma once

#include <cstdint>

// Replaces one imported function in the main executable's import address table (no code is
// patched). Returns false when the import is not found. `original` receives the previous pointer.
bool patch_import(const char* dll_name, const char* function_name, std::uintptr_t detour,
                  std::uintptr_t& original) noexcept;
