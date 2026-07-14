#pragma once

#include "coop/protocol.hpp"
#include <cstdint>
#include <optional>
#include <string>

class Sekiro106RemotePlayerWriter {
public:
    static std::optional<Sekiro106RemotePlayerWriter> create(std::string& error);

    explicit Sekiro106RemotePlayerWriter(std::uintptr_t world_root) noexcept
        : world_root_(world_root) {}

    // Write the state to a specific remote character slot.
    // slot_index must be > 0 (slot 0 is the local player).
    // Returns true on success, false if the slot or pointers are invalid.
    bool write(std::size_t slot_index, const coop::PlayerState& state) noexcept;

    // Get the address of a character in a specific slot.
    [[nodiscard]] std::optional<std::uintptr_t> character_address(std::size_t slot_index) const noexcept;

    // Get the physics module address for a character.
    [[nodiscard]] std::optional<std::uintptr_t> physics_address(std::uintptr_t character) const noexcept;

private:
    std::uintptr_t world_root_{};
};
