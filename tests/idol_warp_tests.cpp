#include "idol_warp_model.hpp"

#include <iostream>

namespace {

int failures = 0;
#define CHECK(expr)                                                     \
    do {                                                                \
        if (!(expr)) {                                                  \
            std::cerr << __LINE__ << ": FAIL: " #expr "\n";             \
            ++failures;                                                 \
        }                                                               \
    } while (false)

}  // namespace

int main() {
    using namespace sekiro106::idol_warp;

    // 1. Map ID derivation & wire codec validation.
    CHECK(map_id_from_bonfire_entity(1102957u) == 0x0B000000u);  // m11_00 Ashina Outskirts
    CHECK(map_id_from_bonfire_entity(1111951u) == 0x0B010000u);  // m11_01 Ashina Castle

    const HostIdolWarp warp{0x0B010000u, 1111951u, 0u, 1u};
    std::array<std::uint8_t, kWireSize> wire{};
    CHECK(encode_host_idol_warp(warp, wire));
    HostIdolWarp decoded{};
    CHECK(decode_host_idol_warp(wire.data(), wire.size(), decoded) && decoded == warp);

    // Reject unknown map ID, bogus bonfire ID, zero seq, bad size.
    CHECK(!encode_host_idol_warp({0x99990000u, 1111951u, 0u, 1u}, wire));
    CHECK(!encode_host_idol_warp({0x0B010000u, 42u, 0u, 1u}, wire));
    CHECK(!encode_host_idol_warp({0x0B010000u, 1111951u, 0u, 0u}, wire));
    CHECK(!decode_host_idol_warp(nullptr, kWireSize, decoded));
    CHECK(!decode_host_idol_warp(wire.data(), 12, decoded));

    // 2. Host baseline Idol is NEVER broadcast; travel to a new Idol triggers broadcast + rebroadcast.
    IdolWarpModel host;
    HostWarpObservation initial{};
    initial.last_bonfire_id = 1102957;  // Dilapidated Temple / Outskirts baseline
    CHECK(!host.observe_host(initial, 1000).has_value());
    CHECK(!host.observe_host(initial, 1200).has_value());

    // Host initiates travel to Ashina Castle (m11_01, bonfire 1111951).
    HostWarpObservation travel = initial;
    travel.next_map_id = 0x0B010000u;
    travel.warp_bonfire_id = 1111951;
    const auto msg = host.observe_host(travel, 2000);
    CHECK(msg.has_value());
    CHECK(msg->map_id == 0x0B010000u && msg->bonfire_entity_id == 1111951u && msg->seq == 1u);
    CHECK(!host.observe_host(travel, 2100).has_value());  // Deduplicated while warp stays queued.

    // Rebroadcast fires every kBroadcastIntervalMs until kBroadcastLifetimeMs.
    CHECK(!host.poll_host_rebroadcast(2500).has_value());
    const auto reb = host.poll_host_rebroadcast(3000);
    CHECK(reb.has_value() && *reb == *msg);
    CHECK(!host.poll_host_rebroadcast(2000 + kBroadcastLifetimeMs + 100).has_value());

    // 3. Client deduplicates by seq, honors auto_follow vs manual [F8], respects cutscene & cooldown.
    IdolWarpModel client;
    CHECK(client.receive_host_warp(*msg));
    CHECK(!client.receive_host_warp(*msg));  // Duplicate seq rejected.
    CHECK(client.has_pending_warp());

    // Blocked during cutscene or loading screen.
    CHECK(!client.consume_client_warp(false, false, true, false, 3100).has_value());
    CHECK(!client.consume_client_warp(true, true, true, false, 3100).has_value());
    // When auto_follow is OFF, waits for manual [F8] trigger.
    CHECK(!client.consume_client_warp(true, false, false, false, 3100).has_value());
    const auto manual = client.consume_client_warp(true, false, false, true, 3100);
    CHECK(manual.has_value() && *manual == *msg);
    CHECK(!client.has_pending_warp());

    // Cooldown prevents double-warping during load transition.
    const HostIdolWarp warp2{0x0B000000u, 1102957u, 0u, 2u};
    CHECK(client.receive_host_warp(warp2));
    CHECK(!client.consume_client_warp(true, false, true, false, 3100 + 2000).has_value());
    const auto auto_w = client.consume_client_warp(true, false, true, false,
                                                   3100 + kClientWarpCooldownMs);
    CHECK(auto_w.has_value() && *auto_w == warp2);

    std::cout << failures << " failures\n";
    return failures != 0;
}
