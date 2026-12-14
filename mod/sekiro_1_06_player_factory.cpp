#include "sekiro_1_06_player_factory.hpp"

#include "sekiro_1_06_player_factory_internal.hpp"
#include "game_mode.hpp"
#include "sekiro_1_06_state_relay.hpp"
#include "ui_prefs.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>

// Exact-build facts. Profile: sekiro.exe 1.6.0.0, SHA-256
// 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90. Every address is an RVA or
// object offset found by static analysis; provenance is
// analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 4d (reproduce with
// tools/ghidra_export.ps1). Nothing is used without the guards in check_world().

namespace sekiro106::player_factory {
namespace detail {

constexpr std::uintptr_t kWorldChrManGlobalRva = 0x3D7A1E0;
constexpr std::uintptr_t kSlabGlobalRva = 0x3D5AAC0;
constexpr std::uintptr_t kSessionContextGlobalRva = 0x3D67408;
constexpr std::uintptr_t kCreatePlayerRva = 0xA49460;     // WorldChrMan::CreatePlayer
constexpr std::uintptr_t kPlayerSetCreateRva = 0xA07960;  // PlayerSet::Create
constexpr std::uintptr_t kPlayerConstructRva = 0xA05A80;  // allocates and constructs PlayerIns
constexpr std::uintptr_t kActivateRva = 0xA4C910;         // looks up a ChrIns by entity id and enables it
constexpr std::uintptr_t kInitPlayerRva = 0xA2EE70;       // per-character init run after activation
constexpr std::uintptr_t kSetTransformRva = 0xA2C040;     // PlayerIns vtable[0x568]
constexpr std::uintptr_t kSetPlayerIdRva = 0x9F5170;      // writes +0x70, refreshes derived state
constexpr std::uintptr_t kRegisterDrawRva = 0xA23790;     // PlayerIns vtable[0x90]; run by FUN_140a7a840 after create
constexpr std::uintptr_t kMakeKeyRva = 0x1BD8E70;         // FUN_141bd8e70: init an empty {ptr, lock} key holder
constexpr std::uintptr_t kSerializeEquipRva = 0x7C2C50;   // FUN_1407c2c50: PlayerGameData -> type-0x0C record
constexpr std::uintptr_t kApplyEquipRva = 0x7C4DD0;       // FUN_1407c4dd0: type-0x0C record -> PlayerGameData
constexpr std::uintptr_t kSetGameDataChrTypeRva = 0x7C4220;  // FUN_1407c4220: sets PlayerGameData+0x8C & updates ChrAsm
constexpr std::uintptr_t kPlayerInsVtableRva = 0x2A2B338;
constexpr std::uintptr_t kPlayerDebugSessionVtableRva = 0x2B86048;
constexpr std::uintptr_t kPlayerNetworkSessionVtableRva = 0x2B86150;

constexpr std::uintptr_t kLocalPlayerOffset = 0x88;       // in WorldChrMan
constexpr std::uintptr_t kPlayerSetOffset = 0x40;         // in WorldChrMan; i32 slot count at +0
constexpr std::uintptr_t kPlayerSlotArrayOffset = 0x48;   // in WorldChrMan; pointer to slot array
constexpr std::uintptr_t kPlayerSlotStride = 0x38;        // first qword of a slot is the ChrIns*
constexpr std::int32_t kMaxPlausibleSlotCount = 64;
constexpr std::uintptr_t kSlabSlotTableOffset = 0x10;     // in slab; pointer to PlayerGameData slots
constexpr std::uintptr_t kSlabSlotStride = 0xA10;
constexpr std::uintptr_t kSlabSlotCount = 5;
constexpr std::uintptr_t kSlabSlotFlagsOffset = 0x20;    // in slab; pointer to one flag byte per slot
constexpr std::uint8_t kSlabEquipmentChanged = 0x04;     // FUN_1407b8de0(slot, 1)
constexpr std::uint8_t kSlabChrTypeChanged = 0x10;       // FUN_1407b8dc0(slot, 1): rebuilds phantom/skin shader
constexpr std::uintptr_t kSessionContextMemberOffset = 0x3238;  // FUN_1408c50b0: global + 0x3238
constexpr std::uintptr_t kEntityIdOffset = 0x08;          // in ChrIns
constexpr std::uintptr_t kPlayerIdOffset = 0x70;          // in PlayerIns
constexpr std::uintptr_t kPlayerFlagsOffset = 0x1A11;     // in PlayerIns; bit 3 is cleared for kinds 1, 2, 0xC
constexpr std::uintptr_t kVisibleFlagOffset = 0x1AF5;     // in PlayerIns; set to 1 by the spawn consumer
constexpr std::uintptr_t kPlayerSessionOffset = 0x2038;   // in PlayerIns; PlayerSession object*
constexpr std::uintptr_t kGameDataPointerOffset = 0x2000; // in PlayerIns; PlayerGameData*
constexpr std::uintptr_t kGameDataIdOffset = 0x10;        // in PlayerGameData
constexpr std::size_t kEquipRecordSize = 0xA0;            // type-0x0C message record
constexpr std::uintptr_t kChrAsmModelOffset = 0x2150;     // in PlayerIns; ChrAsmModel*
constexpr std::uintptr_t kAsmDrawEntityOffset = 0x10;      // in ChrAsmModel; SprjAsmModelDrawEntity*
constexpr std::uintptr_t kAsmDrawEntityFlagsOffset = 0x840;  // in the asm draw entity; bit 0 = draw
constexpr std::uintptr_t kAsmModelDrawEntityVtableRva = 0x2B4AF20;
constexpr std::uintptr_t kSetDrawEnabledSlot = 0xF0;       // asm draw entity vtable slot
constexpr std::uintptr_t kSetDrawEnabledRva = 0xF15D50;    // FUN_140f15d50(entity, bool)
// Collision listener: ChrCtrl construction (FUN_1407e1030) creates it only for the local player.
constexpr std::uintptr_t kEngineHeapGlobalRva = 0x3D9CE18;  // heap passed to the engine allocator
constexpr std::uintptr_t kEngineAllocRva = 0x19DE730;       // FUN_1419de730(size, align, heap)
constexpr std::uintptr_t kCollisionListenerCtorRva = 0xBCFDB0;  // CSChrCollisionListner ctor
constexpr std::uintptr_t kRegisterListenerRva = 0x9534C0;   // FUN_1409534c0(ragdoll, listener, -1)
constexpr std::uintptr_t kChrCtrlOffset = 0x50;             // in ChrIns; PlayerCtrl*
constexpr std::uintptr_t kCtrlRagdollOffset = 0x28;         // in ChrCtrl; FrpgRagdollIns*
constexpr std::uintptr_t kCtrlCollisionListenerOffset = 0x30;  // in ChrCtrl
constexpr std::size_t kCollisionListenerSize = 8;
// Team type (ChrIns+0x74). Hostility comes from a team-pair table (0x143b0caa0); team 6, the
// ordinary enemy team, is hostile to the local player's team 1, so it can be locked on to.
constexpr std::uintptr_t kTeamTypeOffset = 0x74;
constexpr std::uintptr_t kGroundHitOffset = 0x1AE8;     // in ChrIns; collision part stood on, or 0
constexpr unsigned long long kWorldSettleMs = 3000;
constexpr std::int32_t kPvpTeamType = 6;
constexpr std::uintptr_t kModulesOffset = 0x1FF8;         // in ChrIns
constexpr std::uintptr_t kPhysicsModuleOffset = 0x68;     // in the modules block
constexpr std::uintptr_t kPhysicsYawOffset = 0x74;        // in the physics module (f32)
constexpr std::uintptr_t kPhysicsPositionOffset = 0x80;   // in the physics module (3 x f32)

constexpr std::uint32_t kE1PlayerId = 1;
constexpr std::uint32_t kNpcPlayerIdBase = 10000000;   // PlayerGameData ids of NPC players
constexpr std::int32_t kE1PlayerKind = 1;
constexpr std::int8_t kE2ActivateFlag = 1;                // 1 for kind 1, 3 for kind 2 in the consumer
constexpr std::uint32_t kNetworkPlayerControllerType = 2;  // PlayerSpec.type: network-driven player
constexpr std::int32_t kE1PlayerSlot = 1;

constexpr std::size_t kPrologueLength = 24;
using Prologue = std::array<std::uint8_t, kPrologueLength>;

constexpr Prologue kCreatePlayerPrologue = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x83,
                                            0xC1, 0x40, 0xE8, 0xF1, 0xE4, 0xFB, 0xFF, 0x48,
                                            0x8B, 0xD8, 0x48, 0x85, 0xC0, 0x74, 0x17, 0x4C};
constexpr Prologue kPlayerSetCreatePrologue = {0x40, 0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x40,
                                               0x48, 0xC7, 0x44, 0x24, 0x30, 0xFE, 0xFF, 0xFF,
                                               0xFF, 0x48, 0x89, 0x5C, 0x24, 0x68, 0x49, 0x8B};
constexpr Prologue kPlayerConstructPrologue = {0x44, 0x89, 0x44, 0x24, 0x18, 0x53, 0x56, 0x57,
                                               0x48, 0x81, 0xEC, 0x20, 0x01, 0x00, 0x00, 0x48,
                                               0xC7, 0x44, 0x24, 0x38, 0xFE, 0xFF, 0xFF, 0xFF};
constexpr Prologue kActivatePrologue = {0x44, 0x89, 0x44, 0x24, 0x18, 0x89, 0x54, 0x24,
                                        0x10, 0x56, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B,
                                        0x0D, 0xBB, 0xD8, 0x32, 0x03, 0x41, 0x0F, 0xB6};
constexpr Prologue kInitPlayerPrologue = {0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83,
                                          0xEC, 0x20, 0x48, 0x8B, 0x01, 0x48, 0x8B, 0xF9,
                                          0xFF, 0x90, 0xB8, 0x01, 0x00, 0x00, 0x48, 0x8B};
constexpr Prologue kSetTransformPrologue = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                                            0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                                            0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xE9, 0x41};

