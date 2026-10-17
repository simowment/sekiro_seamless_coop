#include "sekiro_1_06_lifecycle_hook.hpp"
#include "game_thread_mailbox.hpp"
#include "sekiro_1_06_character_spawner.hpp"
#include "sekiro_1_06_dispatch_canary.hpp"
#include "sekiro_1_06_peer_position.hpp"
#include "sekiro_1_06_avatar_vitals.hpp"
#include "sekiro_1_06_player_factory.hpp"
#include "sekiro_1_06_ui_overlay.hpp"

#if defined(COOP_HAS_STEAM)
#include "coop/steam_api_dynamic.hpp"
#include <steam_api.h>
#endif

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// Forward declarations of detour and original pointer.
using PeekMessageW_t = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageW_t s_original_peek_message_w = nullptr;

extern "C" void sekiro106_lifecycle_canary() noexcept;
extern "C" BOOL WINAPI DetourPeekMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg);

namespace {

void debug_log(const std::string& msg) noexcept {
    std::ofstream f("sekiro_coop_debug.log", std::ios::app);
    if (f) {
        f << msg << "\n";
    }
}

std::string to_hex(std::uintptr_t value) noexcept {
    std::stringstream ss;
    ss << "0x" << std::hex << std::uppercase << value;
    return ss.str();
}

std::string get_rtti_class_name(std::uintptr_t vtable, std::uintptr_t base) noexcept {
    constexpr std::uintptr_t kMaxModuleSize = 0x5000000; // Safe upper bound of ~80MB for sekiro.exe

    // Validate that the vtable pointer is inside the executable module bounds.
    if (vtable < base + 8 || vtable > base + kMaxModuleSize) {
        return "";
    }

    SIZE_T read = 0;
    std::uintptr_t col_ptr = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(vtable - 8), &col_ptr, sizeof(col_ptr), &read) || col_ptr == 0) {
        return "";
    }

    if (col_ptr < base || col_ptr > base + kMaxModuleSize - 16) {
        return "";
    }

    std::uint32_t type_desc_rva = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(col_ptr + 12), &type_desc_rva, sizeof(type_desc_rva), &read) || type_desc_rva == 0) {
        return "";
    }

    if (type_desc_rva > kMaxModuleSize - 16) {
        return "";
    }

    char name_buf[128] = {};
    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(base + type_desc_rva + 16), name_buf, sizeof(name_buf) - 1, &read)) {
        return std::string(name_buf);
    }
    return "";
}

static std::uintptr_t s_spawned_phantom = 0;
static float s_spawned_phantom_offset_x = 2.0f;

