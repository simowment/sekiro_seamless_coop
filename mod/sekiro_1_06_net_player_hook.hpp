#pragma once

#include "coop/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>

// NetPlayerMemoryManager vtable hook for sekiro.exe 1.6.0.0.
//
// Instead of calling the game's character spawn function directly (which
// requires a valid dispatch-queue entity ID we don't have), this module
// follows the Sekiro Online DLL's proven approach:
//
// 1. Enumerate character slots via WorldChrMan + 0x48 (stride 0x38)
// 2. For each non-local character, check if it has a network module at
//    offset +0x2038 (module index 8 in the modules array at +0x1FF8)
// 3. VirtualProtect the network module's vtable region (0x60 bytes)
// 4. Replace the per-frame state callback at vtable+0x20 with our own
// 5. Our callback receives the game's state buffer pointer and copies
//    our remote PlayerState into it
//
// Safety contract:
//   - install() and update_remote_state() MUST be called on the game thread
//     (via GameThreadMailbox). They touch game-owned structures.
//   - The original vtable pointer is saved and restored on uninstall().
//   - VirtualProtect is used to make the vtable writable before patching.
//
// Provenance: analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md
//             analysis/ghidra/B40DD9C3.../export/decompiled.c
//             (FUN_18002eeb0, FUN_1800396f0, FUN_1800472d0)
class Sekiro106NetPlayerHook {
public:
    // Create the hook by resolving WorldChrMan and validating the build.
    // Returns nullopt on failure with an error message.
    static std::optional<Sekiro106NetPlayerHook> create(std::string& error);

    // Scan all character slots for one with a network module (+0x2038).
    // If found, patches the network module's vtable callback at +0x20.
    // Returns true if a network module was found and patched.
    // MUST be called on the game thread.
    bool install_hook() noexcept;

    // Restore the original vtable callback. Safe to call multiple times.
    // MUST be called on the game thread.
    void uninstall_hook() noexcept;

    // Set the remote player state that our callback will copy into the game.
    // Thread-safe (uses atomic state pointer). Can be called from any thread.
    void set_remote_state(const coop::PlayerState& state) noexcept;

    // Clear the remote state (e.g. on disconnect).
    void clear_remote_state() noexcept;

    // Whether the vtable hook is currently installed.
    [[nodiscard]] bool is_hooked() const noexcept { return hooked_; }

    // Public so the free callback function in the .cpp can access it.
    // This is the remote state pointer — written by the worker thread via
    // set_remote_state(), read by the game-thread callback.
    // Uses double-buffering: set_remote_state alternates between two static
    // buffers and atomically swaps the pointer, so the callback always reads
    // a stable snapshot (no torn reads of the multi-field struct).
    static std::atomic<coop::PlayerState*> g_remote_state;

private:
    explicit Sekiro106NetPlayerHook(std::uintptr_t world_chr_man_global) noexcept
        : world_chr_man_global_(world_chr_man_global) {}

    // Read the WorldChrMan pointer and slot table.
    bool resolve_slot_table(std::uintptr_t& world,
                            std::uintptr_t& table,
                            std::uint32_t& slot_count) noexcept;

    // Read a character pointer from a slot index.
    std::uintptr_t slot_character(std::uintptr_t table,
                                  std::size_t index) noexcept;

    // Check if a character has a network module at +0x2038.
    std::uintptr_t network_module(std::uintptr_t character) noexcept;

    // WorldChrMan global address (base + 0x3D7A1E0).
    std::uintptr_t world_chr_man_global_{};

    // Patched network module vtable address (for restore).
    std::uintptr_t patched_vtable_{0};
    std::uintptr_t original_callback_{0};

    bool hooked_{false};
};
