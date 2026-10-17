#include "coop/session.hpp"

#include "coop/udp_transport.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <utility>

namespace coop {
namespace {

constexpr auto kControlFlushTimeout = std::chrono::milliseconds{500};
constexpr std::size_t kRemoteNativeStateCapacity = 64;

bool constant_time_equal(const ReconnectToken& left, const ReconnectToken& right) {
    unsigned int difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        difference |= std::to_integer<unsigned int>(left[index] ^ right[index]);
    }
    return difference == 0;
}

bool token_is_zero(const ReconnectToken& token) {
    return std::all_of(token.begin(), token.end(), [](std::byte value) { return value == std::byte{0}; });
}

}  // namespace

CoopSession::CoopSession()
    : CoopSession(std::make_unique<UdpSocket>(), std::make_unique<SteadyClock>(),
                  std::make_unique<NullLogger>(), std::make_unique<SystemRandomSource>()) {}

CoopSession::CoopSession(std::unique_ptr<ITransport> transport, std::unique_ptr<IClock> clock,
                         std::unique_ptr<ILogger> logger)
    : CoopSession(std::move(transport), std::move(clock), std::move(logger),
                  std::make_unique<SystemRandomSource>()) {}

CoopSession::CoopSession(std::unique_ptr<ITransport> transport, std::unique_ptr<IClock> clock,
                         std::unique_ptr<ILogger> logger, std::unique_ptr<IRandomSource> random)
    : transport_(std::move(transport)),
      clock_(std::move(clock)),
      logger_(std::move(logger)),
      random_(std::move(random)) {
    if (!transport_ || !clock_ || !logger_ || !random_) {
        throw std::invalid_argument("session dependencies cannot be null");
    }
}

CoopSession::~CoopSession() { stop(); }

bool CoopSession::start(SessionConfig config, std::string& error) {
    stop();
    if (!is_valid_player_name(config.display_name)) {
        error = "display name must contain 1 to " + std::to_string(kMaxPlayerNameLength) + " bytes";
        return false;
    }
    if (!is_valid_build_id(config.build_id)) {
        error = "build identifier must contain 1 to " + std::to_string(kMaxBuildIdLength) + " bytes";
        return false;
    }
    if ((config.capabilities & kRequiredCapabilities) != kRequiredCapabilities) {
        error = "local session capabilities omit a required feature";
        return false;
    }
    if (!transport_->supports(DeliveryClass::unreliable)) {
        error = "transport does not support unreliable delivery";
        return false;
    }
    if (config.require_reliable_transport &&
        !transport_->supports(DeliveryClass::reliable_ordered)) {
        error = "transport does not support required reliable-ordered delivery";
        return false;
    }
    if (config.role == SessionRole::client && config.remote_port == 0) {
        error = "client remote port cannot be zero";
        return false;
    }
    if (config.role == SessionRole::client && config.remote_host.empty()) {
        error = "client remote host cannot be empty";
        return false;
    }
    if (config.hello_interval <= std::chrono::milliseconds::zero() ||
        config.state_interval <= std::chrono::milliseconds::zero() ||
        config.heartbeat_interval <= std::chrono::milliseconds::zero() ||
        config.clock_probe_interval <= std::chrono::milliseconds::zero() ||
        config.peer_timeout <= std::chrono::milliseconds::zero() ||
        config.reconnect_grace < std::chrono::milliseconds::zero()) {
        error = "session intervals must be positive";
        return false;
    }

    if (!generate_identifier(nonce_, error)) {
        state_ = SessionState::failed;
        last_error_ = error;
        logger_->log(LogLevel::error, "session", last_error_);
        return false;
    }

    if (!transport_->open(config.local_port, error)) {
        state_ = SessionState::failed;
        last_error_ = error;
        logger_->log(LogLevel::error, "session", last_error_);
        return false;
    }

    remote_endpoint_.reset();
    if (config.role == SessionRole::client) {
        Endpoint canonical;
        if (!transport_->canonicalize({config.remote_host, config.remote_port}, canonical, error)) {
            transport_->close();
            state_ = SessionState::failed;
            last_error_ = error;
            logger_->log(LogLevel::error, "session", last_error_);
            return false;
        }
        remote_endpoint_ = std::move(canonical);
    }

    config_ = std::move(config);
    clock_origin_ = clock_->now();
    stats_ = {};
    peer_.reset();
    latest_remote_state_.reset();
    remote_native_states_.clear();
    last_error_.clear();
    clear_connection_identity();
    local_peer_id_ = config_.role == SessionRole::host ? 1U : 2U;
    remote_peer_id_ = config_.role == SessionRole::host ? 2U : 1U;
    next_control_sequence_ = 1;
    next_realtime_sequence_ = 1;
    last_hello_ = {};
    last_state_send_ = {};
    last_heartbeat_ = {};
    last_clock_probe_ = {};
    last_peer_packet_ = {};
    estimator_.reset();
    state_ = config_.role == SessionRole::host ? SessionState::listening : SessionState::connecting;
    logger_->log(LogLevel::info, "session", state_text());
    return true;
}

