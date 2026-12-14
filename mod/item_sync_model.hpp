#pragma once

// Pure deterministic state machine for real-time Co-op loot & quest item sharing.
//
// Invariants:
//   - Only base ItemLotParam entries present in the receiver's own local verified catalog
//     are ever accepted; a peer cannot inject arbitrary flag IDs or non-catalog lot IDs.
//   - Baseline flags already set when entering a session are NEVER broadcast retroactively.
//   - Only live 0 -> 1 rising edges during an active Co-op session are shared.
//   - Inbound awards received during a loading screen or cutscene are queued and granted
//     automatically once back in-world, provided the local flag is still 0 (zero duplicates).
//   - Inbound grants mark the flag as known before executing so they never echo back.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sekiro106::item_sync {

inline constexpr std::uint8_t kMessageType = 0x8B;
inline constexpr std::size_t kWireSize = 12;
inline constexpr std::size_t kMaxPendingGrants = 32;
inline constexpr std::size_t kMaxRecentBroadcasts = 24;
inline constexpr std::uint64_t kBroadcastLifetimeMs = 25000;
inline constexpr std::uint64_t kBroadcastIntervalMs = 1200;

struct CatalogEntry {
    std::uint32_t item_lot_id = 0;
    std::uint32_t flag_id = 0;
};

struct SharedItemLot {
    std::uint32_t item_lot_id = 0;
    std::uint32_t flag_id = 0;
    std::uint32_t seq = 0;

    bool operator==(const SharedItemLot&) const = default;
};

inline bool encode_shared_item_lot(const SharedItemLot& msg,
                                   std::array<std::uint8_t, kWireSize>& out) noexcept {
    if (msg.item_lot_id == 0 || msg.flag_id == 0 || msg.seq == 0) return false;
    std::memcpy(out.data(), &msg.item_lot_id, 4);
    std::memcpy(out.data() + 4, &msg.flag_id, 4);
    std::memcpy(out.data() + 8, &msg.seq, 4);
    return true;
}

inline bool decode_shared_item_lot(const std::uint8_t* data, std::size_t size,
                                   SharedItemLot& out) noexcept {
    if (!data || size != kWireSize) return false;
    SharedItemLot parsed{};
    std::memcpy(&parsed.item_lot_id, data, 4);
    std::memcpy(&parsed.flag_id, data + 4, 4);
    std::memcpy(&parsed.seq, data + 8, 4);
    if (parsed.item_lot_id == 0 || parsed.flag_id == 0 || parsed.seq == 0) return false;
    out = parsed;
    return true;
}

class ItemLotSyncModel {
public:
    void reset_session() {
        baseline_ready_ = false;
        known_flags_.clear();
        seen_remote_flags_.clear();
        pending_grants_.clear();
        recent_outbound_.clear();
    }

    void set_catalog(std::vector<CatalogEntry> entries) {
        catalog_.clear();
        lot_to_flag_.clear();
        std::unordered_set<std::uint32_t> used_flags;
        for (const auto& entry : entries) {
            if (entry.item_lot_id == 0 || entry.item_lot_id >= 100000000u || entry.flag_id == 0) {
                continue;
            }
            lot_to_flag_[entry.item_lot_id] = entry.flag_id;
            if (used_flags.insert(entry.flag_id).second) {
                catalog_.push_back(entry);
            }
        }
    }

    [[nodiscard]] const std::vector<CatalogEntry>& catalog() const noexcept { return catalog_; }
    [[nodiscard]] bool baseline_ready() const noexcept { return baseline_ready_; }
    [[nodiscard]] std::size_t pending_grant_count() const noexcept { return pending_grants_.size(); }

    // Observes current local flag states. First call captures baseline silently; subsequent calls
    // detect live 0 -> 1 rising edges and enqueue them for resilient peer broadcast.
    template <typename FlagReader>
    std::vector<SharedItemLot> observe_local_flags(FlagReader&& read_flag, std::uint64_t now_ms) {
        std::vector<SharedItemLot> newly_shared;
        if (catalog_.empty()) return newly_shared;

        if (!baseline_ready_) {
            known_flags_.clear();
            for (const auto& entry : catalog_) {
                if (read_flag(entry.flag_id)) known_flags_.insert(entry.flag_id);
            }
            baseline_ready_ = true;
            return newly_shared;
        }

        for (const auto& entry : catalog_) {
            if (known_flags_.contains(entry.flag_id)) continue;
            if (read_flag(entry.flag_id)) {
                known_flags_.insert(entry.flag_id);
                const SharedItemLot msg{entry.item_lot_id, entry.flag_id, ++next_seq_};
                newly_shared.push_back(msg);
                if (recent_outbound_.size() == kMaxRecentBroadcasts) recent_outbound_.pop_front();
                recent_outbound_.push_back(
                    {msg, now_ms + kBroadcastIntervalMs, now_ms + kBroadcastLifetimeMs});
            }
        }
        return newly_shared;
    }

    // Periodically re-emits recent session lots so a peer who was loading or in another map
    // receives them once its link echoes, without ever replaying pre-session save history.
    std::vector<SharedItemLot> poll_rebroadcasts(std::uint64_t now_ms) {
        std::vector<SharedItemLot> due;
        while (!recent_outbound_.empty() && now_ms >= recent_outbound_.front().expires_ms) {
            recent_outbound_.pop_front();
        }
        for (auto& item : recent_outbound_) {
            if (now_ms >= item.next_send_ms) {
                due.push_back(item.msg);
                item.next_send_ms = now_ms + kBroadcastIntervalMs;
            }
        }
        return due;
    }

    // Validates an inbound peer lot strictly against our local catalog and queues it for grant.
    bool receive_remote(const SharedItemLot& msg) {
        const auto it = lot_to_flag_.find(msg.item_lot_id);
        if (it == lot_to_flag_.end() || it->second != msg.flag_id) return false;
        if (!seen_remote_flags_.insert(msg.flag_id).second) return false;
        if (pending_grants_.size() >= kMaxPendingGrants) return false;
        pending_grants_.push_back(msg);
        return true;
    }

    // Drains up to max_grants ready items when local player is in-world & not in a cutscene.
    // Marks the flag known before returning so the resulting local 0 -> 1 transition never echoes.
    template <typename FlagReader>
    std::vector<SharedItemLot> pop_ready_grants(FlagReader&& read_flag, std::size_t max_grants = 2) {
        std::vector<SharedItemLot> ready;
        while (!pending_grants_.empty() && ready.size() < max_grants) {
            const SharedItemLot msg = pending_grants_.front();
            pending_grants_.pop_front();
            if (read_flag(msg.flag_id)) {
                known_flags_.insert(msg.flag_id);
                continue;  // Already owned locally: never duplicate!
            }
            known_flags_.insert(msg.flag_id);
            ready.push_back(msg);
        }
        return ready;
    }

private:
    struct OutboundItem {
        SharedItemLot msg;
        std::uint64_t next_send_ms = 0;
        std::uint64_t expires_ms = 0;
    };

    std::vector<CatalogEntry> catalog_;
    std::unordered_map<std::uint32_t, std::uint32_t> lot_to_flag_;
    std::unordered_set<std::uint32_t> known_flags_;
    std::unordered_set<std::uint32_t> seen_remote_flags_;
    std::deque<SharedItemLot> pending_grants_;
    std::deque<OutboundItem> recent_outbound_;
    std::uint32_t next_seq_ = 0;
    bool baseline_ready_ = false;
};

}  // namespace sekiro106::item_sync
