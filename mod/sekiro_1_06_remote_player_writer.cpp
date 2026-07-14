#include "sekiro_1_06_remote_player_writer.hpp"
#include "coop/signature_scanner.hpp"

#include <array>
#include <cstring>
#include <limits>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

namespace {

constexpr std::string_view kWorldChrManPattern = "48 8B 35 ?? ?? ?? ?? 44 0F 28 18";
constexpr std::uintptr_t kExpectedWorldChrManRva = 0x3D7A1E0;
constexpr std::uintptr_t kWorldLocalPlayerOffset = 0x88;
constexpr std::uintptr_t kCharacterSlotTableOffset = 0x48;
constexpr std::uintptr_t kCharacterSlotStride = 0x38;
constexpr std::uintptr_t kLocalPlayerModulesOffset = 0x1FF8;
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;
constexpr std::uintptr_t kPhysicsTransformOffset = 0x74;
constexpr std::size_t kPositionXInTransformOffset = 0x0C;
constexpr std::size_t kPositionYInTransformOffset = 0x10;
constexpr std::size_t kPositionZInTransformOffset = 0x14;

template <typename T>
bool read_process_val(std::uintptr_t address, T& value) noexcept {
    if (address < 0x10000 ||
        address > std::numeric_limits<std::uintptr_t>::max() - sizeof(T)) {
        return false;
    }
    SIZE_T received{};
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                             &value, sizeof(value), &received) != FALSE &&
           received == sizeof(value);
}

template <typename T>
bool write_process_val(std::uintptr_t address, const T& value) noexcept {
    if (address < 0x10000 ||
        address > std::numeric_limits<std::uintptr_t>::max() - sizeof(T)) {
        return false;
    }
    SIZE_T written{};
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(address),
                              &value, sizeof(value), &written) != FALSE &&
           written == sizeof(value);
}

bool add_off(std::uintptr_t base, std::uintptr_t offset,
             std::uintptr_t& result) noexcept {
    if (base < 0x10000 || base > std::numeric_limits<std::uintptr_t>::max() - offset) {
        return false;
    }
    result = base + offset;
    return true;
}

std::optional<std::span<const std::byte>> loaded_text_sec(std::string& error) {
    const HMODULE module_handle = GetModuleHandleW(nullptr);
    if (module_handle == nullptr) {
        error = "cannot locate sekiro.exe in memory";
        return std::nullopt;
    }
    MODULEINFO module_info{};
    if (GetModuleInformation(GetCurrentProcess(), module_handle, &module_info,
                             sizeof(module_info)) == FALSE ||
        module_info.lpBaseOfDll != module_handle || module_info.SizeOfImage == 0) {
        error = "cannot query the loaded executable image";
        return std::nullopt;
    }
    const auto module = reinterpret_cast<std::uintptr_t>(module_handle);
    const auto image_size = static_cast<std::uintptr_t>(module_info.SizeOfImage);
    if (module > std::numeric_limits<std::uintptr_t>::max() - image_size ||
        image_size < sizeof(IMAGE_DOS_HEADER)) {
        error = "loaded executable image range is invalid";
        return std::nullopt;
    }
    const auto image_end = module + image_size;

    IMAGE_DOS_HEADER dos{};
    if (!read_process_val(module, dos) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0) {
        error = "loaded executable DOS header is invalid";
        return std::nullopt;
    }
    const auto nt_offset = static_cast<std::uintptr_t>(dos.e_lfanew);
    if (nt_offset > image_size || sizeof(IMAGE_NT_HEADERS64) > image_size - nt_offset) {
        error = "loaded executable NT header range is invalid";
        return std::nullopt;
    }
    std::uintptr_t nt_address{};
    IMAGE_NT_HEADERS64 nt{};
    if (!add_off(module, nt_offset, nt_address) ||
        !read_process_val(nt_address, nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER64) ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.OptionalHeader.SizeOfImage != module_info.SizeOfImage ||
        nt.FileHeader.NumberOfSections == 0 || nt.FileHeader.NumberOfSections > 96) {
        error = "loaded executable PE header is invalid";
        return std::nullopt;
    }

    const auto section_table_offset = nt_offset + sizeof(IMAGE_NT_HEADERS64);
    const auto section_table_size =
        static_cast<std::uintptr_t>(nt.FileHeader.NumberOfSections) *
        sizeof(IMAGE_SECTION_HEADER);
    if (section_table_offset > image_size ||
        section_table_size > image_size - section_table_offset) {
        error = "loaded executable section table is invalid";
        return std::nullopt;
    }
    for (WORD index = 0; index < nt.FileHeader.NumberOfSections; ++index) {
        const auto entry_offset = section_table_offset +
                                  static_cast<std::uintptr_t>(index) *
                                      sizeof(IMAGE_SECTION_HEADER);
        std::uintptr_t entry_address{};
        IMAGE_SECTION_HEADER section{};
        if (!add_off(module, entry_offset, entry_address) ||
            !read_process_val(entry_address, section)) {
            error = "cannot read loaded executable section table";
            return std::nullopt;
        }
        if (std::memcmp(section.Name, ".text", 5) != 0) continue;
        const auto virtual_address = static_cast<std::uintptr_t>(section.VirtualAddress);
        const auto size = static_cast<std::size_t>(section.Misc.VirtualSize);
        if (size == 0 || size > 128U * 1024U * 1024U) {
            error = "loaded executable .text size is invalid";
            return std::nullopt;
        }
        if (virtual_address > image_size || size > image_size - virtual_address) {
            error = "loaded executable .text range is outside the image";
            return std::nullopt;
        }
        std::uintptr_t address{};
        if (!add_off(module, virtual_address, address) ||
            address > image_end || size > image_end - address) {
            error = "loaded executable .text address overflowed";
            return std::nullopt;
        }
        return std::span<const std::byte>(reinterpret_cast<const std::byte*>(address), size);
    }
    error = "loaded executable has no .text section";
    return std::nullopt;
}

}  // namespace

