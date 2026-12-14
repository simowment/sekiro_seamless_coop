#include "sekiro_1_06_peer_name.hpp"

#include "module_directory.hpp"
#include "sekiro_1_06_state_relay.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>

namespace sekiro106::peer_name {
namespace {

constexpr std::uintptr_t kMsgRepositoryGlobalRva = 0x3D964C8;
constexpr std::uintptr_t kVersionsOffset = 0x08;      // in MsgRepository: per-version category tables
constexpr std::uintptr_t kNameCategory = 0xE8;        // empty fallback category of FUN_140c7ce90
constexpr std::uint32_t kAvatarNameTextId = 331101;   // asked for by the avatar's name tag
constexpr std::size_t kMaxNameChars = 32;            // shown (UTF-16)
constexpr std::size_t kMaxNameBytes = 64;            // sent (UTF-8)
constexpr unsigned long long kResendIntervalMs = 3000;


struct alignas(8) NameFmg {
    std::uint8_t header[0x0C] = {0, 0, 2, 0, 0, 0, 0, 0, 1};  // little-endian, version 2
    std::int32_t group_count = 1;
    std::int32_t string_count = 1;
    std::int32_t unicode = 0xFF;
    const std::uint64_t* string_offsets = nullptr;
    std::uint64_t reserved = 0;
    std::int32_t first_index = 0;
    std::int32_t first_id = static_cast<std::int32_t>(kAvatarNameTextId);
    std::int32_t last_id = static_cast<std::int32_t>(kAvatarNameTextId);
    std::int32_t group_pad = 0;
    std::uint64_t offsets[1] = {};
    wchar_t text[kMaxNameChars + 1] = {};
};
static_assert(offsetof(NameFmg, group_count) == 0x0C);
static_assert(offsetof(NameFmg, string_offsets) == 0x18);
static_assert(offsetof(NameFmg, first_index) == 0x28);

std::mutex g_mutex;
std::string g_local_name;
std::string g_peer_name;
bool g_peer_dirty = false;
unsigned long long g_next_publish_ms = 0;  // game thread
bool g_steam_checked = false;  // game thread
std::atomic<unsigned long long> g_next_send_ms{0};
NameFmg g_fmg;                 // game thread

template <typename T>
bool read_value(std::uintptr_t address, T& out) noexcept {
    SIZE_T read = 0;
    return address != 0 &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &out,
                             sizeof(T), &read) != 0 &&
           read == sizeof(T);
}

// The Steam persona name from <SteamPath>/config/loginusers.vdf: the account marked
// "MostRecent" "1", else the first one. (Calling ISteamFriends from here crashed: in this setup
// SteamFriends() returns an interface whose methods are null.)
std::string steam_persona_name() {
    wchar_t steam_path[MAX_PATH] = {};
    DWORD bytes = sizeof(steam_path);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                     nullptr, steam_path, &bytes) != ERROR_SUCCESS) {
        return {};
    }
    std::ifstream file(std::filesystem::path(steam_path) / L"config" / L"loginusers.vdf");
    // Each line is `"key" "value"` or a brace; an account block is `"<steamid>" { ... }`.
    const auto value_of = [](const std::string& line, const char* key) -> std::optional<std::string> {
        const std::string quoted = std::string("\"") + key + "\"";
        const std::size_t at = line.find(quoted);
        if (at == std::string::npos) return std::nullopt;
        const std::size_t open = line.find('"', at + quoted.size());
        const std::size_t close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close == std::string::npos) return std::nullopt;
        return line.substr(open + 1, close - open - 1);
    };
    std::string first, block_name, line;
    while (std::getline(file, line)) {
        if (const auto name = value_of(line, "PersonaName")) {
            block_name = *name;
            if (first.empty()) first = *name;
        }
        if (const auto recent = value_of(line, "MostRecent"); recent == "1" && !block_name.empty()) {
            return block_name;
        }
        if (line.find('}') != std::string::npos) block_name.clear();
    }
    return first;
}

