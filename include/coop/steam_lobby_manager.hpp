#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace coop {

struct SteamLobby {
    std::uint64_t id{0};
    std::uint64_t host_steam_id{0};
    std::string name;
};

class SteamLobbyManager {
public:
    SteamLobbyManager();
    ~SteamLobbyManager();

    // Disable copy/move
    SteamLobbyManager(const SteamLobbyManager&) = delete;
    SteamLobbyManager& operator=(const SteamLobbyManager&) = delete;

    // Actions
    bool create_lobby();
    bool request_lobby_list();
    bool join_lobby(std::uint64_t lobby_id);
    void leave_lobby();

    // Status queries
    [[nodiscard]] bool is_in_lobby() const noexcept;
    [[nodiscard]] std::uint64_t current_lobby_id() const noexcept;
    [[nodiscard]] std::uint64_t host_steam_id() const noexcept;
    [[nodiscard]] std::vector<SteamLobby> discovered_lobbies() const noexcept;

private:
    class Impl;
    Impl* impl_;
};

} // namespace coop
