#pragma once

#include <atomic>
#include <cstdint>

// Coordination flags — set by keybinds or UI menu, consumed by the worker thread in mod_runtime.cpp.
inline std::atomic<bool> g_lobby_action_requested{false};
inline std::atomic<bool> g_lobby_refresh_requested{false};
// Index into the discovered lobby list to join (set by the co-op menu), or -1.
inline std::atomic<int> g_lobby_join_index{-1};

// IAT hook on PeekMessageW that provides a confirmed game-thread entry point.
// Drains GameThreadMailbox and ticks game-thread mod systems without patching game code.
class Sekiro106LifecycleHook {
public:
    static bool install(std::uint32_t& error_code) noexcept;
    static bool uninstall() noexcept;
    [[nodiscard]] static bool is_installed() noexcept;
    [[nodiscard]] static std::uint64_t call_count() noexcept;
    [[nodiscard]] static std::uint32_t thread_id() noexcept;

    static void record_call() noexcept;

    Sekiro106LifecycleHook() = delete;
    static inline std::atomic<std::uint64_t> s_call_count{0};
    static inline std::atomic<std::uint32_t> s_thread_id{0};
    static inline std::atomic<bool> s_installed{false};
};
