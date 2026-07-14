#include "coop/fault_injecting_transport.hpp"

#include "coop/protocol.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace coop {
namespace {

using Milliseconds = std::chrono::milliseconds;

void validate_probability(double probability, const char* name) {
    if (!std::isfinite(probability) || probability < 0.0 || probability > 1.0) {
        throw std::invalid_argument(std::string(name) + " must be finite and between 0 and 1");
    }
}

void validate_duration(Milliseconds duration, const char* name) {
    const auto maximum = std::chrono::duration_cast<Milliseconds>(kMaxFaultInjectionDelay);
    if (duration < Milliseconds::zero() || duration > maximum) {
        throw std::invalid_argument(std::string(name) + " must be between 0 ms and 24 hours");
    }
}

}  // namespace

FaultInjectingTransport::FaultInjectingTransport(std::unique_ptr<ITransport> inner,
                                                 std::unique_ptr<IClock> clock,
                                                 FaultInjectionConfig config)
    : inner_(std::move(inner)),
      clock_(std::move(clock)),
      config_(config),
      random_(config.seed) {
    if (!inner_) throw std::invalid_argument("fault injection transport requires an inner transport");
    if (!clock_) throw std::invalid_argument("fault injection transport requires a clock");
    validate_config(config_);
    queue_.reserve(config_.max_queued_datagrams);
}

FaultInjectingTransport::~FaultInjectingTransport() { close(); }

bool FaultInjectingTransport::open(std::uint16_t local_port, std::string& error) {
    error.clear();
    queue_.clear();
    stats_ = {};
    next_order_ = 0;
    pending_reorder_anchor_.reset();
    random_.seed(config_.seed);
    return inner_->open(local_port, error);
}

void FaultInjectingTransport::close() noexcept {
    queue_.clear();
    pending_reorder_anchor_.reset();
    inner_->close();
}

bool FaultInjectingTransport::send_to(const Endpoint& endpoint, DeliveryClass delivery,
                                      std::span<const std::byte> bytes, std::string& error) {
    error.clear();
    if (!is_open()) {
        error = "fault injection transport is not open";
        return false;
    }
    if (!is_send_delivery_class(delivery)) {
        error = "fault injection send requires a known delivery class";
        return false;
    }
    if (bytes.size() > kMaxDatagramSize) {
        error = "datagram exceeds transport limit";
        return false;
    }
    if (!flush_due(error)) return false;

    ++stats_.submitted_datagrams;
    if (delivery == DeliveryClass::reliable_ordered) {
        if (!inner_->send_to(endpoint, delivery, bytes, error)) {
            ++stats_.delivery_failures;
            return false;
        }
        ++stats_.delivered_datagrams;
        return true;
    }

    if (chance(config_.loss_probability)) {
        ++stats_.dropped_datagrams;
        return true;
    }

    const bool duplicate = chance(config_.duplication_probability);
    const std::size_t copies = duplicate ? 2U : 1U;

    for (std::size_t copy = 0; copy < copies; ++copy) {
        if (queue_.size() >= config_.max_queued_datagrams) {
            ++stats_.queue_overflow_drops;
            continue;
        }

        ScheduledDatagram scheduled;
        scheduled.endpoint = endpoint;
        scheduled.delivery = delivery;
        scheduled.bytes.assign(bytes.begin(), bytes.end());
        scheduled.order = next_order_++;
        if (copy != 0) ++stats_.duplicated_datagrams;
        if (!scheduled.bytes.empty() && chance(config_.corruption_probability)) {
            corrupt(scheduled.bytes);
            ++stats_.corrupted_datagrams;
        }
        assign_delivery(scheduled);
        queue_.push_back(std::move(scheduled));
    }

    return flush_due(error);
}

std::optional<Datagram> FaultInjectingTransport::receive(std::string& error) {
    error.clear();
    if (!is_open()) {
        error = "fault injection transport is not open";
        return std::nullopt;
    }
    if (!flush_due(error)) return std::nullopt;
    return inner_->receive(error);
}

bool FaultInjectingTransport::canonicalize(const Endpoint& endpoint, Endpoint& canonical,
                                           std::string& error) {
    return inner_->canonicalize(endpoint, canonical, error);
}

bool FaultInjectingTransport::flush(std::chrono::milliseconds timeout,
                                    std::string& error) noexcept {
    return inner_->flush(timeout, error);
}

void FaultInjectingTransport::disconnect_peer() noexcept {
    queue_.clear();
    pending_reorder_anchor_.reset();
    inner_->disconnect_peer();
}

bool FaultInjectingTransport::take_peer_disconnect() noexcept {
    return inner_->take_peer_disconnect();
}

bool FaultInjectingTransport::is_open() const noexcept { return inner_->is_open(); }

std::uint16_t FaultInjectingTransport::local_port() const noexcept { return inner_->local_port(); }

