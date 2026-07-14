#include "sekiro_1_06_local_player_reader.hpp"

#include "coop/signature_scanner.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

namespace {

// Reviewed live-verified reader facts. Canonical provenance:
// analysis/notes/SEKIRO_1_06_RUNTIME_FACTS.md; profile: sekiro.exe 1.6.0.0,
// SHA-256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90;
// file size 68,005,448 bytes; SizeOfImage 70,066,176 bytes.
// Exact compiler/linker toolchain is not independently established; see note.
// Live proof is limited to read-only local-transform sampling; c0000 lifecycle
// semantics remain unknown.
constexpr std::string_view kWorldChrManPattern =
    "48 8B 35 ?? ?? ?? ?? 44 0F 28 18";
constexpr std::uintptr_t kExpectedWorldChrManRva = 0x3D7A1E0;
constexpr std::uintptr_t kWorldLocalPlayerOffset = 0x88;
constexpr std::uintptr_t kLocalPlayerModulesOffset = 0x1FF8;
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;
constexpr std::uintptr_t kPhysicsTransformOffset = 0x74;
constexpr std::size_t kPositionXInTransformOffset = 0x0C;
constexpr std::size_t kPositionYInTransformOffset = 0x10;
constexpr std::size_t kPositionZInTransformOffset = 0x14;
constexpr auto kMaxVelocityInterval = std::chrono::milliseconds{500};
constexpr float kMaxPosition = 1'000'000.0F;
constexpr float kMaxYaw = 10'000.0F;
constexpr float kMaxVelocity = 100'000.0F;

template <typename T>
bool read_process_value(std::uintptr_t address, T& value) noexcept {
    if (address < 0x10000 ||
        address > std::numeric_limits<std::uintptr_t>::max() - sizeof(T)) {
        return false;
    }
    SIZE_T received{};
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                             &value, sizeof(value), &received) != FALSE &&
           received == sizeof(value);
}

bool add_offset(std::uintptr_t base, std::uintptr_t offset,
                std::uintptr_t& result) noexcept {
    if (base < 0x10000 || base > std::numeric_limits<std::uintptr_t>::max() - offset) {
        return false;
    }
    result = base + offset;
    return true;
}

bool finite_bounded(float value, float bound) noexcept {
    return std::isfinite(value) && std::abs(value) <= bound;
}

std::optional<std::span<const std::byte>> loaded_text_section(std::string& error) {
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
    if (!read_process_value(module, dos) ||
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
    if (!add_offset(module, nt_offset, nt_address) ||
        !read_process_value(nt_address, nt) ||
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
        if (!add_offset(module, entry_offset, entry_address) ||
            !read_process_value(entry_address, section)) {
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
        if (!add_offset(module, virtual_address, address) ||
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

std::optional<Sekiro106LocalPlayerReader> Sekiro106LocalPlayerReader::create(
    std::string& error) {
    error.clear();
    const auto text = loaded_text_section(error);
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
        if (!add_offset(next_instruction, static_cast<std::uintptr_t>(displacement), root)) {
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
    return Sekiro106LocalPlayerReader(root);
}

std::optional<std::uintptr_t> Sekiro106LocalPlayerReader::physics_address() const noexcept {
    std::uintptr_t world{};
    if (!read_process_value(world_root_, world) || world == 0) return std::nullopt;
    std::uintptr_t address{};
    std::uintptr_t player{};
    if (!add_offset(world, kWorldLocalPlayerOffset, address) ||
        !read_process_value(address, player) || player == 0) {
        return std::nullopt;
    }
    std::uintptr_t modules{};
    if (!add_offset(player, kLocalPlayerModulesOffset, address) ||
        !read_process_value(address, modules) || modules == 0) {
        return std::nullopt;
    }
    std::uintptr_t physics{};
    if (!add_offset(modules, kPhysicsModuleOffset, address) ||
        !read_process_value(address, physics) || physics == 0) {
        return std::nullopt;
    }
    return physics;
}

std::optional<coop::PlayerState> Sekiro106LocalPlayerReader::read() noexcept {
    const auto physics_before = physics_address();
    if (!physics_before) {
        reset_history();
        return std::nullopt;
    }
    std::uintptr_t transform_address{};
    if (!add_offset(*physics_before, kPhysicsTransformOffset, transform_address)) {
        reset_history();
        return std::nullopt;
    }
    std::array<std::byte, kPositionZInTransformOffset + sizeof(float)> block{};
    if (transform_address >
        std::numeric_limits<std::uintptr_t>::max() - block.size()) {
        reset_history();
        return std::nullopt;
    }
    SIZE_T received{};
    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(transform_address),
                          block.data(), block.size(), &received) == FALSE ||
        received != block.size()) {
        reset_history();
        return std::nullopt;
    }
    const auto physics_after = physics_address();
    if (!physics_after || *physics_after != *physics_before) {
        reset_history();
        return std::nullopt;
    }

    coop::PlayerState state{};
    std::memcpy(&state.yaw, block.data(), sizeof(state.yaw));
    std::memcpy(&state.position.x, block.data() + kPositionXInTransformOffset,
                sizeof(state.position.x));
    std::memcpy(&state.position.y, block.data() + kPositionYInTransformOffset,
                sizeof(state.position.y));
    std::memcpy(&state.position.z, block.data() + kPositionZInTransformOffset,
                sizeof(state.position.z));
    if (!finite_bounded(state.yaw, kMaxYaw) ||
        !finite_bounded(state.position.x, kMaxPosition) ||
        !finite_bounded(state.position.y, kMaxPosition) ||
        !finite_bounded(state.position.z, kMaxPosition)) {
        reset_history();
        return std::nullopt;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!has_previous_ || previous_physics_ != *physics_before) {
        previous_physics_ = *physics_before;
        previous_position_ = state.position;
        previous_time_ = now;
        has_previous_ = true;
        return std::nullopt;
    }
    const auto elapsed = now - previous_time_;
    if (elapsed <= std::chrono::steady_clock::duration::zero() ||
        elapsed > kMaxVelocityInterval) {
        reset_history();
        return std::nullopt;
    }
    const float seconds = std::chrono::duration<float>(elapsed).count();
    state.velocity = {
        (state.position.x - previous_position_.x) / seconds,
        (state.position.y - previous_position_.y) / seconds,
        (state.position.z - previous_position_.z) / seconds,
    };
    previous_position_ = state.position;
    previous_time_ = now;
    if (!finite_bounded(state.velocity.x, kMaxVelocity) ||
        !finite_bounded(state.velocity.y, kMaxVelocity) ||
        !finite_bounded(state.velocity.z, kMaxVelocity)) {
        reset_history();
        return std::nullopt;
    }
    return state;
}

void Sekiro106LocalPlayerReader::reset_history() noexcept {
    previous_physics_ = 0;
    previous_position_ = {};
    previous_time_ = {};
    has_previous_ = false;
}
