#include "item_sync_model.hpp"

#include <iostream>
#include <unordered_map>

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
    using namespace sekiro106::item_sync;

    // 1. Wire codec round-trip & invalid rejection.
    const SharedItemLot valid{11000100u, 51100100u, 7u};
    std::array<std::uint8_t, kWireSize> wire{};
    CHECK(encode_shared_item_lot(valid, wire));
    SharedItemLot decoded{};
    CHECK(decode_shared_item_lot(wire.data(), wire.size(), decoded) && decoded == valid);
    CHECK(!encode_shared_item_lot({0u, 51100100u, 1u}, wire));
    CHECK(!encode_shared_item_lot({11000100u, 0u, 1u}, wire));
    CHECK(!encode_shared_item_lot({11000100u, 51100100u, 0u}, wire));
    CHECK(!decode_shared_item_lot(nullptr, kWireSize, decoded));
    CHECK(!decode_shared_item_lot(wire.data(), 8, decoded));

    // 2. Baseline flags already set at session start are NEVER broadcast retroactively.
    ItemLotSyncModel host;
    host.set_catalog({
        {1001u, 50001u},
        {1002u, 50002u},
        {1003u, 50003u},
        {100000000u, 50004u},  // NG+ / invalid high lot ID filtered out
        {0u, 50005u},          // zero lot ID filtered out
    });
    CHECK(host.catalog().size() == 3);

    std::unordered_map<std::uint32_t, bool> host_flags{{50001u, true}, {50002u, false}, {50003u, false}};
    const auto read_host = [&](std::uint32_t f) { return host_flags[f]; };

    CHECK(!host.baseline_ready());
    CHECK(host.observe_local_flags(read_host, 1000).empty());
    CHECK(host.baseline_ready());
    CHECK(host.observe_local_flags(read_host, 1250).empty());

    // 3. Live 0 -> 1 rising edge during session triggers immediate broadcast + resilient rebroadcasts.
    host_flags[50002u] = true;
    const auto emitted = host.observe_local_flags(read_host, 2000);
    CHECK(emitted.size() == 1);
    CHECK(emitted[0].item_lot_id == 1002u && emitted[0].flag_id == 50002u && emitted[0].seq == 1u);
    CHECK(host.observe_local_flags(read_host, 2250).empty());  // No duplicate emit on next scan.

    // Rebroadcast fires after kBroadcastIntervalMs, stops after kBroadcastLifetimeMs.
    CHECK(host.poll_rebroadcasts(2500).empty());
    const auto reb = host.poll_rebroadcasts(3200);
    CHECK(reb.size() == 1 && reb[0] == emitted[0]);
    CHECK(host.poll_rebroadcasts(2000 + kBroadcastLifetimeMs + 100).empty());

    // 4. Receiver validates strictly against local catalog (rejects unknown lot or mismatched flag).
    ItemLotSyncModel client;
    client.set_catalog({{1001u, 50001u}, {1002u, 50002u}, {1003u, 50003u}});
    CHECK(!client.receive_remote({9999u, 50002u, 1u}));   // unknown lot
    CHECK(!client.receive_remote({1002u, 50003u, 1u}));   // mismatched flag
    CHECK(client.receive_remote(emitted[0]));             // valid
    CHECK(!client.receive_remote(emitted[0]));            // deduplicated
    CHECK(client.pending_grant_count() == 1);

    // 5. Client already owns 50001u, does not own 50002u -> grants 1002u only, zero echo back!
    std::unordered_map<std::uint32_t, bool> client_flags{{50001u, true}, {50002u, false}, {50003u, false}};
    const auto read_client = [&](std::uint32_t f) { return client_flags[f]; };
    CHECK(client.observe_local_flags(read_client, 1000).empty());

    // Already-owned remote lot is silently skipped (no duplicate grant).
    CHECK(client.receive_remote({1001u, 50001u, 2u}));
    const auto grants = client.pop_ready_grants(read_client, 4);
    CHECK(grants.size() == 1 && grants[0].item_lot_id == 1002u);
    CHECK(client.pending_grant_count() == 0);

    // Simulate AwardItemLot setting client's flag 50002u -> must NOT echo back!
    client_flags[50002u] = true;
    CHECK(client.observe_local_flags(read_client, 3500).empty());

    std::cout << failures << " failures\n";
    return failures != 0;
}
