#include "../mod/coop_partner.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

int main() {
    using namespace sekiro106::coop_partner;
    int failures = 0;
    const auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::cerr << "FAIL: " << msg << "\n";
            ++failures;
        }
    };

    // 1. Ping encode/decode validation.
    PingMessage ping{PingKind::danger, 12.5f, -4.25f, 88.0f};
    std::array<std::uint8_t, kPingWireSize> wire{};
    check(encode_ping(ping, wire), "encode valid ping");
    PingMessage decoded{};
    check(decode_ping(wire.data(), wire.size(), decoded), "decode valid ping");
    check(decoded.kind == PingKind::danger && decoded.x == 12.5f && decoded.y == -4.25f &&
              decoded.z == 88.0f,
          "ping fields match");

    wire[0] = 9;
    check(!decode_ping(wire.data(), wire.size(), decoded), "reject unknown ping kind");
    check(!decode_ping(wire.data(), wire.size() - 1, decoded), "reject truncated ping");
    PingMessage bad_ping{PingKind::regroup, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    check(!encode_ping(bad_ping, wire), "reject NaN ping coordinates");

    // 2. Relative compass bearing math (Sekiro left-handed Y-up: yaw=0 faces -Z, right is -X).
    const float origin[3] = {0.0f, 0.0f, 0.0f};
    const float ahead[3] = {0.0f, 0.0f, -10.0f};
    const float right[3] = {-10.0f, 3.0f, 0.0f};
    const float left[3] = {10.0f, -2.0f, 0.0f};
    const float behind[3] = {0.0f, 0.0f, 10.0f};
    const float here[3] = {0.1f, 0.0f, -0.1f};

    auto b = compute_partner_bearing(origin, 0.0f, ahead);
    check(b.valid && std::abs(b.distance_m - 10.0f) < 0.01f && std::string(b.direction) == "Ahead",
          "bearing Ahead at yaw 0");
    b = compute_partner_bearing(origin, 0.0f, right);
    check(b.valid && std::abs(b.height_delta_m - 3.0f) < 0.01f &&
              std::string(b.direction) == "Right",
          "bearing Right at yaw 0");
    b = compute_partner_bearing(origin, 0.0f, left);
    check(b.valid && std::string(b.direction) == "Left", "bearing Left at yaw 0");
    b = compute_partner_bearing(origin, 0.0f, behind);
    check(b.valid && std::string(b.direction) == "Behind", "bearing Behind at yaw 0");
    b = compute_partner_bearing(origin, 0.0f, here);
    check(b.valid && std::string(b.direction) == "Here", "bearing Here within 0.5m");

    // Live Ashina Outskirts coordinates (yaw = -1.958): peer stood Ahead-Right of host on screen.
    const float live_host[3] = {169.934f, -46.547f, -157.100f};
    const float live_client[3] = {170.759f, -46.448f, -157.301f};
    b = compute_partner_bearing(live_host, -1.958f, live_client);
    check(b.valid && std::string(b.direction) == "Ahead-Right",
          "live host -> client bearing is Ahead-Right");
    b = compute_partner_bearing(live_client, -1.958f, live_host);
    check(b.valid && std::string(b.direction) == "Behind-Left",
          "live client -> host bearing is Behind-Left");

    const float nan_pos[3] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    check(!compute_partner_bearing(nan_pos, 0.0f, ahead).valid, "bearing rejects NaN");

    // 3. Safe warp eligibility rules.
    const auto coop = coop_rules::default_settings_for_mode(GameMode::coop);
    const auto pvp = coop_rules::default_settings_for_mode(GameMode::pvp);
    check(evaluate_warp_eligibility(coop, true, true, 25.0f, true, true, 5000, 0) ==
              WarpBlockReason::none,
          "warp allowed in healthy co-op");
    check(evaluate_warp_eligibility(pvp, true, true, 25.0f, true, true, 5000, 0) ==
              WarpBlockReason::disabled_by_rules,
          "warp blocked in PvP");
    check(evaluate_warp_eligibility(coop, false, true, 25.0f, true, true, 5000, 0) ==
              WarpBlockReason::not_connected,
          "warp blocked when disconnected");
    check(evaluate_warp_eligibility(coop, true, false, 25.0f, true, true, 5000, 0) ==
              WarpBlockReason::peer_position_unknown,
          "warp blocked when peer position unknown");
    check(evaluate_warp_eligibility(coop, true, true, 25.0f, false, true, 5000, 0) ==
              WarpBlockReason::local_player_downed,
          "warp blocked when local player downed");
    check(evaluate_warp_eligibility(coop, true, true, 25.0f, true, false, 5000, 0) ==
              WarpBlockReason::peer_downed,
          "warp blocked when partner downed");
    check(evaluate_warp_eligibility(coop, true, true, 650.0f, true, true, 5000, 0) ==
              WarpBlockReason::too_far_different_area,
          "warp blocked when partner is >500m away");
    check(evaluate_warp_eligibility(coop, true, true, 25.0f, true, true, 5000, 6000) ==
              WarpBlockReason::cooldown_active,
          "warp blocked during cooldown");

    // 4. Warp destination offset (1.5m behind yaw=0 -> +Z, +0.2m Y).
    float dest[3] = {};
    const float peer[3] = {10.0f, 5.0f, 20.0f};
    compute_warp_destination(peer, 0.0f, dest);
    check(std::abs(dest[0] - 10.0f) < 0.01f &&
              std::abs(dest[1] - (5.0f + kWarpVerticalMarginMeters)) < 0.01f &&
              std::abs(dest[2] - (20.0f + kWarpFollowDistanceMeters)) < 0.01f,
          "warp destination offsets behind partner");

    // 5. Event feed records messages.
    post_event("Partner connected!");
    const auto events = active_events();
    check(!events.empty() && events.back() == "Partner connected!", "event toast recorded");

    std::cout << failures << " failures\n";
    return failures != 0;
}
