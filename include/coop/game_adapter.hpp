#pragma once

#include "coop/protocol.hpp"

namespace coop {

class IGameAdapter {
public:
    virtual ~IGameAdapter() = default;
    [[nodiscard]] virtual PlayerState read_local_player() const = 0;
    virtual void present_remote_player(const PlayerState& state) = 0;
};

}  // namespace coop
