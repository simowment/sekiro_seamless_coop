#include "sekiro_1_06_dispatch_canary.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <span>
#include <sstream>
#include <string>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace sekiro106 {

namespace {

const char* kDebugLogPath =
    "sekiro_coop_debug.log";

void log(const std::string& msg) noexcept {
    std::ofstream f(kDebugLogPath, std::ios::app);
    if (f) f << msg << "\n";
}

std::string hex(std::uintptr_t v) noexcept {
    std::stringstream ss;
    ss << "0x" << std::hex << std::uppercase << v;
    return ss.str();
}

// -----------------------------------------------------------------------
// Build-specific facts for sekiro.exe 1.6.0.0
// SHA-256: 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90
// -----------------------------------------------------------------------

// FUN_140a07b50 — manager list vector-at (RVA 0xA07B50)
constexpr std::uintptr_t kListAtRva = 0xA07B50;
// FUN_140a2a110 — entry entity-id extractor (RVA 0xA2A110)
constexpr std::uintptr_t kGetIdRva = 0xA2A110;
// DAT_143d7a1e0 — NetPlayerManager global (RVA 0x3D7A1E0)
constexpr std::uintptr_t kManagerGlobalRva = 0x3D7A1E0;
// FUN_1408e6b50 — pop_event (dequeue), NOT a registration call; see
// analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 1. Used only as a
// build-validation prologue anchor.
constexpr std::uintptr_t kDequeueEventRva = 0x8E6B50;
constexpr std::uintptr_t kNetModuleGlobalRva = 0x3D948E8;
constexpr std::uintptr_t kDispatchManagerGlobalRva = 0x3D67C90;
constexpr std::uintptr_t kSlabGlobalRva = 0x3D5AAC0;
constexpr std::uintptr_t kSessionContextGlobalRva = 0x3D67408;
constexpr std::uintptr_t kLocalPlayerOffset = 0x88;
constexpr std::uintptr_t kLocalPlayerModuleOffset = 0x20B8;
constexpr std::uintptr_t kModuleSessionOffset = 0x18;
constexpr std::uintptr_t kSessionArgumentOffset = 0x60;
constexpr std::uintptr_t kSlabSlotTableOffset = 0x10;
constexpr std::uintptr_t kSlabSlotStride = 0xA10;
constexpr std::uintptr_t kEngineSessionOffset = 0x3238;
constexpr std::uint32_t kRegistrationType = 0x32;
constexpr std::uint32_t kMaxRegistrationSlot = 64;

constexpr std::array<std::byte, 32> kDequeueEventProloguePattern = {
    std::byte{0x48}, std::byte{0x89}, std::byte{0x5C}, std::byte{0x24},
    std::byte{0x08}, std::byte{0x48}, std::byte{0x89}, std::byte{0x6C},
    std::byte{0x24}, std::byte{0x10}, std::byte{0x48}, std::byte{0x89},
    std::byte{0x74}, std::byte{0x24}, std::byte{0x18}, std::byte{0x48},
    std::byte{0x89}, std::byte{0x7C}, std::byte{0x24}, std::byte{0x20},
    std::byte{0x41}, std::byte{0x56}, std::byte{0x48}, std::byte{0x83},
    std::byte{0xEC}, std::byte{0x20}, std::byte{0x48}, std::byte{0x8B},
    std::byte{0xF1}, std::byte{0x49}, std::byte{0x63}, std::byte{0xD8},
};

// Spawn candidates in the signature region (RVA 0x8D8800-0x8DA000).
// All are called with the 4-arg spawn shape; x64 callees ignore extra args.
// NOTE: the two thunks (0x8D8A50, 0x8D8A70) are excluded — they are indirect
// jumps to unpredictable targets and crashed the game when probed directly.
//   0x8D8A84  handler+0x98 jmp (E9) -> FUN_1408d9bf0
//   0x8D8A90  fn with mov r8d 0x1C/0xFA/0x101 getters
//   0x8D8AF5  signature's last anchor: prologue 40 57 48 83 EC 40 48 C7 44 24 20
//   0x8D9BF0  FUN_1408d9bf0 — type-0xC enqueue (strongest candidate)
constexpr std::array<std::uintptr_t, 4> kProbeCandidates = {
    0x8D8A84, 0x8D8A90, 0x8D8AF5, 0x8D9BF0,
};

struct SpawnDescriptor {
    std::uint64_t type_and_id{};
    std::uintptr_t slab_slot_ptr{};
    std::uint64_t reserved_10{};
    std::uintptr_t engine_session{};
    std::uint64_t reserved_20{};
};
static_assert(sizeof(SpawnDescriptor) == 0x28);

// Active-player list head at manager + 0x40 (count at +0x40, data at +0x48)
constexpr std::uintptr_t kActiveListOffset = 0x40;
// Per-type bucket table array at manager + 0x518 (8 qword slots scanned)
constexpr std::uintptr_t kBucketArrayOffset = 0x518;
constexpr std::uint32_t kBucketSlotCount = 8;
// Hard caps so a garbage count can never run away.
constexpr std::uint32_t kMaxEntriesToDump = 16;

template <typename T>
bool read_val(std::uintptr_t address, T& value) noexcept {
    if (address < 0x10000) return false;
    SIZE_T received{};
    return ReadProcessMemory(GetCurrentProcess(),
                             reinterpret_cast<LPCVOID>(address),
                             &value, sizeof(value), &received) != FALSE &&
           received == sizeof(value);
}

// Raw per-entry probe kept free of C++ locals so SEH is legal here.
bool probe_entry(ListAtFn list_at, GetIdFn get_id,
                 std::uintptr_t list_head, std::int32_t index,
                 std::uintptr_t& out_entry, std::uint32_t& out_id,
                 bool& out_id_ok) noexcept {
    out_entry = 0;
    out_id = 0;
    out_id_ok = false;
    __try {
        const std::uintptr_t entry = list_at(reinterpret_cast<void*>(list_head), index);
        if (entry == 0) return true;  // empty slot, not a fault
        alignas(8) unsigned char scratch[40]{};
        const std::uintptr_t id_ptr = get_id(reinterpret_cast<void*>(entry), scratch);
        out_entry = entry;
        out_id_ok = read_val(id_ptr, out_id);
        return true;
    } __except (1) {
        return false;
    }
}

bool check_prologue(std::uintptr_t address,
                    std::span<const std::byte> expected) noexcept {
    if (address < 0x10000 || expected.empty() || expected.size() > 64) {
        return false;
    }
    std::array<std::byte, 64> actual{};
    SIZE_T received{};
    if (ReadProcessMemory(GetCurrentProcess(),
                          reinterpret_cast<LPCVOID>(address), actual.data(),
                          expected.size(), &received) == FALSE ||
        received != expected.size()) {
        return false;
    }
    return std::memcmp(actual.data(), expected.data(), expected.size()) == 0;
}

// Keep the native call in a function with no C++ objects so MSVC can contain
// an access violation with SEH without crossing object lifetimes.
bool invoke_spawn(SpawnFn fn, void* session_arg,
                  const SpawnDescriptor* descriptor,
                  std::uint32_t& result, DWORD& exception_code) noexcept {
    result = 0;
    exception_code = 0;
    if (fn == nullptr) return false;
    std::uint32_t flags = 1;
    __try {
        result = fn(session_arg, descriptor, &flags, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        exception_code = 0xC0000005u;
        return false;
    }
}

struct SpawnSnapshot {
    std::int32_t active_count = -1;
    std::array<std::uint64_t, 4> slot_qwords{};
};

void snapshot_spawn_state(std::uintptr_t manager, std::uintptr_t slab_slot,
                          SpawnSnapshot& snap) noexcept {
    read_val(manager + kActiveListOffset, snap.active_count);
    for (std::size_t i = 0; i < snap.slot_qwords.size(); ++i) {
        read_val(slab_slot + i * 8, snap.slot_qwords[i]);
    }
}

}  // namespace

std::optional<DispatchCanary> DispatchCanary::create(std::string& error) noexcept {
    error.clear();
    const HMODULE base = GetModuleHandleW(nullptr);
    if (!base) {
        error = "no module base";
        return std::nullopt;
    }
    const auto base_addr = reinterpret_cast<std::uintptr_t>(base);

    DispatchCanary c;
    c.spawn_fn_ = reinterpret_cast<SpawnFn>(base_addr + kProbeCandidates.back());
    if (!check_prologue(base_addr + kDequeueEventRva,
                        std::span<const std::byte>(kDequeueEventProloguePattern.data(),
                                                   kDequeueEventProloguePattern.size()))) {
        error = "dequeue prologue mismatch";
        return std::nullopt;
    }
    log("dispatch_canary: created base=" + hex(base_addr) +
        " candidates=" + std::to_string(kProbeCandidates.size()));
    return c;
}

bool DispatchCanary::enqueue_spawn(std::uint32_t slot_index,
                                   float x, float y, float z) noexcept {
    if (!spawn_fn_) {
        log("dispatch_canary: called before create");
        return false;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (base == 0) {
        log("dispatch_canary: no module base");
        return false;
    }

    std::uintptr_t manager = 0;
    if (!read_val(base + kManagerGlobalRva, manager) || manager == 0) {
        log("dispatch_canary: manager global null");
        return false;
    }

    // --- Active-player list at manager+0x40 ---
    std::int32_t count = 0;
    if (!read_val(manager + kActiveListOffset, count)) {
        log("dispatch_canary: failed reading active count");
        return false;
    }
    log("dispatch_canary: manager=" + hex(manager) +
        " active_count=" + std::to_string(count));

    const std::int32_t dump = (count < 0) ? 0 :
        (count > static_cast<std::int32_t>(kMaxEntriesToDump)
             ? static_cast<std::int32_t>(kMaxEntriesToDump) : count);
    for (std::int32_t i = 0; i < dump; ++i) {
        std::uintptr_t entry = 0;
        std::uint32_t id = 0;
        bool id_ok = false;
        const bool ok = probe_entry(list_at_fn_, get_id_fn_,
                                    manager + kActiveListOffset, i,
                                    entry, id, id_ok);
        if (!ok) {
            log("dispatch_canary:   [" + std::to_string(i) + "] EXCEPTION");
        } else if (entry == 0) {
            log("dispatch_canary:   [" + std::to_string(i) + "] entry=null");
        } else if (!id_ok) {
            log("dispatch_canary:   [" + std::to_string(i) + "] entry=" +
                hex(entry) + " id unreadable");
        } else {
            log("dispatch_canary:   [" + std::to_string(i) + "] entry=" +
                hex(entry) + " entity_id=" + hex(id) +
                " (" + std::to_string(id) + ")");
        }
    }

    // --- Per-type bucket tables at manager+0x518 ---
    for (std::uint32_t b = 0; b < kBucketSlotCount; ++b) {
        std::uintptr_t bucket = 0;
        if (!read_val(manager + kBucketArrayOffset + b * 8, bucket)) {
            log("dispatch_canary:   bucket[" + std::to_string(b) + "] unreadable");
            continue;
        }
        if (bucket == 0) {
            log("dispatch_canary:   bucket[" + std::to_string(b) + "] null");
            continue;
        }
        std::int32_t bcount = 0;
        read_val(bucket, bcount);
        log("dispatch_canary:   bucket[" + std::to_string(b) + "]=" + hex(bucket) +
            " count=" + std::to_string(bcount));
    }

    // --- Net-module gate state (the spawn pipeline's hard gate) ---
    std::uintptr_t net_module = 0;
    read_val(base + kNetModuleGlobalRva, net_module);
    log("dispatch_canary: net_module=" + hex(net_module) +
        (net_module == 0 ? " (NULL -> spawn gate closed)" : " (active)"));

    if (net_module != 0) {
        std::int32_t state = -1;
        if (read_val(net_module + 0x184, state)) {
            log("dispatch_canary: net_module state(+0x184)=" + std::to_string(state) +
                ((state == 3 || state == 6) ? " (READY)" : " (NOT ready)"));
        }
    }

    std::uintptr_t dispatch_mgr_probe = 0;
    read_val(base + kDispatchManagerGlobalRva, dispatch_mgr_probe);
    log("dispatch_canary: dispatch_manager=" + hex(dispatch_mgr_probe) +
        (dispatch_mgr_probe == 0 ? " (NULL)" : ""));

    // --- FUN_1408d9bf0 enqueue gates: dispatch_mgr+0x10, slab+8, slab+0x18 ---
    std::uintptr_t slab_probe = 0;
    read_val(base + kSlabGlobalRva, slab_probe);
    if (slab_probe != 0) {
        std::uintptr_t gate_mgr10 = 0, gate_slab8 = 0, gate_slab18 = 0;
        if (dispatch_mgr_probe != 0) read_val(dispatch_mgr_probe + 0x10, gate_mgr10);
        read_val(slab_probe + 0x8, gate_slab8);
        read_val(slab_probe + 0x18, gate_slab18);
        log("dispatch_canary: enqueue gates mgr+0x10=" + hex(gate_mgr10) +
            " slab+8=" + hex(gate_slab8) +
            " slab+0x18=" + hex(gate_slab18) +
            ((gate_mgr10 != 0 && gate_slab8 != 0 && gate_slab18 != 0)
                 ? " (OPEN)" : " (CLOSED)"));
    } else {
        log("dispatch_canary: slab global null (enqueue gate closed)");
    }

    std::uintptr_t lp = 0, mod = 0, sess = 0;
    read_val(manager + kLocalPlayerOffset, lp);
    if (lp != 0) read_val(lp + kLocalPlayerModuleOffset, mod);
    if (mod != 0) read_val(mod + kModuleSessionOffset, sess);
    log("dispatch_canary: session_chain local=" + hex(lp) +
        " module=" + hex(mod) + " session=" + hex(sess) +
        (sess == 0 ? " (session null -> spawn gated)" : ""));

    log("dispatch_canary: enumeration complete");

    if (slot_index > kMaxRegistrationSlot) {
        log("dispatch_canary: slot index rejected=" + std::to_string(slot_index));
        return false;
    }

    // Match the reference chain: local player -> module +0x20b8 -> session
    // context +0x60. In title/single-player state this is normally null, so
    // the canary refuses to call the engine until the native context exists.
    std::uintptr_t local_player = 0;
    std::uintptr_t module = 0;
    std::uintptr_t session_context = 0;
    if (!read_val(manager + kLocalPlayerOffset, local_player) ||
        local_player == 0 ||
        !read_val(local_player + kLocalPlayerModuleOffset, module) ||
        module == 0 ||
        !read_val(module + kModuleSessionOffset, session_context) ||
        session_context == 0) {
        log("dispatch_canary: native session chain unavailable local=" +
            hex(local_player) + " module=" + hex(module) +
            " session=" + hex(session_context));
        return false;
    }

    std::uintptr_t slab = 0;
    std::uintptr_t slot_table = 0;
    if (!read_val(base + kSlabGlobalRva, slab) || slab == 0 ||
        !read_val(slab + kSlabSlotTableOffset, slot_table) ||
        slot_table == 0) {
        log("dispatch_canary: slab chain unavailable slab=" + hex(slab) +
            " slots=" + hex(slot_table));
        return false;
    }
    const std::uintptr_t slot_delta =
        static_cast<std::uintptr_t>(slot_index) * kSlabSlotStride;
    if (slot_table > static_cast<std::uintptr_t>(-1) - slot_delta) {
        log("dispatch_canary: slab slot address overflow");
        return false;
    }
    const std::uintptr_t slab_slot = slot_table + slot_delta;

    std::uintptr_t engine_session_global = 0;
    if (!read_val(base + kSessionContextGlobalRva, engine_session_global) ||
        engine_session_global == 0) {
        log("dispatch_canary: engine session global null");
        return false;
    }

    SpawnDescriptor descriptor{};
    descriptor.type_and_id = (static_cast<std::uint64_t>(2) << 32) |
                             static_cast<std::uint64_t>(slot_index);
    descriptor.slab_slot_ptr = slab_slot;
    descriptor.engine_session = engine_session_global + kEngineSessionOffset;

    const std::uintptr_t session_arg = session_context + kSessionArgumentOffset;

    log("dispatch_canary: probing slot=" + std::to_string(slot_index) +
        " pos=(" + std::to_string(x) + "," + std::to_string(y) + "," +
        std::to_string(z) + ") session_arg=" + hex(session_arg) +
        " slab_slot=" + hex(slab_slot));

    // --- Probe every candidate with the reference spawn shape ---
    bool any_spawned = false;
    for (std::size_t i = 0; i < kProbeCandidates.size(); ++i) {
        const std::uintptr_t rva = kProbeCandidates[i];
        const std::uintptr_t addr = base + rva;

        SpawnSnapshot before{};
        snapshot_spawn_state(manager, slab_slot, before);

        std::uint32_t result = 0;
        DWORD exception_code = 0;
        const bool called = invoke_spawn(
            reinterpret_cast<SpawnFn>(addr),
            reinterpret_cast<void*>(session_arg), &descriptor,
            result, exception_code);

        SpawnSnapshot after{};
        snapshot_spawn_state(manager, slab_slot, after);

        const std::int32_t count_delta =
            (before.active_count >= 0 && after.active_count >= 0)
                ? after.active_count - before.active_count : 0;
        bool slot_written = false;
        for (std::size_t q = 0; q < after.slot_qwords.size(); ++q) {
            if (after.slot_qwords[q] != before.slot_qwords[q]) {
                slot_written = true;
                break;
            }
        }

        log("dispatch_canary: probe[" + std::to_string(i) + "] rva=" + hex(rva) +
            " called=" + (called ? "yes" : "no") +
            " result=" + std::to_string(result) +
            (called ? std::string("") : " exception=" + hex(exception_code)) +
            " count_delta=" + std::to_string(count_delta) +
            " slot_written=" + (slot_written ? "yes" : "no"));

        if (called && result != 0 && (count_delta > 0 || slot_written)) {
            any_spawned = true;
        }
    }

    log("dispatch_canary: probe complete any_spawned=" +
        (any_spawned ? std::string("yes") : std::string("no")));
    return any_spawned;
}

}  // namespace sekiro106