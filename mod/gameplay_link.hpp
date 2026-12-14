#pragma once

#include "coop/protocol.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace mod_messages {

// Private NativeState framing. The session already rejects old sessions and out-of-order
// datagrams. The two world numbers also reject packets crossing an in-session reload.
class GameplayLink {
public:
    static constexpr std::size_t kHeaderSize = 6 * sizeof(std::uint32_t) + 1;
    static constexpr std::size_t kPayloadLimit = sekiro106::state_relay::kMaxStatePacketSize;

    struct Stats {
        std::uint64_t retried{}, delivered{}, expired{}, duplicate{}, rejected{}, dropped{}, stalls{};
    };

    // A changed identity is a barrier, including transitions to/from the loading screen.
    // The local pointer is never serialized.
    void restart();
    // Called before consuming the worker's batch. Transport heartbeats do not prove
    // the peer's game thread has advanced.
    bool expire_peer(std::uint64_t now);
    bool set_world(std::uintptr_t identity, std::uint32_t area, bool alive = true,
                   bool cutscene = false);
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] bool different_area() const noexcept;
    [[nodiscard]] std::uint32_t peer_world() const noexcept { return peer_world_; }
    [[nodiscard]] std::uint32_t peer_area() const noexcept { return peer_area_; }
    [[nodiscard]] bool peer_in_cutscene() const noexcept {
        return peer_area_ && !(peer_world_ & 1u);
    }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::size_t pending() const noexcept { return pending_.size(); }

    void queue(const sekiro106::state_relay::StatePacket& packet, std::uint64_t now);
    std::optional<sekiro106::state_relay::StatePacket> receive(std::span<const std::byte> bytes,
                                                              std::uint64_t arrival_ms);
    std::vector<std::vector<std::byte>> flush(std::uint64_t now);

private:
    struct Event {
        sekiro106::state_relay::StatePacket packet;
        std::uint32_t sequence;
        std::uint64_t expires, retry;
    };
    void reset_window();
    void encode(std::uint32_t sequence, const sekiro106::state_relay::StatePacket* packet);

    std::uintptr_t identity_{};
    std::uint32_t area_{}, peer_area_{}, world_{}, peer_world_{};
    std::uint32_t sent_{}, received_{}, retired_{};
    bool echoed_{}, ack_due_{}, alive_{};
    std::uint64_t heartbeat_{}, peer_deadline_{};
    Stats stats_{};
    std::deque<Event> pending_;
    std::vector<std::vector<std::byte>> outgoing_;
};

}  // namespace mod_messages