bool FaultInjectingTransport::supports(DeliveryClass delivery) const noexcept {
    return inner_->supports(delivery);
}

void FaultInjectingTransport::validate_config(const FaultInjectionConfig& config) {
    validate_probability(config.loss_probability, "loss probability");
    validate_probability(config.duplication_probability, "duplication probability");
    validate_probability(config.corruption_probability, "corruption probability");
    validate_probability(config.reordering_probability, "reordering probability");
    validate_duration(config.fixed_latency, "fixed latency");
    validate_duration(config.jitter, "jitter");
    validate_duration(config.reordering_delay, "reordering delay");

    const auto maximum = std::chrono::duration_cast<Milliseconds>(kMaxFaultInjectionDelay);
    if (config.fixed_latency.count() + config.jitter.count() +
            config.reordering_delay.count() >
        maximum.count()) {
        throw std::invalid_argument("combined fault injection delay exceeds 24 hours");
    }
    if (config.max_queued_datagrams == 0 ||
        config.max_queued_datagrams > kMaxFaultInjectionQueuedDatagrams) {
        throw std::invalid_argument("fault injection queue limit is outside the supported range");
    }
}

bool FaultInjectingTransport::flush_due(std::string& error) {
    const auto now = clock_->now();
    while (true) {
        const auto next = std::min_element(
            queue_.begin(), queue_.end(), [](const ScheduledDatagram& left, const ScheduledDatagram& right) {
                if (left.delivery_time != right.delivery_time) {
                    return left.delivery_time < right.delivery_time;
                }
                if (left.overtakes == right.order) return true;
                if (right.overtakes == left.order) return false;
                return left.order < right.order;
            });
        if (next == queue_.end() || next->delivery_time > now) return true;

        ScheduledDatagram scheduled = std::move(*next);
        queue_.erase(next);
        if (pending_reorder_anchor_ == scheduled.order) pending_reorder_anchor_.reset();
        if (!inner_->send_to(scheduled.endpoint, scheduled.delivery, scheduled.bytes, error)) {
            ++stats_.delivery_failures;
            return false;
        }
        ++stats_.delivered_datagrams;
    }
}

bool FaultInjectingTransport::chance(double probability) {
    if (probability <= 0.0) return false;
    if (probability >= 1.0) return true;
    constexpr double denominator = 9'007'199'254'740'992.0;  // 2^53
    const double sample = static_cast<double>(random_() >> 11U) / denominator;
    return sample < probability;
}

std::uint64_t FaultInjectingTransport::random_bounded(std::uint64_t upper_bound) {
    const std::uint64_t threshold = (std::uint64_t{} - upper_bound) % upper_bound;
    while (true) {
        const std::uint64_t sample = random_();
        if (sample >= threshold) return sample % upper_bound;
    }
}

Milliseconds FaultInjectingTransport::random_jitter() {
    const auto maximum = config_.jitter.count();
    if (maximum == 0) return Milliseconds::zero();
    const auto width = static_cast<std::uint64_t>(maximum) * 2U + 1U;
    const auto sample = static_cast<std::int64_t>(random_bounded(width));
    return Milliseconds{sample - maximum};
}

void FaultInjectingTransport::assign_delivery(ScheduledDatagram& scheduled) {
    auto delay = config_.fixed_latency + random_jitter();
    if (delay < Milliseconds::zero()) delay = Milliseconds::zero();
    auto delivery_time = add_delay_saturated(clock_->now(), delay);

    if (pending_reorder_anchor_) {
        const auto anchor = std::find_if(
            queue_.begin(), queue_.end(), [this](const ScheduledDatagram& candidate) {
                return candidate.order == *pending_reorder_anchor_;
            });
        if (anchor != queue_.end()) {
            if (delivery_time > anchor->delivery_time) delivery_time = anchor->delivery_time;
            scheduled.overtakes = anchor->order;
            ++stats_.reordered_datagrams;
        }
        pending_reorder_anchor_.reset();
    } else if (chance(config_.reordering_probability)) {
        delivery_time = add_delay_saturated(clock_->now(), delay + config_.reordering_delay);
        pending_reorder_anchor_ = scheduled.order;
    }
    scheduled.delivery_time = delivery_time;
}

IClock::TimePoint FaultInjectingTransport::add_delay_saturated(IClock::TimePoint now,
                                                               Milliseconds delay) noexcept {
    const auto converted = std::chrono::duration_cast<IClock::TimePoint::duration>(delay);
    const auto latest_safe_time = IClock::TimePoint::max() - converted;
    return now > latest_safe_time ? IClock::TimePoint::max() : now + converted;
}

void FaultInjectingTransport::corrupt(std::vector<std::byte>& bytes) {
    const auto index = static_cast<std::size_t>(random_bounded(bytes.size()));
    const auto bit = static_cast<unsigned int>(random_bounded(8));
    bytes[index] ^= static_cast<std::byte>(1U << bit);
}

}  // namespace coop
