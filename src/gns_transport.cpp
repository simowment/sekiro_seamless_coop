#include "coop/gns_transport.hpp"

#include "coop/protocol.hpp"

#include <steam/steamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace coop {

class GnsTransportImpl;

namespace {

constexpr auto kCandidateFirstMessageTimeout = std::chrono::seconds{3};

struct GnsProcessState {
    // GNS owns one callback queue per process. Serializing every adapter entry
    // point keeps callback routing and adapter destruction in one lifetime
    // domain even when callers use different threads.
    std::mutex api_mutex;
    std::mutex registry_mutex;
    std::size_t references{};
    ISteamNetworkingSockets* sockets{};
    std::unordered_map<HSteamListenSocket, GnsTransportImpl*> listeners;
    std::unordered_map<HSteamNetConnection, GnsTransportImpl*> connections;
};

GnsProcessState& process_state() {
    static GnsProcessState state;
    return state;
}

void connection_status_changed(SteamNetConnectionStatusChangedCallback_t* info);

bool acquire_runtime(ISteamNetworkingSockets*& sockets, std::string& error) {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    if (state.references == 0) {
        SteamNetworkingErrMsg message{};
        if (!GameNetworkingSockets_Init(nullptr, message)) {
            error = std::string("GameNetworkingSockets initialization failed: ") + message;
            return false;
        }
        state.sockets = SteamNetworkingSockets();
        if (state.sockets == nullptr) {
            GameNetworkingSockets_Kill();
            error = "GameNetworkingSockets returned no socket interface";
            return false;
        }
        if (!SteamNetworkingUtils()->SetGlobalCallback_SteamNetConnectionStatusChanged(
                connection_status_changed)) {
            state.sockets = nullptr;
            GameNetworkingSockets_Kill();
            error = "GameNetworkingSockets callback registration failed";
            return false;
        }
    }
    ++state.references;
    sockets = state.sockets;
    return true;
}

void release_runtime() noexcept {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    if (state.references == 0) return;
    --state.references;
    if (state.references != 0) return;

    state.listeners.clear();
    state.connections.clear();
    state.sockets = nullptr;
    // Keep initialization and shutdown mutually exclusive. Releasing this
    // mutex before Kill would let a new acquire publish an interface that the
    // old shutdown immediately invalidates.
    GameNetworkingSockets_Kill();
}

void register_listener(HSteamListenSocket handle, GnsTransportImpl* owner) {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    state.listeners[handle] = owner;
}

void unregister_listener(HSteamListenSocket handle, GnsTransportImpl* owner) noexcept {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    const auto found = state.listeners.find(handle);
    if (found != state.listeners.end() && found->second == owner) state.listeners.erase(found);
}

void register_connection(HSteamNetConnection handle, GnsTransportImpl* owner) {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    state.connections[handle] = owner;
}

void unregister_connection(HSteamNetConnection handle, GnsTransportImpl* owner) noexcept {
    auto& state = process_state();
    std::lock_guard lock(state.registry_mutex);
    const auto found = state.connections.find(handle);
    if (found != state.connections.end() && found->second == owner) {
        state.connections.erase(found);
    }
}

Endpoint endpoint_from(const SteamNetworkingIPAddr& address) {
    char text[SteamNetworkingIPAddr::k_cchMaxString]{};
    address.ToString(text, sizeof(text), false);
    return {.address = text, .port = address.m_port};
}

bool parse_endpoint(const Endpoint& endpoint, SteamNetworkingIPAddr& address,
                    Endpoint& canonical, std::string& error) {
    if (endpoint.address.empty() || endpoint.port == 0) {
        error = "GNS direct-IP endpoint requires a numeric address and non-zero port";
        return false;
    }
    address.Clear();
    if (!address.ParseString(endpoint.address.c_str())) {
        error = "GNS direct-IP endpoint is not a numeric IPv4 or IPv6 address";
        return false;
    }
    address.m_port = endpoint.port;
    canonical = endpoint_from(address);
    return true;
}

std::string result_error(const char* action, EResult result) {
    return std::string(action) + " failed with GNS result " +
           std::to_string(static_cast<int>(result));
}

}  // namespace

class GnsTransportImpl {
public:
    explicit GnsTransportImpl(GnsMode mode) : mode_(mode) {}
    ~GnsTransportImpl() { close(); }