// Publishes `name` as MenuText 331101 through the name FMG in category 0xE8.
void publish(const std::string& name) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::uintptr_t repository = 0, versions = 0, categories = 0, current = 0;
    if (!read_value(base + kMsgRepositoryGlobalRva, repository) ||
        !read_value(repository + kVersionsOffset, versions) || !read_value(versions, categories) ||
        categories == 0 || !read_value(categories + kNameCategory * 8, current)) {
        return;
    }
    const auto ours = reinterpret_cast<std::uintptr_t>(&g_fmg);
    if (current != 0 && current != ours) return;  // the category is in use: leave it alone

    wchar_t text[kMaxNameChars + 1] = {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()),
                                           text, static_cast<int>(kMaxNameChars));
    text[std::max(length, 0)] = L'\0';
    std::memcpy(g_fmg.text, text, sizeof(text));
    g_fmg.string_offsets = g_fmg.offsets;
    g_fmg.offsets[0] = offsetof(NameFmg, text);
    if (current == 0) {
        *reinterpret_cast<std::uintptr_t*>(categories + kNameCategory * 8) = ours;
    }
}

}  // namespace

std::string local_name() {
    std::lock_guard lock(g_mutex);
    return g_local_name;
}

void set_local_name(const std::string& name) {
    std::lock_guard lock(g_mutex);
    g_local_name = name.substr(0, kMaxNameBytes);
    g_next_send_ms = 0;
}

std::string peer_name() {
    std::lock_guard lock(g_mutex);
    return g_peer_name;
}

void reset_session() noexcept {
    std::lock_guard lock(g_mutex);
    g_peer_name.clear();
    g_peer_dirty = false;
    g_next_publish_ms = g_next_send_ms = 0;
}

std::string ini_display_name() {
    wchar_t directory[MAX_PATH] = {};
    if (!module_directory(reinterpret_cast<const void*>(&ini_display_name), directory, MAX_PATH)) {
        return {};
    }
    const std::wstring ini = std::wstring(directory) + L"\\sekiro_coop.ini";
    wchar_t wide[34] = {};
    const DWORD read = GetPrivateProfileStringW(L"network", L"display_name", L"", wide, 34, ini.c_str());
    if (read == 0 || read >= 33) return {};
    std::string ascii;
    ascii.reserve(read);
    for (DWORD i = 0; i < read; ++i) {
        if (wide[i] < 0x20 || wide[i] > 0x7E) return {};
        ascii.push_back(static_cast<char>(wide[i]));
    }
    return ascii;
}

void tick() noexcept {
    if (!g_steam_checked) {
        g_steam_checked = true;
        std::string initial_name = ini_display_name();
        if (initial_name.empty()) initial_name = steam_persona_name();
        std::lock_guard lock(g_mutex);
        if (g_local_name.empty()) g_local_name = initial_name.substr(0, kMaxNameBytes);
    }
    std::string name, peer;
    bool peer_dirty = false;
    {
        std::lock_guard lock(g_mutex);
        name = g_local_name;
        peer = g_peer_name;
        peer_dirty = g_peer_dirty;
        g_peer_dirty = false;
    }
    // Republished every second as well: loading a world rebuilds MsgRepository's tables, which
    // drops the name FMG (live: a name received during the client's load never showed).
    const unsigned long long now = GetTickCount64();
    if (!peer.empty() && (peer_dirty || now >= g_next_publish_ms)) {
        g_next_publish_ms = now + 1000;
        publish(peer);
    }

    if (name.empty() || now < g_next_send_ms) return;
    g_next_send_ms = now + kResendIntervalMs;
    state_relay::StatePacket packet;
    packet.type = kMessageType;
    packet.size = static_cast<std::uint32_t>(name.size());
    std::memcpy(packet.bytes.data(), name.data(), name.size());
    state_relay::push_outbound(packet);
}

void receive(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size == 0 || size > kMaxNameBytes) return;
    std::string name(reinterpret_cast<const char*>(data), size);
    std::lock_guard lock(g_mutex);
    if (name == g_peer_name) return;
    g_peer_name = std::move(name);
    g_peer_dirty = true;
}

}  // namespace sekiro106::peer_name