std::optional<Sekiro106RemotePlayerWriter> Sekiro106RemotePlayerWriter::create(
    std::string& error) {
    error.clear();
    const auto text = loaded_text_sec(error);
    if (!text) return std::nullopt;
    const auto pattern = coop::MaskedBytePattern::parse(kWorldChrManPattern);
    if (!pattern) {
        error = "internal WorldChrMan signature is invalid";
        return std::nullopt;
    }
    const auto matches = coop::scan_signature(*text, *pattern, 1);
    if (!matches) {
        error = "WorldChrMan signature did not match exactly once";
        return std::nullopt;
    }

    const auto instruction = reinterpret_cast<std::uintptr_t>(text->data()) + matches->front();
    std::int32_t displacement{};
    std::memcpy(&displacement, reinterpret_cast<const void*>(instruction + 3),
                sizeof(displacement));
    const auto next_instruction = instruction + 7;
    std::uintptr_t root{};
    if (displacement >= 0) {
        if (!add_off(next_instruction, static_cast<std::uintptr_t>(displacement), root)) {
            error = "WorldChrMan signature displacement overflowed";
            return std::nullopt;
        }
    } else {
        const auto magnitude = static_cast<std::uintptr_t>(-
            static_cast<std::int64_t>(displacement));
        if (next_instruction < magnitude) {
            error = "WorldChrMan signature displacement underflowed";
            return std::nullopt;
        }
        root = next_instruction - magnitude;
    }
    const auto module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (root < module || root - module != kExpectedWorldChrManRva) {
        error = "WorldChrMan signature resolved to an unexpected RVA";
        return std::nullopt;
    }
    return Sekiro106RemotePlayerWriter(root);
}

std::optional<std::uintptr_t> Sekiro106RemotePlayerWriter::character_address(std::size_t slot_index) const noexcept {
    if (slot_index == 0) return std::nullopt; // Slot 0 is local player

    std::uintptr_t world{};
    if (!read_process_val(world_root_, world) || world == 0) return std::nullopt;

    std::uintptr_t table_ptr{};
    if (!read_process_val(world + kCharacterSlotTableOffset, table_ptr) || table_ptr == 0) {
        return std::nullopt;
    }

    std::uintptr_t character_ptr_addr{};
    if (!add_off(table_ptr, slot_index * kCharacterSlotStride, character_ptr_addr)) {
        return std::nullopt;
    }

    std::uintptr_t character{};
    if (!read_process_val(character_ptr_addr, character) || character == 0) {
        return std::nullopt;
    }

    // Verify it is not the local player
    std::uintptr_t local_player{};
    if (read_process_val(world + kWorldLocalPlayerOffset, local_player) && character == local_player) {
        return std::nullopt;
    }

    return character;
}

std::optional<std::uintptr_t> Sekiro106RemotePlayerWriter::physics_address(std::uintptr_t character) const noexcept {
    std::uintptr_t address{};
    std::uintptr_t modules{};
    if (!add_off(character, kLocalPlayerModulesOffset, address) ||
        !read_process_val(address, modules) || modules == 0) {
        return std::nullopt;
    }
    std::uintptr_t physics{};
    if (!add_off(modules, kPhysicsModuleOffset, address) ||
        !read_process_val(address, physics) || physics == 0) {
        return std::nullopt;
    }
    return physics;
}

bool Sekiro106RemotePlayerWriter::write(std::size_t slot_index, const coop::PlayerState& state) noexcept {
    const auto character = character_address(slot_index);
    if (!character) return false;

    const auto physics = physics_address(*character);
    if (!physics) return false;

    std::uintptr_t transform_address{};
    if (!add_off(*physics, kPhysicsTransformOffset, transform_address)) {
        return false;
    }

    // Write position (X, Y, Z) and yaw to transform block.
    // transform_address points to:
    // +0x00: yaw
    // +0x0C: position.x
    // +0x10: position.y
    // +0x14: position.z
    if (!write_process_val(transform_address, state.yaw)) return false;
    if (!write_process_val(transform_address + kPositionXInTransformOffset, state.position.x)) return false;
    if (!write_process_val(transform_address + kPositionYInTransformOffset, state.position.y)) return false;
    if (!write_process_val(transform_address + kPositionZInTransformOffset, state.position.z)) return false;

    return true;
}
