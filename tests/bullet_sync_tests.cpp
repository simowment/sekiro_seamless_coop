#include "bullet_sync_model.hpp"

#include <iostream>
#include <limits>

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
    using namespace sekiro106::bullet_sync;

    // 1. Wire codec round-trip & malformed/NaN rejection.
    BulletSpawnMsg msg{};
    msg.bullet_param_id = 10000100;  // Shuriken-style BulletParam ID
    msg.field0 = 0;
    msg.dummy_poly_id = 120;
    msg.target_entity_id = -1;
    msg.field6 = -1;
    msg.field7 = 0;
    msg.field6c = 1;
    msg.flags = kFlagTargetIsPeer;
    for (std::size_t i = 0; i < kTransformFloatCount; ++i) {
        msg.transform[i] = static_cast<float>(i) * 0.5f - 3.0f;
    }

    std::array<std::uint8_t, kWireSize> wire{};
    CHECK(encode_bullet_spawn(msg, wire));
    BulletSpawnMsg decoded{};
    CHECK(decode_bullet_spawn(wire.data(), wire.size(), decoded) && decoded == msg);

    // Reject non-positive bullet ID, NaN/Inf/huge floats, null/short buffer.
    auto bad_id = msg;
    bad_id.bullet_param_id = 0;
    CHECK(!encode_bullet_spawn(bad_id, wire));
    auto bad_nan = msg;
    bad_nan.transform[5] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!encode_bullet_spawn(bad_nan, wire));
    auto bad_huge = msg;
    bad_huge.transform[2] = 500000.0f;
    CHECK(!encode_bullet_spawn(bad_huge, wire));
    CHECK(!decode_bullet_spawn(nullptr, kWireSize, decoded));
    CHECK(!decode_bullet_spawn(wire.data(), 64, decoded));

    // 2. Emitter tracking deduplicates active emitters, ignores non-local owners, prunes ended IDs.
    BulletSyncModel model;
    model.begin_frame();
    CHECK(!model.observe_active_emitter(0u, true));          // invalid 0
    CHECK(!model.observe_active_emitter(0xFFFFFFFFu, true)); // invalid sentinel
    CHECK(!model.observe_active_emitter(10u, false));        // enemy emitter ignored
    CHECK(model.observe_active_emitter(11u, true));          // fresh local player emitter
    CHECK(!model.observe_active_emitter(11u, true));         // duplicate same frame
    model.end_frame();

    // Next frame: 11 still active -> no re-emit; 12 spawns -> emit.
    model.begin_frame();
    CHECK(!model.observe_active_emitter(11u, true));
    CHECK(model.observe_active_emitter(12u, true));
    model.end_frame();

    // Frame 3: 11 despawned, 12 still active -> 11 pruned so recycled ID 11 can emit again later.
    model.begin_frame();
    CHECK(!model.observe_active_emitter(12u, true));
    model.end_frame();
    model.begin_frame();
    CHECK(model.observe_active_emitter(11u, true));
    model.end_frame();

    // 3. Inbound rate limiter caps floods within kRateWindowMs and resets next window.
    for (std::uint32_t i = 0; i < kMaxSpawnsPerWindow; ++i) {
        CHECK(model.allow_inbound_spawn(5000));
    }
    CHECK(!model.allow_inbound_spawn(5500));
    CHECK(model.allow_inbound_spawn(5000 + kRateWindowMs));

    std::cout << failures << " failures\n";
    return failures != 0;
}
