#pragma once

#include <cstdint>
#include <optional>
#include <string>

// Dispatch event injection canary — experimental path for spawning a phantom
// from the verified game thread. Resolves FUN_1408e4010 (dispatch singleton)
// and FUN_1408e6b50 (dispatch_event enqueue) from our fingerprinted RVA table
// in analysis/notes/SEKIRO_1_06_SPAWN_FUNCTION.md, gated by a permissive 0x48
// prologue byte check and SEH-protected execution.
//
// SAFETY: This is a canary. Calling dispatch_event with an inferred struct
// layout can crash Sekiro. We intentionally do *not* validate the full struct
// footprint — we discover it by running and reading the crash dump or the
// subsequent slot-table scan.
//
// Always log every attempt to sekiro_coop_debug.log.

namespace sekiro106 {

class DispatchCanary {
public:
    static std::optional<DispatchCanary> create(std::string& error) noexcept;

    // Queue a spawn-typed dispatch event with the given entity_id + position.
    // Returns true if enqueue completed without raising (SEH traps hard faults
    // in the called engine function). False for null singleton, prologue
    // mismatch, or SEH-faulted enqueue.
    bool enqueue_spawn(std::uint32_t entity_id,
                       float x, float y, float z) noexcept;

private:
    using SingletonFn = void* (*)();
    // The exact signature of FUN_1408e6b50 is unverified. The most likely
    // 3-arg shape mirrors FUN_1408e6d20 (dispatch_next) — singleton, type,
    // &out_buf. We use that as the primary shape.
    using EventFn3 = void (*)(void* /*singleton*/, std::uint32_t /*type*/, void* /*record*/);
    DispatchCanary() noexcept = default;
    SingletonFn singleton_ = nullptr;
    EventFn3   event3_      = nullptr;
};

}  // namespace sekiro106
