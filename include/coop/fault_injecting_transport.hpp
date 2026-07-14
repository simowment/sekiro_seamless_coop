#pragma once

#include "coop/clock.hpp"
#include "coop/transport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace coop {

inline constexpr std::size_t kMaxFaultInjectionQueuedDatagrams = 4'096;
inline constexpr std::chrono::hours kMaxFaultInjectionDelay{24};

struct FaultInjectionConfig {
    std::uint64_t seed{};
    double loss_probability{};
    double duplication_probability{};
    double corruption_probability{};
    double reordering_probability{};
    std::chrono::milliseconds fixed_latency{};
    std::chrono::milliseconds jitter{};
    std::chrono::milliseconds reordering_delay{};
    std::size_t max_queued_datagrams{1'024};
};

struct FaultInjectionStats {
    std::uint64_t submitted_datagrams{};
    std::uint64_t dropped_datagrams{};
    std::uint64_t duplicated_datagrams{};
    std::uint64_t corrupted_datagrams{};
    std::uint64_t reordered_datagrams{};
    std::uint64_t queue_overflow_drops{};
    std::uint64_t delivered_datagrams{};
    std::uint64_t delivery_failures{};

    bool operator==(const FaultInjectionStats&) const = default;
};

// Faults are applied only to unreliable outbound datagrams. Reliable
// traffic is forwarded immediately so this decorator cannot violate the
// reliable-ordered contract. Delayed traffic is released whenever send_to() or
// receive() is called, which keeps the simulator deterministic and free of
// worker threads. Payloads are copied before corruption and are never included
// in diagnostics.
class FaultInjectingTransport final : public ITransport {
public:
    FaultInjectingTransport(std::unique_ptr<ITransport> inner, std::unique_ptr<IClock> clock,
                            FaultInjectionConfig config = {});
    ~FaultInjectingTransport() override;

    FaultInjectingTransport(const FaultInjectingTransport&) = delete;
    FaultInjectingTransport& operator=(const FaultInjectingTransport&) = delete;

    bool open(std::uint16_t local_port, std::string& error) override;
    void close() noexcept override;
    bool send_to(const Endpoint& endpoint, DeliveryClass delivery,
                 std::span<const std::byte> bytes,
                 std::string& error) override;
    std::optional<Datagram> receive(std::string& error) override;
    bool canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                      std::string& error) override;
    bool flush(std::chrono::milliseconds timeout, std::string& error) noexcept override;
    void disconnect_peer() noexcept override;
    bool take_peer_disconnect() noexcept override;

    [[nodiscard]] bool is_open() const noexcept override;
    [[nodiscard]] std::uint16_t local_port() const noexcept override;
    [[nodiscard]] bool supports(DeliveryClass delivery) const noexcept override;
    [[nodiscard]] std::size_t queued_datagrams() const noexcept { return queue_.size(); }
    [[nodiscard]] const FaultInjectionStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const FaultInjectionConfig& config() const noexcept { return config_; }

private:
    struct ScheduledDatagram {
        Endpoint endpoint;
        DeliveryClass delivery{DeliveryClass::unknown};
        std::vector<std::byte> bytes;
        IClock::TimePoint delivery_time;
        std::uint64_t order{};
        std::optional<std::uint64_t> overtakes;
    };

    static void validate_config(const FaultInjectionConfig& config);
    bool flush_due(std::string& error);
    bool chance(double probability);
    std::uint64_t random_bounded(std::uint64_t upper_bound);
    std::chrono::milliseconds random_jitter();
    void assign_delivery(ScheduledDatagram& scheduled);
    static IClock::TimePoint add_delay_saturated(IClock::TimePoint now,
                                                 std::chrono::milliseconds delay) noexcept;
    void corrupt(std::vector<std::byte>& bytes);

    std::unique_ptr<ITransport> inner_;
    std::unique_ptr<IClock> clock_;
    FaultInjectionConfig config_;
    FaultInjectionStats stats_;
    std::mt19937_64 random_;
    std::vector<ScheduledDatagram> queue_;
    std::uint64_t next_order_{};
    std::optional<std::uint64_t> pending_reorder_anchor_;
};

}  // namespace coop
