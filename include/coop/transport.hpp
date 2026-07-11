#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace coop {

struct Endpoint {
    std::string address;
    std::uint16_t port{};

    bool operator==(const Endpoint&) const = default;
};

struct Datagram {
    Endpoint sender;
    std::vector<std::byte> bytes;
};

class ITransport {
public:
    virtual ~ITransport() = default;

    virtual bool open(std::uint16_t local_port, std::string& error) = 0;
    virtual void close() noexcept = 0;
    virtual bool send_to(const Endpoint& endpoint, std::span<const std::byte> bytes,
                         std::string& error) = 0;
    virtual std::optional<Datagram> receive(std::string& error) = 0;
    virtual bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                              std::string& error) = 0;

    [[nodiscard]] virtual bool is_open() const noexcept = 0;
    [[nodiscard]] virtual std::uint16_t local_port() const noexcept = 0;
};

}  // namespace coop
