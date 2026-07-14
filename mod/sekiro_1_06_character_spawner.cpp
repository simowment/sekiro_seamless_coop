#include "sekiro_1_06_character_spawner.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <span>
#include <fstream>
#include <sstream>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

namespace {

void debug_log(const std::string& msg) noexcept {
    std::ofstream f("C:\\Users\\got\\Documents\\code\\sekiro_seamless_coop\\sekiro_coop_debug.log", std::ios::app);
    if (f) {
        f << msg << "\n";
    }
}

std::string to_hex(std::uintptr_t value) noexcept {
    std::stringstream ss;
    ss << "0x" << std::hex << std::uppercase << value;
    return ss.str();
}

// ---- Build-specific facts for sekiro.exe 1.6.0.0 -------------------------
//
// Profile: sekiro.exe 1.6.0.0
// SHA-256: 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90
// Provenance: analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md
//             analysis/ghidra/23E174.../spawn-dispatch/
//             analysis/ghidra/23E174.../remote-reconcile-hook-target/

constexpr std::uintptr_t kWorldChrManRva = 0x3D7A1E0;
constexpr std::uintptr_t kSpawnCharacterRva = 0xA4C910;
constexpr std::uintptr_t kInitCharacterRva = 0xA2EE70;

// Expected prologue bytes (from on-disk binary cross-validation).
// Only the first N bytes are checked — enough to reject a build mismatch.
constexpr std::array<std::byte, 16> kSpawnCharacterPrologue = {
    std::byte{0x44}, std::byte{0x89}, std::byte{0x44}, std::byte{0x24},
    std::byte{0x18}, std::byte{0x89}, std::byte{0x54}, std::byte{0x24},
    std::byte{0x10}, std::byte{0x56}, std::byte{0x48}, std::byte{0x83},
    std::byte{0xEC}, std::byte{0x40}, std::byte{0x48}, std::byte{0x8B},
};

constexpr std::array<std::byte, 14> kInitCharacterPrologue = {
    std::byte{0x48}, std::byte{0x89}, std::byte{0x74}, std::byte{0x24},
    std::byte{0x18}, std::byte{0x57}, std::byte{0x48}, std::byte{0x83},
    std::byte{0xEC}, std::byte{0x20}, std::byte{0x48}, std::byte{0x8B},
    std::byte{0x01}, std::byte{0x48},
};

// ---- Character struct offsets (shared with remote_player_writer) ---------
constexpr std::uintptr_t kLocalPlayerModulesOffset = 0x1FF8;
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;
constexpr std::uintptr_t kPhysicsTransformOffset = 0x74;
constexpr std::size_t kPositionXInTransformOffset = 0x0C;
constexpr std::size_t kPositionYInTransformOffset = 0x10;
constexpr std::size_t kPositionZInTransformOffset = 0x14;
constexpr std::size_t kVelocityXOffset = 0x80;
constexpr std::size_t kVelocityYOffset = 0x84;
constexpr std::size_t kVelocityZOffset = 0x88;

// Visibility flag offset within ChrIns (from remote-reconcile decompilation).
constexpr std::uintptr_t kChrInsVisibilityFlagOffset = 0x1AF5;

// ---- Bounded memory helpers ----------------------------------------------

template <typename T>
bool read_val(std::uintptr_t address, T& value) noexcept {
    if (address < 0x10000 ||
        address > std::numeric_limits<std::uintptr_t>::max() - sizeof(T)) {
        return false;
    }
    SIZE_T received{};
    return ReadProcessMemory(GetCurrentProcess(),
                             reinterpret_cast<LPCVOID>(address),
                             &value, sizeof(value), &received) != FALSE &&
           received == sizeof(value);
}

template <typename T>
bool write_val(std::uintptr_t address, const T& value) noexcept {
    if (address < 0x10000 ||
        address > std::numeric_limits<std::uintptr_t>::max() - sizeof(T)) {
        return false;
    }
    SIZE_T written{};
    return WriteProcessMemory(GetCurrentProcess(),
                              reinterpret_cast<LPVOID>(address),
                              &value, sizeof(value), &written) != FALSE &&
           written == sizeof(value);
}

bool add_off(std::uintptr_t base, std::uintptr_t offset,
             std::uintptr_t& result) noexcept {
    if (base < 0x10000 ||
        base > std::numeric_limits<std::uintptr_t>::max() - offset) {
        return false;
    }
    result = base + offset;
    return true;
}

bool check_prologue(std::uintptr_t fn_address,
                    std::span<const std::byte> expected) noexcept {
    if (fn_address < 0x10000) return false;
    std::array<std::byte, 32> buffer{};
    if (expected.size() > buffer.size()) return false;
    SIZE_T received{};
    if (ReadProcessMemory(GetCurrentProcess(),
                          reinterpret_cast<LPCVOID>(fn_address),
                          buffer.data(), expected.size(), &received) == FALSE ||
        received != expected.size()) {
        return false;
    }
    return std::memcmp(buffer.data(), expected.data(), expected.size()) == 0;
}

}  // namespace

