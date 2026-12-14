#include "sekiro_1_06_item_sync.hpp"

#include "coop_partner.hpp"
#include "game_memory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace sekiro106::item_sync {
namespace {

// Sekiro 1.6.0.0 (SHA-256 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90).
// Verified from sekiro_1_06.gpr; see SEKIRO_1_06_NETPLAY_FACTS.md.
constexpr std::uintptr_t kSoloParamRepoGlobalRva = 0x3D978B0;
constexpr std::uintptr_t kItemLotParamIndex = 0x13;
constexpr std::uintptr_t kFindItemLotParamRva = 0x10C2880;
constexpr std::array<std::uint8_t, 16> kFindItemLotParamPrologue{
    0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0xC7,
    0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF, 0x48};
constexpr std::uintptr_t kItemLotGetFlagOffset = 0x80;

constexpr std::uintptr_t kMapItemManGlobalRva = 0x3D6CDC0;
constexpr std::uintptr_t kAwardItemLotRva = 0x918810;
constexpr std::array<std::uint8_t, 16> kAwardItemLotPrologue{
    0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57, 0x41, 0x54,
    0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D};

constexpr std::uintptr_t kFlagManagerGlobalRva = 0x3D55FE8;
constexpr std::uintptr_t kFlagGetterRva = 0x6C3E60;
constexpr std::array<std::uint8_t, 16> kFlagGetterPrologue{
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0xB9,
    0x28, 0x02, 0x00, 0x00, 0x00, 0x8B, 0xDA, 0x74};
constexpr std::uintptr_t kFlagReadyOffset = 0x228;

constexpr unsigned long long kScanIntervalMs = 250;

std::mutex g_mutex;
ItemLotSyncModel g_model;
bool g_catalog_loaded = false;
unsigned long long g_next_scan_ms = 0;
bool g_test_award_fired = false;
unsigned long long g_test_award_ready_ms = 0;

std::atomic<std::uint32_t> g_catalog_entries{0};
std::atomic<std::uint64_t> g_items_shared{0};
std::atomic<std::uint64_t> g_items_received{0};
std::atomic<std::uint64_t> g_items_granted{0};
std::atomic<std::uint64_t> g_grant_failures{0};
std::atomic<std::uint32_t> g_pending_grants{0};

#if defined(_MSC_VER)
struct ItemLotLookupHandle {
    std::int32_t row_id = -1;
    std::int32_t pad = 0;
    std::uintptr_t row_ptr = 0;
};

bool call_find_item_lot_seh(std::uintptr_t fn_addr, std::int32_t row_id,
                            std::uintptr_t& out_row) noexcept {
    using FindFn = void (*)(ItemLotLookupHandle*, std::int32_t);
    ItemLotLookupHandle handle{};
    __try {
        reinterpret_cast<FindFn>(fn_addr)(&handle, row_id);
        out_row = handle.row_ptr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_row = 0;
        return false;
    }
}

bool call_get_event_flag_seh(std::uintptr_t fn_addr, std::uintptr_t flag_man,
                             std::uint32_t flag_id, bool& out_value) noexcept {
    using GetFlagFn = std::uint8_t (*)(std::uintptr_t, std::uint32_t, std::uint8_t);
    out_value = false;
    __try {
        out_value = reinterpret_cast<GetFlagFn>(fn_addr)(flag_man, flag_id, 0) != 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool call_award_item_lot_seh(std::uintptr_t fn_addr, std::uintptr_t map_item_man,
                             std::uint32_t lot_id) noexcept {
    using AwardFn = void (*)(std::uintptr_t, std::uint32_t, std::uint8_t);
    __try {
        reinterpret_cast<AwardFn>(fn_addr)(map_item_man, lot_id, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
#endif

void ensure_catalog_loaded(std::uintptr_t base) noexcept {
    if (g_catalog_loaded || !base) return;
#if defined(_MSC_VER)
    std::array<std::uint8_t, 16> find_code{};
    std::uintptr_t param_repo = 0;
    std::uint32_t table_count = 0;
    std::uintptr_t res_cap = 0, holder = 0, hdr = 0;
    std::uint16_t row_count = 0;
    std::int32_t neg10 = 0;
    if (!read_value(base + kFindItemLotParamRva, find_code) ||
        find_code != kFindItemLotParamPrologue ||
        !read_value(base + kSoloParamRepoGlobalRva, param_repo) || !param_repo ||
        !read_value(param_repo + 0x70 + kItemLotParamIndex * 0x48, table_count) ||
        table_count == 0 ||
        !read_value(param_repo + 0x78 + kItemLotParamIndex * 0x48, res_cap) || !res_cap ||
        !read_value(res_cap + 0x70, holder) || !holder ||
        !read_value(holder + 0x70, hdr) || !hdr ||
        !read_value(hdr + 10, row_count) || row_count == 0 || row_count > 16384 ||
        !read_value(hdr - 0x10, neg10) || neg10 < 0 || neg10 > 0x1000000) {
        return;
    }
    const std::uintptr_t id_table =
        hdr + (static_cast<std::uintptr_t>(neg10 + 0xF) & ~std::uintptr_t{0xF});
    std::vector<CatalogEntry> entries;
    entries.reserve(row_count / 2);
    for (std::uint16_t i = 0; i < row_count; ++i) {
        std::uint32_t row_id = 0;
        if (!read_value(id_table + static_cast<std::uintptr_t>(i) * 8, row_id)) break;
        if (row_id == 0 || row_id >= 100000000u) continue;
        std::uintptr_t row_ptr = 0;
        if (!call_find_item_lot_seh(base + kFindItemLotParamRva, static_cast<std::int32_t>(row_id),
                                    row_ptr) ||
            !row_ptr) {
            continue;
        }
        std::int32_t flag_id = -1;
        if (read_value(row_ptr + kItemLotGetFlagOffset, flag_id) && flag_id > 0) {
            entries.push_back({row_id, static_cast<std::uint32_t>(flag_id)});
        }
    }
    std::lock_guard lock(g_mutex);
    g_model.set_catalog(std::move(entries));
    g_catalog_entries.store(static_cast<std::uint32_t>(g_model.catalog().size()));
    g_catalog_loaded = true;
#endif
}

bool get_flag_reader_context(std::uintptr_t base, std::uintptr_t& flag_man) noexcept {
    std::array<std::uint8_t, 16> code{};
    std::uint8_t ready = 0;
    return base != 0 && read_value(base + kFlagGetterRva, code) && code == kFlagGetterPrologue &&
           read_value(base + kFlagManagerGlobalRva, flag_man) && flag_man != 0 &&
           read_value(flag_man + kFlagReadyOffset, ready) && ready != 0;
}

bool award_lot_native(std::uintptr_t base, std::uint32_t lot_id) noexcept {
#if !defined(_MSC_VER)
    (void)base;
    (void)lot_id;
    return false;
#else
    std::array<std::uint8_t, 16> code{};
    std::uintptr_t map_item_man = 0;
    if (!base || !read_value(base + kAwardItemLotRva, code) || code != kAwardItemLotPrologue ||
        !read_value(base + kMapItemManGlobalRva, map_item_man) || !map_item_man) {
        return false;
    }
    return call_award_item_lot_seh(base + kAwardItemLotRva, map_item_man, lot_id);
#endif
}

void push_wire(const SharedItemLot& msg) noexcept {
    std::array<std::uint8_t, kWireSize> wire{};
    if (!encode_shared_item_lot(msg, wire)) return;
    state_relay::StatePacket packet;
    packet.type = kMessageType;
    packet.size = static_cast<std::uint32_t>(wire.size());
    std::memcpy(packet.bytes.data(), wire.data(), wire.size());
    state_relay::push_outbound(packet);
}

// Opt-in headless test helper: if SEKIRO_COOP_TEST_AWARD_LOT=<lot_id|auto> is set on Host,
// grants one real ItemLot natively 3s after entering the session so 2-player loot sharing
// can be verified end-to-end without manual chest clicking.
template <typename FlagReader>
void maybe_run_test_award(std::uintptr_t base, bool is_host, bool in_world, bool cutscene,
                          unsigned long long now, FlagReader&& read_flag) noexcept {
    if (!is_host || g_test_award_fired || !in_world || cutscene) return;
    static const auto s_spec = []() noexcept -> std::pair<bool, std::uint32_t> {
        char buf[24]{};
        const DWORD len = GetEnvironmentVariableA("SEKIRO_COOP_TEST_AWARD_LOT", buf, sizeof(buf));
        if (len == 0 || len >= sizeof(buf)) return {false, 0u};
        if (std::strcmp(buf, "auto") == 0) return {true, 0u};
        char* end = nullptr;
        const unsigned long v = std::strtoul(buf, &end, 10);
        return (end && *end == '\0' && v > 0 && v < 100000000ul)
                   ? std::pair<bool, std::uint32_t>{true, static_cast<std::uint32_t>(v)}
                   : std::pair<bool, std::uint32_t>{false, 0u};
    }();
    if (!s_spec.first) {
        g_test_award_fired = true;
        return;
    }
    if (g_test_award_ready_ms == 0) {
        g_test_award_ready_ms = now;
        return;
    }
    if (now - g_test_award_ready_ms < 3000) return;
    g_test_award_fired = true;
    std::uint32_t lot_id = s_spec.second;
    if (lot_id == 0) {
        std::lock_guard lock(g_mutex);
        for (const auto& entry : g_model.catalog()) {
            if (!read_flag(entry.flag_id)) {
                lot_id = entry.item_lot_id;
                break;
            }
        }
    }
    if (lot_id != 0) award_lot_native(base, lot_id);
}

}  // namespace

Stats stats() noexcept {
    return {g_catalog_entries.load(), g_items_shared.load(), g_items_received.load(),
            g_items_granted.load(), g_grant_failures.load(), g_pending_grants.load()};
}

void reset_session() noexcept {
    std::lock_guard lock(g_mutex);
    g_model.reset_session();
    g_pending_grants.store(0);
    g_next_scan_ms = 0;
    g_test_award_ready_ms = 0;
}

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    SharedItemLot msg{};
    if (!decode_shared_item_lot(data, size, msg)) return;
    std::lock_guard lock(g_mutex);
    if (g_model.receive_remote(msg)) {
        g_items_received.fetch_add(1);
        g_pending_grants.store(static_cast<std::uint32_t>(g_model.pending_grant_count()));
    }
}

void tick(bool connected, bool enabled, bool in_world, bool cutscene, bool is_host) noexcept {
    if (!connected || !enabled) return;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    ensure_catalog_loaded(base);
    if (!g_catalog_loaded) return;

    const auto now = GetTickCount64();

    // Always rebroadcast recent session pickups even while loading/changing maps so a
    // partner who was mid-transition still receives them reliably.
    {
        std::vector<SharedItemLot> due;
        {
            std::lock_guard lock(g_mutex);
            due = g_model.poll_rebroadcasts(now);
        }
        for (const auto& msg : due) push_wire(msg);
    }

    if (!in_world || cutscene || now < g_next_scan_ms) return;
    g_next_scan_ms = now + kScanIntervalMs;

    std::uintptr_t flag_man = 0;
    if (!get_flag_reader_context(base, flag_man)) return;

    const auto read_flag = [base, flag_man](std::uint32_t flag_id) noexcept -> bool {
#if defined(_MSC_VER)
        bool value = false;
        return call_get_event_flag_seh(base + kFlagGetterRva, flag_man, flag_id, value) && value;
#else
        (void)base;
        (void)flag_man;
        (void)flag_id;
        return false;
#endif
    };

    // 1. Grant queued inbound remote ItemLots first (suppresses echo before observing local).
    std::vector<SharedItemLot> to_grant;
    {
        std::lock_guard lock(g_mutex);
        to_grant = g_model.pop_ready_grants(read_flag, 2);
        g_pending_grants.store(static_cast<std::uint32_t>(g_model.pending_grant_count()));
    }
    for (const auto& msg : to_grant) {
        if (award_lot_native(base, msg.item_lot_id)) {
            g_items_granted.fetch_add(1);
            coop_partner::post_event("Shared loot received from partner!");
        } else {
            g_grant_failures.fetch_add(1);
        }
    }

    // 2. Capture baseline / detect live local 0 -> 1 pickups and broadcast 0x8B.
    std::vector<SharedItemLot> newly_shared;
    bool baseline_was_ready = false;
    {
        std::lock_guard lock(g_mutex);
        baseline_was_ready = g_model.baseline_ready();
        newly_shared = g_model.observe_local_flags(read_flag, now);
    }
    for (const auto& msg : newly_shared) {
        g_items_shared.fetch_add(1);
        push_wire(msg);
    }
    if (baseline_was_ready) {
        maybe_run_test_award(base, is_host, in_world, cutscene, now, read_flag);
    }
}

}  // namespace sekiro106::item_sync
