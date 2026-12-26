#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

// Steam rich presence through the game's own steam_api64.dll (SDK 1.37 flat
// API, ISteamFriends "SteamFriends015", the interface BO3 itself requests).
// Unavailable under clients without Steam: every call then reports failure
// and stack sharing stays off. CSteamID is an 8-byte trivially copyable value,
// so the x64 ABI passes it exactly like a uint64_t.
namespace steam_presence {
class Api {
public:
    bool ready() const {return friends_ && set_ && get_ && request_;}
    bool set(const char* key,const char* value) const {return ready() && set_(friends_,key,value);}
    std::string get(uint64_t player,const char* key) const {
        if(!ready())return {};
        const auto value=get_(friends_,player,key);
        return value?std::string(value):std::string();
    }
    // Asks Steam to refresh a player's rich presence; results arrive later.
    void request(uint64_t player) const {if(ready())request_(friends_,player);}
    // A friend's Steam name, or empty when Steam does not know it.
    std::string name(uint64_t player) const {
        if(!ready() || !name_)return {};
        const auto value=name_(friends_,player);
        return value?std::string(value):std::string();
    }
    // The signed-in player's SteamID64, or 0.
    uint64_t self() const {return user_ && steam_id_?steam_id_(user_):0;}

    static Api load() {
        Api api;
        const auto module=GetModuleHandleW(L"steam_api64.dll");
        if(!module)return api;
        using Client=void*(*)();
        using Handle=int32_t(*)();
        using Friends=void*(*)(void*,int32_t,int32_t,const char*);
        const auto client=reinterpret_cast<Client>(GetProcAddress(module,"SteamClient"));
        const auto user=reinterpret_cast<Handle>(GetProcAddress(module,"SteamAPI_GetHSteamUser"));
        const auto pipe=reinterpret_cast<Handle>(GetProcAddress(module,"SteamAPI_GetHSteamPipe"));
        const auto friends=reinterpret_cast<Friends>(GetProcAddress(module,"SteamAPI_ISteamClient_GetISteamFriends"));
        api.set_=reinterpret_cast<Set>(GetProcAddress(module,"SteamAPI_ISteamFriends_SetRichPresence"));
        api.get_=reinterpret_cast<Get>(GetProcAddress(module,"SteamAPI_ISteamFriends_GetFriendRichPresence"));
        api.request_=reinterpret_cast<Request>(GetProcAddress(module,"SteamAPI_ISteamFriends_RequestFriendRichPresence"));
        api.name_=reinterpret_cast<Name>(GetProcAddress(module,"SteamAPI_ISteamFriends_GetFriendPersonaName"));
        if(!client || !user || !pipe || !friends)return {};
        const auto instance=client();
        const auto user_handle=user(),pipe_handle=pipe();
        if(!instance || !user_handle || !pipe_handle)return {};
        api.friends_=friends(instance,user_handle,pipe_handle,"SteamFriends015");
        // Optional: the flat GetSteamID returns the CSteamID's 64-bit value.
        using User=void*(*)(void*,int32_t,int32_t,const char*);
        if(const auto users=reinterpret_cast<User>(GetProcAddress(module,"SteamAPI_ISteamClient_GetISteamUser"))) {
            api.user_=users(instance,user_handle,pipe_handle,"SteamUser019");
            api.steam_id_=reinterpret_cast<SteamId>(GetProcAddress(module,"SteamAPI_ISteamUser_GetSteamID"));
        }
        return api.ready()?api:Api{};
    }
private:
    using Set=bool(*)(void*,const char*,const char*);
    using Get=const char*(*)(void*,uint64_t,const char*);
    using Request=void(*)(void*,uint64_t);
    using Name=const char*(*)(void*,uint64_t);
    using SteamId=uint64_t(*)(void*);
    void* friends_{};
    void* user_{};
    Set set_{};
    Get get_{};
    Request request_{};
    Name name_{};
    SteamId steam_id_{};
};
}
