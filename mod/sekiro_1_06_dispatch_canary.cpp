#include "sekiro_1_06_dispatch_canary.hpp"

#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace sekiro106 {

namespace {

const char* kDebugLogPath = "C:\\Users\\got\\Documents\\code\\sekiro_seamless_coop\\sekiro_coop_debug.log";

void log(const std::string& msg) noexcept {
    std::ofstream f(kDebugLogPath, std::ios::app);
    if (f) f << msg << "\n";
}

std::string hex(std::uintptr_t v) noexcept {
    std::stringstream ss;
    ss << "0x" << std::hex << std::uppercase << v;
    return ss.str();
}

// Strategy A: No SEH. The canary is permitted to fault. Crashes are the
// discovery mechanism — Windows Error Reporting / Just-In-Time debugging on
// the access violation reveals the real argument and register state.
bool first_byte_ok(std::uintptr_t func_ptr, std::uint8_t expected, const char* name) noexcept {
    std::uint8_t b = *reinterpret_cast<std::uint8_t*>(func_ptr);
    if (b != expected) {
        log(std::string("dispatch_canary: ") + name + " @ " + hex(func_ptr) +
            " prologue byte 0x" + std::to_string(b) + " != expected 0x" +
            std::to_string(expected));
    }
    return true;  // permissive — proceed either way
}

// AMD64 REX.W (0x48) is the most common prefix for a function that takes
// any 64-bit register argument. Mismatch is logged, not fatal.
constexpr std::uint8_t kPermissivePrefix = 0x48;

// RVAs from analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md. Fingerprinted for
// sekiro.exe 1.6.0.0 (SHA-256 23E174F0…ECDF90).
constexpr std::uintptr_t kDispatchSingletonRva = 0x8E4010;
constexpr std::uintptr_t kDispatchEventRva      = 0x8E6B50;

// Dispatch-event record layout — best-guess from analysis note:
//   - 32-bit type (0x32 = spawn)
//   - 32-bit entity_id
//   - 32-bit sub_type
//   - 32-bit mode_flag
//   - 3 floats position (12 bytes)
//   - 4 floats rotation (16 bytes)
//   - pad to >= 0x38 bytes
struct alignas(8) DispatchRecord {
    std::uint32_t type;
    std::uint32_t entity_id;
    std::uint32_t sub_type;
    std::uint32_t mode_flag;
    float position[3];
    float rotation[4];
    std::uint8_t pad[12];
};
static_assert(sizeof(DispatchRecord) >= 0x38, "DispatchRecord must be >= 0x38 bytes");

}  // namespace

std::optional<DispatchCanary> DispatchCanary::create(std::string& error) noexcept {
    error.clear();
    const HMODULE base = GetModuleHandleW(nullptr);
    if (!base) {
        error = "no module base";
        return std::nullopt;
    }

    const auto base_addr = reinterpret_cast<std::uintptr_t>(base);
    const auto singleton_addr = base_addr + kDispatchSingletonRva;
    const auto event_addr     = base_addr + kDispatchEventRva;

    if (!first_byte_ok(singleton_addr, kPermissivePrefix, "singleton")) {
        log("dispatch_canary: continuing despite singleton prologue mismatch");
    }
    if (!first_byte_ok(event_addr, kPermissivePrefix, "event")) {
        log("dispatch_canary: continuing despite event prologue mismatch");
    }

    DispatchCanary c;
    c.singleton_   = reinterpret_cast<SingletonFn>(singleton_addr);
    c.event3_      = reinterpret_cast<EventFn3>(event_addr);
    log("dispatch_canary: created singleton=" + hex(singleton_addr) +
        " event=" + hex(event_addr));
    return c;
}

bool DispatchCanary::enqueue_spawn(std::uint32_t entity_id,
                                   float x, float y, float z) noexcept {
    if (!singleton_ || !event3_) {
        log("dispatch_canary: enqueue_spawn called before create");
        return false;
    }

    // Direct call. If the singleton function rejects our pivot decoding, or
    // the event function rejects our record layout, Sekiro will crash.
    // Crashes here are the discovery mechanism.
    void* singleton = nullptr;
    singleton = singleton_();
    if (!singleton) {
        log("dispatch_canary: singleton returned null");
        return false;
    }

    DispatchRecord rec{};
    rec.type      = 0x32u;
    rec.entity_id = entity_id;
    rec.sub_type  = 1u;
    rec.mode_flag = 1u;
    rec.position[0] = x;
    rec.position[1] = y;
    rec.position[2] = z;
    rec.rotation[0] = 0.0f;
    rec.rotation[1] = 0.0f;
    rec.rotation[2] = 0.0f;
    rec.rotation[3] = 1.0f;  // W = 1 identity quaternion

    event3_(singleton, 0x32u, &rec);

    log(std::string("dispatch_canary: enqueued type=0x32 id=") +
        std::to_string(entity_id));
    return true;
}

}  // namespace sekiro106
