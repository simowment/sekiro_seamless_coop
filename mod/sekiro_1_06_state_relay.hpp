#pragma once

// Relays the engine's own per-player state packets between a local PlayerIns and a remote one.
//
// Each frame the local player's PadManipulator (vtable slot 11, FUN_1407eeb50) encodes its
// position, rotation, animation and flags into a "type 1" message and hands it to its
// PlayerSession (vtable slot 1, send). A remote player's NetworkManipulator (vtable slot 9,
// FUN_1407ec250) asks its own PlayerSession for type-1 messages (vtable slot 6, receive) and
// drives the character from them. Offline both sessions are PlayerDebugSession objects.
//
// The relay gives each of the two session objects a private copy of its vtable (no code is
// patched): the local copy taps slot 1, the remote copy answers slot 6 from our inbound queue.
// Evidence: analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 4f.
//
// Threading: attach/detach/maintain run on the game thread. push_inbound/pop_outbound may be
// called from any thread.

#include <array>
#include <cstddef>
#include <cstdint>

namespace sekiro106::state_relay {

inline constexpr std::uint32_t kStateMessageType = 1;      // position, rotation, movement
inline constexpr std::uint32_t kBehaviorMessageType = 0x18; // animation / behavior state
// Hit report: when the local player damages another player's character, the engine hands a
// 0xC0-byte record to that character's PlayerSession (slot 4, type 0x14 in PlayerNetworkSession).
inline constexpr std::uint32_t kHitMessageType = 0x14;
inline constexpr std::uint32_t kHitMessageSize = 0xC0;
// True for the engine message types the relay carries.
constexpr bool is_relayed_type(std::uint32_t type) noexcept {
    return type == kStateMessageType || type == kBehaviorMessageType;
}
inline constexpr std::size_t kMaxStatePacketSize = 0x400;  // receive buffer the engine offers
inline constexpr std::uint64_t kPacketLifetimeMs = 650;

struct StatePacket {
    std::uint32_t type = kStateMessageType;
    std::uint32_t size = 0;
    std::array<std::uint8_t, kMaxStatePacketSize> bytes{};
};

struct Stats {
    std::uint64_t tapped = 0;          // relayed messages captured from the local player
    std::uint64_t fed = 0;             // relayed messages handed to the remote player
    std::uint64_t receive_calls = 0;   // remote receive calls (all types)
    std::uint64_t dropped = 0;         // queue overflow, malformed or expired packets
    std::uint64_t hits_captured = 0;   // hit reports the engine addressed to the remote player
    std::uint64_t hp_scaled = 0;
    std::uint16_t avatar_max_hp = 0;
    bool local_attached = false;
    bool remote_attached = false;
};

// Game thread. Replace the session vtable of the local player / the given remote player.
// Return false (and change nothing) when a guard fails.
bool attach_local(std::uintptr_t local_player) noexcept;
bool attach_remote(std::uintptr_t remote_player) noexcept;

// Game thread. Re-attach the tap when the engine has recreated the local player (death, load).
void maintain(std::uintptr_t local_player) noexcept;

// Game thread: the receiver uses the current avatar's HP capacity, even for
// packets buffered before it existed. Zero means no verified capacity.
void set_avatar_max_hp(std::int32_t maximum) noexcept;

// Game thread. The remote player is gone (the engine destroyed it): forget its session without
// touching it, so a new avatar can be attached.
void forget_remote() noexcept;

// Game thread. Restore the original vtables of objects still carrying ours.
void detach_all() noexcept;

// Loopback test: every tapped packet is queued for the remote after `delay_ms`, with its world
// position moved by `offset_x` metres. Disabled by default.
void set_loopback(bool enabled, std::uint32_t delay_ms, float offset_x) noexcept;

// Any thread. Outbound: packets tapped from the local player, oldest first.
bool pop_outbound(StatePacket& packet) noexcept;
// Any thread. Queues a mod-defined message (not an engine message) for the peer.
void push_outbound(const StatePacket& packet) noexcept;
// Any thread. Inbound: packets for the remote player.
void push_inbound(const StatePacket& packet) noexcept;

[[nodiscard]] Stats stats() noexcept;
// Any thread. World position (x, y, z) carried by the newest queued state message from the peer.
bool latest_inbound_position(float (&position)[3]) noexcept;
// Number of remote receive calls per message type (index < kTypeCount).
inline constexpr std::size_t kTypeCount = 0x4E;
[[nodiscard]] std::array<std::uint64_t, kTypeCount> receive_calls_by_type() noexcept;
// Number of messages the local player sent, per type (diagnostics).
[[nodiscard]] std::array<std::uint64_t, kTypeCount> local_sends_by_type() noexcept;

}  // namespace sekiro106::state_relay