void CoopSession::stop() noexcept {
    if (state_ == SessionState::connected && peer_) {
        try {
            if (send_payload(*peer_, Goodbye{0})) {
                std::string flush_error;
                static_cast<void>(transport_->flush(kControlFlushTimeout, flush_error));
            }
        } catch (...) {
        }
    }
    transport_->close();
    peer_.reset();
    remote_endpoint_.reset();
    latest_remote_state_.reset();
    remote_native_states_.clear();
    clear_connection_identity();
    estimator_.reset();
    state_ = SessionState::stopped;
}

void CoopSession::tick(const PlayerState& local_state) {
    tick(std::optional<PlayerState>{local_state});
}

void CoopSession::tick(const std::optional<PlayerState>& local_state) {
    if (state_ == SessionState::stopped || state_ == SessionState::failed) return;
    const auto now = clock_->now();
    const auto local_tick = session_time_ms();
    if (local_tick > kMaxSessionTickMs) {
        last_error_ = "session exceeded the seven-day protocol tick limit";
        logger_->log(LogLevel::error, "session", last_error_);
        transport_->close();
        peer_.reset();
        remote_endpoint_.reset();
        latest_remote_state_.reset();
        remote_native_states_.clear();
        estimator_.reset();
        pending_clock_originate_tick_.reset();
        state_ = SessionState::failed;
        return;
    }

    for (int index = 0; index < 64; ++index) {
        std::string receive_error;
        auto datagram = transport_->receive(receive_error);
        if (!datagram) {
            if (!receive_error.empty()) last_error_ = std::move(receive_error);
            break;
        }
        process_datagram(*datagram, now);
        if (state_ == SessionState::stopped || state_ == SessionState::failed) break;
    }

    if (transport_->take_peer_disconnect() && state_ == SessionState::connected) {
        transition_after_disconnect(true, now);
    }

    if (state_ == SessionState::connected && peer_ &&
        now - last_peer_packet_ > config_.peer_timeout) {
        last_error_ = "peer timed out";
        logger_->log(LogLevel::warning, "session", last_error_);
        transition_after_disconnect(true, now);
    }

    if (state_ == SessionState::connecting) {
        if (session_id_ != 0 && now > reconnect_deadline_) clear_connection_identity();
        if (now - last_hello_ >= config_.hello_interval) {
            if (!remote_endpoint_) {
                last_error_ = "client endpoint is unavailable";
                state_ = SessionState::failed;
                return;
            }
            const Endpoint& host = *remote_endpoint_;
            if (session_id_ != 0 && !token_is_zero(reconnect_token_)) {
                send_payload(host, Reconnect{nonce_, local_peer_id_, reconnect_token_});
            } else {
                send_payload(host,
                             Hello{nonce_, config_.capabilities, config_.display_name, config_.build_id});
            }
            last_hello_ = now;
        }
    }

    if (state_ != SessionState::connected || !peer_) return;

    if (local_state && now - last_state_send_ >= config_.state_interval) {
        auto timestamped_state = *local_state;
        timestamped_state.sample_time_ms = local_tick;
        send_payload(*peer_, timestamped_state);
        last_state_send_ = now;
    }
    if (now - last_heartbeat_ >= config_.heartbeat_interval) {
        send_payload(*peer_, Heartbeat{});
        last_heartbeat_ = now;
    }
    if (pending_clock_originate_tick_ &&
        local_tick - *pending_clock_originate_tick_ > kMaxRttMs) {
        pending_clock_originate_tick_.reset();
    }
    if ((negotiated_capabilities_ & kCapabilityClockSync) != 0 &&
        !pending_clock_originate_tick_ &&
        now - last_clock_probe_ >= config_.clock_probe_interval) {
        std::uint64_t probe_tick = 0;
        if (send_payload(*peer_, ClockProbe{}, &probe_tick)) {
            pending_clock_originate_tick_ = probe_tick;
        }
        last_clock_probe_ = now;
    }
}

