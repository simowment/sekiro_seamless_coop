#pragma once

#include "coop/protocol.hpp"

#include <cstdint>
#include <optional>
#include <string>

// Guarded character spawner for sekiro.exe 1.6.0.0.
//
// This class resolves and validates the engine's native character creation
// function (FUN_140a4c910, RVA 0xA4C910) and its initialization companion
// (FUN_140a2ee70, RVA 0xA2EE70) from the loaded executable, then provides
// methods to spawn a phantom character and update its transform.
//
// Safety contract:
//   - spawn_phantom() and update_phantom() MUST be called on the game thread
//     (via GameThreadMailbox). They touch game-owned structures.
//   - Prologue bytes are validated against the expected pattern before any
//     function pointer is dereferenced.
//   - The WorldChrMan global is read and null-checked before each spawn.
//   - All returned pointers are range-checked.
//
// Provenance: analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md
class Sekiro106CharacterSpawner {
public:
    static std::optional<Sekiro106CharacterSpawner> create(std::string& error);

    // Spawn a phantom character at the given position with the given parameters.
    // MUST be called on the game thread.
    // Returns the ChrIns pointer on success, nullopt on failure.
    [[nodiscard]] std::optional<std::uintptr_t> spawn_phantom(
        float x, float y, float z, float yaw,
        std::uint32_t entity_id,
        std::uint32_t sub_type,
        std::uint32_t mode_flag) noexcept;

    // Update a spawned phantom's physics transform from a network PlayerState.
    // MUST be called on the game thread.
    // character must be a valid ChrIns pointer returned by spawn_phantom().
    // Returns true if the transform was written; false on pointer failure.
    bool update_phantom(
        std::uintptr_t character, const coop::PlayerState& state) noexcept;

    // Check whether the spawn/init function prologues match the expected bytes.
    // Called once during create(); can be re-checked if needed.
    [[nodiscard]] bool prologues_valid() const noexcept { return prologues_valid_; }

private:
    explicit Sekiro106CharacterSpawner(std::uintptr_t world_chr_man_global) noexcept
        : world_chr_man_global_(world_chr_man_global) {}

    bool validate_prologues() noexcept;

    // Address of the WorldChrMan global (base + 0x3D7A1E0).
    // Dereferencing this yields the current WorldChrMan object pointer.
    std::uintptr_t world_chr_man_global_{};

    // Resolved function pointers into the loaded sekiro.exe.
    // spawn_character: ChrIns* (WorldChrMan*, uint32_t entity_id,
    //                             uint32_t sub_type, uint32_t mode_flag)
    using SpawnCharacterFn = std::uintptr_t (*)(
        std::uintptr_t, std::uint32_t, std::uint32_t, std::uint32_t);
    // init_character: void (ChrIns*)
    using InitCharacterFn = void (*)(std::uintptr_t);

    SpawnCharacterFn spawn_fn_{};
    InitCharacterFn init_fn_{};
    bool prologues_valid_{false};
};