void handle_character_dump() noexcept {
    static bool was_pressed = false;
    const bool is_pressed = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;

    if (is_pressed && !was_pressed) {
        if (s_spawned_phantom != 0) {
            debug_log("Phantom already spawned at " + to_hex(s_spawned_phantom) + ". Resetting pointer to spawn a new one.");
            s_spawned_phantom = 0;
        }

        debug_log("---------------- WorldChrMan NPC SCAN & SPAWN (F5 pressed) ----------------");
        const HMODULE module = GetModuleHandleW(nullptr);
        if (module != nullptr) {
            const auto base = reinterpret_cast<std::uintptr_t>(module);
            const std::uintptr_t world_root = base + 0x3D7A1E0; // WorldChrMan

            std::uintptr_t world = 0;
            SIZE_T read = 0;
            if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world_root), &world, sizeof(world), &read) && world != 0) {
                std::uintptr_t local_player = 0;
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world + 0x88), &local_player, sizeof(local_player), &read);

                float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f;
                if (local_player != 0) {
                    std::uintptr_t pl_vtable = 0;
                    std::string pl_class = "";
                    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(local_player), &pl_vtable, sizeof(pl_vtable), &read) && pl_vtable != 0) {
                        pl_class = get_rtti_class_name(pl_vtable, base);
                    }
                    debug_log("Local Player: pointer=" + to_hex(local_player) + " class=" + pl_class);

                    // Safely read coordinates directly from physics module offsets.
                    std::uintptr_t modules = 0;
                    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(local_player + 0x1FF8), &modules, sizeof(modules), &read) && modules != 0) {
                        std::uintptr_t physics = 0;
                        if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(modules + 0x68), &physics, sizeof(physics), &read) && physics != 0) {
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x80), &x, sizeof(x), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x84), &y, sizeof(y), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x88), &z, sizeof(z), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x74), &yaw, sizeof(yaw), &read);
                        }
                    }
                    debug_log("Local Position: x=" + std::to_string(x) + " y=" + std::to_string(y) + " z=" + std::to_string(z) + " yaw=" + std::to_string(yaw));
                }

                std::uintptr_t table_start = 0;
                std::uintptr_t table_end = 0;
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world + 0x48), &table_start, sizeof(table_start), &read);
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world + 0x60), &table_end, sizeof(table_end), &read);

                debug_log("WorldChrMan=" + to_hex(world) +
                          " table_start=" + to_hex(table_start) +
                          " table_end=" + to_hex(table_end));

                std::vector<std::uint32_t> discovered_npc_ids;
                std::vector<std::uint32_t> discovered_chara_init_ids;

                if (table_start != 0 && table_end != 0 && table_end >= table_start) {
                    std::size_t num_elements = (table_end - table_start) / 0x38;
                    if (num_elements > 50000) {
                        debug_log("Warning: table elements count (" + std::to_string(num_elements) + ") exceeds safety limit. Clamping to 50000.");
                        num_elements = 50000;
                    }
                    debug_log("Scanning character table elements count=" + std::to_string(num_elements) + "...");

                    std::size_t rtti_object_count = 0;
                    for (std::size_t i = 0; i < num_elements; ++i) {
                        std::uintptr_t val = 0;
                        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(table_start + i * 0x38), &val, sizeof(val), &read);

                        std::string class_name = "";
                        if (val != 0 && val > 0x10000) {
                            std::uintptr_t vtable = 0;
                            if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(val), &vtable, sizeof(vtable), &read) && vtable != 0) {
                                class_name = get_rtti_class_name(vtable, base);
                            }
                        }

                        if (!class_name.empty()) {
                            rtti_object_count++;
                            if (class_name == ".?AVEnemyIns@NS_SPRJ@@" ||
                                class_name == ".?AVReplayGhostIns@NS_SPRJ@@" ||
                                class_name == ".?AVPlayerIns@NS_SPRJ@@") {

                                std::uint32_t entity_id = 0;
                                std::uint32_t chara_init_id = 0;
                                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(val + 0x68), &entity_id, sizeof(entity_id), &read);
                                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(val + 0x6C), &chara_init_id, sizeof(chara_init_id), &read);

                                debug_log("  Element " + std::to_string(i) + ": val=" + to_hex(val) +
                                          " class=" + class_name +
                                          " entity_id=" + std::to_string(entity_id) +
                                          " chara_init_id=" + std::to_string(chara_init_id));

                                if (entity_id != 0) {
                                    if (std::find(discovered_npc_ids.begin(), discovered_npc_ids.end(), entity_id) == discovered_npc_ids.end()) {
                                        discovered_npc_ids.push_back(entity_id);
                                    }
                                }
                                if (chara_init_id != 0) {
                                    if (std::find(discovered_chara_init_ids.begin(), discovered_chara_init_ids.end(), chara_init_id) == discovered_chara_init_ids.end()) {
                                        discovered_chara_init_ids.push_back(chara_init_id);
                                    }
                                }
                            } else {
                                debug_log("  Element " + std::to_string(i) + ": val=" + to_hex(val) + " class=" + class_name);
                            }
                        }
                    }
                    debug_log("Scan complete. Found " + std::to_string(rtti_object_count) + " RTTI objects.");
                } else {
                    debug_log("Failed to read character table bounds");
                }

                // Build unique spawn candidates.
                std::vector<std::uint32_t> spawn_candidates;
                spawn_candidates.push_back(10000);
                spawn_candidates.push_back(10000000);
                spawn_candidates.push_back(11000500); // Hanbei
                spawn_candidates.push_back(11000100); // Emma
                spawn_candidates.push_back(11000200); // Sculptor

                for (std::uint32_t id : discovered_npc_ids) {
                    if (std::find(spawn_candidates.begin(), spawn_candidates.end(), id) == spawn_candidates.end()) {
                        spawn_candidates.push_back(id);
                    }
                }
                for (std::uint32_t id : discovered_chara_init_ids) {
                    if (std::find(spawn_candidates.begin(), spawn_candidates.end(), id) == spawn_candidates.end()) {
                        spawn_candidates.push_back(id);
                    }
                }

                // Spawner attempts.
                std::string spawner_err;
                auto spawner = Sekiro106CharacterSpawner::create(spawner_err);
                if (spawner) {
                    debug_log("---------------- STARTING TEST SPAWN COMBINATIONS ----------------");
                    bool spawned_any = false;
                    for (std::uint32_t id : spawn_candidates) {
                        for (std::uint32_t sub_type : {0, 1, 2}) {
                            for (std::uint32_t mode_flag : {0, 1}) {
                                debug_log("Testing spawn: entity_id=" + std::to_string(id) +
                                          " sub_type=" + std::to_string(sub_type) +
                                          " mode_flag=" + std::to_string(mode_flag));

                                auto character = spawner->spawn_phantom(x + 2.0f, y, z, yaw, id, sub_type, mode_flag);
                                if (character) {
                                    debug_log("  ==> SPAWN SUCCESS for entity_id=" + std::to_string(id) +
                                              " sub_type=" + std::to_string(sub_type) +
                                              " mode_flag=" + std::to_string(mode_flag) +
                                              "! pointer=" + to_hex(*character));
                                    spawned_any = true;
                                    break; // Bail out of all three loops on first success — we already have a phantom.
                                }
                            }
                            if (spawned_any) break;
                        }
                        if (spawned_any) break;
                    }
                    debug_log("---------------- TEST SPAWNS COMPLETE (Success=" + std::to_string(spawned_any) + ") ----------------");

                    if (!spawned_any) {
                        debug_log("---------------- STARTING DISPATCH CANARY INJECTION (5-arg) ----------------");
                        std::string canary_err;
                        auto canary = sekiro106::DispatchCanary::create(canary_err);
                        if (!canary) {
                            debug_log("Dispatch canary failed to create: " + canary_err);
                        } else {
                            // Use slot index 1 for the net player slot.
                            if (canary->enqueue_spawn(1u, x + 2.0f, y, z)) {
                                debug_log("  -> dispatch canary call completed for id=16777217 (a dequeue; see NETPLAY_FACTS section 1)");
                            } else {
                                debug_log("  -> dispatch canary call failed for id=16777217 (a dequeue; see NETPLAY_FACTS section 1)");
                            }
                        }
                    }
                } else {
                    debug_log("Failed to create spawner: " + spawner_err);
                }
            } else {
                debug_log("WorldChrMan is null");
            }
        }
    }
    was_pressed = is_pressed;
}

