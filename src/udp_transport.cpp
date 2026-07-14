#include "coop/udp_transport.hpp"

#include "coop/protocol.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace coop {
namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidNativeSocket = INVALID_SOCKET;

bool ensure_network(std::string& error) {
    static std::once_flag flag;
    static int startup_result = WSASYSNOTREADY;
    std::call_once(flag, [] {
        WSADATA data{};
        startup_result = WSAStartup(MAKEWORD(2, 2), &data);
    });
    if (startup_result != 0) {
        error = "WSAStartup failed: " + std::to_string(startup_result);
        return false;
    }
    return true;
}

int last_socket_error() { return WSAGetLastError(); }
bool would_block(int error) { return error == WSAEWOULDBLOCK; }
void close_native(NativeSocket socket) { closesocket(socket); }
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidNativeSocket = -1;

bool ensure_network(std::string&) { return true; }
int last_socket_error() { return errno; }
bool would_block(int error) { return error == EAGAIN || error == EWOULDBLOCK; }
void close_native(NativeSocket socket) { ::close(socket); }
#endif

NativeSocket native(std::uintptr_t handle) { return static_cast<NativeSocket>(handle); }

bool resolve_ipv4(const Endpoint& endpoint, sockaddr_in& address, std::string& error) {
    address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(endpoint.port);
    if (inet_pton(AF_INET, endpoint.address.c_str(), &address.sin_addr) == 1) return true;

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;

    addrinfo* result = nullptr;
    const auto port = std::to_string(endpoint.port);
    const int code = getaddrinfo(endpoint.address.c_str(), port.c_str(), &hints, &result);
    if (code != 0 || result == nullptr) {
#ifdef _WIN32
        error = "cannot resolve endpoint: " + std::to_string(code);
#else
        error = std::string("cannot resolve endpoint: ") + gai_strerror(code);
#endif
        return false;
    }

    std::memcpy(&address, result->ai_addr, sizeof(address));
    freeaddrinfo(result);
    return true;
}

}  // namespace

UdpSocket::~UdpSocket() { close(); }

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : handle_(std::exchange(other.handle_, kInvalidHandle)),
      local_port_(std::exchange(other.local_port_, std::uint16_t{})) {}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, kInvalidHandle);
        local_port_ = std::exchange(other.local_port_, std::uint16_t{});
    }
    return *this;
}

bool UdpSocket::open(std::uint16_t local_port, std::string& error) {
    close();
    if (!ensure_network(error)) return false;

    const NativeSocket socket_handle = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_handle == kInvalidNativeSocket) {
        error = "socket creation failed: " + std::to_string(last_socket_error());
        return false;
    }

    sockaddr_in bind_address{};
    bind_address.sin_family = AF_INET;
    bind_address.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_address.sin_port = htons(local_port);
    if (::bind(socket_handle, reinterpret_cast<const sockaddr*>(&bind_address), sizeof(bind_address)) != 0) {
        error = "socket bind failed: " + std::to_string(last_socket_error());
        close_native(socket_handle);
        return false;
    }

#ifdef _WIN32
    u_long nonblocking = 1;
    if (ioctlsocket(socket_handle, static_cast<long>(FIONBIO), &nonblocking) != 0) {
#else
    if (fcntl(socket_handle, F_SETFL, fcntl(socket_handle, F_GETFL, 0) | O_NONBLOCK) != 0) {
#endif
        error = "cannot make socket nonblocking: " + std::to_string(last_socket_error());
        close_native(socket_handle);
        return false;
    }

    sockaddr_in actual_address{};
#ifdef _WIN32
    int address_length = sizeof(actual_address);
#else
    socklen_t address_length = sizeof(actual_address);
#endif
    if (getsockname(socket_handle, reinterpret_cast<sockaddr*>(&actual_address), &address_length) != 0) {
        error = "getsockname failed: " + std::to_string(last_socket_error());
        close_native(socket_handle);
        return false;
    }

    handle_ = static_cast<std::uintptr_t>(socket_handle);
    local_port_ = ntohs(actual_address.sin_port);
    return true;
}

void UdpSocket::close() noexcept {
    if (is_open()) {
        close_native(native(handle_));
        handle_ = kInvalidHandle;
        local_port_ = 0;
    }
}

bool UdpSocket::send_to(const Endpoint& endpoint, DeliveryClass delivery,
                        std::span<const std::byte> bytes, std::string& error) {
    if (!is_open()) {
        error = "socket is not open";
        return false;
    }
    if (delivery != DeliveryClass::unreliable) {
        error = "raw UDP supports only unreliable delivery";
        return false;
    }
    if (bytes.size() > kMaxDatagramSize) {
        error = "datagram exceeds transport limit";
        return false;
    }

    sockaddr_in address{};
    if (!resolve_ipv4(endpoint, address, error)) return false;
    const int sent = ::sendto(native(handle_), reinterpret_cast<const char*>(bytes.data()),
                              static_cast<int>(bytes.size()), 0,
                              reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    if (sent != static_cast<int>(bytes.size())) {
        error = "sendto failed: " + std::to_string(last_socket_error());
        return false;
    }
    return true;
}

std::optional<Datagram> UdpSocket::receive(std::string& error) {
    if (!is_open()) {
        error = "socket is not open";
        return std::nullopt;
    }

    std::array<std::byte, kMaxDatagramSize> buffer{};
    sockaddr_in sender{};
#ifdef _WIN32
    int sender_length = sizeof(sender);
#else
    socklen_t sender_length = sizeof(sender);
#endif
    const int received = ::recvfrom(native(handle_), reinterpret_cast<char*>(buffer.data()),
                                    static_cast<int>(buffer.size()), 0,
                                    reinterpret_cast<sockaddr*>(&sender), &sender_length);
    if (received < 0) {
        const int code = last_socket_error();
        if (!would_block(code)) error = "recvfrom failed: " + std::to_string(code);
        return std::nullopt;
    }

    std::array<char, INET_ADDRSTRLEN> address_text{};
    if (inet_ntop(AF_INET, &sender.sin_addr, address_text.data(), address_text.size()) == nullptr) {
        error = "inet_ntop failed: " + std::to_string(last_socket_error());
        return std::nullopt;
    }

    Datagram datagram;
    datagram.sender = {.address = address_text.data(), .port = ntohs(sender.sin_port)};
    datagram.delivery = DeliveryClass::unknown;
    datagram.bytes.assign(buffer.begin(), buffer.begin() + received);
    return datagram;
}

bool UdpSocket::canonicalize(const Endpoint& endpoint, Endpoint& canonical, std::string& error) {
    sockaddr_in address{};
    if (!resolve_ipv4(endpoint, address, error)) return false;
    std::array<char, INET_ADDRSTRLEN> address_text{};
    if (inet_ntop(AF_INET, &address.sin_addr, address_text.data(), address_text.size()) == nullptr) {
        error = "inet_ntop failed: " + std::to_string(last_socket_error());
        return false;
    }
    canonical = {.address = address_text.data(), .port = endpoint.port};
    return true;
}

bool UdpSocket::is_open() const noexcept { return handle_ != kInvalidHandle; }

}  // namespace coop