std::optional<Sekiro106CharacterSpawner> Sekiro106CharacterSpawner::create(
    std::string& error) {
    error.clear();

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (base == 0) {
        error = "cannot locate sekiro.exe module base";
        return std::nullopt;
    }

    std::uintptr_t wcm_global{};
    if (!add_off(base, kWorldChrManRva, wcm_global)) {
        error = "WorldChrMan global address overflowed";
        return std::nullopt;
    }

    auto spawner = Sekiro106CharacterSpawner(wcm_global);

    // Resolve function addresses.
    std::uintptr_t spawn_addr{};
    std::uintptr_t init_addr{};
    if (!add_off(base, kSpawnCharacterRva, spawn_addr) ||
        !add_off(base, kInitCharacterRva, init_addr)) {
        error = "spawn function address overflowed";
        return std::nullopt;
    }

    spawner.spawn_fn_ = reinterpret_cast<SpawnCharacterFn>(spawn_addr);
    spawner.init_fn_ = reinterpret_cast<InitCharacterFn>(init_addr);

    // Validate prologues before allowing any spawn call.
    if (!spawner.validate_prologues()) {
        error = "spawn/init function prologues do not match the expected build";
        return std::nullopt;
    }

    return spawner;
}

bool Sekiro106CharacterSpawner::validate_prologues() noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (base == 0) return false;

    std::uintptr_t spawn_addr{};
    std::uintptr_t init_addr{};
    if (!add_off(base, kSpawnCharacterRva, spawn_addr) ||
        !add_off(base, kInitCharacterRva, init_addr)) {
        return false;
    }

    const auto spawn_ok = check_prologue(
        spawn_addr,
        std::span<const std::byte>(kSpawnCharacterPrologue.data(),
                                   kSpawnCharacterPrologue.size()));
    const auto init_ok = check_prologue(
        init_addr,
        std::span<const std::byte>(kInitCharacterPrologue.data(),
                                   kInitCharacterPrologue.size()));

    prologues_valid_ = spawn_ok && init_ok;
    return prologues_valid_;
}