bool patch_iat(const char* dll_name, const char* function_name, uintptr_t detour_address, uintptr_t& original_address) {
    HMODULE base = GetModuleHandleW(nullptr);
    if (!base) return false;

    auto dos_header = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
    if (dos_header->e_magic != IMAGE_DOS_SIGNATURE) return false;

    auto nt_headers = reinterpret_cast<PIMAGE_NT_HEADERS>(reinterpret_cast<uintptr_t>(base) + static_cast<std::uintptr_t>(dos_header->e_lfanew));
    if (nt_headers->Signature != IMAGE_NT_SIGNATURE) return false;

    IMAGE_DATA_DIRECTORY import_dir = nt_headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (import_dir.Size == 0) return false;

    auto import_descriptor = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(reinterpret_cast<uintptr_t>(base) + import_dir.VirtualAddress);

    for (; import_descriptor->Name != 0; ++import_descriptor) {
        const char* name = reinterpret_cast<const char*>(reinterpret_cast<uintptr_t>(base) + import_descriptor->Name);
        if (_stricmp(name, dll_name) == 0) {
            auto thunk = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<uintptr_t>(base) + import_descriptor->FirstThunk);
            auto original_thunk = reinterpret_cast<PIMAGE_THUNK_DATA>(reinterpret_cast<uintptr_t>(base) + import_descriptor->OriginalFirstThunk);

            for (size_t i = 0; thunk[i].u1.Function != 0; ++i) {
                const char* func_name = nullptr;
                if (IMAGE_SNAP_BY_ORDINAL(original_thunk[i].u1.Ordinal)) {
                    continue;
                } else {
                    auto import_by_name = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(reinterpret_cast<uintptr_t>(base) + original_thunk[i].u1.AddressOfData);
                    func_name = import_by_name->Name;
                }

                if (func_name && strcmp(func_name, function_name) == 0) {
                    DWORD old_protect = 0;
                    if (VirtualProtect(&thunk[i].u1.Function, sizeof(uintptr_t), PAGE_READWRITE, &old_protect)) {
                        original_address = thunk[i].u1.Function;
                        thunk[i].u1.Function = detour_address;
                        VirtualProtect(&thunk[i].u1.Function, sizeof(uintptr_t), old_protect, &old_protect);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

}  // namespace

extern "C" BOOL WINAPI DetourPeekMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg) {
    static thread_local bool s_inside_detour = false;
    if (!s_inside_detour) {
        s_inside_detour = true;
        sekiro106_lifecycle_canary();
        s_inside_detour = false;
    }
    if (s_original_peek_message_w == nullptr) {
        return FALSE;
    }
    return s_original_peek_message_w(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
}

extern "C" void sekiro106_lifecycle_canary() noexcept {
    Sekiro106LifecycleHook::record_call();

    static int canary_tick_count = 0;
    if (canary_tick_count++ > 600) {
        canary_tick_count = 0;
        OutputDebugStringA("[sekiro_coop] lifecycle canary ticking...\n");
    }
#if defined(COOP_HAS_STEAM)
    if (Dyn_SteamAPI_RunCallbacks) {
        Dyn_SteamAPI_RunCallbacks();
    }
#endif
    GameThreadMailbox::instance().drain_and_execute();
    sekiro106::player_factory::poll_trigger_files();
    sekiro106::avatar_vitals::tick();
    handle_character_dump();

    // Keybinds — set coordination flags consumed by the worker thread.
    static bool was_f6 = false, was_f7 = false, was_f8 = false, was_f9 = false;
    const bool f6 = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
    const bool f7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    const bool f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f6 && !was_f6) g_lobby_action_requested.store(true);
    if (f7 && !was_f7) g_lobby_refresh_requested.store(true);
    if (f8 && !was_f8) g_spawn_requested.store(true);
    if (f9 && !was_f9) Sekiro106UiOverlay::toggle_visible();
    was_f6 = f6; was_f7 = f7; was_f8 = f8; was_f9 = f9;

    // Render the in-game UI overlay.
    Sekiro106UiOverlay::render();

    // Drive the spawned phantom's position if one exists. Prefers the verified
    // peer state published by the worker via sekiro106::peer_position; falls
    // back to the live local-player position plus a small offset so the F5
    // path remains useful when no peer has connected yet.
    if (s_spawned_phantom != 0) {
        auto peer = sekiro106::peer_position::get_latest();
        const bool have_peer = peer.has_value();

        const HMODULE module = GetModuleHandleW(nullptr);
        if (module != nullptr) {
            const auto base = reinterpret_cast<std::uintptr_t>(module);
            const std::uintptr_t world_root = base + 0x3D7A1E0;

            float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f;
            bool have_local = false;
            std::uintptr_t world = 0;
            SIZE_T read = 0;
            if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world_root), &world, sizeof(world), &read) && world != 0) {
                std::uintptr_t local_player = 0;
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(world + 0x88), &local_player, sizeof(local_player), &read);
                if (local_player != 0) {
                    std::uintptr_t modules = 0;
                    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(local_player + 0x1FF8), &modules, sizeof(modules), &read) && modules != 0) {
                        std::uintptr_t physics = 0;
                        if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(modules + 0x68), &physics, sizeof(physics), &read) && physics != 0) {
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x80), &x, sizeof(x), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x84), &y, sizeof(y), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x88), &z, sizeof(z), &read);
                            ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(physics + 0x74), &yaw, sizeof(yaw), &read);
                            have_local = true;
                        }
                    }
                }
            }

            if (have_peer) {
                x     = peer->position.x;
                y     = peer->position.y;
                z     = peer->position.z;
                yaw   = peer->yaw;
            } else if (have_local) {
                x = x + s_spawned_phantom_offset_x;
            }

            // Write the resulting position to the phantom's physics module.
            std::uintptr_t ph_modules = 0;
            if (have_local || have_peer) {
                if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(s_spawned_phantom + 0x1FF8), &ph_modules, sizeof(ph_modules), &read) && ph_modules != 0) {
                    std::uintptr_t ph_physics = 0;
                    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(ph_modules + 0x68), &ph_physics, sizeof(ph_physics), &read) && ph_physics != 0) {
                        SIZE_T written = 0;
                        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(ph_physics + 0x80), &x, sizeof(x), &written);
                        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(ph_physics + 0x84), &y, sizeof(y), &written);
                        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(ph_physics + 0x88), &z, sizeof(z), &written);
                        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(ph_physics + 0x74), &yaw, sizeof(yaw), &written);
                    }
                }
            }
        }
    }
}