constexpr Prologue kSetPlayerIdPrologue = {0x48, 0x83, 0xEC, 0x28, 0x89, 0x51, 0x70, 0xE8,
                                           0x54, 0x13, 0x00, 0x00, 0x48, 0x83, 0xC4, 0x28,
                                           0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr Prologue kRegisterDrawPrologue = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
                                            0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48,
                                            0x8B, 0x81, 0xF8, 0x1F, 0x00, 0x00, 0x48, 0x8B};

constexpr Prologue kEngineAllocPrologue = {0x49, 0x8B, 0x00, 0x4D, 0x8B, 0xC8, 0x4C, 0x8B,
                                           0xC2, 0x48, 0x8B, 0xD1, 0x49, 0x8B, 0xC9, 0x48,
                                           0xFF, 0x60, 0x50, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr Prologue kCollisionListenerCtorPrologue = {0x48, 0x89, 0x4C, 0x24, 0x08, 0x48, 0x83, 0xEC,
                                                     0x18, 0x48, 0xC7, 0x04, 0x24, 0xFE, 0xFF, 0xFF,
                                                     0xFF, 0x48, 0x8D, 0x05, 0x48, 0x25, 0xE0, 0x01};
constexpr Prologue kRegisterListenerPrologue = {0x48, 0x85, 0xD2, 0x0F, 0x84, 0xD0, 0x00, 0x00,
                                                0x00, 0x53, 0x55, 0x41, 0x56, 0x48, 0x83, 0xEC,
                                                0x20, 0x48, 0x8B, 0x05, 0x68, 0xA1, 0x41, 0x03};
constexpr Prologue kSerializeEquipPrologue = {0x40, 0x53, 0x55, 0x48, 0x83, 0xEC, 0x28, 0x48,
                                              0x8B, 0xDA, 0x48, 0x8B, 0xE9, 0x48, 0x85, 0xD2,
                                              0x75, 0x09, 0x32, 0xC0, 0x48, 0x83, 0xC4, 0x28};
constexpr Prologue kApplyEquipPrologue = {0x40, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x28,
                                          0x48, 0x8B, 0xFA, 0x4C, 0x8B, 0xF1, 0x48, 0x85,
                                          0xD2, 0x0F, 0x84, 0x6D, 0x01, 0x00, 0x00, 0x8B};
constexpr Prologue kSetGameDataChrTypePrologue = {
    0x48, 0x83, 0xEC, 0x28, 0x80, 0xB9, 0x70, 0x08, 0x00, 0x00, 0x00, 0x44,
    0x8B, 0xC2, 0x89, 0x91, 0x8C, 0x00, 0x00, 0x00, 0x0F, 0xB6, 0x91, 0xB2};

constexpr Prologue kMakeKeyPrologue = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
                                       0xD9, 0x48, 0xC7, 0x01, 0x00, 0x00, 0x00, 0x00,
                                       0x48, 0x83, 0xC1, 0x08, 0xE8, 0x17, 0x30, 0xE2};

