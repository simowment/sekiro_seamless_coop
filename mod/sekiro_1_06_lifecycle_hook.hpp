#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

// Coordination flags — set by keybinds in the lifecycle canary (game thread),
// consumed by the worker thread in mod_runtime.cpp.
inline std::atomic<bool> g_lobby_action_requested{false};
inline std::atomic<bool> g_lobby_refresh_requested{false};
inline std::atomic<bool> g_spawn_requested{false};
// Index into the discovered lobby list to join (set by the co-op menu), or -1.
inline std::atomic<int> g_lobby_join_index{-1};

// IAT hook on PeekMessageW that provides a confirmed game-thread entry point.
// The detour calls sekiro106_lifecycle_canary() which records the call and
// drains the GameThreadMailbox — the safe dispatch path for all game-thread
// work including phantom spawn and transform updates.
//
// The former inline CALL detour at RVA 0xA7A275 crashed during its first live
// canary and was removed. This IAT hook is a safer alternative that does not
// patch executable code.

class Sekiro106LifecycleHook {
public:
    static bool install(std::uint32_t& error_code) noexcept;
    static bool uninstall() noexcept;
    [[nodiscard]] static bool is_installed() noexcept;
    [[nodiscard]] static std::uint64_t call_count() noexcept;
    [[nodiscard]] static std::uint32_t thread_id() noexcept;

    static void record_call() noexcept;

    // Auto-spawn attempt driven by the worker on session-connect transition.
    // Executes on the game thread via a GameThreadMailbox lambda. Tries each
    // candidate entity_id through Sekiro106CharacterSpawner; on full miss,
    // enqueues a type-0x32 dispatch-event injection as a fallback so we
    // capture a crash-shape (or success) on the next per-frame update.
    static void attempt_auto_spawn(const std::vector<std::uint32_t>& candidates, bool is_host) noexcept;

    Sekiro106LifecycleHook() = delete;
    static inline std::atomic<std::uint64_t> s_call_count{0};
    static inline std::atomic<std::uint32_t> s_thread_id{0};
    static inline std::atomic<bool> s_installed{false};
};
