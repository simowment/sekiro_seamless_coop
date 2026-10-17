#ifdef _MSC_VER
#pragma warning(disable: 4273)
#endif
#include "coop/steam_lobby_manager.hpp"
#include "coop/steam_api_dynamic.hpp"
#include <steam_api.h>
#include <mutex>
#include <fstream>

namespace {
void lobby_log(const std::string& msg) noexcept {
    std::ofstream f("sekiro_coop_debug.log", std::ios::app);
    if (f) f << "[lobby] " << msg << "\n";
}
}

// Forwarding stubs for Steamworks SDK callbacks to prevent linker errors
extern "C" {
    void __cdecl SteamAPI_RegisterCallback(CCallbackBase *pCallback, int iCallback) {
        if (Dyn_SteamAPI_RegisterCallback) {
            Dyn_SteamAPI_RegisterCallback(pCallback, iCallback);
        }
    }
    void __cdecl SteamAPI_UnregisterCallback(CCallbackBase *pCallback) {
        if (Dyn_SteamAPI_UnregisterCallback) {
            Dyn_SteamAPI_UnregisterCallback(pCallback);
        }
    }
    void __cdecl SteamAPI_RegisterCallResult(CCallbackBase *pCallback, SteamAPICall_t hAPICall) {
        if (Dyn_SteamAPI_RegisterCallResult) {
            Dyn_SteamAPI_RegisterCallResult(pCallback, hAPICall);
        }
    }
    void __cdecl SteamAPI_UnregisterCallResult(CCallbackBase *pCallback, SteamAPICall_t hAPICall) {
        if (Dyn_SteamAPI_UnregisterCallResult) {
            Dyn_SteamAPI_UnregisterCallResult(pCallback, hAPICall);
        }
    }
}

namespace coop {

class SteamLobbyManager::Impl {
public:
    Impl() : 
        m_CallbackLobbyMatchList(this, &Impl::OnLobbyMatchList),
        m_CallbackLobbyEnter(this, &Impl::OnLobbyEnter) 
    {}

    ~Impl() {
        leave_lobby();
    }

    bool create_lobby() {
        if (!Dyn_SteamMatchmaking) return false;
        SteamAPICall_t hCall = Dyn_SteamMatchmaking()->CreateLobby(k_ELobbyTypePublic, 4);
        m_CallbackLobbyCreated.Set(hCall, this, &Impl::OnLobbyCreated);
        return true;
    }

    bool request_lobby_list() {
        if (!Dyn_SteamMatchmaking) return false;
        Dyn_SteamMatchmaking()->AddRequestLobbyListStringFilter("game_name", "sekiro_seamless_coop", k_ELobbyComparisonEqual);
        Dyn_SteamMatchmaking()->RequestLobbyList();
        return true;
    }

    bool join_lobby(std::uint64_t lobby_id) {
        if (!Dyn_SteamMatchmaking) return false;
        CSteamID steam_lobby_id(lobby_id);
        Dyn_SteamMatchmaking()->JoinLobby(steam_lobby_id);
        return true;
    }

    void leave_lobby() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (is_in_lobby_) {
            if (Dyn_SteamMatchmaking) {
                CSteamID steam_lobby_id(current_lobby_id_);
                Dyn_SteamMatchmaking()->LeaveLobby(steam_lobby_id);
            }
            is_in_lobby_ = false;
            current_lobby_id_ = 0;
            host_steam_id_ = 0;
        }
    }

    mutable std::mutex mutex_;
    bool is_in_lobby_ = false;
    std::uint64_t current_lobby_id_ = 0;
    std::uint64_t host_steam_id_ = 0;
    std::vector<SteamLobby> discovered_lobbies_;

    // Lobby Creation Call Result
    void OnLobbyCreated(LobbyCreated_t* pCallback, bool bIOFailure) {
        if (bIOFailure || pCallback->m_eResult != k_EResultOK) {
            OutputDebugStringA("[sekiro_coop] OnLobbyCreated: error: Lobby creation failed!\n");
            lobby_log("OnLobbyCreated: FAILED (bIOFailure=" + std::to_string(bIOFailure) +
                      " result=" + std::to_string(pCallback->m_eResult) + ")");
            return;
        }

        CSteamID lobby_id(pCallback->m_ulSteamIDLobby);
        OutputDebugStringA(("[sekiro_coop] OnLobbyCreated: Success! Lobby ID = " + std::to_string(lobby_id.ConvertToUint64()) + "\n").c_str());
        lobby_log("OnLobbyCreated: SUCCESS lobby_id=" + std::to_string(lobby_id.ConvertToUint64()));

        if (Dyn_SteamUser && Dyn_SteamMatchmaking) {
            CSteamID my_id = Dyn_SteamUser()->GetSteamID();
            std::string my_id_str = std::to_string(my_id.ConvertToUint64());
            Dyn_SteamMatchmaking()->SetLobbyData(lobby_id, "host_steam_id", my_id_str.c_str());
            Dyn_SteamMatchmaking()->SetLobbyData(lobby_id, "game_name", "sekiro_seamless_coop");
            
            std::string lobby_name = "Wolf's Lobby";
            if (Dyn_SteamFriends) {
                lobby_name = std::string(Dyn_SteamFriends()->GetPersonaName()) + "'s Lobby";
            }
            Dyn_SteamMatchmaking()->SetLobbyData(lobby_id, "name", lobby_name.c_str());
        }

        std::lock_guard<std::mutex> lock(mutex_);
        is_in_lobby_ = true;
        current_lobby_id_ = pCallback->m_ulSteamIDLobby;
        if (Dyn_SteamUser) {
            host_steam_id_ = Dyn_SteamUser()->GetSteamID().ConvertToUint64();
        }
    }
    CCallResult<Impl, LobbyCreated_t> m_CallbackLobbyCreated;