// Argument block for the PlayerIns constructor, built by the engine's FUN_1407f8910.
struct PlayerSpec {
    std::uint32_t id;           // +0x00
    std::uint32_t type;         // +0x04  selects the controller object
    void* game_data;            // +0x08  PlayerGameData (0xA10 bytes)
    void* key;                  // +0x10  null selects PlayerDebugSession, else PlayerNetworkSession
    void* context;              // +0x18  FUN_1408c50b0() = global + 0x3238
    std::uint32_t extra;        // +0x20
    std::uint32_t reserved;     // +0x24
};
static_assert(sizeof(PlayerSpec) == 0x28);
static_assert(offsetof(PlayerSpec, key) == 0x10);

using CreatePlayerFn = std::uintptr_t (*)(std::uintptr_t world_chr_man, std::int32_t kind,
                                          const PlayerSpec* spec);
using ActivateFn = std::uintptr_t (*)(std::uintptr_t world_chr_man, std::uint32_t entity_id,
                                      std::int32_t kind, std::int8_t flag);
using InitPlayerFn = void (*)(std::uintptr_t player);
using SetPlayerIdFn = void (*)(std::uintptr_t player, std::int32_t id);
using EquipRecordFn = std::uint64_t (*)(std::uintptr_t game_data, void* record);
using SetDrawEnabledFn = void (*)(std::uintptr_t entity, bool enabled);
using EngineAllocFn = void* (*)(std::size_t size, std::size_t alignment, void* heap);
using ConstructFn = void* (*)(void* self);
using RegisterListenerFn = void (*)(std::uintptr_t ragdoll, void* listener, std::int32_t index);
using MakeKeyFn = void* (*)(void* key_holder);
using SetTransformFn = void (*)(std::uintptr_t player, const float* position,
                                const float* rotation, std::uint8_t flag);



bool prologue_matches(std::uintptr_t address, const Prologue& expected) noexcept {
    Prologue actual{};
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                             actual.data(), actual.size(), &read) != 0 &&
           read == actual.size() && actual == expected;
}

bool fail(Report& report, const char* stage, const std::string& message) {
    report.text("stage", stage);
    report.text("error", message);
    report.flag("ok", false);
    return false;
}

std::uintptr_t slot_entry(const Context& context, std::int32_t index) noexcept {
    return context.slot_array + static_cast<std::uintptr_t>(index) * kPlayerSlotStride;
}

bool read_transform(std::uintptr_t chr, Transform& out) noexcept {
    std::uintptr_t modules = 0;
    std::uintptr_t physics = 0;
    return read_value(chr + kModulesOffset, modules) && modules != 0 &&
           read_value(modules + kPhysicsModuleOffset, physics) && physics != 0 &&
           read_value(physics + kPhysicsPositionOffset, out.x) &&
           read_value(physics + kPhysicsPositionOffset + 4, out.y) &&
           read_value(physics + kPhysicsPositionOffset + 8, out.z) &&
           read_value(physics + kPhysicsYawOffset, out.yaw);
}

void report_transform(Report& report, const std::string& prefix, const Transform& value) {
    report.real((prefix + "_x").c_str(), value.x);
    report.real((prefix + "_y").c_str(), value.y);
    report.real((prefix + "_z").c_str(), value.z);
    report.real((prefix + "_yaw").c_str(), value.yaw);
}

