#pragma once

#include <functional>
#include <mutex>
#include <vector>

class GameThreadMailbox {
public:
    using Task = std::function<void()>;

    static GameThreadMailbox& instance() noexcept;

    // Enqueue a task to be run on the game thread.
    // Returns true if enqueued, false if the queue is full.
    bool enqueue(Task task) noexcept;

    // Drain and execute all pending tasks on the current (game) thread.
    // This should only be called by the game thread (e.g. from the lifecycle hook detour).
    void drain_and_execute() noexcept;

    // Clear all pending tasks.
    void clear() noexcept;

    // Get the current queue size.
    [[nodiscard]] std::size_t size() noexcept;

private:
    GameThreadMailbox() = default;
    ~GameThreadMailbox() = default;
    GameThreadMailbox(const GameThreadMailbox&) = delete;
    GameThreadMailbox& operator=(const GameThreadMailbox&) = delete;
    GameThreadMailbox(GameThreadMailbox&&) = delete;
    GameThreadMailbox& operator=(GameThreadMailbox&&) = delete;

    std::mutex mtx_;
    std::vector<Task> tasks_;
    static constexpr std::size_t kMaxQueueSize = 256;
};