    bool open(std::uint16_t local_port, std::string& error) {
        std::lock_guard api_lock(process_state().api_mutex);
        close_unlocked();
        error.clear();
        if (mode_ == GnsMode::listener && local_port == 0) {
            error = "GNS listener requires a specific non-zero port";
            return false;
        }
        if (mode_ == GnsMode::connector && local_port != 0) {
            error = "GNS connector does not accept a local listen port";
            return false;
        }
        if (!acquire_runtime(sockets_, error)) return false;
        runtime_acquired_ = true;

        if (mode_ == GnsMode::listener) {
            SteamNetworkingIPAddr address;
            address.Clear();
            address.m_port = local_port;
            listen_socket_ = sockets_->CreateListenSocketIP(address, 0, nullptr);
            if (listen_socket_ == k_HSteamListenSocket_Invalid) {
                error = "GNS could not create the direct-IP listen socket";
                close_unlocked();
                return false;
            }
            register_listener(listen_socket_, this);
            local_port_ = local_port;
        }
        return true;
    }

    void close() noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        close_unlocked();
    }

    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes, std::string& error) {
        std::lock_guard api_lock(process_state().api_mutex);
        error.clear();
        if (!is_open_unlocked()) {
            error = "GNS transport is not open";
            return false;
        }
        if (!is_send_delivery_class(delivery)) {
            error = "GNS send requires a known delivery class";
            return false;
        }
        if (bytes.size() > kMaxDatagramSize) {
            error = "message exceeds the protocol limit";
            return false;
        }

        sockets_->RunCallbacks();
        if (peer_ended_) {
            error = pending_error_.empty() ? "GNS peer connection ended" : pending_error_;
            return false;
        }
        if (mode_ == GnsMode::connector && connection_ == k_HSteamNetConnection_Invalid) {
            SteamNetworkingIPAddr address;
            Endpoint canonical;
            if (!parse_endpoint(endpoint, address, canonical, error)) return false;
            connection_ = sockets_->ConnectByIPAddress(address, 0, nullptr);
            if (connection_ == k_HSteamNetConnection_Invalid) {
                error = "GNS could not create the direct-IP connection";
                return false;
            }
            remote_endpoint_ = std::move(canonical);
            peer_ended_ = false;
            pending_error_.clear();
            register_connection(connection_, this);
        }
        if (connection_ == k_HSteamNetConnection_Invalid) {
            error = "GNS peer connection is not available";
            return false;
        }
        if (remote_endpoint_.port != 0 && endpoint != remote_endpoint_) {
            error = "GNS send endpoint does not match the active peer";
            return false;
        }

        const int flags = delivery == DeliveryClass::reliable_ordered
                              ? k_nSteamNetworkingSend_ReliableNoNagle
                              : k_nSteamNetworkingSend_UnreliableNoDelay;
        const auto result = sockets_->SendMessageToConnection(
            connection_, bytes.data(), static_cast<std::uint32_t>(bytes.size()), flags, nullptr);
        if (result == k_EResultOK) return true;
        if (result == k_EResultIgnored && delivery == DeliveryClass::unreliable) {
            return true;
        }
        error = result_error("GNS send", result);
        return false;
    }

    std::optional<Datagram> receive(std::string& error) {
        std::lock_guard api_lock(process_state().api_mutex);
        error.clear();
        if (!is_open_unlocked()) {
            error = "GNS transport is not open";
            return std::nullopt;
        }
        sockets_->RunCallbacks();
        if (connection_ == k_HSteamNetConnection_Invalid) {
            if (!pending_error_.empty()) error = std::exchange(pending_error_, {});
            return std::nullopt;
        }

        ISteamNetworkingMessage* message = nullptr;
        const int received = sockets_->ReceiveMessagesOnConnection(connection_, &message, 1);
        if (received < 0) {
            error = peer_ended_ && !pending_error_.empty()
                        ? std::exchange(pending_error_, {})
                        : "GNS failed while polling the peer connection";
            disconnect_peer_unlocked("peer receive failed");
            peer_disconnect_pending_ = true;
            return std::nullopt;
        }
        if (received == 0) {
            if (peer_ended_) {
                error = pending_error_.empty() ? "GNS peer connection ended"
                                               : std::exchange(pending_error_, {});
                disconnect_peer_unlocked("peer receive queue drained");
                peer_disconnect_pending_ = true;
            } else if (first_message_deadline_ &&
                       std::chrono::steady_clock::now() >= *first_message_deadline_) {
                error = "GNS candidate timed out before its first message";
                disconnect_peer_unlocked("candidate sent no protocol message");
                peer_disconnect_pending_ = true;
            }
            return std::nullopt;
        }
        if (message == nullptr) {
            error = "GNS returned an empty message handle";
            return std::nullopt;
        }
        first_message_deadline_.reset();
        if (message->m_cbSize < 0 ||
            static_cast<std::size_t>(message->m_cbSize) > kMaxDatagramSize) {
            message->Release();
            error = "GNS message exceeds the protocol limit";
            disconnect_peer_unlocked("peer exceeded message limit");
            peer_disconnect_pending_ = true;
            return std::nullopt;
        }

        Datagram datagram;
        datagram.sender = remote_endpoint_;
        datagram.delivery = (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0
                                ? DeliveryClass::reliable_ordered
                                : DeliveryClass::unreliable;
        const auto* begin = static_cast<const std::byte*>(message->m_pData);
        datagram.bytes.assign(begin, begin + message->m_cbSize);
        message->Release();
        return datagram;
    }

    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical, std::string& error) {
        std::lock_guard api_lock(process_state().api_mutex);
        error.clear();
        if (!is_open_unlocked()) {
            error = "GNS transport is not open";
            return false;
        }
        SteamNetworkingIPAddr address;
        return parse_endpoint(endpoint, address, canonical, error);
    }

    bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        error.clear();
        if (timeout < std::chrono::milliseconds::zero()) {
            error = "GNS flush timeout cannot be negative";
            return false;
        }
        if (!is_open_unlocked()) {
            error = "GNS transport is not open";
            return false;
        }
        if (connection_ == k_HSteamNetConnection_Invalid || peer_ended_) {
            error = "GNS peer connection is not available";
            return false;
        }

        const auto connection = connection_;
        auto result = sockets_->FlushMessagesOnConnection(connection);
        if (result != k_EResultOK) {
            error = result_error("GNS flush", result);
            return false;
        }

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            SteamNetConnectionRealTimeStatus_t status{};
            result = sockets_->GetConnectionRealTimeStatus(connection, &status, 0, nullptr);
            if (result != k_EResultOK) {
                error = result_error("GNS reliable-drain query", result);
                return false;
            }
            if (status.m_cbPendingReliable == 0 &&
                status.m_cbSentUnackedReliable == 0) {
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                error = "GNS timed out draining reliable messages";
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    }

    void disconnect_peer() noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        disconnect_peer_unlocked("session released peer");
    }

    bool take_peer_disconnect() noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        return std::exchange(peer_disconnect_pending_, false);
    }

    [[nodiscard]] bool is_open() const noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        return is_open_unlocked();
    }

    [[nodiscard]] std::uint16_t local_port() const noexcept {
        std::lock_guard api_lock(process_state().api_mutex);
        return local_port_;
    }

    void on_connection_status(const SteamNetConnectionStatusChangedCallback_t& info) {
        const auto state = info.m_info.m_eState;
        if (state == k_ESteamNetworkingConnectionState_Connecting) {
            if (mode_ != GnsMode::listener ||
                info.m_info.m_hListenSocket != listen_socket_) {
                return;
            }
            if (connection_ != k_HSteamNetConnection_Invalid && connection_ != info.m_hConn) {
                sockets_->CloseConnection(info.m_hConn, 0, "listener already has a peer", false);
                return;
            }
            connection_ = info.m_hConn;
            remote_endpoint_ = endpoint_from(info.m_info.m_addrRemote);
            first_message_deadline_ =
                std::chrono::steady_clock::now() + kCandidateFirstMessageTimeout;
            peer_ended_ = false;
            peer_disconnect_pending_ = false;
            pending_error_.clear();
            register_connection(connection_, this);
            const auto result = sockets_->AcceptConnection(connection_);
            if (result != k_EResultOK) {
                const auto accept_error = result_error("GNS accept", result);
                disconnect_peer_unlocked("connection acceptance failed");
                pending_error_ = accept_error;
            }
            return;
        }

        if (info.m_hConn != connection_) return;
        if (state == k_ESteamNetworkingConnectionState_Connected) {
            remote_endpoint_ = endpoint_from(info.m_info.m_addrRemote);
            return;
        }
        if (state == k_ESteamNetworkingConnectionState_ClosedByPeer ||
            state == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
            // The callback can run before the application receive queue is
            // drained. Keep the handle alive so receive() can copy every
            // already-delivered reliable message before CloseConnection,
            // which otherwise discards unread data.
            peer_ended_ = true;
            pending_error_ = std::string("GNS peer connection ended: ") +
                             info.m_info.m_szEndDebug;
        }
    }