// Read-only. Every value the actions depend on is read and cross-checked here.
bool check_world(Report& report, Context& context) noexcept {
    const HMODULE module = GetModuleHandleW(nullptr);
    if (module == nullptr) return fail(report, "module", "no main module");
    context.base = reinterpret_cast<std::uintptr_t>(module);
    report.address("module_base", context.base);

    const struct {
        const char* name;
        std::uintptr_t rva;
        const Prologue* prologue;
    } functions[] = {{"CreatePlayer", kCreatePlayerRva, &kCreatePlayerPrologue},
                     {"PlayerSetCreate", kPlayerSetCreateRva, &kPlayerSetCreatePrologue},
                     {"PlayerConstruct", kPlayerConstructRva, &kPlayerConstructPrologue},
                     {"Activate", kActivateRva, &kActivatePrologue},
                     {"InitPlayer", kInitPlayerRva, &kInitPlayerPrologue},
                     {"SetTransform", kSetTransformRva, &kSetTransformPrologue},
                     {"SetPlayerId", kSetPlayerIdRva, &kSetPlayerIdPrologue},
                     {"RegisterDraw", kRegisterDrawRva, &kRegisterDrawPrologue},
                     {"MakeKey", kMakeKeyRva, &kMakeKeyPrologue},
                     {"EngineAlloc", kEngineAllocRva, &kEngineAllocPrologue},
                     {"CollisionListenerCtor", kCollisionListenerCtorRva,
                      &kCollisionListenerCtorPrologue},
                     {"RegisterListener", kRegisterListenerRva, &kRegisterListenerPrologue},
                     {"SerializeEquip", kSerializeEquipRva, &kSerializeEquipPrologue},
                     {"ApplyEquip", kApplyEquipRva, &kApplyEquipPrologue},
                     {"SetGameDataChrType", kSetGameDataChrTypeRva, &kSetGameDataChrTypePrologue}};
    for (const auto& function : functions) {
        if (!prologue_matches(context.base + function.rva, *function.prologue)) {
            return fail(report, "prologue",
                        std::string("unexpected bytes at ") + function.name + " (wrong build?)");
        }
    }
    report.flag("prologues_match", true);

    if (!read_value(context.base + kWorldChrManGlobalRva, context.world) || context.world == 0) {
        return fail(report, "world_chr_man", "WorldChrMan is null (not in a world?)");
    }
    report.address("world_chr_man", context.world);

    if (!read_value(context.world + kLocalPlayerOffset, context.local_player) ||
        context.local_player == 0) {
        return fail(report, "local_player", "local player is null");
    }
    std::uintptr_t local_vtable = 0;
    if (!read_value(context.local_player, local_vtable) ||
        local_vtable != context.base + kPlayerInsVtableRva) {
        report.address("local_player_vtable", local_vtable);
        return fail(report, "local_player", "local player vtable is not PlayerIns");
    }
    report.address("local_player", context.local_player);

    if (!read_value(context.world + kPlayerSetOffset, context.slot_count) ||
        context.slot_count < 2 || context.slot_count > kMaxPlausibleSlotCount) {
        report.number("slot_count", context.slot_count);
        return fail(report, "player_set", "implausible player set slot count");
    }
    if (!read_value(context.world + kPlayerSlotArrayOffset, context.slot_array) ||
        context.slot_array == 0) {
        return fail(report, "player_set", "player set slot array is null");
    }
    report.number("slot_count", context.slot_count);
    report.address("slot_array", context.slot_array);

    std::uintptr_t slot_zero = 0;
    if (!read_value(slot_entry(context, 0), slot_zero) || slot_zero != context.local_player) {
        report.address("slot0", slot_zero);
        return fail(report, "player_set", "slot 0 is not the local player");
    }

    std::string occupancy;
    for (std::int32_t index = 0; index < context.slot_count; ++index) {
        std::uintptr_t entry = 0;
        if (!read_value(slot_entry(context, index), entry)) {
            return fail(report, "player_set", "slot " + std::to_string(index) + " unreadable");
        }
        occupancy += entry != 0 ? '1' : '0';
        if (index >= 1 && entry == 0 && context.expected_slot < 0) context.expected_slot = index;
        if (index == kE1PlayerSlot) context.created_player = entry;
    }
    report.text("slot_occupancy", occupancy);
    report.number("expected_slot", context.expected_slot);

    std::uintptr_t session_global = 0;
    if (!read_value(context.base + kSessionContextGlobalRva, session_global) || session_global == 0) {
        return fail(report, "session_context", "session context global is null");
    }
    context.session_context = session_global + kSessionContextMemberOffset;
    report.address("session_context", context.session_context);

    if (context.expected_slot >= 0) {
        std::uintptr_t slab = 0;
        std::uintptr_t slab_table = 0;
        if (!read_value(context.base + kSlabGlobalRva, slab) || slab == 0 ||
            !read_value(slab + kSlabSlotTableOffset, slab_table) || slab_table == 0) {
            return fail(report, "slab", "slab or its slot table is null");
        }
        context.game_data =
            slab_table + static_cast<std::uintptr_t>(context.expected_slot) * kSlabSlotStride;
        std::uint32_t game_data_probe = 0;
        if (!read_value(context.game_data, game_data_probe)) {
            return fail(report, "slab", "PlayerGameData slot unreadable");
        }
        report.address("game_data", context.game_data);
    }

    std::uintptr_t local_session = 0;
    std::uintptr_t local_session_vtable = 0;
    if (read_value(context.local_player + kPlayerSessionOffset, local_session) && local_session != 0) {
        read_value(local_session, local_session_vtable);
    }
    report.address("local_session_vtable", local_session_vtable);
    report.flag("local_session_is_debug",
                local_session_vtable == context.base + kPlayerDebugSessionVtableRva);

    report.flag("check_passed", true);
    return true;
}

struct CallOutcome {
    bool returned = false;
    std::uintptr_t value = 0;
    std::uint32_t exception_code = 0;
    std::uintptr_t exception_address = 0;
};

#if defined(_MSC_VER)
int record_exception(EXCEPTION_POINTERS* info, CallOutcome& outcome) noexcept {
    outcome.exception_code = info->ExceptionRecord->ExceptionCode;
    outcome.exception_address =
        reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}
#define SEKIRO_GUARDED_CALL(outcome, statement)                                          \
    __try {                                                                              \
        statement;                                                                       \
        (outcome).returned = true;                                                       \
    } __except (record_exception(GetExceptionInformation(), outcome)) {                  \
    }
#else
#define SEKIRO_GUARDED_CALL(outcome, statement) (void)(outcome)
#endif

// Each engine call has its own function: structured exception handling needs plain data only.
CallOutcome call_create_player(std::uintptr_t function, std::uintptr_t world,
                               const PlayerSpec& spec) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, outcome.value = reinterpret_cast<CreatePlayerFn>(function)(
                                     world, kE1PlayerKind, &spec));
    return outcome;
}

CallOutcome call_activate(std::uintptr_t function, std::uintptr_t world, std::uint32_t entity_id) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, outcome.value = reinterpret_cast<ActivateFn>(function)(
                                     world, entity_id, kE1PlayerKind, kE2ActivateFlag));
    return outcome;
}

CallOutcome call_init_player(std::uintptr_t function, std::uintptr_t player) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<InitPlayerFn>(function)(player));
    return outcome;
}

CallOutcome call_set_player_id(std::uintptr_t function, std::uintptr_t player,
                               std::int32_t chr_type = kE1PlayerKind) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<SetPlayerIdFn>(function)(player, chr_type));
    return outcome;
}

CallOutcome call_set_game_data_chr_type(std::uintptr_t function, std::uintptr_t game_data,
                                        std::int32_t chr_type) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<SetPlayerIdFn>(function)(game_data, chr_type));
    return outcome;
}

// Applies Sekiro's native 3-step chrType update (FUN_1408d87e0):
//   1. FUN_1407c4220(PlayerGameData, chr_type)
//   2. OR 0x10 (FUN_1407b8dc0) on slab per-slot flag byte so the engine rebuilds the shader
//   3. FUN_1409f5170(PlayerIns, chr_type)
// chr_type = 0 renders the real opaque Wolf skin; chr_type = 1 renders the white phantom glow.
void apply_avatar_chr_type(const Context& context, std::uintptr_t player,
                           std::int32_t chr_type) noexcept {
    std::uintptr_t avatar_data = 0;
    if (read_value(player + kGameDataPointerOffset, avatar_data) && avatar_data != 0) {
        call_set_game_data_chr_type(context.base + kSetGameDataChrTypeRva, avatar_data, chr_type);
        std::uintptr_t slab = 0, slots = 0, flags = 0;
        if (read_value(context.base + kSlabGlobalRva, slab) && slab != 0 &&
            read_value(slab + kSlabSlotTableOffset, slots) && slots != 0 &&
            avatar_data >= slots && (avatar_data - slots) % kSlabSlotStride == 0 &&
            read_value(slab + kSlabSlotFlagsOffset, flags) && flags != 0) {
            const std::uintptr_t slot = (avatar_data - slots) / kSlabSlotStride;
            std::uint8_t slot_flags = 0;
            if (slot < kSlabSlotCount && read_value(flags + slot, slot_flags)) {
                write_value(flags + slot,
                            static_cast<std::uint8_t>(slot_flags | kSlabChrTypeChanged |
                                                      kSlabEquipmentChanged));
            }
        }
    }
    call_set_player_id(context.base + kSetPlayerIdRva, player, chr_type);
}