std::string CoopSession::state_text() const {
    switch (state_) {
        case SessionState::stopped: return "stopped";
        case SessionState::listening: return "listening";
        case SessionState::connecting: return "connecting";
        case SessionState::connected: return "connected";
        case SessionState::failed: return "failed";
    }
    return "unknown";
}

void CoopSession::process_datagram(const Datagram& datagram, TimePoint now) {
    const auto decoded = decode_packet(datagram.bytes);
    if (!decoded) {
        ++stats_.malformed_packets;
        if (config_.role == SessionRole::host && state_ == SessionState::listening) {
            transport_->disconnect_peer();
        }
        return;
    }
    const Packet& packet = *decoded.packet;
    const auto expected_delivery = delivery_class(packet_type(packet.payload));
    if (datagram.delivery != DeliveryClass::unknown &&
        datagram.delivery != expected_delivery) {
        ++stats_.malformed_packets;
        if (config_.role == SessionRole::host && state_ == SessionState::listening) {
            transport_->disconnect_peer();
        }
        return;
    }
    ++stats_.received_packets;

    if (config_.role == SessionRole::host && std::holds_alternative<Hello>(packet.payload)) {
        const auto& hello = std::get<Hello>(packet.payload);
        if (state_ == SessionState::connected && (!peer_ || datagram.sender != *peer_)) {
            ++stats_.rejected_packets;
            return;
        }
        if (packet.session_id != 0 || packet.sender_id != 0 || hello.nonce == 0) {
            ++stats_.rejected_packets;
            if (state_ == SessionState::listening) {
                reject_handshake(datagram.sender, hello.nonce,
                                 RejectReason::malformed_handshake,
                                 "invalid initial handshake");
            }
            return;
        }
        if (hello.build_id != config_.build_id) {
            ++stats_.rejected_packets;
            if (state_ == SessionState::listening) {
                reject_handshake(datagram.sender, hello.nonce,
                                 RejectReason::incompatible_build,
                                 "peer build is incompatible");
            }
            return;
        }
        const auto negotiated = hello.capabilities & config_.capabilities;
        if ((negotiated & kRequiredCapabilities) != kRequiredCapabilities) {
            ++stats_.rejected_packets;
            if (state_ == SessionState::listening) {
                reject_handshake(datagram.sender, hello.nonce,
                                 RejectReason::missing_capability,
                                 "peer lacks a required capability");
            }
            return;
        }

        if (state_ == SessionState::listening) {
            peer_ = datagram.sender;
            reconnect_address_ = datagram.sender.address;
            std::string random_error;
            if (!generate_identifier(session_id_, random_error)) {
                last_error_ = random_error;
                state_ = SessionState::failed;
                logger_->log(LogLevel::error, "session", last_error_);
                return;
            }
            peer_nonce_ = hello.nonce;
            negotiated_capabilities_ = negotiated;
            if ((negotiated_capabilities_ & kCapabilityReconnect) != 0) {
                if (!generate_token(reconnect_token_, random_error)) {
                    last_error_ = random_error;
                    state_ = SessionState::failed;
                    logger_->log(LogLevel::error, "session", last_error_);
                    return;
                }
                reconnect_deadline_ = now + config_.reconnect_grace;
            } else {
                reconnect_token_.fill(std::byte{0});
                reconnect_deadline_ = {};
            }
            state_ = SessionState::connected;
            last_peer_packet_ = now;
            last_remote_control_sequence_ = packet.sequence;
            send_welcome(*peer_, false);
            logger_->log(LogLevel::info, "session", "peer connected");
        } else if (state_ == SessionState::connected && peer_ == datagram.sender &&
                   hello.nonce == peer_nonce_ &&
                   (!last_remote_control_sequence_ ||
                    is_sequence_newer(packet.sequence, *last_remote_control_sequence_))) {
            last_peer_packet_ = now;
            last_remote_control_sequence_ = packet.sequence;
            send_welcome(*peer_, false);
        }
        return;
    }

    if (config_.role == SessionRole::host && std::holds_alternative<Reconnect>(packet.payload)) {
        const auto& reconnect = std::get<Reconnect>(packet.payload);
        const bool endpoint_matches = reconnect_address_.empty() ||
                                      reconnect_address_ == datagram.sender.address;
        const bool state_allows = state_ == SessionState::listening || state_ == SessionState::connected;
        if (!state_allows || (negotiated_capabilities_ & kCapabilityReconnect) == 0 ||
            packet.session_id == 0 || packet.session_id != session_id_ ||
            packet.sender_id != remote_peer_id_ || reconnect.peer_id != remote_peer_id_ ||
            reconnect.nonce == 0 || now > reconnect_deadline_ || !endpoint_matches ||
            !constant_time_equal(reconnect.token, reconnect_token_)) {
            ++stats_.rejected_packets;
            if (state_ == SessionState::listening) transport_->disconnect_peer();
            return;
        }
        if (last_remote_control_sequence_ &&
            !is_sequence_newer(packet.sequence, *last_remote_control_sequence_)) {
            ++stats_.stale_packets;
            if (state_ == SessionState::listening) transport_->disconnect_peer();
            return;
        }

        const bool newly_resumed = state_ != SessionState::connected || !peer_ ||
                                   *peer_ != datagram.sender || peer_nonce_ != reconnect.nonce;
        peer_ = datagram.sender;
        reconnect_address_ = datagram.sender.address;
        peer_nonce_ = reconnect.nonce;
        state_ = SessionState::connected;
        last_peer_packet_ = now;
        last_remote_control_sequence_ = packet.sequence;
        if (newly_resumed) ++stats_.reconnects;
        send_welcome(*peer_, true);
        logger_->log(LogLevel::info, "session", "peer reconnected");
        return;
    }

    if (config_.role == SessionRole::client && state_ == SessionState::connecting &&
        std::holds_alternative<Welcome>(packet.payload) && remote_endpoint_ &&
        datagram.sender == *remote_endpoint_) {
        const auto& welcome = std::get<Welcome>(packet.payload);
        const bool resuming = session_id_ != 0 && !token_is_zero(reconnect_token_);
        const bool session_matches = resuming ? packet.session_id == session_id_ : packet.session_id != 0;
        if (!session_matches || welcome.resumed != resuming || packet.sender_id != remote_peer_id_ ||
            welcome.peer_id != local_peer_id_ ||
            welcome.client_nonce != nonce_ ||
            (welcome.capabilities & kRequiredCapabilities) != kRequiredCapabilities ||
            (welcome.capabilities & ~config_.capabilities) != 0 ||
            (last_remote_control_sequence_ &&
             !is_sequence_newer(packet.sequence, *last_remote_control_sequence_))) {
            ++stats_.rejected_packets;
            return;
        }
        peer_ = datagram.sender;
        session_id_ = packet.session_id;
        negotiated_capabilities_ = welcome.capabilities;
        reconnect_token_ = welcome.reconnect_token;
        reconnect_address_ = datagram.sender.address;
        reconnect_deadline_ = now + config_.reconnect_grace;
        state_ = SessionState::connected;
        last_peer_packet_ = now;
        last_remote_control_sequence_ = packet.sequence;
        if (welcome.resumed) ++stats_.reconnects;
        logger_->log(LogLevel::info, "session", welcome.resumed ? "session resumed" : "session connected");
        return;
    }

    if (config_.role == SessionRole::client && state_ == SessionState::connecting &&
        std::holds_alternative<Reject>(packet.payload) && packet.session_id == 0 &&
        packet.sender_id == remote_peer_id_ && remote_endpoint_ && datagram.sender == *remote_endpoint_) {
        const auto& rejection = std::get<Reject>(packet.payload);
        if (session_id_ != 0 || rejection.client_nonce != nonce_) {
            ++stats_.rejected_packets;
            return;
        }
        last_error_ = rejection.message.empty() ? "host rejected the session" : rejection.message;
        transport_->close();
        state_ = SessionState::failed;
        ++stats_.rejected_packets;
        logger_->log(LogLevel::error, "session", last_error_);
        return;
    }

    if (state_ != SessionState::connected || !peer_ || *peer_ != datagram.sender) {
        ++stats_.rejected_packets;
        if (config_.role == SessionRole::host && state_ == SessionState::listening) {
            transport_->disconnect_peer();
        }
        return;
    }
    if (packet.session_id != session_id_ || packet.sender_id != remote_peer_id_) {
        ++stats_.rejected_packets;
        return;
    }
    auto& last_remote_sequence = expected_delivery == DeliveryClass::reliable_ordered
                                     ? last_remote_control_sequence_
                                     : last_remote_realtime_sequence_;
    if (last_remote_sequence && !is_sequence_newer(packet.sequence, *last_remote_sequence)) {
        ++stats_.stale_packets;
        return;
    }
    if (const auto* player = std::get_if<PlayerState>(&packet.payload)) {
        if ((negotiated_capabilities_ & kCapabilityPlayerState) == 0) {
            ++stats_.rejected_packets;
            return;
        }
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        reconnect_deadline_ = now + config_.reconnect_grace;
        latest_remote_state_ = *player;
        ++stats_.remote_state_samples;
    } else if (std::holds_alternative<Heartbeat>(packet.payload)) {
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        reconnect_deadline_ = now + config_.reconnect_grace;
    } else if (std::holds_alternative<ClockProbe>(packet.payload)) {
        if ((negotiated_capabilities_ & kCapabilityClockSync) == 0) {
            ++stats_.rejected_packets;
            return;
        }
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        reconnect_deadline_ = now + config_.reconnect_grace;
        // t1 = probe header tick, t2 = local receipt time
        send_payload(*peer_, ClockReply{packet.tick, session_time_ms()});
    } else if (std::holds_alternative<ClockReply>(packet.payload)) {
        if ((negotiated_capabilities_ & kCapabilityClockSync) == 0) {
            ++stats_.rejected_packets;
            return;
        }
        const auto& reply = std::get<ClockReply>(packet.payload);
        // Reject stale or unsolicited replies — require a matching pending probe.
        if (!pending_clock_originate_tick_.has_value() ||
            reply.originate_tick != *pending_clock_originate_tick_) {
            ++stats_.rejected_packets;
            return;
        }
        // Clear pending so one reply cannot be replayed, even if the
        // measurement itself is bounded-invalid.
        pending_clock_originate_tick_.reset();
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        reconnect_deadline_ = now + config_.reconnect_grace;
        // t1 = originate_tick, t2 = receive_tick, t3 = reply header tick, t4 = now
        static_cast<void>(
            estimator_.apply_measurement(reply.originate_tick, reply.receive_tick,
                                         packet.tick, session_time_ms()));
    } else if (const auto* native = std::get_if<NativeState>(&packet.payload)) {
        if ((negotiated_capabilities_ & kCapabilityNativeState) == 0) {
            ++stats_.rejected_packets;
            return;
        }
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        reconnect_deadline_ = now + config_.reconnect_grace;
        ++stats_.native_state_received;
        if (remote_native_states_.size() == kRemoteNativeStateCapacity) {
            remote_native_states_.pop_front();
            ++stats_.native_state_drops;
        }
        remote_native_states_.push_back(native->bytes);
    } else if (std::holds_alternative<Goodbye>(packet.payload)) {
        last_remote_sequence = packet.sequence;
        last_peer_packet_ = now;
        ++stats_.graceful_disconnects;
        if (config_.role == SessionRole::client) {
            peer_.reset();
            remote_endpoint_.reset();
            latest_remote_state_.reset();
            remote_native_states_.clear();
            clear_connection_identity();
            transport_->close();
            state_ = SessionState::stopped;
            last_error_ = "host ended the session";
            logger_->log(LogLevel::info, "session", last_error_);
        } else {
            last_error_.clear();
            transition_after_disconnect(false, now);
        }
    } else {
        ++stats_.rejected_packets;
    }
}

