#include "game_thread_mailbox.hpp"

GameThreadMailbox& GameThreadMailbox::instance() noexcept {
    static GameThreadMailbox instance;
    return instance;
}

bool GameThreadMailbox::enqueue(Task task) noexcept {
    if (!task) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    if (tasks_.size() >= kMaxQueueSize) {
        return false;
    }
    tasks_.push_back(std::move(task));
    return true;
}

void GameThreadMailbox::drain_and_execute() noexcept {
    std::vector<Task> local_tasks;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (tasks_.empty()) return;
        local_tasks = std::move(tasks_);
        tasks_.clear();
    }

    for (const auto& task : local_tasks) {
        if (task) {
            try {
                task();
            } catch (...) {
                // Prevent task exceptions from propagating back to the game thread caller.
            }
        }
    }
}

void GameThreadMailbox::clear() noexcept {
    std::lock_guard<std::mutex> lock(mtx_);
    tasks_.clear();
}

std::size_t GameThreadMailbox::size() noexcept {
    std::lock_guard<std::mutex> lock(mtx_);
    return tasks_.size();
}