CallOutcome call_register_draw(std::uintptr_t function, std::uintptr_t player) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<InitPlayerFn>(function)(player));
    return outcome;
}

CallOutcome call_set_transform(std::uintptr_t function, std::uintptr_t player, const float* position,
                               const float* rotation) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<SetTransformFn>(function)(player, position,
                                                                             rotation, 1));
    return outcome;
}

// True when the engine call raised an exception (and the report now says so).
bool call_raised(Report& report, const char* stage, const CallOutcome& outcome) {
    report.flag((std::string(stage) + "_returned").c_str(), outcome.returned);
    if (outcome.returned) return false;
    report.address("exception_code", outcome.exception_code);
    report.address("exception_address", outcome.exception_address);
    fail(report, stage, "engine call raised an exception");
    return true;
}

CallOutcome call_engine_alloc(std::uintptr_t function, std::size_t size, void* heap) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, outcome.value = reinterpret_cast<std::uintptr_t>(
                                     reinterpret_cast<EngineAllocFn>(function)(size, size, heap)));
    return outcome;
}

CallOutcome call_construct(std::uintptr_t function, std::uintptr_t object) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<ConstructFn>(function)(
                                     reinterpret_cast<void*>(object)));
    return outcome;
}

CallOutcome call_register_listener(std::uintptr_t function, std::uintptr_t ragdoll,
                                   std::uintptr_t listener) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<RegisterListenerFn>(function)(
                                     ragdoll, reinterpret_cast<void*>(listener), -1));
    return outcome;
}

CallOutcome call_set_draw_enabled(std::uintptr_t function, std::uintptr_t entity,
                                  bool enabled) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<SetDrawEnabledFn>(function)(entity, enabled));
    return outcome;
}

CallOutcome call_make_key(std::uintptr_t function, void* key_holder) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, reinterpret_cast<MakeKeyFn>(function)(key_holder));
    return outcome;
}

CallOutcome call_equip_record(std::uintptr_t function, std::uintptr_t game_data, void* record) noexcept {
    CallOutcome outcome;
    SEKIRO_GUARDED_CALL(outcome, outcome.value = reinterpret_cast<EquipRecordFn>(function)(game_data, record));
    return outcome;
}

// Loopback of the engine's type-0x0C path: serialize the local player's equipment into a record,
// then apply it to the created player through the engine's own setters.
bool copy_equipment_via_engine(Report& report, const Context& context, std::uintptr_t player) noexcept {
    std::uintptr_t source = 0;
    std::uintptr_t target = 0;
    if (!read_value(context.local_player + kGameDataPointerOffset, source) || source == 0 ||
        !read_value(player + kGameDataPointerOffset, target) || target == 0 || source == target) {
        fail(report, "equipment", "game data pointers unreadable or shared");
        return false;
    }
    std::uint32_t target_id = 0;
    read_value(target + kGameDataIdOffset, target_id);

    alignas(16) std::array<std::uint32_t, kEquipRecordSize / 4> record{};
    const CallOutcome serialized =
        call_equip_record(context.base + kSerializeEquipRva, source, record.data());
    if (call_raised(report, "equip_serialize", serialized)) return false;
    record[0] = target_id;  // the apply step copies the id into the target; keep the target's own
    const CallOutcome applied =
        call_equip_record(context.base + kApplyEquipRva, target, record.data());
    if (call_raised(report, "equip_apply", applied)) return false;
    report.flag("equipment_copied", true);
    return true;
}

std::atomic<bool> g_create_attempted{false};
std::atomic<bool> g_player_initialized{false};
// Game thread only: the avatar this module created and the world it was created in.
std::uintptr_t g_avatar = 0;
std::int32_t g_avatar_coop_team = -1;  // team the engine gave the avatar; used in co-op mode
std::uintptr_t g_settling_local_player = 0;
unsigned long long g_settling_since_ms = 0;
std::atomic<bool> g_avatar_shown{true};

// Appearance sync: our record goes out on change (and every kAppearanceResendMs); the peer's
// record is applied to the avatar whenever it differs from what the avatar last received.
constexpr unsigned long long kAppearanceResendMs = 5000;
using EquipRecord = std::array<std::uint32_t, kEquipRecordSize / 4>;
std::mutex g_peer_appearance_mutex;
EquipRecord g_peer_appearance{};
bool g_have_peer_appearance = false;
EquipRecord g_applied_appearance{};   // game thread
bool g_appearance_applied = false;    // game thread; reset when the avatar is recreated
EquipRecord g_sent_appearance{};      // game thread
unsigned long long g_next_appearance_send_ms = 0;