bool CoopSession::send_payload(const Endpoint& endpoint, PacketPayload payload,
                               std::uint64_t* out_tick) {
    try {
        const PacketType type = packet_type(payload);
        const DeliveryClass expected_delivery = delivery_class(type);
        Packet packet;
        packet.protocol_minor = kProtocolMinor;
        auto& next_sequence = expected_delivery == DeliveryClass::reliable_ordered
                                  ? next_control_sequence_
                                  : next_realtime_sequence_;
        packet.sequence = next_sequence++;
        packet.tick = session_time_ms();
        if (out_tick) *out_tick = packet.tick;
        packet.flags = packet_flags(type);

        if (std::holds_alternative<Hello>(payload) || std::holds_alternative<Reject>(payload)) {
            packet.session_id = 0;
            packet.sender_id = std::holds_alternative<Hello>(payload) ? 0U : local_peer_id_;
        } else {
            packet.session_id = session_id_;
            packet.sender_id = local_peer_id_;
        }
        packet.payload = std::move(payload);

        const auto bytes = encode_packet(packet);
        DeliveryClass actual_delivery = expected_delivery;
        bool downgraded = false;
        if (!transport_->supports(actual_delivery)) {
            if (actual_delivery != DeliveryClass::reliable_ordered ||
                config_.require_reliable_transport ||
                !transport_->supports(DeliveryClass::unreliable)) {
                last_error_ = "transport cannot provide the packet's delivery class";
                return false;
            }
            actual_delivery = DeliveryClass::unreliable;
            downgraded = true;
        }
        std::string error;
        if (!transport_->send_to(endpoint, actual_delivery, bytes, error)) {
            last_error_ = std::move(error);
            return false;
        }
        if (downgraded) ++stats_.delivery_downgrades;
        ++stats_.sent_packets;
        return true;
    } catch (const std::exception& exception) {
        last_error_ = exception.what();
        return false;
    }
}

