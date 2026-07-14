#include "coop/loopback_transport.hpp"

#include "coop/protocol.hpp"

#include <mutex>
#include <unordered_map>
#include <utility>

namespace coop {

struct LoopbackNetwork::Impl {
    std::mutex mutex;
    std::unordered_map<std::uint16_t, LoopbackTransport*> peers;
    std::uint16_t next_ephemeral_port{49152};
};

LoopbackNetwork::LoopbackNetwork() : impl_(std::make_shared<Impl>()) {}
LoopbackNetwork::~LoopbackNetwork() = default;

LoopbackTransport::LoopbackTransport(std::shared_ptr<LoopbackNetwork> network)
    : network_(std::move(network)) {}

LoopbackTransport::~LoopbackTransport() { close(); }

bool LoopbackTransport::open(std::uint16_t local_port, std::string& error) {
    close();
    if (!network_) {
        error = "loopback network is missing";
        return false;
    }

    auto& implementation = *network_->impl_;
    std::lock_guard lock(implementation.mutex);
    if (local_port == 0) {
        constexpr std::uint32_t ephemeral_count = 65'535U - 49'152U + 1U;
        for (std::uint32_t attempt = 0; attempt < ephemeral_count; ++attempt) {
            const auto candidate = implementation.next_ephemeral_port;
            implementation.next_ephemeral_port =
                candidate == 65'535U ? std::uint16_t{49'152}
                                     : static_cast<std::uint16_t>(candidate + 1U);
            if (!implementation.peers.contains(candidate)) {
                local_port = candidate;
                break;
            }
        }
        if (local_port == 0) {
            error = "loopback ephemeral ports are exhausted";
            return false;
        }
    } else if (implementation.peers.contains(local_port)) {
        error = "loopback port is already in use";
        return false;
    }

    inbox_.clear();
    dropped_datagrams_ = 0;
    local_port_ = local_port;
    implementation.peers.emplace(local_port_, this);
    return true;
}

void LoopbackTransport::close() noexcept {
    if (network_ && local_port_ != 0) {
        auto& implementation = *network_->impl_;
        std::lock_guard lock(implementation.mutex);
        const auto found = implementation.peers.find(local_port_);
        if (found != implementation.peers.end() && found->second == this) {
            implementation.peers.erase(found);
        }
        inbox_.clear();
        dropped_datagrams_ = 0;
        local_port_ = 0;
    }
}

bool LoopbackTransport::send_to(const Endpoint& endpoint, DeliveryClass delivery,
                                std::span<const std::byte> bytes, std::string& error) {
    error.clear();
    if (!is_open()) {
        error = "loopback transport is not open";
        return false;
    }
    if (!is_send_delivery_class(delivery)) {
        error = "loopback send requires a known delivery class";
        return false;
    }
    if (bytes.size() > kMaxDatagramSize) {
        error = "datagram exceeds transport limit";
        return false;
    }
    if (endpoint.address != "loopback" && endpoint.address != "127.0.0.1" &&
        endpoint.address != "localhost") {
        error = "loopback transport only accepts local endpoints";
        return false;
    }

    auto& implementation = *network_->impl_;
    std::lock_guard lock(implementation.mutex);
    const auto target = implementation.peers.find(endpoint.port);
    if (target == implementation.peers.end()) {
        if (delivery == DeliveryClass::reliable_ordered) {
            error = "loopback reliable target is not available";
            return false;
        }
        return true;
    }
    if (target->second->inbox_.size() >= kMaxLoopbackQueuedDatagrams) {
        if (delivery == DeliveryClass::reliable_ordered) {
            error = "loopback reliable receive queue is full";
            return false;
        }
        ++target->second->dropped_datagrams_;
        return true;
    }
    Datagram datagram;
    datagram.sender = {.address = "loopback", .port = local_port_};
    datagram.delivery = delivery;
    datagram.bytes.assign(bytes.begin(), bytes.end());
    target->second->inbox_.push_back(std::move(datagram));
    return true;
}

std::optional<Datagram> LoopbackTransport::receive(std::string& error) {
    if (!is_open()) {
        error = "loopback transport is not open";
        return std::nullopt;
    }

    auto& implementation = *network_->impl_;
    std::lock_guard lock(implementation.mutex);
    if (inbox_.empty()) return std::nullopt;
    auto datagram = std::move(inbox_.front());
    inbox_.pop_front();
    return datagram;
}

bool LoopbackTransport::canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                                     std::string& error) {
    if (endpoint.address != "loopback" && endpoint.address != "127.0.0.1" &&
        endpoint.address != "localhost") {
        error = "loopback transport only accepts local endpoints";
        return false;
    }
    canonical = {.address = "loopback", .port = endpoint.port};
    return true;
}

}  // namespace coop