void sync_appearance(const Context& context) noexcept {
    std::uintptr_t local_data = 0;
    alignas(16) EquipRecord local{};
    if (read_value(context.local_player + kGameDataPointerOffset, local_data) && local_data != 0 &&
        call_equip_record(context.base + kSerializeEquipRva, local_data, local.data()).returned) {
        const unsigned long long now = GetTickCount64();
        if (local != g_sent_appearance || now >= g_next_appearance_send_ms) {
            state_relay::StatePacket packet;
            packet.type = kAppearanceMessageType;
            packet.size = static_cast<std::uint32_t>(kEquipRecordSize);
            std::memcpy(packet.bytes.data(), local.data(), kEquipRecordSize);
            state_relay::push_outbound(packet);
            g_sent_appearance = local;
            g_next_appearance_send_ms = now + kAppearanceResendMs;
        }
    }

    if (!g_player_initialized.load() || context.created_player == 0) return;
    alignas(16) EquipRecord peer{};
    {
        std::lock_guard lock(g_peer_appearance_mutex);
        if (!g_have_peer_appearance) return;
        peer = g_peer_appearance;
    }
    if (g_appearance_applied && peer == g_applied_appearance) return;
    std::uintptr_t avatar_data = 0;
    std::uint32_t avatar_id = 0;
    if (!read_value(context.created_player + kGameDataPointerOffset, avatar_data) ||
        avatar_data == 0 || !read_value(avatar_data + kGameDataIdOffset, avatar_id)) {
        return;
    }
    const auto source = peer;
    peer[0] = avatar_id;  // the apply step copies the id into the target; keep the avatar's own
    if (!call_equip_record(context.base + kApplyEquipRva, avatar_data, peer.data()).returned) return;
    // What the engine's type-0x0C receiver (FUN_1408d7930) does next: FUN_1407b8de0(slot, 1) sets
    // bit 0x04 in the slab's per-slot flag bytes, which makes the engine rebuild the look.
    std::uintptr_t slab = 0, slots = 0, flags = 0;
    if (!read_value(context.base + kSlabGlobalRva, slab) || slab == 0 ||
        !read_value(slab + kSlabSlotTableOffset, slots) || slots == 0 || avatar_data < slots ||
        (avatar_data - slots) % kSlabSlotStride != 0 ||
        !read_value(slab + kSlabSlotFlagsOffset, flags) || flags == 0) {
        return;
    }
    const std::uintptr_t slot = (avatar_data - slots) / kSlabSlotStride;
    std::uint8_t slot_flags = 0;
    if (slot < kSlabSlotCount && read_value(flags + slot, slot_flags) &&
        write_value(flags + slot, static_cast<std::uint8_t>(slot_flags | kSlabEquipmentChanged))) {
        g_applied_appearance = source;
        g_appearance_applied = true;
    }
}

void run_create(Report& report, bool use_network_session, bool as_npc_player) noexcept {
    Context context;
    if (!check_world(report, context)) return;
    if (context.expected_slot < 0) {
        fail(report, "create", "no free player slot >= 1");
        return;
    }
    if (g_create_attempted.exchange(true)) {
        fail(report, "create", "a create was already attempted in this process");
        return;
    }

    PlayerSpec spec{};
    spec.id = kE1PlayerId;
    spec.type = kNetworkPlayerControllerType;
    spec.game_data = reinterpret_cast<void*>(context.game_data);
    spec.key = nullptr;  // null key -> PlayerDebugSession: no session, connection or Steam needed
    // A non-null key selects PlayerNetworkSession, which is what the engine's own flow uses. The
    // key is an empty engine-initialised {ptr, lock} holder; the session copies it.
    alignas(16) static std::array<std::uint8_t, 0x40> s_key_storage{};
    if (use_network_session) {
        const CallOutcome made = call_make_key(context.base + kMakeKeyRva, s_key_storage.data());
        if (call_raised(report, "make_key", made)) return;
        spec.key = s_key_storage.data();
    }
    report.flag("network_session_requested", use_network_session);
    // PlayerIns::SetupModel (FUN_140a2c2b0) gives the full draw setup only to the local player
    // (id 0) and to NPC players, recognised by a PlayerGameData id in [10,000,000, 10,000,040)
    // (vtable[0x1B0], FUN_140a2b4e0). Online phantoms get a reduced setup that Sekiro never draws.
    if (as_npc_player) {
        const std::uint32_t npc_id = kNpcPlayerIdBase + static_cast<std::uint32_t>(context.expected_slot);
        if (!write_value(context.game_data + kGameDataIdOffset, npc_id)) {
            fail(report, "create", "could not set the NPC-player game data id");
            return;
        }
        report.number("npc_player_game_data_id", npc_id);
    }
    spec.context = reinterpret_cast<void*>(context.session_context);
    spec.extra = 0;

    report.number("spec_id", spec.id);
    report.number("spec_type", spec.type);
    report.number("kind", kE1PlayerKind);

    const CallOutcome outcome =
        call_create_player(context.base + kCreatePlayerRva, context.world, spec);
    if (call_raised(report, "create", outcome)) return;
    report.address("returned_player", outcome.value);
    if (outcome.value == 0) {
        fail(report, "create", "CreatePlayer returned null");
        return;
    }

    std::uintptr_t stored = 0;
    read_value(slot_entry(context, context.expected_slot), stored);
    report.address("slot_entry_after", stored);
    report.flag("slot_holds_returned_player", stored == outcome.value);

    std::uintptr_t vtable = 0;
    std::uint32_t player_id = 0;
    std::uintptr_t session = 0;
    std::uintptr_t session_vtable = 0;
    read_value(outcome.value, vtable);
    read_value(outcome.value + kPlayerIdOffset, player_id);
    if (read_value(outcome.value + kPlayerSessionOffset, session) && session != 0) {
        read_value(session, session_vtable);
    }
    report.address("player_vtable_rva", vtable != 0 ? vtable - context.base : 0);
    report.flag("player_is_PlayerIns", vtable == context.base + kPlayerInsVtableRva);
    report.number("player_id_field", player_id);
    report.address("session_vtable_rva", session_vtable != 0 ? session_vtable - context.base : 0);
    report.flag("session_is_debug", session_vtable == context.base + kPlayerDebugSessionVtableRva);
    report.flag("session_is_network",
                session_vtable == context.base + kPlayerNetworkSessionVtableRva);

    report.text("stage", "created");
    report.flag("ok", stored == outcome.value);
}

