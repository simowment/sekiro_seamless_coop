#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// Forward declarations of Steamworks interfaces to avoid header inclusion conflicts
class ISteamUser;
class ISteamMatchmaking;
class ISteamFriends;
class ISteamNetworking;

class CCallbackBase;

typedef bool (__cdecl *SteamAPI_Init_t)();
typedef void (__cdecl *SteamAPI_Shutdown_t)();
typedef void (__cdecl *SteamAPI_RunCallbacks_t)();
typedef ISteamUser* (__cdecl *SteamUser_t)();
typedef ISteamMatchmaking* (__cdecl *SteamMatchmaking_t)();
typedef ISteamFriends* (__cdecl *SteamFriends_t)();
typedef ISteamNetworking* (__cdecl *SteamNetworking_t)();
typedef void (__cdecl *SteamAPI_RegisterCallback_t)(CCallbackBase *pCallback, int iCallback);
typedef void (__cdecl *SteamAPI_UnregisterCallback_t)(CCallbackBase *pCallback);
typedef void (__cdecl *SteamAPI_RegisterCallResult_t)(CCallbackBase *pCallback, std::uint64_t hAPICall);
typedef void (__cdecl *SteamAPI_UnregisterCallResult_t)(CCallbackBase *pCallback, std::uint64_t hAPICall);

inline SteamAPI_Init_t Dyn_SteamAPI_Init = nullptr;
inline SteamAPI_Shutdown_t Dyn_SteamAPI_Shutdown = nullptr;
inline SteamAPI_RunCallbacks_t Dyn_SteamAPI_RunCallbacks = nullptr;
inline SteamUser_t Dyn_SteamUser = nullptr;
inline SteamMatchmaking_t Dyn_SteamMatchmaking = nullptr;
inline SteamFriends_t Dyn_SteamFriends = nullptr;
inline SteamNetworking_t Dyn_SteamNetworking = nullptr;
inline SteamAPI_RegisterCallback_t Dyn_SteamAPI_RegisterCallback = nullptr;
inline SteamAPI_UnregisterCallback_t Dyn_SteamAPI_UnregisterCallback = nullptr;
inline SteamAPI_RegisterCallResult_t Dyn_SteamAPI_RegisterCallResult = nullptr;
inline SteamAPI_UnregisterCallResult_t Dyn_SteamAPI_UnregisterCallResult = nullptr;

inline bool LoadSteamAPIDynamically() {
    HMODULE h = GetModuleHandleA("steam_api64.dll");
    if (!h) {
        h = LoadLibraryA("steam_api64.dll");
    }
    if (!h) return false;

    Dyn_SteamAPI_Init = (SteamAPI_Init_t)GetProcAddress(h, "SteamAPI_Init");
    Dyn_SteamAPI_Shutdown = (SteamAPI_Shutdown_t)GetProcAddress(h, "SteamAPI_Shutdown");
    Dyn_SteamAPI_RunCallbacks = (SteamAPI_RunCallbacks_t)GetProcAddress(h, "SteamAPI_RunCallbacks");
    Dyn_SteamUser = (SteamUser_t)GetProcAddress(h, "SteamUser");
    Dyn_SteamMatchmaking = (SteamMatchmaking_t)GetProcAddress(h, "SteamMatchmaking");
    Dyn_SteamFriends = (SteamFriends_t)GetProcAddress(h, "SteamFriends");
    Dyn_SteamNetworking = (SteamNetworking_t)GetProcAddress(h, "SteamNetworking");
    Dyn_SteamAPI_RegisterCallback = (SteamAPI_RegisterCallback_t)GetProcAddress(h, "SteamAPI_RegisterCallback");
    Dyn_SteamAPI_UnregisterCallback = (SteamAPI_UnregisterCallback_t)GetProcAddress(h, "SteamAPI_UnregisterCallback");
    Dyn_SteamAPI_RegisterCallResult = (SteamAPI_RegisterCallResult_t)GetProcAddress(h, "SteamAPI_RegisterCallResult");
    Dyn_SteamAPI_UnregisterCallResult = (SteamAPI_UnregisterCallResult_t)GetProcAddress(h, "SteamAPI_UnregisterCallResult");

    return (Dyn_SteamAPI_Init != nullptr) && 
           (Dyn_SteamAPI_Shutdown != nullptr) && 
           (Dyn_SteamAPI_RunCallbacks != nullptr);
}
