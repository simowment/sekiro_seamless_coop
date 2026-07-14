#pragma once

#include "coop/transport.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>

namespace coop {

class UdpSocket final : public ITransport {
public:
    UdpSocket() = default;
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;

    bool open(std::uint16_t local_port, std::string& error) override;
    void close() noexcept override;
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes,
                 std::string& error) override;
    std::optional<Datagram> receive(std::string& error) override;
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override;

    [[nodiscard]] bool is_open() const noexcept override;
    [[nodiscard]] std::uint16_t local_port() const noexcept override { return local_port_; }
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override {
        return delivery == DeliveryClass::unreliable;
    }

private:
    static constexpr std::uintptr_t kInvalidHandle = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t handle_{kInvalidHandle};
    std::uint16_t local_port_{};
};

}  // namespace coop