// The asm (equipment) draw entity of a player built at runtime is created with drawing disabled
// (bit 0 of entity+0x840), so FUN_140f14a70 never submits its parts. The engine's own setter is
// the entity's vtable slot 0xF0 (FUN_140f15d50: bit 0 = argument); calling it with 1 makes the
// body render. The entity is ChrAsmModel (PlayerIns+0x2150) + 0x10.
bool set_body_draw(Report& report, const Context& context, std::uintptr_t player, bool shown) noexcept {
    std::uintptr_t asm_model = 0, entity = 0, entity_vtable = 0, setter = 0;
    if (!read_value(player + kChrAsmModelOffset, asm_model) || asm_model == 0 ||
        !read_value(asm_model + kAsmDrawEntityOffset, entity) || entity == 0 ||
        !read_value(entity, entity_vtable) ||
        entity_vtable != context.base + kAsmModelDrawEntityVtableRva ||
        !read_value(entity_vtable + kSetDrawEnabledSlot, setter) ||
        setter != context.base + kSetDrawEnabledRva) {
        fail(report, "draw", "asm draw entity guard failed");
        return false;
    }
    const CallOutcome outcome = call_set_draw_enabled(setter, entity, shown);
    if (call_raised(report, "set_draw_enabled", outcome)) return false;
    std::uint32_t flags = 0;
    read_value(entity + kAsmDrawEntityFlagsOffset, flags);
    report.flag("body_draw_enabled", (flags & 1U) != 0);
    return ((flags & 1U) != 0) == shown;
}

// The body collision listener (CSChrCollisionListner at ChrCtrl+0x30) is created by ChrCtrl
// construction (FUN_1407e1030) only for the local player, so a created player has none: other
// characters pass through it and attacks never connect. Do what that branch does: allocate the
// listener from the engine heap, construct it, store it and register it on every ragdoll body.
bool attach_collision_listener(Report& report, const Context& context,
                               std::uintptr_t player) noexcept {
    std::uintptr_t ctrl = 0, ragdoll = 0, existing = 0, heap = 0;
    if (!read_value(player + kChrCtrlOffset, ctrl) || ctrl == 0 ||
        !read_value(ctrl + kCtrlRagdollOffset, ragdoll) || ragdoll == 0 ||
        !read_value(ctrl + kCtrlCollisionListenerOffset, existing) ||
        !read_value(context.base + kEngineHeapGlobalRva, heap) || heap == 0) {
        fail(report, "collision", "ChrCtrl, ragdoll or engine heap unreadable");
        return false;
    }
    if (existing != 0) {
        report.flag("collision_listener_existed", true);
        return true;
    }
    const CallOutcome allocated = call_engine_alloc(context.base + kEngineAllocRva,
                                                    kCollisionListenerSize,
                                                    reinterpret_cast<void*>(heap));
    if (call_raised(report, "collision_alloc", allocated)) return false;
    if (allocated.value == 0) {
        fail(report, "collision", "engine allocation failed");
        return false;
    }
    const CallOutcome constructed =
        call_construct(context.base + kCollisionListenerCtorRva, allocated.value);
    if (call_raised(report, "collision_ctor", constructed)) return false;
    if (!write_value(ctrl + kCtrlCollisionListenerOffset, allocated.value)) {
        fail(report, "collision", "listener store failed");
        return false;
    }
    const CallOutcome registered =
        call_register_listener(context.base + kRegisterListenerRva, ragdoll, allocated.value);
    if (call_raised(report, "collision_register", registered)) return false;
    report.flag("collision_listener_attached", true);
    return true;
}

void run_place(Report& report, float offset_x, float offset_z,
               const float* world_position) noexcept {
    Context context;
    if (!check_world(report, context)) return;
    const std::uintptr_t player = context.created_player;
    if (player == 0) {
        fail(report, "place", "no player in the E1 slot; run create first");
        return;
    }
    std::uintptr_t vtable = 0;
    if (!read_value(player, vtable) || vtable != context.base + kPlayerInsVtableRva) {
        fail(report, "place", "slot 1 does not hold a PlayerIns");
        return;
    }

    std::uint32_t entity_id = 0;
    if (!read_value(player + kEntityIdOffset, entity_id)) {
        fail(report, "place", "entity id unreadable");
        return;
    }
    report.address("player", player);
    report.address("entity_id", entity_id);

    Transform local;
    if (!read_transform(context.local_player, local)) {
        fail(report, "place", "local transform unreadable");
        return;
    }
    report_transform(report, "local", local);
    report.real("offset_x", offset_x);
    report.real("offset_z", offset_z);
    Transform before;
    if (read_transform(player, before)) report_transform(report, "before", before);

    if (!g_player_initialized.load()) {
        // The engine fills this slot from the peer's type-8 record; here it comes from the local player.
        if (!copy_equipment_via_engine(report, context, player)) return;

        // What FUN_140a7a840 does right after CreatePlayer for kinds 1, 2 and 0xC.
        const CallOutcome id_set = call_set_player_id(context.base + kSetPlayerIdRva, player);
        if (call_raised(report, "set_player_id", id_set)) return;
        const CallOutcome drawn = call_register_draw(context.base + kRegisterDrawRva, player);
        if (call_raised(report, "register_draw", drawn)) return;
        std::uint8_t player_flags = 0;
        if (read_value(player + kPlayerFlagsOffset, player_flags)) {
            report.flag("flag_bit3_cleared",
                        write_value(player + kPlayerFlagsOffset,
                                    static_cast<std::uint8_t>(player_flags & 0xF7)));
        }

        const CallOutcome activated =
            call_activate(context.base + kActivateRva, context.world, entity_id);
        if (call_raised(report, "activate", activated)) return;
        report.address("activate_result", activated.value);
        report.flag("activate_returned_same_player", activated.value == player);
        if (activated.value != player) {
            fail(report, "activate", "activation did not return the created player");
            return;
        }
        const CallOutcome initialized = call_init_player(context.base + kInitPlayerRva, player);
        if (call_raised(report, "init", initialized)) return;
        read_value(player + kTeamTypeOffset, g_avatar_coop_team);
        const std::int32_t initial_chr_type = ui_prefs::current().phantom_appearance ? 1 : 0;
        if (initial_chr_type != kE1PlayerKind) {
            apply_avatar_chr_type(context, player, initial_chr_type);
            if (g_avatar_coop_team >= 0) write_value(player + kTeamTypeOffset, g_avatar_coop_team);
        }
        if (!set_body_draw(report, context, player, true)) return;
        if (!attach_collision_listener(report, context, player)) return;
        g_player_initialized.store(true);
    }

    // The engine reads these with MOVDQA, which faults unless they are 16-byte aligned.
    alignas(16) float position[4] = {local.x + offset_x, local.y, local.z + offset_z, 1.0f};
    if (world_position != nullptr) {
        position[0] = world_position[0];
        position[1] = world_position[1];
        position[2] = world_position[2];
    }
    alignas(16) const float rotation[4] = {0.0f, local.yaw, 0.0f, 1.0f};
    const CallOutcome placed =
        call_set_transform(context.base + kSetTransformRva, player, position, rotation);
    if (call_raised(report, "set_transform", placed)) return;
    report.flag("visible_flag_written", write_value(player + kVisibleFlagOffset, std::uint16_t{1}));

    Transform after;
    if (read_transform(player, after)) report_transform(report, "after", after);
    std::uint8_t flags = 0;
    std::uint16_t visible = 0;
    read_value(player + kPlayerFlagsOffset, flags);
    read_value(player + kVisibleFlagOffset, visible);
    report.number("flags_1A11", flags);
    report.number("visible_1AF5", visible);

    report.text("stage", "placed");
    report.flag("ok", true);
}

}  // namespace detail