    // Lobby Search Callback
    void OnLobbyMatchList(LobbyMatchList_t* pCallback) {
        OutputDebugStringA(("[sekiro_coop] OnLobbyMatchList: Discovered " + std::to_string(pCallback->m_nLobbiesMatching) + " lobbies.\n").c_str());
        lobby_log("OnLobbyMatchList: discovered=" + std::to_string(pCallback->m_nLobbiesMatching));
        std::vector<SteamLobby> temp_lobbies;
        if (Dyn_SteamMatchmaking) {
            for (std::uint32_t i = 0; i < pCallback->m_nLobbiesMatching; ++i) {
                CSteamID lobby_id = Dyn_SteamMatchmaking()->GetLobbyByIndex(i);
                if (!lobby_id.IsValid()) continue;

                const char* host_id_str = Dyn_SteamMatchmaking()->GetLobbyData(lobby_id, "host_steam_id");
                const char* name_str = Dyn_SteamMatchmaking()->GetLobbyData(lobby_id, "name");

                SteamLobby lobby;
                lobby.id = lobby_id.ConvertToUint64();
                if (host_id_str && host_id_str[0] != '\0') {
                    try {
                        lobby.host_steam_id = std::stoull(host_id_str);
                    } catch (...) {
                        lobby.host_steam_id = 0;
                    }
                }
                lobby.name = name_str ? name_str : "Sekiro Co-op Lobby";
                OutputDebugStringA(("[sekiro_coop]   Lobby " + std::to_string(i) + ": ID = " + std::to_string(lobby.id) + ", Name = " + lobby.name + "\n").c_str());
                temp_lobbies.push_back(lobby);
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);
        discovered_lobbies_ = std::move(temp_lobbies);
    }
    CCallback<Impl, LobbyMatchList_t> m_CallbackLobbyMatchList;

    // Lobby Join Callback
    void OnLobbyEnter(LobbyEnter_t* pCallback) {
        if (pCallback->m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess) {
            OutputDebugStringA(("[sekiro_coop] OnLobbyEnter: error: Failed to enter lobby, response = " + std::to_string(pCallback->m_EChatRoomEnterResponse) + "\n").c_str());
            lobby_log("OnLobbyEnter: FAILED response=" + std::to_string(pCallback->m_EChatRoomEnterResponse));
            return;
        }

        CSteamID lobby_id(pCallback->m_ulSteamIDLobby);
        OutputDebugStringA(("[sekiro_coop] OnLobbyEnter: Entered Lobby ID = " + std::to_string(lobby_id.ConvertToUint64()) + "\n").c_str());
        lobby_log("OnLobbyEnter: SUCCESS lobby_id=" + std::to_string(lobby_id.ConvertToUint64()));

        std::uint64_t resolved_host_steam_id = 0;
        if (Dyn_SteamMatchmaking) {
            const char* host_id_str = Dyn_SteamMatchmaking()->GetLobbyData(lobby_id, "host_steam_id");
            if (host_id_str && host_id_str[0] != '\0') {
                try {
                    resolved_host_steam_id = std::stoull(host_id_str);
                } catch (...) {
                    resolved_host_steam_id = 0;
                }
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);
        is_in_lobby_ = true;
        current_lobby_id_ = pCallback->m_ulSteamIDLobby;
        host_steam_id_ = resolved_host_steam_id;
    }
    CCallback<Impl, LobbyEnter_t> m_CallbackLobbyEnter;
};

SteamLobbyManager::SteamLobbyManager() : impl_(new Impl()) {}
SteamLobbyManager::~SteamLobbyManager() {
    delete impl_;
}

bool SteamLobbyManager::create_lobby() {
    return impl_->create_lobby();
}

bool SteamLobbyManager::request_lobby_list() {
    return impl_->request_lobby_list();
}

bool SteamLobbyManager::join_lobby(std::uint64_t lobby_id) {
    return impl_->join_lobby(lobby_id);
}

void SteamLobbyManager::leave_lobby() {
    impl_->leave_lobby();
}

bool SteamLobbyManager::is_in_lobby() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->is_in_lobby_;
}

std::uint64_t SteamLobbyManager::current_lobby_id() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->current_lobby_id_;
}

std::uint64_t SteamLobbyManager::host_steam_id() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->host_steam_id_;
}

std::vector<SteamLobby> SteamLobbyManager::discovered_lobbies() const noexcept {
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    return impl_->discovered_lobbies_;
}

} // namespace coop