std::optional<std::uintptr_t> Sekiro106CharacterSpawner::spawn_phantom(
    float x, float y, float z, float yaw,
    std::uint32_t entity_id,
    std::uint32_t sub_type,
    std::uint32_t mode_flag) noexcept {

    debug_log("[spawner] spawn_phantom called: entity_id=" + std::to_string(entity_id) +
              " sub_type=" + std::to_string(sub_type) + " mode_flag=" + std::to_string(mode_flag) +
              " pos=(" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ")");

    if (!prologues_valid_ || spawn_fn_ == nullptr || init_fn_ == nullptr) {
        debug_log("[spawner] error: prologues_valid=" + std::to_string(prologues_valid_) +
                  " spawn_fn=" + to_hex(reinterpret_cast<std::uintptr_t>(spawn_fn_)) +
                  " init_fn=" + to_hex(reinterpret_cast<std::uintptr_t>(init_fn_)));
        return std::nullopt;
    }

    // Read the current WorldChrMan object pointer from the global.
    std::uintptr_t world_chr_man{};
    if (!read_val(world_chr_man_global_, world_chr_man) || world_chr_man == 0) {
        debug_log("[spawner] error: failed to read WorldChrMan from global: " + to_hex(world_chr_man_global_));
        return std::nullopt;
    }
    debug_log("[spawner] WorldChrMan pointer: " + to_hex(world_chr_man));

    // Call the native spawn function.
    // Signature: ChrIns* spawn_character(WorldChrMan* world, uint32_t entity_id,
    //                                     uint32_t sub_type, uint32_t mode_flag)
    debug_log("[spawner] calling native spawn_fn_...");
    std::uintptr_t character = 0;
    try {
        character = spawn_fn_(world_chr_man, entity_id, sub_type, mode_flag);
    } catch (...) {
        debug_log("[spawner] CRASH: exception thrown during spawn_fn_ call");
        return std::nullopt;
    }
    debug_log("[spawner] native spawn_fn_ returned: " + to_hex(character));

    if (character == 0) {
        debug_log("[spawner] error: spawn_fn_ returned null pointer");
        return std::nullopt;
    }

    // Call the initialization function on the new character.
    debug_log("[spawner] calling native init_fn_ on: " + to_hex(character));
    try {
        init_fn_(character);
    } catch (...) {
        debug_log("[spawner] CRASH: exception thrown during init_fn_ call");
        return std::nullopt;
    }
    debug_log("[spawner] native init_fn_ completed");

    // Set the visibility flag (ChrIns + 0x1AF5 = 1).
    std::uint16_t visibility = 1;
    if (write_val(character + kChrInsVisibilityFlagOffset, visibility)) {
        debug_log("[spawner] visibility flag set successfully");
    } else {
        debug_log("[spawner] warning: failed to write visibility flag at " + to_hex(character + kChrInsVisibilityFlagOffset));
    }

    // Set the initial transform via the same physics module path used by
    // the remote player writer. This gives the phantom an initial position
    // before the per-frame network update takes over.
    std::uintptr_t modules_addr{};
    std::uintptr_t modules{};
    if (add_off(character, kLocalPlayerModulesOffset, modules_addr) &&
        read_val(modules_addr, modules) && modules != 0) {
        std::uintptr_t physics_addr{};
        std::uintptr_t physics{};
        if (add_off(modules, kPhysicsModuleOffset, physics_addr) &&
            read_val(physics_addr, physics) && physics != 0) {
            std::uintptr_t transform_addr{};
            if (add_off(physics, kPhysicsTransformOffset, transform_addr)) {
                write_val(transform_addr, yaw);
                write_val(transform_addr + kPositionXInTransformOffset, x);
                write_val(transform_addr + kPositionYInTransformOffset, y);
                write_val(transform_addr + kPositionZInTransformOffset, z);
            }
        }
    }

    return character;
}

bool Sekiro106CharacterSpawner::update_phantom(
    std::uintptr_t character, const coop::PlayerState& state) noexcept {

    if (character == 0 || character < 0x10000) return false;

    // Navigate to the physics module and write the transform.
    // This reuses the same pointer chain as Sekiro106RemotePlayerWriter.
    std::uintptr_t modules_addr{};
    std::uintptr_t modules{};
    if (!add_off(character, kLocalPlayerModulesOffset, modules_addr) ||
        !read_val(modules_addr, modules) || modules == 0) {
        return false;
    }

    std::uintptr_t physics_addr{};
    std::uintptr_t physics{};
    if (!add_off(modules, kPhysicsModuleOffset, physics_addr) ||
        !read_val(physics_addr, physics) || physics == 0) {
        return false;
    }

    std::uintptr_t transform_addr{};
    if (!add_off(physics, kPhysicsTransformOffset, transform_addr)) {
        return false;
    }

    // Write position and yaw to the transform block.
    if (!write_val(transform_addr, state.yaw)) return false;
    if (!write_val(transform_addr + kPositionXInTransformOffset, state.position.x))
        return false;
    if (!write_val(transform_addr + kPositionYInTransformOffset, state.position.y))
        return false;
    if (!write_val(transform_addr + kPositionZInTransformOffset, state.position.z))
        return false;

    return true;
}