void Sekiro106LifecycleHook::attempt_auto_spawn(const std::vector<std::uint32_t>& candidates, bool is_host) noexcept {
    // Cooldown: only attempt once per ~3 seconds to avoid spamming the engine.
    static std::uint64_t s_last_attempt_us = 0;
    LARGE_INTEGER freq{}, count{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) {
        // No usable clock — bail before spamming at 60Hz. Logged as breadcrumb.
        debug_log("auto-spawn: QueryPerformanceFrequency unavailable — cooldown disabled");
        return;
    }
    QueryPerformanceCounter(&count);
    const auto now_us = static_cast<std::uint64_t>(count.QuadPart * 1'000'000ULL / freq.QuadPart);
    if (s_last_attempt_us != 0 && (now_us - s_last_attempt_us) < 3'000'000ULL) {
        return;
    }
    s_last_attempt_us = now_us;

    // Silent return if not loaded in-world yet.
    const auto check_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (check_base == 0) return;
    std::uintptr_t check_world_chr_man = 0;
    SIZE_T check_read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(check_base + 0x3D7A1E0), &check_world_chr_man, sizeof(check_world_chr_man), &check_read) || check_world_chr_man == 0) {
        return;
    }
    std::uintptr_t check_local_player = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(check_world_chr_man + 0x88), &check_local_player, sizeof(check_local_player), &check_read) || check_local_player == 0) {
        return;
    }

    // Slot census: report the state of the first few character slots on every
    // ~3s tick. This is the definitive experiment for Path 1: if patching the
    // online gates and enqueuing the 0x32 dispatch event for slot 1 causes the
    // engine to natively allocate a network character, one of slots 1-4 will
    // transition from null to a populated ChrIns carrying a network module at
    // +0x2038. A slot that stays null across ticks is evidence the force-
    // approach alone is insufficient and a real network session (like the
    // reference mod's Steam P2P) is required.
    {
        std::uintptr_t census_table = 0;
        if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(check_world_chr_man + 0x48), &census_table, sizeof(census_table), &check_read) && census_table != 0) {
            for (std::uint32_t i = 0; i < 6; ++i) {
                std::uintptr_t slot_char = 0;
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(census_table + i * 0x38), &slot_char, sizeof(slot_char), &check_read);
                if (slot_char == 0) {
                    debug_log("auto-spawn census: slot " + std::to_string(i) + " = null");
                    continue;
                }
                // Probe the network-module double-deref at +0x2038 exactly the
                // way Sekiro106NetPlayerHook::network_module does.
                std::uintptr_t modules_base = 0;
                std::uintptr_t net_vtable = 0;
                if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(slot_char + 0x2038), &modules_base, sizeof(modules_base), &check_read) && modules_base != 0) {
                    ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(modules_base), &net_vtable, sizeof(net_vtable), &check_read);
                }
                
                std::uintptr_t module_24 = 0;
                std::uintptr_t session_ctx = 0;
                if (slot_char == check_local_player) {
                    if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(slot_char + 0x20b8), &module_24, sizeof(module_24), &check_read) && module_24 != 0) {
                        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(module_24 + 0x18), &session_ctx, sizeof(session_ctx), &check_read);
                    }
                }

                debug_log("auto-spawn census: slot " + std::to_string(i) +
                          " char=" + to_hex(slot_char) +
                          (slot_char == check_local_player ? " [LOCAL]" : "") +
                          " net_module=" + (net_vtable != 0 ? to_hex(net_vtable) : std::string("none")) +
                          (slot_char == check_local_player ? " module24=" + to_hex(module_24) + " session_ctx=" + to_hex(session_ctx) : ""));
            }
        }
    }

    // Net-player spawn via engine dispatch system (Path 1).
    // Patches the two single-player online gates (FUN_141072fe0 and
    // FUN_1408e47e0) to force online mode, then enqueues a type-0x32
    // dispatch event via FUN_1408e6b50 with the net-player slot index as
    // the entity ID. The per-frame update dequeues this event and calls
    // FUN_140a4c910 to create a real ChrIns with a network module at +0x2038.
    (void)candidates;  // unused — the 0x32 path uses slot index as entity ID
    (void)is_host;     // unused — role is encoded in the dispatch record
    std::string canary_err;
    auto canary = sekiro106::DispatchCanary::create(canary_err);
    if (canary) {
        // Slot index 1 for the net player slot.
        if (canary->enqueue_spawn(1u, 0.0f, 0.0f, 0.0f)) {
            debug_log("auto-spawn: enqueue_spawn completed for slot 1");
            Sekiro106UiOverlay::set_status("Spawn enqueued — check census log");
        } else {
            debug_log("auto-spawn: enqueue_spawn failed (check log for gates/slab)");
            Sekiro106UiOverlay::set_status("Spawn failed: enqueue rejected");
        }
    } else {
        debug_log("auto-spawn: dispatch canary create failed: " + canary_err);
        Sekiro106UiOverlay::set_status("Spawn failed: canary init error");
    }
}