void CoopSession::queue_native_state(std::span<const std::byte> bytes) {
    if (bytes.empty() || bytes.size() > kMaxNativeStateSize) return;
    if (state_ != SessionState::connected || !peer_) return;
    if ((negotiated_capabilities_ & kCapabilityNativeState) == 0) return;
    if (send_payload(*peer_, NativeState{std::vector<std::byte>(bytes.begin(), bytes.end())})) {
        ++stats_.native_state_sent;
    }
}

bool CoopSession::pop_remote_native_state(std::vector<std::byte>& out) {
    if (remote_native_states_.empty()) return false;
    out = std::move(remote_native_states_.front());
    remote_native_states_.pop_front();
    return true;
}

void CoopSession::send_welcome(const Endpoint& endpoint, bool resumed) {
    send_payload(endpoint,
                 Welcome{peer_nonce_, remote_peer_id_, negotiated_capabilities_, reconnect_token_, resumed});
}

void CoopSession::reject_handshake(const Endpoint& endpoint, std::uint64_t client_nonce,
                                   RejectReason reason, std::string message) {
    if (send_payload(endpoint, Reject{client_nonce, reason, std::move(message)})) {
        std::string flush_error;
        static_cast<void>(transport_->flush(kControlFlushTimeout, flush_error));
    }
    transport_->disconnect_peer();
}

