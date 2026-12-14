#include "sekiro_1_06_state_relay.hpp"
#include "sekiro_1_06_state_hp.hpp"

#include "game_memory.hpp"

#include <cstring>
#include <deque>
#include <mutex>

// Exact-build facts. Profile: sekiro.exe 1.6.0.0, SHA-256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
// Provenance: analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 4f (static decompilation of
// FUN_1407eeb50, FUN_1408da080, FUN_1407ec250, FUN_1408d8050, FUN_141061700/810; live probe of
// the loopback ring showing a 76-byte type-1 message per frame from the local player).

namespace sekiro106::state_relay {
namespace {

constexpr std::uintptr_t kPlayerDebugSessionVtableRva = 0x2B86048;
constexpr std::uintptr_t kNetworkManipulatorVtableRva = 0x29D4530;
constexpr std::size_t kSessionSlotCount = 12;      // PlayerSession interface
constexpr std::size_t kSendSlot = 1;               // (self, buf, size, type)
constexpr std::size_t kReceiveSlot = 6;            // (self, out, buffer, type) -> out
constexpr std::size_t kHitSlot = 4;                // (self, record) hit report, 0xC0 bytes
constexpr std::uintptr_t kPlayerSessionOffset = 0x2038;    // in PlayerIns
constexpr std::uintptr_t kManipulatorOffset = 0x58;        // in PlayerIns
constexpr std::uintptr_t kNetStateOffset = 0x340;          // in NetworkManipulator
constexpr std::uintptr_t kNetStateHolderOffset = 0x1E0;    // in the net state object
constexpr std::uintptr_t kHolderSessionOffset = 0x18;      // in the holder
constexpr std::size_t kMaxInboundPackets = 64;
// A remote player whose session has no peer key (our PlayerDebugSession avatar) is displaced by
// FUN_1408dd290 every time a state message is decoded: a debug-loopback feature that rings clones
// around the player at this radius (metres). It is read nowhere else; zero removes the offset.
constexpr std::uintptr_t kDebugCloneRadiusRva = 0x3B02ED0;
constexpr float kDebugCloneRadiusDefault = 2.0f;

// The engine's receive buffer descriptor and result (FUN_141061b40 / FUN_14105e420).
struct ReceiveBuffer {
    void* data;
    std::uint64_t capacity;  // low 32 bits used
};
struct ReceiveResult {
    void* data;
    std::uint64_t capacity;
    std::uint64_t size;      // low 32 bits used
};

using SendFn = void (*)(void* self, const void* buffer, std::uint32_t size, std::uint32_t type);

// A vtable copy: [0] is the RTTI locator that precedes the original vtable, [1..] the slots.
struct VtableCopy {
    std::array<std::uintptr_t, kSessionSlotCount + 1> entries{};
    std::uintptr_t original = 0;  // original vtable address
    std::uintptr_t object = 0;    // session object currently carrying the copy
    [[nodiscard]] std::uintptr_t table() const noexcept {
        return reinterpret_cast<std::uintptr_t>(&entries[1]);
    }
};

struct TimedPacket {
    unsigned long long release_ms;
    StatePacket packet;
};

std::mutex g_mutex;
VtableCopy g_local;
VtableCopy g_remote;
SendFn g_original_send = nullptr;
std::deque<TimedPacket> g_outbound;
std::deque<TimedPacket> g_inbound_state;     // type 1
std::deque<TimedPacket> g_inbound_behavior;  // type 0x18
Stats g_stats;
std::array<std::uint64_t, kTypeCount> g_receive_by_type{};
std::array<std::uint64_t, kTypeCount> g_local_sends_by_type{};
bool g_loopback = false;
std::uint32_t g_loopback_delay_ms = 0;
float g_loopback_offset_x = 0.0f;

std::uintptr_t module_base() noexcept {
    return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
}


std::uintptr_t debug_session_of(std::uintptr_t player) noexcept {
    std::uintptr_t session = 0;
    std::uintptr_t vtable = 0;
    if (!read_value(player + kPlayerSessionOffset, session) || session == 0 ||
        !read_value(session, vtable) || vtable != module_base() + kPlayerDebugSessionVtableRva) {
        return 0;
    }
    return session;
}

bool install_copy(VtableCopy& copy, std::uintptr_t session) noexcept {
    std::uintptr_t vtable = 0;
    if (!read_value(session, vtable)) return false;
    for (std::size_t i = 0; i < copy.entries.size(); ++i) {
        if (!read_value(vtable - sizeof(std::uintptr_t) + i * sizeof(std::uintptr_t),
                        copy.entries[i])) {
            return false;
        }
    }
    copy.original = vtable;
    return true;
}

std::deque<TimedPacket>& inbound_queue(std::uint32_t type) {
    return type == kBehaviorMessageType ? g_inbound_behavior : g_inbound_state;
}

void enqueue_locked(std::deque<TimedPacket>& queue, const StatePacket& packet,
                    unsigned long long release_ms) {
    if (!packet.size || packet.size > packet.bytes.size()) {
        ++g_stats.dropped;
        return;
    }
    if (queue.size() >= kMaxInboundPackets) {
        queue.pop_front();
        ++g_stats.dropped;
    }
    queue.push_back({release_ms, packet});
}

void discard_expired(std::deque<TimedPacket>& queue, unsigned long long now) {
    while (!queue.empty() && now >= queue.front().release_ms + kPacketLifetimeMs) {
        queue.pop_front();
        ++g_stats.dropped;
    }
}

void tap_send(void* self, const void* buffer, std::uint32_t size, std::uint32_t type) {
    if (type < kTypeCount) {
        std::lock_guard lock(g_mutex);
        ++g_local_sends_by_type[type];
    }
    if (is_relayed_type(type) && buffer != nullptr && size != 0 && size <= kMaxStatePacketSize) {
        StatePacket packet;
        packet.type = type;
        packet.size = size;
        std::memcpy(packet.bytes.data(), buffer, size);
        std::lock_guard lock(g_mutex);
        ++g_stats.tapped;
        if (g_loopback) {
            const auto offset = type == kStateMessageType
                ? avatar_vitals::parse_player_layout({packet.bytes.data(), size}).position_offset : 0;
            if (offset != 0) {
                float x = 0.0f;
                std::memcpy(&x, packet.bytes.data() + offset, sizeof(x));
                x += g_loopback_offset_x;
                std::memcpy(packet.bytes.data() + offset, &x, sizeof(x));
            }
            enqueue_locked(inbound_queue(type), packet, GetTickCount64() + g_loopback_delay_ms);
        } else {
            enqueue_locked(g_outbound, packet, GetTickCount64());
        }
    }
    // Keep the engine's own behaviour (its debug loopback ring) intact.
    if (g_original_send != nullptr) g_original_send(self, buffer, size, type);
}

// Replaces slot 4 of the remote player's session: the engine reports a hit the local player landed
// on the remote player. It goes to the peer, whose player takes it.
void capture_hit(void* /*self*/, const void* record) {
    if (record == nullptr) return;
    StatePacket packet;
    packet.type = kHitMessageType;
    packet.size = kHitMessageSize;
    std::memcpy(packet.bytes.data(), record, kHitMessageSize);
    std::lock_guard lock(g_mutex);
    ++g_stats.hits_captured;
    enqueue_locked(g_outbound, packet, GetTickCount64());
}

ReceiveResult* feed_receive(void* /*self*/, ReceiveResult* out, const ReceiveBuffer* buffer,
                            std::uint32_t type) {
    out->data = nullptr;
    out->capacity = 0;
    out->size = 0;
    std::lock_guard lock(g_mutex);
    ++g_stats.receive_calls;
    if (type < kTypeCount) ++g_receive_by_type[type];
    // Only relayed types are answered. Every other type reads as "nothing queued", which keeps
    // the remote from draining the engine's shared debug ring.
    if (!is_relayed_type(type) || buffer == nullptr || buffer->data == nullptr) return out;
    std::deque<TimedPacket>& queue = inbound_queue(type);
    const auto now = GetTickCount64();
    discard_expired(queue, now);
    if (queue.empty() || queue.front().release_ms > now) return out;
    const StatePacket& packet = queue.front().packet;
    if (packet.size <= static_cast<std::uint32_t>(buffer->capacity)) {
        std::memcpy(buffer->data, packet.bytes.data(), packet.size);
        // Capacity is known only after creation. Scale the copy the engine actually
        // consumes, never the source packet or the character's HP after decoding.
        if (!g_loopback && type == kStateMessageType && g_stats.avatar_max_hp &&
            avatar_vitals::normalize_state_hp(
                {static_cast<std::uint8_t*>(buffer->data), packet.size}, g_stats.avatar_max_hp)) {
            ++g_stats.hp_scaled;
        }
        out->data = buffer->data;
        out->capacity = buffer->capacity;
        out->size = packet.size;
        ++g_stats.fed;
    } else {
        ++g_stats.dropped;
    }
    queue.pop_front();
    return out;
}

void restore(VtableCopy& copy) noexcept {
    std::uintptr_t vtable = 0;
    if (copy.object != 0 && read_value(copy.object, vtable) && vtable == copy.table()) {
        *reinterpret_cast<volatile std::uintptr_t*>(copy.object) = copy.original;
    }
    copy.object = 0;
}

}  // namespace

bool attach_local(std::uintptr_t local_player) noexcept {
    const std::uintptr_t session = debug_session_of(local_player);
    if (session == 0) return false;
    std::lock_guard lock(g_mutex);
    if (g_local.original == 0) {
        if (!install_copy(g_local, session)) return false;
        g_original_send = reinterpret_cast<SendFn>(g_local.entries[1 + kSendSlot]);
        g_local.entries[1 + kSendSlot] = reinterpret_cast<std::uintptr_t>(&tap_send);
    }
    *reinterpret_cast<volatile std::uintptr_t*>(session) = g_local.table();
    g_local.object = session;
    g_stats.local_attached = true;
    return true;
}

bool attach_remote(std::uintptr_t remote_player) noexcept {
    const std::uintptr_t session = debug_session_of(remote_player);
    if (session == 0) return false;
    // The NetworkManipulator must read from this very session: manipulator -> net state ->
    // holder -> session.
    std::uintptr_t manipulator = 0, manipulator_vtable = 0, net_state = 0, holder = 0,
                   holder_session = 0;
    if (!read_value(remote_player + kManipulatorOffset, manipulator) ||
        !read_value(manipulator, manipulator_vtable) ||
        manipulator_vtable != module_base() + kNetworkManipulatorVtableRva ||
        !read_value(manipulator + kNetStateOffset, net_state) || net_state == 0 ||
        !read_value(net_state + kNetStateHolderOffset, holder) ||
        !read_value(holder + kHolderSessionOffset, holder_session) || holder_session != session) {
        return false;
    }
    std::lock_guard lock(g_mutex);
    if (g_remote.original == 0) {
        if (!install_copy(g_remote, session)) return false;
        g_remote.entries[1 + kReceiveSlot] = reinterpret_cast<std::uintptr_t>(&feed_receive);
        g_remote.entries[1 + kHitSlot] = reinterpret_cast<std::uintptr_t>(&capture_hit);
    }
    *reinterpret_cast<volatile std::uintptr_t*>(session) = g_remote.table();
    g_remote.object = session;
    g_stats.remote_attached = true;
    float radius = 0.0f;
    const std::uintptr_t radius_address = module_base() + kDebugCloneRadiusRva;
    if (read_value(radius_address, radius) && radius == kDebugCloneRadiusDefault) {
        *reinterpret_cast<volatile float*>(radius_address) = 0.0f;
    }
    return true;
}

void maintain(std::uintptr_t local_player) noexcept {
    bool attached = false;
    {
        std::lock_guard lock(g_mutex);
        attached = g_stats.local_attached;
    }
    if (!attached || local_player == 0) return;
    std::uintptr_t session = 0;
    if (!read_value(local_player + kPlayerSessionOffset, session) || session == 0) return;
    std::uintptr_t vtable = 0;
    if (read_value(session, vtable) && vtable != g_local.table()) attach_local(local_player);
}

void set_avatar_max_hp(std::int32_t maximum) noexcept {
    std::lock_guard lock(g_mutex);
    g_stats.avatar_max_hp = maximum > 0 && maximum <= UINT16_MAX
        ? static_cast<std::uint16_t>(maximum) : 0;
}

void forget_remote() noexcept {
    std::lock_guard lock(g_mutex);
    g_remote.object = 0;
    g_stats.avatar_max_hp = 0;
    g_stats.remote_attached = false;
    g_inbound_state.clear();
    g_inbound_behavior.clear();
}

void detach_all() noexcept {
    std::lock_guard lock(g_mutex);
    restore(g_local);
    restore(g_remote);
    g_stats.local_attached = false;
    g_stats.avatar_max_hp = 0;
    g_stats.remote_attached = false;
    g_inbound_state.clear();
    g_inbound_behavior.clear();
    g_outbound.clear();
}

void set_loopback(bool enabled, std::uint32_t delay_ms, float offset_x) noexcept {
    std::lock_guard lock(g_mutex);
    g_loopback = enabled;
    g_loopback_delay_ms = delay_ms;
    g_loopback_offset_x = offset_x;
}

bool pop_outbound(StatePacket& packet) noexcept {
    std::lock_guard lock(g_mutex);
    discard_expired(g_outbound, GetTickCount64());
    if (g_outbound.empty()) return false;
    packet = g_outbound.front().packet;
    g_outbound.pop_front();
    return true;
}

void push_outbound(const StatePacket& packet) noexcept {
    std::lock_guard lock(g_mutex);
    enqueue_locked(g_outbound, packet, GetTickCount64());
}

void push_inbound(const StatePacket& packet) noexcept {
    std::lock_guard lock(g_mutex);
    if (is_relayed_type(packet.type))
        enqueue_locked(inbound_queue(packet.type), packet, GetTickCount64());
}

bool latest_inbound_position(float (&position)[3]) noexcept {
    std::lock_guard lock(g_mutex);
    discard_expired(g_inbound_state, GetTickCount64());
    for (auto it = g_inbound_state.rbegin(); it != g_inbound_state.rend(); ++it) {
        const auto& packet = it->packet;
        if (packet.size <= packet.bytes.size() &&
            avatar_vitals::read_state_position({packet.bytes.data(), packet.size}, position)) return true;
    }
    return false;
}

Stats stats() noexcept {
    std::lock_guard lock(g_mutex);
    return g_stats;
}

std::array<std::uint64_t, kTypeCount> local_sends_by_type() noexcept {
    std::lock_guard lock(g_mutex);
    return g_local_sends_by_type;
}

std::array<std::uint64_t, kTypeCount> receive_calls_by_type() noexcept {
    std::lock_guard lock(g_mutex);
    return g_receive_by_type;
}

}  // namespace sekiro106::state_relay
