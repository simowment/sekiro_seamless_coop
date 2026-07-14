#pragma once

#include "coop/transport.hpp"

#include <cstdint>
#include <memory>

namespace coop {

enum class GnsMode : std::uint8_t { listener, connector };

class GnsTransportImpl;

// One-peer direct-IP GameNetworkingSockets adapter. The first milestone is
// intentionally limited to a listener or connector selected at construction;
// Valve types stay behind the ITransport boundary.
class GnsTransport final : public ITransport {
public:
    explicit GnsTransport(GnsMode mode);
    ~GnsTransport() override;

    GnsTransport(const GnsTransport&) = delete;
    GnsTransport& operator=(const GnsTransport&) = delete;

    bool open(std::uint16_t local_port, std::string& error) override;
    void close() noexcept override;
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes, std::string& error) override;
    std::optional<Datagram> receive(std::string& error) override;
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override;
    bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept override;
    void disconnect_peer() noexcept override;
    bool take_peer_disconnect() noexcept override;

    [[nodiscard]] bool is_open() const noexcept override;
    [[nodiscard]] std::uint16_t local_port() const noexcept override;
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override;

private:
    std::unique_ptr<GnsTransportImpl> impl_;
};

}  // namespace coop
