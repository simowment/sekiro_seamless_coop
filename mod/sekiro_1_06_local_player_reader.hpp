#pragma once

#include "coop/protocol.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

class Sekiro106LocalPlayerReader {
public:
    static std::optional<Sekiro106LocalPlayerReader> create(std::string& error);

    [[nodiscard]] std::optional<coop::PlayerState> read() noexcept;

private:
    explicit Sekiro106LocalPlayerReader(std::uintptr_t world_root) noexcept
        : world_root_(world_root) {}

    void reset_history() noexcept;
    [[nodiscard]] std::optional<std::uintptr_t> physics_address() const noexcept;

    std::uintptr_t world_root_{};
    std::uintptr_t previous_physics_{};
    coop::Vec3 previous_position_{};
    std::chrono::steady_clock::time_point previous_time_{};
    bool has_previous_{};
};