using namespace detail;

void set_remote_avatar_shown(bool shown) noexcept { g_avatar_shown.store(shown); }

void reset_appearance() noexcept {
    std::lock_guard lock(g_peer_appearance_mutex);
    g_have_peer_appearance = false;
    g_appearance_applied = false;
    g_next_appearance_send_ms = 0;
}

// True once the local player has existed and stood on ground for kWorldSettleMs. An avatar
// created while the map is still loading never activates (draw mode -2, no ground contact).
bool world_settled(const Context& context) noexcept {
    const unsigned long long now = GetTickCount64();
    if (context.local_player != g_settling_local_player) {
        g_settling_local_player = context.local_player;
        g_settling_since_ms = now;
    }
    std::uintptr_t ground = 0;
    if (!read_value(context.local_player + kGroundHitOffset, ground) || ground == 0) {
        g_settling_since_ms = now;
        return false;
    }
    return now - g_settling_since_ms >= kWorldSettleMs;
}

bool ensure_remote_avatar() noexcept {
    Report report;
    Context context;
    if (!check_world(report, context)) return false;
    // The engine destroyed or replaced the avatar (area reload): start over with a new one.
    if (g_avatar != 0 && context.created_player != g_avatar) {
        g_avatar = 0;
        g_create_attempted.store(false);
        g_player_initialized.store(false);
        g_appearance_applied = false;
        state_relay::forget_remote();
    }
    if (!world_settled(context)) return false;
    // Send our own state from now on: the peer creates its avatar of us only once it has data.
    state_relay::set_loopback(false, 0, 0.0f);
    if (!state_relay::stats().local_attached && !state_relay::attach_local(context.local_player)) {
        return false;
    }
    // A type-1 delta can omit movement. Wait for a usable position before creating
    // the actor: creating it too early leaves the NetworkManipulator idle.
    float peer_position[3] = {};
    if ((!context.created_player || !g_player_initialized.load()) &&
        !state_relay::latest_inbound_position(peer_position)) return false;
    if (context.created_player == 0) {
        if (g_create_attempted.load()) return false;
        Report create_report;
        run_create(create_report, false, true);
        context = Context{};
        if (!check_world(report, context) || context.created_player == 0) return false;
        g_avatar = context.created_player;
    }
    if (!g_player_initialized.load()) {
        Report place_report;
        // Place it where the peer actually is: a spot beside the local player can be inside
        // scenery (e.g. the Sculptor's Idol at a fresh load), and the engine then never completes
        // the placement request (PlayerIns+0x1AF5), leaving the avatar inactive.
        run_place(place_report, 0.0f, 0.0f, peer_position);
        if (!g_player_initialized.load()) return false;
    }
    if (!state_relay::stats().remote_attached &&
        !state_relay::attach_remote(context.created_player)) {
        return false;
    }
    return true;
}

void detail::maintain_remote_avatar() noexcept {
    Report report;
    Context context;
    if (!check_world(report, context)) return;

    // Only while the session runs (the relay's local end is attached once the world settled).
    if (state_relay::stats().local_attached) sync_appearance(context);

    if (g_player_initialized.load() && context.created_player != 0) {
        // Keep the body's draw flag in the requested state: the engine clears it again while it
        // processes the placement request (PlayerIns+0x1AF5), and the runtime hides the avatar
        // while no peer is connected.
        std::uintptr_t asm_model = 0, entity = 0;
        std::uint32_t flags = 0;
        if (read_value(context.created_player + kChrAsmModelOffset, asm_model) && asm_model != 0 &&
            read_value(asm_model + kAsmDrawEntityOffset, entity) && entity != 0 &&
            read_value(entity + kAsmDrawEntityFlagsOffset, flags) &&
            ((flags & 1U) != 0) != g_avatar_shown.load()) {
            set_body_draw(report, context, context.created_player, g_avatar_shown.load());
        }

        // Live toggle between Real Wolf skin (chrType=0) and Co-op White Phantom (chrType=1).
        std::int32_t current_chr_type = -1;
        const std::int32_t wanted_chr_type = ui_prefs::current().phantom_appearance ? 1 : 0;
        if (read_value(context.created_player + kPlayerIdOffset, current_chr_type) &&
            current_chr_type != wanted_chr_type) {
            apply_avatar_chr_type(context, context.created_player, wanted_chr_type);
        }

        // Team for the current mode: hostile in PvP, the engine's own (ally) team in co-op. The
        // mode can change at runtime, and the engine re-derives ChrIns+0x74 on some events.
        std::int32_t team = 0;
        if (g_avatar_coop_team >= 0 && read_value(context.created_player + kTeamTypeOffset, team)) {
            const std::int32_t wanted =
                g_avatar_shown.load() && game_mode() == GameMode::pvp ? kPvpTeamType : g_avatar_coop_team;
            if (team != wanted) write_value(context.created_player + kTeamTypeOffset, wanted);
        }
    }

    // Re-attach the state tap when the engine has recreated the local player.
    if (state_relay::stats().local_attached) {
        std::uintptr_t world = 0;
        std::uintptr_t local_player = 0;
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        if (read_value(base + kWorldChrManGlobalRva, world) && world != 0 &&
            read_value(world + kLocalPlayerOffset, local_player)) {
            state_relay::maintain(local_player);
        }
    }
}

void receive_appearance(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size != kEquipRecordSize) return;
    std::lock_guard lock(g_peer_appearance_mutex);
    std::memcpy(g_peer_appearance.data(), data, kEquipRecordSize);
    g_have_peer_appearance = true;
}

}  // namespace sekiro106::player_factory