void CoopSession::transition_after_disconnect(bool allow_reconnect, TimePoint now) {
    const bool preserve = allow_reconnect && session_id_ != 0 &&
                          (negotiated_capabilities_ & kCapabilityReconnect) != 0 &&
                          config_.reconnect_grace > std::chrono::milliseconds::zero() &&
                          !token_is_zero(reconnect_token_);
    transport_->disconnect_peer();
    peer_.reset();
    latest_remote_state_.reset();
    remote_native_states_.clear();
    last_hello_ = {};
    last_clock_probe_ = {};
    last_peer_packet_ = {};
    estimator_.reset();
    pending_clock_originate_tick_.reset();
    std::string random_error;
    if (!generate_identifier(nonce_, random_error)) {
        clear_connection_identity();
        state_ = SessionState::failed;
        last_error_ = random_error;
        logger_->log(LogLevel::error, "session", last_error_);
        return;
    }
    if (preserve) {
        reconnect_deadline_ = now + config_.reconnect_grace;
    } else {
        clear_connection_identity();
    }
    state_ = config_.role == SessionRole::host ? SessionState::listening : SessionState::connecting;
    logger_->log(LogLevel::info, "session", state_text());
}

void CoopSession::clear_connection_identity() {
    session_id_ = 0;
    peer_nonce_ = 0;
    negotiated_capabilities_ = 0;
    reconnect_token_.fill(std::byte{0});
    reconnect_address_.clear();
    reconnect_deadline_ = {};
    last_remote_control_sequence_.reset();
    last_remote_realtime_sequence_.reset();
    estimator_.reset();
    pending_clock_originate_tick_.reset();
}

bool CoopSession::generate_identifier(std::uint64_t& identifier, std::string& error) noexcept {
    for (int attempt = 0; attempt < 4; ++attempt) {
        identifier = 0;
        auto bytes = std::as_writable_bytes(std::span<std::uint64_t>(&identifier, 1));
        if (!random_->fill(bytes, error)) return false;
        if (identifier != 0) return true;
    }
    error = "random source repeatedly produced a zero identifier";
    return false;
}

bool CoopSession::generate_token(ReconnectToken& token, std::string& error) noexcept {
    for (int attempt = 0; attempt < 4; ++attempt) {
        token.fill(std::byte{0});
        if (!random_->fill(token, error)) return false;
        if (!token_is_zero(token)) return true;
    }
    error = "random source repeatedly produced a zero reconnect token";
    return false;
}

std::uint64_t CoopSession::session_time_ms() const noexcept {
    const auto now = clock_->now();
    if (now <= clock_origin_) return 0;
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - clock_origin_).count();
    return static_cast<std::uint64_t>(elapsed);
}

std::optional<std::uint64_t> CoopSession::estimated_remote_time_ms() const noexcept {
    return estimator_.estimate_remote_ms(session_time_ms());
}

}  // namespace coop