void Sekiro106LifecycleHook::record_call() noexcept {
    s_call_count.fetch_add(1, std::memory_order_relaxed);
    s_thread_id.store(GetCurrentThreadId(), std::memory_order_relaxed);
}

bool Sekiro106LifecycleHook::install(std::uint32_t& error_code) noexcept {
    error_code = 0;
    if (s_installed.load(std::memory_order_acquire)) {
        error_code = 1;
        return false;
    }

    if (!patch_iat("user32.dll", "PeekMessageW", reinterpret_cast<uintptr_t>(DetourPeekMessageW), reinterpret_cast<uintptr_t&>(s_original_peek_message_w))) {
        error_code = 2;
        return false;
    }
    s_installed.store(true, std::memory_order_release);
    return true;
}

bool Sekiro106LifecycleHook::uninstall() noexcept {
    if (!s_installed.load(std::memory_order_acquire)) {
        return false;
    }
    if (s_original_peek_message_w != nullptr) {
        uintptr_t unused = 0;
        patch_iat("user32.dll", "PeekMessageW", reinterpret_cast<uintptr_t>(s_original_peek_message_w), unused);
    }
    s_installed.store(false, std::memory_order_release);
    return true;
}

bool Sekiro106LifecycleHook::is_installed() noexcept {
    return s_installed.load(std::memory_order_acquire);
}

std::uint64_t Sekiro106LifecycleHook::call_count() noexcept {
    return s_call_count.load(std::memory_order_relaxed);
}

std::uint32_t Sekiro106LifecycleHook::thread_id() noexcept {
    return s_thread_id.load(std::memory_order_relaxed);
}
