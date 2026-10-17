#pragma once

#include <cstdint>
#include <optional>
#include <string>

// Net-player spawn probe canary.
//
// FUN_1408e6b50 is a dequeue (pop_event), not a registration entry; see
// analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md section 1. The actual spawn
// request path is the type-0xC enqueue FUN_1408d9bf0, reached through
// the jmp at handler+0x98 (RVA 0x8D8A84). The signature region's last anchor
// is the prologue at 0x8D8AF5.
//
// This canary dumps ground truth (active list, buckets, gates) then probes
// each candidate RVA with the 4-arg spawn shape under SEH and reports which
// one actually creates a ChrIns (active-list count delta / slab slot write).
//
// Provenance:
//   analysis/ghidra/23E174F.../spawn-body/decompiled.c (FUN_140a4c910 lookup)
//   analysis/ghidra/23E174F.../register-body/decompiled.c (+0x40 list scan)
//   analysis/ghidra/23E174F.../spawn-probe-cand/decompiled.c (FUN_1408d9bf0)

namespace sekiro106 {

// longlong FUN_140a07b50(list_head, index) -> entry ptr (stride 0x38 vector-at)
using ListAtFn = std::uintptr_t (*)(void* list_head, std::int32_t index);
// int* FUN_140a2a110(entry, scratch) -> writes entity id, returns ptr to it
using GetIdFn = std::uintptr_t (*)(void* entry, void* scratch);
// uint FUN_1408d9bf0(session_arg, descriptor) — called with the 4-arg shape
// (session_arg, &descriptor, &flags, 1); x64 callees ignore extra args.
using SpawnFn = std::uint32_t (*)(void* session_arg,
                                  const void* descriptor,
                                  std::uint32_t* flags,
                                  std::uint32_t mode);

class DispatchCanary {
public:
    static std::optional<DispatchCanary> create(std::string& error) noexcept;

    // Dump manager state, then probe every candidate spawn entry with the
    // reference spawn shape. Returns true if any candidate returned non-zero
    // without faulting.
    bool enqueue_spawn(std::uint32_t slot_index,
                       float x, float y, float z) noexcept;

private:
    DispatchCanary() noexcept = default;

    ListAtFn list_at_fn_ = nullptr;
    GetIdFn get_id_fn_ = nullptr;
    SpawnFn spawn_fn_ = nullptr;
};

}  // namespace sekiro106