#pragma once

#include "coop/transport.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>

namespace coop {

inline constexpr std::size_t kMaxLoopbackQueuedDatagrams = 1'024;

class LoopbackTransport;

class LoopbackNetwork {
public:
    LoopbackNetwork();
    ~LoopbackNetwork();

    LoopbackNetwork(const LoopbackNetwork&) = delete;
    LoopbackNetwork& operator=(const LoopbackNetwork&) = delete;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;

    friend class LoopbackTransport;
};

class LoopbackTransport final : public ITransport {
public:
    explicit LoopbackTransport(std::shared_ptr<LoopbackNetwork> network);
    ~LoopbackTransport() override;

    LoopbackTransport(const LoopbackTransport&) = delete;
    LoopbackTransport& operator=(const LoopbackTransport&) = delete;

    bool open(std::uint16_t local_port, std::string& error) override;
    void close() noexcept override;
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes,
                 std::string& error) override;
    std::optional<Datagram> receive(std::string& error) override;
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override;

    [[nodiscard]] bool is_open() const noexcept override { return local_port_ != 0; }
    [[nodiscard]] std::uint16_t local_port() const noexcept override { return local_port_; }
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override {
        return is_send_delivery_class(delivery);
    }
    [[nodiscard]] std::uint64_t dropped_datagrams() const noexcept { return dropped_datagrams_; }

private:
    std::shared_ptr<LoopbackNetwork> network_;
    std::deque<Datagram> inbox_;
    std::uint16_t local_port_{};
    std::uint64_t dropped_datagrams_{};
};

}  // namespace coop
