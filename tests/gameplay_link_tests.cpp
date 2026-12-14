#include "gameplay_link.hpp"
#include "coop_session_events.hpp"
#include "idol_warp_model.hpp"
#include "item_sync_model.hpp"
#include "world_state.hpp"
#include "world_sync_apply.hpp"
#include "coop/session.hpp"

#include <chrono>
#include <iostream>
#include <thread>

namespace {

using mod_messages::GameplayLink;
using namespace sekiro106::state_relay;

int failures = 0;
#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; ++failures; } } while (false)

void exercise_reload() {
    GameplayLink a, b;
    a.set_world(1, 10);
    b.set_world(2, 10);
    for (unsigned i = 0; i < 4; ++i) {
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
    }
    CHECK(a.ready() && b.ready());
    StatePacket full{kStateMessageType, kMaxStatePacketSize};
    full.bytes.back() = 0xff;
    a.queue(full, 8);
    for (auto& bytes : a.flush(8)) {
        CHECK(bytes.size() == GameplayLink::kHeaderSize + kMaxStatePacketSize);
        bytes.push_back(std::byte{1});
        CHECK(!b.receive(bytes, 8));
        bytes.pop_back();
        const auto valid = b.receive(bytes, 8);
        CHECK(valid && valid->bytes.back() == 0xff);
    }
    CHECK(b.stats().rejected == 1 && a.stats().dropped == 0);
    StatePacket packet{kHitMessageType, kHitMessageSize};
    a.queue(packet, 10);
    auto old = a.flush(10);
    CHECK(old.size() == 1);
    b.set_world(0, 0);
    CHECK(!b.ready());
    for (const auto& bytes : old) CHECK(!b.receive(bytes, 11));
    b.set_world(2, 11);
    for (unsigned i = 20; i < 24; ++i) {
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
    }
    CHECK(a.different_area() && b.different_area());
    CHECK(!a.ready() && !b.ready() && a.pending() == 0);
    // Cross-area events (0x8B item_sync, 0x8C idol_warp) MUST still pass when echoed across areas!
    {
        StatePacket item_pkt{sekiro106::item_sync::kMessageType, sekiro106::item_sync::kWireSize};
        item_pkt.bytes[0] = 0x5A;
        a.queue(item_pkt, 25);
        bool got_item = false;
        for (auto& bytes : a.flush(25)) {
            const auto rx = b.receive(bytes, 25);
            if (rx && rx->type == sekiro106::item_sync::kMessageType && rx->bytes[0] == 0x5A) {
                got_item = true;
            }
        }
        CHECK(got_item);
        StatePacket warp_pkt{sekiro106::idol_warp::kMessageType, sekiro106::idol_warp::kWireSize};
        warp_pkt.bytes[0] = 0x33;
        a.queue(warp_pkt, 26);
        bool got_warp = false;
        for (auto& bytes : a.flush(26)) {
            const auto rx = b.receive(bytes, 26);
            if (rx && rx->type == sekiro106::idol_warp::kMessageType && rx->bytes[0] == 0x33) {
                got_warp = true;
            }
        }
        CHECK(got_warp);
    }
    a.set_world(3, 11);
    for (unsigned i = 30; i < 34; ++i) {
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
    }
    CHECK(a.ready() && b.ready());
    for (const auto& bytes : old) CHECK(!b.receive(bytes, 34));
    CHECK(b.stats().delivered == 0);

    // Same object and area, but a new life. A delayed hit must not follow the revival.
    a.queue(packet, 40);
    auto before_revive = a.flush(40);
    CHECK(!b.set_world(2, 11, false));
    CHECK(b.set_world(2, 11, true));
    CHECK(!b.ready());
    for (const auto& bytes : before_revive) CHECK(!b.receive(bytes, 41));
    for (unsigned i = 50; i < 54; ++i) {
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
    }
    CHECK(a.ready() && b.ready() && !a.pending());

    // A resumed transport session retains its id. Both sides can reconnect from
    // the same area without accepting packets from the previous handshake.
    a.queue(packet, 60);
    const auto previous_session = a.flush(60);
    b.restart();
    for (const auto& bytes : previous_session) CHECK(!b.receive(bytes, 61));
    for (unsigned i = 70; i < 74; ++i) {
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
    }
    CHECK(a.ready() && b.ready() && !a.pending());
    a.queue(packet, 80);
    for (unsigned i = 0; i < 75; ++i) a.queue(packet, 81);
    CHECK(a.pending() == 48 && a.stats().dropped == 28);
    for (auto& bytes : a.flush(900)) CHECK(!b.receive(bytes, 900));
    CHECK(!a.pending() && a.stats().expired == 48);
    a.queue(packet, 910);
    for (auto& bytes : a.flush(910)) CHECK(b.receive(bytes, 910).has_value());
    CHECK(b.stats().delivered == 1);
    // Same map and character: entering and leaving a scene invalidate both queues.
    a.queue(packet, 915);
    const auto pre_scene = a.flush(915);
    CHECK(b.set_world(2, 11, true, true));
    for (auto& bytes : b.flush(920)) a.receive(bytes, 920);
    CHECK(a.peer_in_cutscene() && !a.ready() && !b.ready() && a.pending() == 0);
    CHECK(!a.different_area() && !b.set_world(2, 11, true, true));
    CHECK(b.set_world(2, 11));
    for (unsigned i = 930; i < 934; ++i) {
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
    }
    CHECK(!a.peer_in_cutscene() && a.ready() && b.ready());
    for (const auto& bytes : pre_scene) CHECK(!b.receive(bytes, 934));
    CHECK(b.stats().delivered == 1);

    a.queue(packet, 940);
    const auto buffered = a.flush(940);
    CHECK(!b.expire_peer(1800));
    CHECK(b.expire_peer(2300) && !b.ready());
    CHECK(!b.expire_peer(2301) && b.stats().stalls == 1);
    for (const auto& bytes : buffered) CHECK(!b.receive(bytes, 2301));
    for (unsigned i = 2302; i < 2306; ++i) {
        for (auto& bytes : b.flush(i)) a.receive(bytes, i);
        for (auto& bytes : a.flush(i)) b.receive(bytes, i);
    }
    CHECK(a.ready() && b.ready() && !a.pending() && b.stats().delivered == 1);
}

void exercise_campaign() {
    using namespace sekiro106::world_sync;
    unsigned idols = 0, encounters = 0, pickups = 0, interactions = 0, stories = 0;
    for (const auto& area : kAreas) {
        CHECK(find_area(area.key()) == &area);
        idols += area.idol_count;
        encounters += area.encounter_count;
        const auto* flags = find_milestones(area.key());
        CHECK(flags);
        if (!flags) continue;
        pickups += flags->treasure_count;
        interactions += flags->interaction_count;
        stories += flags->story_count;
        WorldState state{};
        for (unsigned i = 0; i < flags->treasure_count; ++i) {
            const auto id = flags->treasures[i];
            CHECK(id && (i == 0 || id > flags->treasures[i - 1]));
            const auto region = id / 10000 % 1000;
            CHECK(region == 0 || region == area.map * 10u + area.block);
            state.pickups[i / 32] |= 1u << (i % 32);
        }
        CHECK(!valid_world(area, state));
        state.pickups_valid = 1;
        CHECK(state.pickup_count() == flags->treasure_count && valid_world(area, state));
        auto invalid = state;
        invalid.pickups.back() |= 1u << 31;
        CHECK(!valid_world(area, invalid));
        invalid = state;
        invalid.interactions = static_cast<std::uint16_t>(1u << flags->interaction_count);
        CHECK(!valid_world(area, invalid));
        invalid = state;
        invalid.stories = static_cast<std::uint16_t>(1u << flags->story_count);
        CHECK(!valid_world(area, invalid));
        state.idols = static_cast<std::uint16_t>((1u << area.idol_count) - 1);
        state.encounters = static_cast<std::uint16_t>((1u << area.encounter_count) - 1);
        CHECK(valid_world(area, state));
        ++state.idols;
        CHECK(!valid_world(area, state));
        for (unsigned i = 0; i < std::size(kBosses); ++i) {
            const auto& boss = kBosses[i];
            const bool here = boss.map == area.map && boss.block == area.block;
            WorldState fight{};
            fight.active = 1u << i;
            CHECK(valid_world(area, fight) == here);
            fight.phases = fight.active;
            CHECK(valid_world(area, fight) == (here && boss.phase));
            fight.resolved = fight.active;
            CHECK(!valid_world(area, fight));
            fight.active = 0;
            CHECK(!valid_world(area, fight));
        }
    }
    CHECK(idols == 55 && encounters == 55 && find_area(0) == nullptr);
    CHECK(pickups == 582 && interactions == 16 && stories == 15);
    Snapshot temple{0x0b00, 0x0b00, {}, {}, true, true};
    CHECK(temple.can_regroup() && temple.can_share_enemy(2093));
    CHECK(!temple.can_share_enemy(2048 + 123));
    temple.local.active = 1;
    CHECK(!temple.can_share_enemy(2093) && !temple.can_regroup());
    temple.peer.active = 1;
    CHECK(temple.can_share_enemy(2048 + 123) && !temple.can_regroup());
    temple.peer_valid = false;
    CHECK(!temple.can_share_enemy(2048 + 123));
    Snapshot castle{0x0b01, 0x0b01, {}, {}, true, true};
    castle.local.active = castle.peer.active = 1u << 2;
    castle.local.phases = 1u << 2;
    CHECK(!castle.can_share_enemy(264));
    castle.peer.phases = castle.local.phases;
    CHECK(castle.can_share_enemy(264));
}

void exercise_udp_loss() {
    coop::CoopSession host, client;
    coop::SessionConfig config;
    std::string error;
    CHECK(host.start(config, error));
    config.role = coop::SessionRole::client;
    config.remote_port = host.bound_port();
    CHECK(client.start(config, error));
    GameplayLink sender, receiver;
    sender.set_world(1, 10);
    receiver.set_world(2, 10);
    std::vector<std::uint8_t> delivered;
    std::size_t state_packets = 0;
    bool dropped_event = false, dropped_ack = false, queued = false;
    std::vector<std::byte> bytes;
    for (unsigned now = 0; now < 3000; now += 5) {
        host.tick(std::nullopt);
        client.tick(std::nullopt);
        while (host.pop_remote_native_state(bytes)) sender.receive(bytes, now);
        while (client.pop_remote_native_state(bytes)) {
            if (const auto packet = receiver.receive(bytes, now)) {
                if (packet->type == kHitMessageType) delivered.push_back(packet->bytes[0]);
                if (packet->type == kStateMessageType) {
                    CHECK(packet->size == GameplayLink::kPayloadLimit);
                    ++state_packets;
                }
            }
        }
        if (sender.ready() && receiver.ready() && !queued) {
            for (std::uint8_t id = 1; id <= 3; ++id) {
                StatePacket packet{kHitMessageType, kHitMessageSize};
                packet.bytes[0] = id;
                sender.queue(packet, now);
            }
            sender.queue({kStateMessageType, GameplayLink::kPayloadLimit}, now);
            queued = true;
        }
        if (host.state() == coop::SessionState::connected) {
            for (auto& frame : sender.flush(now)) {
                if (queued && frame.size() == GameplayLink::kHeaderSize + kHitMessageSize &&
                    !dropped_event) {
                    dropped_event = true;
                    continue;
                }
                host.queue_native_state(frame);
            }
        }
        if (client.state() == coop::SessionState::connected) {
            for (auto& frame : receiver.flush(now)) {
                if (!delivered.empty() && !dropped_ack) {
                    dropped_ack = true;
                    continue;
                }
                client.queue_native_state(frame);
            }
        }
        if (queued && !sender.pending()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(dropped_event && dropped_ack);
    CHECK(delivered == std::vector<std::uint8_t>({1, 2, 3}));
    CHECK(state_packets == 1);
    CHECK(sender.stats().retried >= 6 && receiver.stats().duplicate >= 3);
    CHECK(sender.pending() == 0 && sender.stats().expired == 0);
    CHECK(host.stats().native_state_sent && client.stats().native_state_received);
}

void exercise_world_flag_planner_and_events() {
    using namespace sekiro106::world_sync;
    using namespace sekiro106::coop_events;

    // 1. Flag ID math matches FUN_1406c63f0 (category=1, map=AA, block=B, page=0, bit=xxx).
    const Area* outskirts = find_area(0x0b00);  // m11_00 (Ashina Outskirts)
    CHECK(outskirts != nullptr);
    CHECK(regional_flag_id(*outskirts, 0) == 11100000u);
    CHECK(regional_flag_id(*outskirts, 605) == 11100605u);
    const Area* castle = find_area(0x0b01);  // m11_01 (Ashina Castle)
    CHECK(castle != nullptr);
    CHECK(regional_flag_id(*castle, 602) == 11110602u);

    // 2. Host never plans writes; disabled or unpaired never plans writes.
    Snapshot snap{0x0b00, 0x0b00, {}, {}, true, true};
    snap.peer.interactions = 0b0011;  // offsets 605, 610 in m11_00
    snap.peer.idols = 0b0001;         // idol 0 -> 11100000
    snap.peer.encounters = 0b0001;    // encounter 300 -> 11100300
    // Boss 0 = Gyoubu (m11_00, completion 9301); Boss 2 = Genichiro (m11_01, completion 9303)
    snap.peer.resolved = (1u << 0) | (1u << 2);
    snap.peer.stories = 0b0001;       // story flag 0 (off by default)

    FlagSyncPolicy policy{};
    CHECK(plan_world_flag_writes(snap, false, policy).empty());  // disabled by default
    policy.enabled = true;
    CHECK(plan_world_flag_writes(snap, true, policy).empty());   // host never writes

    // Cutscene or different area blocks all writes.
    Snapshot in_scene = snap;
    in_scene.cutscene = true;
    CHECK(plan_world_flag_writes(in_scene, false, policy).empty());

    // Client plans interactions, idols, encounters, and ONLY same-area boss (Gyoubu 9301, NOT Genichiro 9303!).
    const auto batch1 = plan_world_flag_writes(snap, false, policy, 10);
    CHECK(batch1.size() == 5);
    CHECK(batch1[0] == (PlannedFlag{11100605u, PlannedFlagKind::interaction}));
    CHECK(batch1[1] == (PlannedFlag{11100610u, PlannedFlagKind::interaction}));
    CHECK(batch1[2] == (PlannedFlag{11100000u, PlannedFlagKind::idol}));
    CHECK(batch1[3] == (PlannedFlag{11100300u, PlannedFlagKind::encounter}));
    CHECK(batch1[4] == (PlannedFlag{9301u, PlannedFlagKind::boss_completion}));

    // Rate limit respects max_per_tick.
    CHECK(plan_world_flag_writes(snap, false, policy, 2).size() == 2);

    // Monotonic 0->1 only: flags already set on client are skipped, and client-only flags are never cleared.
    snap.local.interactions = 0b0101;  // client has bit 0 and bit 2; peer has bit 0 and bit 1
    snap.local.idols = 0b0001;
    snap.local.encounters = 0b0001;
    snap.local.resolved = (1u << 0);
    const auto batch2 = plan_world_flag_writes(snap, false, policy, 10);
    CHECK(batch2.size() == 1 &&
          batch2[0] == (PlannedFlag{11100610u, PlannedFlagKind::interaction}));

    // 3. SessionEvent (0x8A) wire round-trip & malformed rejection.
    const SessionEvent ev{SessionEventKind::idol_rest, 0, 42, 0x0b00};
    std::array<std::uint8_t, kSessionEventWireSize> wire{};
    CHECK(encode_session_event(ev, wire));
    SessionEvent decoded{};
    CHECK(decode_session_event(wire.data(), wire.size(), decoded) && decoded == ev);
    wire[0] = 99;
    CHECK(!decode_session_event(wire.data(), wire.size(), decoded));
    CHECK(!decode_session_event(nullptr, kSessionEventWireSize, decoded));
    CHECK(!decode_session_event(wire.data(), 4, decoded));

    // 4. PlayerLifeTracker distinguishes in-place resurrection vs true death across reload.
    PlayerLifeTracker life;
    CHECK(!life.observe(0x1000, true, 320, 320).has_value());
    CHECK(!life.observe(0x1000, true, 0, 320).has_value());
    CHECK(life.observe(0x1000, true, 160, 320) == SessionEventKind::resurrected);
    // Now die and reload into a new PlayerIns pointer (0x2000) after loading screen (0).
    CHECK(!life.observe(0x1000, true, 0, 320).has_value());
    CHECK(!life.observe(0, false, 0, 0).has_value());
    CHECK(life.observe(0x2000, true, 320, 320) == SessionEventKind::true_death);
    // Normal area travel (alive -> reload -> alive) must NOT emit true_death.
    CHECK(!life.observe(0, false, 0, 0).has_value());
    CHECK(!life.observe(0x3000, true, 320, 320).has_value());

    // 5. Boss banner summary reflects active/phase/synced state accurately.
    Snapshot boss_snap{0x0b01, 0x0b01, {}, {}, true, true};
    CHECK(!summarize_boss_encounter(boss_snap).visible);
    boss_snap.peer.active = 1u << 2;  // Genichiro
    auto banner = summarize_boss_encounter(boss_snap);
    CHECK(banner.visible && !banner.synced && !banner.local_fighting && banner.peer_fighting);
    boss_snap.local.active = 1u << 2;
    banner = summarize_boss_encounter(boss_snap);
    CHECK(banner.visible && banner.synced && !banner.local_phase_two);
    boss_snap.peer.phases = 1u << 2;
    banner = summarize_boss_encounter(boss_snap);
    CHECK(banner.visible && !banner.synced && banner.peer_phase_two);
    boss_snap.local.phases = 1u << 2;
    banner = summarize_boss_encounter(boss_snap);
    CHECK(banner.visible && banner.synced && banner.local_phase_two);
}

}  // namespace

int main() {
    exercise_reload();
    exercise_campaign();
    exercise_world_flag_planner_and_events();
    exercise_udp_loss();
    return failures ? 1 : 0;
}
