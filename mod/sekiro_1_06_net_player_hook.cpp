#include "sekiro_1_06_net_player_hook.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

namespace {

void debug_log(const std::string& msg) noexcept {
    std::ofstream f("C:\\Users\\got\\Documents\\code\\sekiro_seamless_coop\\sekiro_coop_debug.log",
                    std::ios::app);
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
//             analysis/ghidra/B40DD9C3.../export/decompiled.c

constexpr std::uintptr_t kWorldChrManRva = 0x3D7A1E0;

// WorldChrMan layout (live-verified by sekiro_transform_probe.py):
constexpr std::uintptr_t kSlotTableOffset = 0x48;
constexpr std::uintptr_t kSlotStride = 0x38;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;

// Character modules array and network module offset:
// The DLL uses character + 0x2038 which is modules[8] where
// modules_base = character + 0x1FF8, so 0x1FF8 + 8*8 = 0x2038.
// The network module pointer is a double-dereference: **(modules + 0x2038)
// which gives the network module's vtable base.
constexpr std::uintptr_t kNetworkModuleSlotOffset = 0x2038;

// Vtable patching: the DLL replaces the function pointer at vtable+0x20.
// VirtualProtect covers 0x60 bytes of the vtable region.
constexpr std::uintptr_t kCallbackVtableOffset = 0x20;
constexpr std::uintptr_t kVtableProtectSize = 0x60;

// Maximum number of character slots to scan.
constexpr std::uint32_t kMaxSlots = 16;

// ---- Bounded memory helpers (same pattern as remote_player_writer) --------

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

// ---- The replacement callback function -----------------------------------
//
// This function replaces the game's per-frame network state callback at
// vtable+0x20. The game calls it with (network_module_ptr, &state_buffer).
// Our version copies our remote PlayerState into state_buffer.
//
// Signature (inferred from FUN_1800396f0):
//   void callback(void* network_module_ptr, void* state_buffer)
//
// The DLL's version iterates slots, finds the matching character, reads
// its network component, and copies 0xA8 bytes. Our simplified version
// copies our PlayerState-derived data directly into state_buffer.
//
// IMPORTANT: This function is called by the game on the game thread.
// It must be fast, must not allocate, and must not throw.

// The remote state is stored in the static atomic in the header.
// This callback reads it and writes into the game's buffer.
// NOTE: The state buffer offsets below are UNVERIFIED guesses based on the
// DLL's 0xA8 byte copy and the game's transform structure. Writing to wrong
// offsets in a game-owned buffer could corrupt game state. These MUST be
// verified with live testing before relying on them. The callback is designed
// to be safe even if these offsets are wrong — it writes at most 7 floats
// (28 bytes) into a 0xA8-byte buffer, so it won't overflow.
//
// Expected layout (NEEDS LIVE VERIFICATION):
//   +0x00: position.x (float)
//   +0x04: position.y (float)
//   +0x08: position.z (float)
//   +0x0C: yaw (float)
//   +0x10: velocity.x (float)
//   +0x14: velocity.y (float)
//   +0x18: velocity.z (float)

void net_player_state_callback(void* network_module_ptr, void* state_buffer) noexcept {
    if (network_module_ptr == nullptr || state_buffer == nullptr) return;

    auto* remote = Sekiro106NetPlayerHook::g_remote_state.load(
        std::memory_order_acquire);
    if (remote == nullptr) return;

    const auto buf_addr = reinterpret_cast<std::uintptr_t>(state_buffer);

    // Write position
    write_val(buf_addr + 0x00, remote->position.x);
    write_val(buf_addr + 0x04, remote->position.y);
    write_val(buf_addr + 0x08, remote->position.z);

    // Write yaw
    write_val(buf_addr + 0x0C, remote->yaw);

    // Write velocity
    write_val(buf_addr + 0x10, remote->velocity.x);
    write_val(buf_addr + 0x14, remote->velocity.y);
    write_val(buf_addr + 0x18, remote->velocity.z);
}

}  // namespace

// Static atomic definition for remote state.
std::atomic<coop::PlayerState*> Sekiro106NetPlayerHook::g_remote_state{nullptr};

std::optional<Sekiro106NetPlayerHook> Sekiro106NetPlayerHook::create(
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

    return Sekiro106NetPlayerHook(wcm_global);
}

bool Sekiro106NetPlayerHook::resolve_slot_table(
    std::uintptr_t& world, std::uintptr_t& table,
    std::uint32_t& slot_count) noexcept {

    if (!read_val(world_chr_man_global_, world) || world == 0) {
        debug_log("[net_hook] error: failed to read WorldChrMan from global: " +
                  to_hex(world_chr_man_global_));
        return false;
    }

    if (!read_val(world + kSlotTableOffset, table) || table == 0) {
        debug_log("[net_hook] error: slot table is null. WorldChrMan=" + to_hex(world));
        return false;
    }

    // The slot count field location is not yet verified. Rather than read a
    // potentially garbage value, scan a bounded number of slots. Each slot
    // read is validated, so an over-estimate is safe.
    slot_count = kMaxSlots;

    debug_log("[net_hook] WorldChrMan=" + to_hex(world) +
              " table=" + to_hex(table) +
              " scanning_slots=" + std::to_string(slot_count));
    return true;
}

std::uintptr_t Sekiro106NetPlayerHook::slot_character(
    std::uintptr_t table, std::size_t index) noexcept {

    std::uintptr_t addr{};
    if (!add_off(table, index * kSlotStride, addr)) return 0;

    std::uintptr_t character{};
    if (!read_val(addr, character) || character == 0) return 0;

    return character;
}

std::uintptr_t Sekiro106NetPlayerHook::network_module(
    std::uintptr_t character) noexcept {

    // The DLL reads: lpAddress = **(character + 0x2038)
    // This is: read u64 at (character + 0x2038) -> modules_base
    //          read u64 at modules_base -> vtable_ptr
    std::uintptr_t modules_base_addr{};
    if (!add_off(character, kNetworkModuleSlotOffset, modules_base_addr)) {
        return 0;
    }

    std::uintptr_t modules_base{};
    if (!read_val(modules_base_addr, modules_base) || modules_base == 0) {
        return 0;
    }

    // The DLL does **(character + 0x2038), meaning double dereference.
    // modules_base is the first level. The second dereference gives
    // the actual vtable/function table pointer.
    std::uintptr_t vtable_ptr{};
    if (!read_val(modules_base, vtable_ptr) || vtable_ptr == 0) {
        return 0;
    }

    return vtable_ptr;
}

bool Sekiro106NetPlayerHook::install_hook() noexcept {
    if (hooked_) {
        debug_log("[net_hook] install_hook: already hooked");
        return true;
    }

    debug_log("[net_hook] install_hook: scanning character slots for network modules...");

    std::uintptr_t world{}, table{};
    std::uint32_t slot_count{};
    if (!resolve_slot_table(world, table, slot_count)) {
        return false;
    }

    // Read local player to skip it.
    std::uintptr_t local_player{};
    read_val(world + kLocalPlayerOffset, local_player);

    for (std::uint32_t i = 0; i < slot_count; ++i) {
        auto character = slot_character(table, i);
        if (character == 0) {
            continue;
        }

        if (character == local_player) {
            debug_log("[net_hook] slot " + std::to_string(i) +
                      ": local player, skipping");
            continue;
        }

        debug_log("[net_hook] slot " + std::to_string(i) +
                  ": character=" + to_hex(character) +
                  " (non-local), checking for network module...");

        auto vtable_ptr = network_module(character);
        if (vtable_ptr == 0) {
            debug_log("[net_hook] slot " + std::to_string(i) +
                      ": no network module at +0x2038");
            continue;
        }

        debug_log("[net_hook] slot " + std::to_string(i) +
                  ": FOUND network module vtable=" + to_hex(vtable_ptr));

        // Read the current callback at vtable+0x20.
        std::uintptr_t current_callback{};
        if (!read_val(vtable_ptr + kCallbackVtableOffset, current_callback)) {
            debug_log("[net_hook] error: cannot read current callback at vtable+0x20");
            continue;
        }

        debug_log("[net_hook] current callback at vtable+0x20: " + to_hex(current_callback));

        // VirtualProtect the vtable region to make it writable.
        DWORD old_protect{};
        if (VirtualProtect(reinterpret_cast<LPVOID>(vtable_ptr),
                           kVtableProtectSize, PAGE_EXECUTE_READWRITE,
                           &old_protect) == FALSE) {
            debug_log("[net_hook] error: VirtualProtect failed for vtable region");
            continue;
        }

        // Replace the callback with our function.
        auto new_callback = reinterpret_cast<std::uintptr_t>(net_player_state_callback);
        if (!write_val(vtable_ptr + kCallbackVtableOffset, new_callback)) {
            debug_log("[net_hook] error: failed to write new callback");
            // Restore protection even on failure.
            DWORD dummy{};
            VirtualProtect(reinterpret_cast<LPVOID>(vtable_ptr),
                           kVtableProtectSize, old_protect, &dummy);
            continue;
        }

        // Restore the original protection.
        DWORD dummy{};
        VirtualProtect(reinterpret_cast<LPVOID>(vtable_ptr),
                       kVtableProtectSize, old_protect, &dummy);

        // Save state for uninstall.
        patched_vtable_ = vtable_ptr;
        original_callback_ = current_callback;
        hooked_ = true;

        debug_log("[net_hook] SUCCESS: patched vtable+0x20 with our callback. "
                  "vtable=" + to_hex(vtable_ptr) +
                  " old_cb=" + to_hex(current_callback) +
                  " new_cb=" + to_hex(new_callback));
        return true;
    }

    debug_log("[net_hook] install_hook: no character slots with network modules found. "
              "This may indicate single-player mode with no network players allocated.");
    return false;
}

void Sekiro106NetPlayerHook::uninstall_hook() noexcept {
    if (!hooked_ || patched_vtable_ == 0) {
        hooked_ = false;
        return;
    }

    debug_log("[net_hook] uninstall_hook: restoring original callback at vtable=" +
              to_hex(patched_vtable_));

    DWORD old_protect{};
    if (VirtualProtect(reinterpret_cast<LPVOID>(patched_vtable_),
                       kVtableProtectSize, PAGE_EXECUTE_READWRITE,
                       &old_protect) != FALSE) {
        write_val(patched_vtable_ + kCallbackVtableOffset, original_callback_);
        DWORD dummy{};
        VirtualProtect(reinterpret_cast<LPVOID>(patched_vtable_),
                       kVtableProtectSize, old_protect, &dummy);
        debug_log("[net_hook] uninstall_hook: original callback restored");
    } else {
        debug_log("[net_hook] error: VirtualProtect failed during uninstall");
    }

    hooked_ = false;
    patched_vtable_ = 0;
    original_callback_ = 0;
}

void Sekiro106NetPlayerHook::set_remote_state(
    const coop::PlayerState& state) noexcept {
    // Double-buffering: alternate between two static buffers so the
    // game-thread callback always reads a stable snapshot. The worker
    // writes to the inactive buffer, then atomically swaps the pointer.
    // The callback loads the pointer and reads from whichever buffer
    // it got — that buffer won't be written again until the next swap.
    static coop::PlayerState s_buffers[2]{};
    static std::atomic<int> s_active_index{0};
    const int next = 1 - s_active_index.load(std::memory_order_relaxed);
    s_buffers[next] = state;
    s_active_index.store(next, std::memory_order_release);
    g_remote_state.store(&s_buffers[next], std::memory_order_release);
}

void Sekiro106NetPlayerHook::clear_remote_state() noexcept {
    g_remote_state.store(nullptr, std::memory_order_release);
}