private:
    [[nodiscard]] bool is_open_unlocked() const noexcept {
        if (!runtime_acquired_ || sockets_ == nullptr) return false;
        return mode_ == GnsMode::connector ||
               listen_socket_ != k_HSteamListenSocket_Invalid;
    }

    void disconnect_peer_unlocked(const char* debug) noexcept {
        if (sockets_ != nullptr && connection_ != k_HSteamNetConnection_Invalid) {
            const auto connection = std::exchange(connection_, k_HSteamNetConnection_Invalid);
            unregister_connection(connection, this);
            sockets_->CloseConnection(connection, 0, debug, false);
        }
        remote_endpoint_ = {};
        first_message_deadline_.reset();
        pending_error_.clear();
        peer_ended_ = false;
        peer_disconnect_pending_ = false;
    }

    void close_unlocked() noexcept {
        disconnect_peer_unlocked("transport closed");
        if (sockets_ != nullptr && listen_socket_ != k_HSteamListenSocket_Invalid) {
            const auto listener = std::exchange(listen_socket_, k_HSteamListenSocket_Invalid);
            unregister_listener(listener, this);
            sockets_->CloseListenSocket(listener);
        }
        local_port_ = 0;
        sockets_ = nullptr;
        if (runtime_acquired_) {
            runtime_acquired_ = false;
            release_runtime();
        }
    }

    GnsMode mode_;
    ISteamNetworkingSockets* sockets_{};
    HSteamListenSocket listen_socket_{k_HSteamListenSocket_Invalid};
    HSteamNetConnection connection_{k_HSteamNetConnection_Invalid};
    std::uint16_t local_port_{};
    Endpoint remote_endpoint_;
    std::optional<std::chrono::steady_clock::time_point> first_message_deadline_;
    std::string pending_error_;
    bool peer_ended_{};
    bool peer_disconnect_pending_{};
    bool runtime_acquired_{};
};

