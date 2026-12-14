// Include the implementation to exercise the actual receive queues, reconciliation ledger,
// pose blending, and guarded game-memory writes.
#include "../mod/sekiro_1_06_enemy_sync.cpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>

int main() {
    using namespace sekiro106::enemy_sync;
    using sekiro106::scale_vital;
    int failures = 0;
    const auto check = [&](bool value, const char* msg) {
        if (!value) {
            std::cerr << "FAIL: " << msg << "\n";
            ++failures;
        }
    };

    // Both temple diagnostics (31272/5972), in distance order on the host. Map
    // c1001 objects, friendly NPCs and inactive actors all have positive HP.
    constexpr std::array temple_teams{30, 26, 30, 26, 26, 30, 6, 0, 30, 0};
    for (std::size_t i = 0; i < temple_teams.size(); ++i)
        check(is_combatant_team(temple_teams[i]) == (i == 6), "filter noncombatants");
    check(!is_combatant_team(-1) && !is_combatant_team(1) && !is_combatant_team(34) &&
          is_combatant_team(7) && is_combatant_team(33), "restrict combat roles");

    // 1. Handover guards reject null/unsupported objects cleanly.
    check(!handover_enemy(0, true), "handover rejects null remote");
    check(!handover_enemy(0, false), "handover rejects null local");

    // 2. HostEnemyState receive coalesces by entity_id across split packets.
    HostEnemyState first{7, 200, 60, 0, 0, 0, 200, 60, 7, 6};
    HostEnemyState latest{7, 150, 40, 20, 10, 0, 200, 60, 7, 6};
    HostEnemyState other{8, 100, 30, 0, 0, 0, 100, 30, 8, 6};
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&first), sizeof(first));
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&other), sizeof(other));
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&latest), sizeof(latest));
    check(g_inbound_states.size() == 2, "states coalesce by entity_id");
    check(g_inbound_states.at(7).hp == 150 && g_inbound_states.at(7).ack_hp_damage == 20,
          "latest host state preserved");
    check(g_inbound_states.at(8).hp == 100, "other entity preserved");
    // Same actor was near6 in both prior live diagnostics and near5 after reload.
    HostEnemyState temple{268451885, 195, 75, 0, 0, 0, 195, 75, 2093, 6};
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&temple), sizeof(temple));
    auto invalid_temple = temple;
    invalid_temple.team = 26;
    invalid_temple.hp = 0;
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&invalid_temple), sizeof(temple));
    check(g_inbound_states.at(temple.entity_id).hp == 195 && !is_valid_state(invalid_temple),
          "NPC cannot replace temple combatant");
    invalid_temple = temple;
    invalid_temple.hp = 196;
    check(!is_valid_state(invalid_temple), "reject vitals beyond capacity");
    HostEnemyLedgerEntry tracked{};
    observe_host_actor(tracked, 1, temple);
    tracked.applied_hp_damage = 45;
    observe_host_actor(tracked, 2, temple);
    check(tracked.generation == 1 && tracked.applied_hp_damage == 0 &&
          !consume_client_damage(tracked, {temple.entity_id, 45, 0, 0}).hp_delta,
          "replacement without death invalidates past damage");
    ClientEnemyLedgerEntry binding{};
    binding.actor = 2;
    binding.team = 6;
    binding.net_id = 2093;
    binding.initialized = true;
    binding.generation = 1;
    check(can_drive_actor(binding, 2, 1, 2093, 6) && !can_drive_actor(binding, 2, 0, 2093, 6) &&
          !can_drive_actor(binding, 2, 1, 2094, 6) && !can_drive_actor(binding, 3, 1, 2093, 6),
          "pose and AI require the same live actor, slot and generation");
    for (const int maximum : {75, 195, 240, 3352}) {
        ClientEnemyLedgerEntry prediction{};
        for (int hp = temple.max_hp; hp >= 0; --hp) {
            temple.hp = hp;
            const auto bar = scale_vital(hp, temple.max_hp, maximum);
            const auto remote = scale_vital(bar, maximum, temple.max_hp);
            const auto result = reconcile_client_enemy(prediction, temple,
                scale_vital(scale_vital(hp + 1, temple.max_hp, maximum), maximum, temple.max_hp), 75);
            check((bar > 0) == (hp > 0) && bar <= maximum && remote >= hp &&
                  !result.send_damage && result.target_hp == hp,
                  "host-only damage cannot generate feedback across different HP capacities");
        }
    }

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
    rec = reconcile_client_enemy(client_entry, {7, 120, 40, 0, 0, 0}, 120, 40);
    check(rec.target_hp == 120 && rec.target_posture == 40 && !rec.send_damage,
          "an older ack cannot make the client subtract a confirmed hit twice");

    // Host kills enemy -> client latches death to 0.
    host_hp = 0;
    observe_host_vitals(host_entry, host_hp);
    rec = reconcile_client_enemy(
        client_entry,
        {7, 0, 0, host_entry.applied_hp_damage, host_entry.applied_posture_damage,
         host_entry.generation},
        80, 30);
    check(rec.target_hp == 0 && rec.death_latched, "host death latches client HP to 0");
    rec = reconcile_client_enemy(client_entry, {7, 120, 40, 50, 20, 0}, 0, 0);
    check(rec.death_latched && rec.target_hp == 0 && !rec.send_damage,
          "pre-death snapshots cannot resurrect an enemy within its generation");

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
    rec = reconcile_client_enemy(client_entry, {7, 0, 0, 50, 20, 0}, 200, 60);
    check(client_entry.generation == 1 && rec.target_hp == 200 && !rec.death_latched,
          "late death from before rest cannot kill the new generation");
    const HostEnemyState respawned{7, 200, 60, 0, 0, 1, 200, 60, 7, 6};
    const ClientEnemyDamage fresh_hit{7, 12, 4, 1};
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&respawned), sizeof(respawned));
    receive(kStatesMessageType, reinterpret_cast<const std::uint8_t*>(&latest), sizeof(latest));
    receive(kDamageMessageType, reinterpret_cast<const std::uint8_t*>(&fresh_hit), sizeof(fresh_hit));
    receive(kDamageMessageType, reinterpret_cast<const std::uint8_t*>(&stale_gen), sizeof(stale_gen));
    check(g_inbound_states.at(7).generation == 1 && g_inbound_damage.at(7).total_hp_damage == 12,
          "out of order packets cannot evict current generation state or hits");
    rec = reconcile_client_enemy(client_entry, respawned, std::numeric_limits<std::int32_t>::min(), -5);
    check(rec.send_damage && rec.outbound_damage.total_hp_damage == 200 &&
              rec.outbound_damage.total_posture_damage == 60,
          "overkill never sends more than the remaining HP or posture");

    // 5. Drift-gated pose correction: deadzone, blend, snap, yaw wrap, NaN rejection.
    EnemyPose out{};
    check(compute_pose_correction({7, 1.0f, 0.0f, 1.0f, 0.0f}, {7, 1.1f, 0.0f, 1.1f, 0.2f}, out) ==
              PoseAction::none,
          "small drift inside 0.35m deadzone ignored");
    check(compute_pose_correction({7, 1, 0, 1, 0}, {7, 1.1f, 0, 1.1f, kPi}, out) ==
              PoseAction::blend && out.x == 1 && out.y == 0 && out.z == 1 &&
              std::abs(out.yaw - kPi * kPoseBlendAlpha) < 0.001f,
          "stationary half turn follows host without pulling the enemy sideways");
    check(compute_pose_correction({7, 1, 0, 1, 3.13f}, {7, 1, 0, 1, -3.13f}, out) ==
              PoseAction::none, "jitter across the angle seam stays in the deadzone");
    check(compute_pose_correction({7, 1, 0, 1, 0}, {7, 1.1f, 0.3f, 1, 0}, out) ==
              PoseAction::blend && out.x == 1 && std::abs(out.y - 0.105f) < 0.001f,
          "height drift has its own vertical threshold");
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
    const EnemyPose valid{7, 1, 0, 0, 1};
    EnemyPose invalid = valid;
    invalid.yaw = std::numeric_limits<float>::max();
    receive(kPositionsMessageType, reinterpret_cast<const std::uint8_t*>(&valid), sizeof(valid));
    receive(kPositionsMessageType, reinterpret_cast<const std::uint8_t*>(&invalid), sizeof(invalid));
    check(g_inbound_poses.at(7).yaw == 1, "invalid large angle cannot replace valid pose");
    const EnemyPose after_rest{7, 2, 0, 0, 1, 1};
    receive(kPositionsMessageType, reinterpret_cast<const std::uint8_t*>(&after_rest), sizeof(after_rest));
    receive(kPositionsMessageType, reinterpret_cast<const std::uint8_t*>(&valid), sizeof(valid));
    check(g_inbound_poses.at(7).generation == 1 &&
          compute_pose_correction(valid, after_rest, out) == PoseAction::none,
          "late poses cannot displace an enemy after rest");
    check(compute_pose_correction(valid, {8, 10, 0, 0, 0}, out) == PoseAction::none,
          "an unrelated actor's pose is ignored");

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

    // 7. NetAI record bounds validation (prevents FUN_1407ea5c0 / FUN_1407eb2a0 traps).
    std::array<std::uint8_t, 0x1C> net_pos{};
    std::array<std::uint8_t, 0x158> net_act{};
    const float ok_floats[6] = {10.0f, 2.0f, -5.0f, 0.0f, 1.5f, 0.0f};
    std::memcpy(net_pos.data(), ok_floats, sizeof(ok_floats));
    net_act[0x140] = 4;   // <= 16 u32 cmds
    net_act[0x141] = 8;   // <= 32 u64 params
    check(is_valid_netai_record(net_pos.data(), net_pos.size(), net_act.data(), net_act.size()),
          "valid NetAI record accepted");
    net_act[0x140] = 17;  // exceeds 16 u32 slots -> out of bounds in FUN_1407ea5c0
    check(!is_valid_netai_record(net_pos.data(), net_pos.size(), net_act.data(), net_act.size()),
          "oversized NetAI cmd count rejected");
    net_act[0x140] = 4;
    net_act[0x141] = 33;  // exceeds 32 u64 slots
    check(!is_valid_netai_record(net_pos.data(), net_pos.size(), net_act.data(), net_act.size()),
          "oversized NetAI param count rejected");
    net_act[0x141] = 8;
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(net_pos.data(), &nan_val, sizeof(nan_val));
    check(!is_valid_netai_record(net_pos.data(), net_pos.size(), net_act.data(), net_act.size()),
          "NaN position in NetAI record rejected");

    std::cout << failures << " failures\n";
    return failures != 0;
}
