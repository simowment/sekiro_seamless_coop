#include "coop/steam_transport.hpp"
#include "coop/steam_api_dynamic.hpp"
#include <steam_api.h>
#include <mutex>
#include <vector>

namespace coop {

class SteamTransportImpl {
public:
    SteamTransportImpl() : m_CallbackP2PSessionRequest(this, &SteamTransportImpl::OnP2PSessionRequest) {}
    
    ~SteamTransportImpl() {
        close();
    }

    bool open(std::uint16_t local_port, std::string& error) {
        (void)local_port;
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_open_) {
            error = "Transport already open";
            return false;
        }

        if (!Dyn_SteamNetworking) {
            error = "SteamNetworking API not available";
            return false;
        }

        is_open_ = true;
        error.clear();
        return true;
    }

    void close() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_open_) {
            is_open_ = false;
        }
    }

    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes,
                 std::string& error) {
        if (!is_open()) {
            error = "Transport is closed";
            return false;
        }

        std::uint64_t target_steam_id_val = 0;
        try {
            target_steam_id_val = std::stoull(endpoint.address);
        } catch (...) {
            error = "Invalid target SteamID address format: " + endpoint.address;
            return false;
        }

        CSteamID target_id(target_steam_id_val);
        if (!target_id.IsValid()) {
            error = "Invalid SteamID: " + endpoint.address;
            return false;
        }

        EP2PSend send_type = k_EP2PSendUnreliable;
        int channel = 1;
        if (delivery == DeliveryClass::reliable_ordered) {
            send_type = k_EP2PSendReliable;
            channel = 0;
        }

        if (!Dyn_SteamNetworking) {
            error = "SteamNetworking API not available";
            return false;
        }

        bool success = Dyn_SteamNetworking()->SendP2PPacket(
            target_id,
            bytes.data(),
            static_cast<std::uint32_t>(bytes.size()),
            send_type,
            channel
        );

        if (!success) {
            error = "SendP2PPacket failed";
            return false;
        }

        error.clear();
        return true;
    }

    std::optional<Datagram> receive(std::string& error) {
        if (!is_open()) {
            error = "Transport is closed";
            return std::nullopt;
        }

        if (!Dyn_SteamNetworking) {
            error = "SteamNetworking API not available";
            return std::nullopt;
        }

        // Channel 0 carries reliable-ordered control packets; channel 1 carries unreliable gameplay traffic.
        for (int channel : {0, 1}) {
            std::uint32_t msg_size = 0;
            if (!Dyn_SteamNetworking()->IsP2PPacketAvailable(&msg_size, channel)) {
                continue;
            }

            std::vector<std::byte> buf(msg_size);
            std::uint32_t bytes_read = 0;
            CSteamID remote_id;

            bool success = Dyn_SteamNetworking()->ReadP2PPacket(
                buf.data(),
                msg_size,
                &bytes_read,
                &remote_id,
                channel
            );

            if (!success || bytes_read == 0) {
                continue;
            }

            buf.resize(bytes_read);

            Datagram dgram;
            dgram.sender.address = std::to_string(remote_id.ConvertToUint64());
            dgram.sender.port = 0;
            dgram.delivery = (channel == 0) ? DeliveryClass::reliable_ordered
                                            : DeliveryClass::unreliable;
            dgram.bytes = std::move(buf);

            error.clear();
            return dgram;
        }

        error.clear();
        return std::nullopt;
    }

    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) {
        std::uint64_t steam_id_val = 0;
        try {
            steam_id_val = std::stoull(endpoint.address);
        } catch (...) {
            error = "Invalid SteamID address format: " + endpoint.address;
            return false;
        }

        CSteamID id(steam_id_val);
        if (!id.IsValid()) {
            error = "Invalid SteamID: " + endpoint.address;
            return false;
        }

        canonical.address = std::to_string(steam_id_val);
        canonical.port = 0;
        error.clear();
        return true;
    }

    bool is_open() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return is_open_;
    }

    std::uint16_t local_port() const noexcept {
        return 0;
    }

    bool supports(DeliveryClass delivery) const noexcept {
        return delivery == DeliveryClass::unreliable || delivery == DeliveryClass::reliable_ordered;
    }

private:
    void OnP2PSessionRequest(P2PSessionRequest_t* pCallback) {
        if (Dyn_SteamNetworking) {
            Dyn_SteamNetworking()->AcceptP2PSessionWithUser(pCallback->m_steamIDRemote);
            OutputDebugStringA(("[sekiro_coop] Accepted Steam P2P session request from " + std::to_string(pCallback->m_steamIDRemote.ConvertToUint64()) + "\n").c_str());
        }
    }

    mutable std::mutex mutex_;
    bool is_open_ = false;

    CCallback<SteamTransportImpl, P2PSessionRequest_t> m_CallbackP2PSessionRequest;
};

SteamTransport::SteamTransport() : impl_(std::make_unique<SteamTransportImpl>()) {}
SteamTransport::~SteamTransport() = default;

bool SteamTransport::open(std::uint16_t local_port, std::string& error) {
    return impl_->open(local_port, error);
}

void SteamTransport::close() noexcept {
    impl_->close();
}

bool SteamTransport::send_to(const Endpoint& endpoint, DeliveryClass delivery,
                             std::span<const std::byte> bytes,
                             std::string& error) {
    return impl_->send_to(endpoint, delivery, bytes, error);
}

std::optional<Datagram> SteamTransport::receive(std::string& error) {
    return impl_->receive(error);
}

bool SteamTransport::canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                                  std::string& error) {
    return impl_->canonicalize(endpoint, canonical, error);
}

bool SteamTransport::is_open() const noexcept {
    return impl_->is_open();
}

std::uint16_t SteamTransport::local_port() const noexcept {
    return impl_->local_port();
}

bool SteamTransport::supports(DeliveryClass delivery) const noexcept {
    return impl_->supports(delivery);
}

} // namespace coop