namespace {

void connection_status_changed(SteamNetConnectionStatusChangedCallback_t* info) {
    if (info == nullptr) return;
    GnsTransportImpl* owner = nullptr;
    {
        auto& state = process_state();
        std::lock_guard lock(state.registry_mutex);
        const auto connection = state.connections.find(info->m_hConn);
        if (connection != state.connections.end()) {
            owner = connection->second;
        } else if (info->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid) {
            const auto listener = state.listeners.find(info->m_info.m_hListenSocket);
            if (listener != state.listeners.end()) owner = listener->second;
        }
    }
    if (owner != nullptr) owner->on_connection_status(*info);
}

}  // namespace

GnsTransport::GnsTransport(GnsMode mode) : impl_(std::make_unique<GnsTransportImpl>(mode)) {}
GnsTransport::~GnsTransport() = default;

bool GnsTransport::open(std::uint16_t local_port, std::string& error) {
    return impl_->open(local_port, error);
}

void GnsTransport::close() noexcept { impl_->close(); }

bool GnsTransport::send_to(const Endpoint& endpoint, DeliveryClass delivery,
                           std::span<const std::byte> bytes, std::string& error) {
    return impl_->send_to(endpoint, delivery, bytes, error);
}

std::optional<Datagram> GnsTransport::receive(std::string& error) {
    return impl_->receive(error);
}

bool GnsTransport::canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                                std::string& error) {
    return impl_->canonicalize(endpoint, canonical, error);
}

bool GnsTransport::flush(std::chrono::milliseconds timeout, std::string& error) noexcept {
    return impl_->flush(timeout, error);
}

void GnsTransport::disconnect_peer() noexcept { impl_->disconnect_peer(); }

bool GnsTransport::take_peer_disconnect() noexcept {
    return impl_->take_peer_disconnect();
}

bool GnsTransport::is_open() const noexcept { return impl_->is_open(); }
std::uint16_t GnsTransport::local_port() const noexcept { return impl_->local_port(); }

bool GnsTransport::supports(DeliveryClass delivery) const noexcept {
    return is_send_delivery_class(delivery);
}

}  // namespace coop
