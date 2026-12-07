// Include the implementation to exercise the actual receive queues, reconciliation ledger,
// pose blending, and guarded game-memory writes.
#include "../mod/sekiro_1_06_enemy_sync.cpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>

int main() {
    using namespace sekiro106::enemy_sync;
    int failures = 0;
    const auto check = [&](bool value, const char* msg) {
        if (!value) {
            std::cerr << "FAIL: " << msg << "\n";
            ++failures;
        }
    };

    // 1. Handover guards reject null/unsupported objects cleanly.
    check(!handover_enemy(0, true), "handover rejects null remote");
    check(!handover_enemy(0, false), "handover rejects null local");

    // 2. HostEnemyState receive coalesces by entity_id across split packets.
    HostEnemyState first{7, 200, 60, 0, 0, 0};
    HostEnemyState latest{7, 150, 40, 20, 10, 0};
    HostEnemyState other{8, 100, 30, 0, 0, 0};
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&first), sizeof(first));
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&other), sizeof(other));
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&latest), sizeof(latest));
    check(g_inbound_states.size() == 2, "states coalesce by entity_id");
    check(g_inbound_states.at(7).hp == 150 && g_inbound_states.at(7).ack_hp_damage == 20,
          "latest host state preserved");
    check(g_inbound_states.at(8).hp == 100, "other entity preserved");

    // 3. Pending cumulative client damage is retained before deadline and deduplicated on max.
    ClientEnemyDamage dmg1{7, 50, 20, 0};
    ClientEnemyDamage dmg_dup{7, 30, 10, 0};  // older/reordered packet
    receive(kDamageMessageType, reinterpret_cast<const std::uint8_t*>(&dmg1), sizeof(dmg1));
    receive(kDamageMessageType, reinterpret_cast<const std::uint8_t*>(&dmg_dup), sizeof(dmg_dup));
    g_next_tick_ms = GetTickCount64() + 10000;
    tick_host(0, 0, false);
    check(g_inbound_damage.size() == 1 && g_inbound_damage.at(7).total_hp_damage == 50,
          "host retains highest cumulative damage before deadline");

    // 4. End-to-end Host + Client reconciliation: concurrent hits, packet loss, duplication, death, respawn.
    HostEnemyLedgerEntry host_entry{};
    ClientEnemyLedgerEntry client_entry{};
    std::int32_t host_hp = 200;
    std::int32_t host_posture = 60;

    // Initial sync: client adopts host 200/60.
    auto rec = reconcile_client_enemy(
        client_entry,
        {7, host_hp, host_posture, host_entry.applied_hp_damage, host_entry.applied_posture_damage,
         host_entry.generation},
        200, 60);
    check(rec.target_hp == 200 && !rec.send_damage, "initial sync matches host");

    // Client hits enemy for 50 HP / 20 posture while host simultaneously hits for 30 HP.
    host_hp -= 30;  // 170 on host
    rec = reconcile_client_enemy(
        client_entry,
        {7, 200, 60, 0, 0, 0},  // stale pre-hit snapshot from host
        150, 40);
    check(rec.target_hp == 150 && rec.target_posture == 40,
          "optimistic client prediction prevents HP snap-back");
    check(rec.send_damage && rec.outbound_damage.total_hp_damage == 50 &&
              rec.outbound_damage.total_posture_damage == 20,
          "client sends cumulative damage");

    // Simulate UDP packet loss: next host snapshot still has ack=0 -> client keeps resending & no snap-back.
    rec = reconcile_client_enemy(client_entry, {7, host_hp, host_posture, 0, 0, 0}, 150, 40);
    check(rec.target_hp == 120 && rec.send_damage && rec.outbound_damage.total_hp_damage == 50,
          "unacked client hit combines cleanly with host hit (170 - 50 = 120) and retries");

    // Host receives packet AND a duplicate copy -> applies 50 exactly once!
    observe_host_vitals(host_entry, host_hp);
    const auto d1 = consume_client_damage(host_entry, rec.outbound_damage);
    const auto d2 = consume_client_damage(host_entry, rec.outbound_damage);
    check(d1.hp_delta == 50 && d1.posture_delta == 20, "host consumes damage once");
    check(d2.hp_delta == 0 && d2.posture_delta == 0, "duplicate packet is idempotent no-op");
    host_hp = std::max(0, host_hp - d1.hp_delta);  // 120
    host_posture = std::max(0, host_posture - d1.posture_delta);

    // Host acks 50 -> client converges cleanly with zero pending outbound damage.
    rec = reconcile_client_enemy(
        client_entry,
        {7, host_hp, host_posture, host_entry.applied_hp_damage, host_entry.applied_posture_damage,
         host_entry.generation},
        120, 40);
    check(rec.target_hp == 120 && !rec.send_damage, "client converges once acked");

    // Host kills enemy -> client latches death to 0.
    host_hp = 0;
    observe_host_vitals(host_entry, host_hp);
    rec = reconcile_client_enemy(
        client_entry,
        {7, 0, 0, host_entry.applied_hp_damage, host_entry.applied_posture_damage,
         host_entry.generation},
        80, 30);
    check(rec.target_hp == 0 && rec.death_latched, "host death latches client HP to 0");

    // Enemy respawns at Sculptor's Idol -> host advances generation, stale damage ignored, client resets.
    host_hp = 200;
    observe_host_vitals(host_entry, host_hp);
    check(host_entry.generation == 1 && host_entry.applied_hp_damage == 0,
          "respawn advances generation and resets applied damage");
    const ClientEnemyDamage stale_gen{7, 999, 999, 0};
    check(consume_client_damage(host_entry, stale_gen).hp_delta == 0,
          "stale generation damage ignored");
    rec = reconcile_client_enemy(client_entry, {7, 200, 60, 0, 0, host_entry.generation}, 0, 0);
    check(rec.target_hp == 200 && client_entry.generation == 1 && client_entry.total_hp_damage == 0,
          "client resets ledger cleanly on new generation");

    // 5. Drift-gated pose correction: deadzone, blend, snap, yaw wrap, NaN rejection.
    EnemyPose out{};
    check(compute_pose_correction({7, 1.0f, 0.0f, 1.0f, 0.0f}, {7, 1.1f, 0.0f, 1.1f, 0.2f}, out) ==
              PoseAction::none,
          "small drift inside 0.35m deadzone ignored");
    check(compute_pose_correction({7, 0.0f, 0.0f, 0.0f, 3.0f}, {7, 2.0f, 0.1f, 0.0f, -3.0f}, out) ==
              PoseAction::blend,
          "medium drift blends smoothly");
    check(std::abs(out.x - 0.7f) < 0.01f && std::abs(out.y - 0.0f) < 0.001f,
          "blend moves 35% XZ and preserves small Y");
    check(out.yaw > 3.0f || out.yaw < -3.0f, "yaw blends via shortest arc across pi boundary");
    check(compute_pose_correction({7, 0.0f, 0.0f, 0.0f, 0.0f}, {7, 10.0f, 0.0f, 0.0f, 1.0f}, out) ==
              PoseAction::snap &&
              out.x == 10.0f,
          "large drift >6m snaps immediately");
    check(compute_pose_correction({7, 0.0f, 0.0f, 0.0f, 0.0f},
                                  {7, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f},
                                  out) == PoseAction::none,
          "NaN pose rejected");

    // 6. Real memory write test: living enemy pose blends/snaps; dead enemy pose is skipped!
    std::array<std::uint8_t, 0x2100> chr{};
    std::array<std::uint8_t, 0x100> modules{}, physics{};
    std::array<std::uint8_t, 0x200> data_mod{};
    const auto modules_ptr = reinterpret_cast<std::uintptr_t>(modules.data());
    const auto physics_ptr = reinterpret_cast<std::uintptr_t>(physics.data());
    const auto data_ptr = reinterpret_cast<std::uintptr_t>(data_mod.data());
    std::memcpy(chr.data() + kModulesOffset, &modules_ptr, sizeof(modules_ptr));
    std::memcpy(modules.data() + kPhysicsModuleOffset, &physics_ptr, sizeof(physics_ptr));
    std::memcpy(modules.data() + kDataModuleOffset, &data_ptr, sizeof(data_ptr));

    // Unsupported object rejected without modifying active manipulator.
    const std::uintptr_t sentinel = 1234;
    std::memcpy(chr.data() + kManipulatorOffset, &sentinel, sizeof(sentinel));
    check(!handover_enemy(reinterpret_cast<std::uintptr_t>(chr.data()), true),
          "handover rejects synthetic chr");
    std::uintptr_t unchanged = 0;
    std::memcpy(&unchanged, chr.data() + kManipulatorOffset, sizeof(unchanged));
    check(unchanged == sentinel, "manipulator untouched on rejection");

    // Dead enemy (HP == 0): apply_pose must skip!
    std::int32_t hp = 0;
    std::memcpy(data_mod.data() + kHpOffset, &hp, sizeof(hp));
    EnemyPose far_pose{7, 12.0f, 34.0f, 56.0f, 1.5f};
    check(apply_pose(reinterpret_cast<std::uintptr_t>(chr.data()), far_pose) == PoseAction::none,
          "dead enemy pose skipped");

    // Alive enemy (HP == 100): far pose snaps position and yaw!
    hp = 100;
    std::memcpy(data_mod.data() + kHpOffset, &hp, sizeof(hp));
    check(apply_pose(reinterpret_cast<std::uintptr_t>(chr.data()), far_pose) == PoseAction::snap,
          "living enemy far pose snaps");
    float actual_xyz[3]{};
    float actual_yaw = 0.0f;
    std::memcpy(actual_xyz, physics.data() + kPhysicsPositionOffset, sizeof(actual_xyz));
    std::memcpy(&actual_yaw, physics.data() + kPhysicsYawOffset, sizeof(actual_yaw));
    check(actual_xyz[0] == 12.0f && actual_xyz[1] == 34.0f && actual_xyz[2] == 56.0f &&
              actual_yaw == 1.5f,
          "physics xyz and yaw written");

    std::cout << failures << " failures\n";
    return failures != 0;
}
