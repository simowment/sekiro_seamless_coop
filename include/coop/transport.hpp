#pragma once

#include "coop/delivery.hpp"

#include <chrono>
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
    DeliveryClass delivery{DeliveryClass::unknown};
    std::vector<std::byte> bytes;
};

class ITransport {
public:
    virtual ~ITransport() = default;

    virtual bool open(std::uint16_t local_port, std::string& error) = 0;
    virtual void close() noexcept = 0;
    virtual bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                         std::span<const std::byte> bytes,
                         std::string& error) = 0;
    virtual std::optional<Datagram> receive(std::string& error) = 0;
    virtual bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                              std::string& error) = 0;

    // Best-effort graceful-shutdown hook. Immediate transports can keep the
    // default; connection-oriented transports may wait for reliable sends to
    // be acknowledged up to the supplied bound.
    virtual bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept {
        static_cast<void>(timeout);
        error.clear();
        return true;
    }

    // Drop only the active peer while keeping any listener open. Datagram
    // transports need no action; one-peer connection transports override it.
    virtual void disconnect_peer() noexcept {}

    // Consume a remote peer-end notification after all already-delivered
    // messages have been drained. Datagram transports have no connection event.
    virtual bool take_peer_disconnect() noexcept { return false; }

    [[nodiscard]] virtual bool is_open() const noexcept = 0;
    [[nodiscard]] virtual std::uint16_t local_port() const noexcept = 0;
    [[nodiscard]] virtual bool supports(DeliveryClass delivery) const noexcept = 0;
};

}  // namespace coop
