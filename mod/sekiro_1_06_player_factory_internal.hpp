#pragma once

// Shared between sekiro_1_06_player_factory.cpp (avatar lifecycle and engine calls) and
// sekiro_1_06_player_factory_triggers.cpp (trigger-file experiments). Not for other modules.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace sekiro106::player_factory::detail {

constexpr float kE2OffsetRight = 2.0f;                    // metres along +x from the local player

class Report {
public:
    void text(const char* key, const std::string& value) { field(key, "\"" + value + "\""); }
    void number(const char* key, long long value) { field(key, std::to_string(value)); }
    void flag(const char* key, bool value) { field(key, value ? "true" : "false"); }
    void real(const char* key, float value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.3f", static_cast<double>(value));
        field(key, buffer);
    }
    void address(const char* key, std::uint64_t value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "\"0x%llX\"", static_cast<unsigned long long>(value));
        field(key, buffer);
    }
    [[nodiscard]] std::string json() const { return "{\n" + body_ + "\n}\n"; }

private:
    void field(const char* key, const std::string& value) {
        if (!body_.empty()) body_ += ",\n";
        body_ += std::string("  \"") + key + "\": " + value;
    }
    std::string body_;
};

// Everything the actions need; filled by check_world().
struct Context {
    std::uintptr_t base = 0;
    std::uintptr_t world = 0;
    std::uintptr_t local_player = 0;
    std::uintptr_t slot_array = 0;
    std::uintptr_t game_data = 0;        // slab slot for expected_slot; 0 when no free slot
    std::uintptr_t session_context = 0;
    std::uintptr_t created_player = 0;   // ChrIns* in kE1PlayerSlot, or 0
    std::int32_t slot_count = 0;
    std::int32_t expected_slot = -1;     // first free slot >= 1, or -1
};

struct Transform {
    float x = 0, y = 0, z = 0, yaw = 0;
};

template <typename T>
bool read_value(std::uintptr_t address, T& out) noexcept {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &out,
                             sizeof(T), &read) != 0 &&
           read == sizeof(T);
}

template <typename T>
bool write_value(std::uintptr_t address, const T& value) noexcept {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(address), &value,
                              sizeof(T), &written) != 0 &&
           written == sizeof(T);
}

bool fail(Report& report, const char* stage, const std::string& message);
bool check_world(Report& report, Context& context) noexcept;
bool read_transform(std::uintptr_t chr, Transform& out) noexcept;
void report_transform(Report& report, const std::string& prefix, const Transform& value);
void run_create(Report& report, bool use_network_session, bool as_npc_player) noexcept;
// Places the created player at the local player's position plus (offset_x, offset_z), or at
// `world_position` when it is given.
void run_place(Report& report, float offset_x, float offset_z,
               const float* world_position = nullptr) noexcept;

// Game thread, every poll: keep the avatar's draw flag and PvP team as requested and re-attach the
// state tap when the engine recreates the local player.
void maintain_remote_avatar() noexcept;

}  // namespace sekiro106::player_factory::detail
