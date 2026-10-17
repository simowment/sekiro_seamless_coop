#pragma once

#include "coop/clock.hpp"
#include "coop/clock_offset_estimator.hpp"
#include "coop/logger.hpp"
#include "coop/protocol.hpp"
#include "coop/random.hpp"
#include "coop/transport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace coop {

enum class SessionRole { host, client };
enum class SessionState { stopped, listening, connecting, connected, failed };

struct SessionConfig {
    SessionRole role{SessionRole::host};
    std::uint16_t local_port{};
    std::string remote_host{"127.0.0.1"};
    std::uint16_t remote_port{27050};
    std::string display_name{"Wolf"};
    std::string build_id{"prototype-0.1"};
    std::uint64_t capabilities{kDefaultCapabilities};
    bool require_reliable_transport{};
    std::chrono::milliseconds hello_interval{250};
    std::chrono::milliseconds state_interval{33};
    std::chrono::milliseconds heartbeat_interval{500};
    std::chrono::milliseconds clock_probe_interval{2000};
    std::chrono::milliseconds peer_timeout{3000};
    std::chrono::milliseconds reconnect_grace{5000};
};

struct SessionStats {
    std::uint64_t sent_packets{};
    std::uint64_t received_packets{};
    std::uint64_t malformed_packets{};
    std::uint64_t rejected_packets{};
    std::uint64_t stale_packets{};
    std::uint64_t remote_state_samples{};
    std::uint64_t reconnects{};
    std::uint64_t delivery_downgrades{};
    std::uint64_t graceful_disconnects{};
    std::uint64_t native_state_sent{};
    std::uint64_t native_state_received{};
    std::uint64_t native_state_drops{};
};

class CoopSession {
public:
    CoopSession();
    CoopSession(std::unique_ptr<ITransport> transport, std::unique_ptr<IClock> clock,
                std::unique_ptr<ILogger> logger);
    CoopSession(std::unique_ptr<ITransport> transport, std::unique_ptr<IClock> clock,
                std::unique_ptr<ILogger> logger, std::unique_ptr<IRandomSource> random);
    ~CoopSession();

    CoopSession(const CoopSession&) = delete;
    CoopSession& operator=(const CoopSession&) = delete;

    bool start(SessionConfig config, std::string& error);
    void stop() noexcept;
    void tick(const PlayerState& local_state);
    void tick(const std::optional<PlayerState>& local_state);

    [[nodiscard]] SessionState state() const noexcept { return state_; }
    [[nodiscard]] std::string state_text() const;
    [[nodiscard]] std::uint16_t bound_port() const noexcept { return transport_->local_port(); }
    [[nodiscard]] const std::optional<PlayerState>& latest_remote_state() const noexcept {
        return latest_remote_state_;
    }
    void queue_native_state(std::span<const std::byte> bytes);
    bool pop_remote_native_state(std::vector<std::byte>& out);
    [[nodiscard]] const SessionStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }
    [[nodiscard]] std::uint64_t session_id() const noexcept { return session_id_; }
    [[nodiscard]] std::uint32_t local_peer_id() const noexcept { return local_peer_id_; }
    [[nodiscard]] std::uint64_t negotiated_capabilities() const noexcept {
        return negotiated_capabilities_;
    }
    [[nodiscard]] const ClockOffsetEstimator& clock_estimator() const noexcept {
        return estimator_;
    }
    [[nodiscard]] std::optional<std::uint64_t> estimated_remote_time_ms() const noexcept;

private:
    using TimePoint = IClock::TimePoint;

    void process_datagram(const Datagram& datagram, TimePoint now);
    bool send_payload(const Endpoint& endpoint, PacketPayload payload,
                      std::uint64_t* out_tick = nullptr);
    void send_welcome(const Endpoint& endpoint, bool resumed);
    void reject_handshake(const Endpoint& endpoint, std::uint64_t client_nonce,
                          RejectReason reason, std::string message);
    void transition_after_disconnect(bool allow_reconnect, TimePoint now);
    void clear_connection_identity();
    bool generate_identifier(std::uint64_t& identifier, std::string& error) noexcept;
    bool generate_token(ReconnectToken& token, std::string& error) noexcept;
    std::uint64_t session_time_ms() const noexcept;

    SessionConfig config_;
    std::unique_ptr<ITransport> transport_;
    std::unique_ptr<IClock> clock_;
    std::unique_ptr<ILogger> logger_;
    std::unique_ptr<IRandomSource> random_;
    SessionState state_{SessionState::stopped};
    std::optional<Endpoint> peer_;
    std::optional<Endpoint> remote_endpoint_;
    std::optional<PlayerState> latest_remote_state_;
    std::deque<std::vector<std::byte>> remote_native_states_;
    SessionStats stats_;
    std::string last_error_;
    std::uint64_t nonce_{};
    std::uint64_t session_id_{};
    std::uint64_t peer_nonce_{};
    std::uint64_t negotiated_capabilities_{};
    std::uint32_t local_peer_id_{};
    std::uint32_t remote_peer_id_{};
    std::uint32_t next_control_sequence_{1};
    std::uint32_t next_realtime_sequence_{1};
    std::optional<std::uint32_t> last_remote_control_sequence_;
    std::optional<std::uint32_t> last_remote_realtime_sequence_;
    ReconnectToken reconnect_token_{};
    std::string reconnect_address_;
    TimePoint reconnect_deadline_{};
    TimePoint clock_origin_{};
    TimePoint last_hello_{};
    TimePoint last_state_send_{};
    TimePoint last_heartbeat_{};
    TimePoint last_clock_probe_{};
    TimePoint last_peer_packet_{};
    ClockOffsetEstimator estimator_;
    std::optional<std::uint64_t> pending_clock_originate_tick_;
};

}  // namespace coop
