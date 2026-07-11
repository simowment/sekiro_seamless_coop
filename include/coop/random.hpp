#pragma once

#include <cstddef>
#include <span>
#include <string>

namespace coop {

class IRandomSource {
public:
    virtual ~IRandomSource() = default;
    virtual bool fill(std::span<std::byte> destination, std::string& error) noexcept = 0;
};

// Uses the operating system's cryptographic random generator. A failure is
// surfaced to the session so it can fail closed before issuing an identifier or
// reconnect bearer token.
class SystemRandomSource final : public IRandomSource {
public:
    bool fill(std::span<std::byte> destination, std::string& error) noexcept override;
};

}  // namespace coop
