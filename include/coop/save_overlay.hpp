#pragma once

#include <cstdint>
#include <string>

namespace coop {

// Save implementations must journal or overlay session changes. The network
// layer never writes a game save directly.
class ISaveOverlay {
public:
    virtual ~ISaveOverlay() = default;

    virtual bool begin(std::uint64_t session_id, std::string& error) = 0;
    virtual bool checkpoint(std::uint64_t tick, std::string& error) = 0;
    virtual bool commit(std::string& error) = 0;
    virtual void rollback() noexcept = 0;
    [[nodiscard]] virtual bool is_active() const noexcept = 0;
};

}  // namespace coop
