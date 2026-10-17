#pragma once

#include "coop/transport.hpp"
#include <memory>

namespace coop {

class SteamTransportImpl;

class SteamTransport final : public ITransport {
public:
    SteamTransport();
    ~SteamTransport() override;

    SteamTransport(const SteamTransport&) = delete;
    SteamTransport& operator=(const SteamTransport&) = delete;

    bool open(std::uint16_t local_port, std::string& error) override;
    void close() noexcept override;
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes,
                 std::string& error) override;
    std::optional<Datagram> receive(std::string& error) override;
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override;
    [[nodiscard]] bool is_open() const noexcept override;
    [[nodiscard]] std::uint16_t local_port() const noexcept override;
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override;

private:
    std::unique_ptr<SteamTransportImpl> impl_;
};

} // namespace coop
