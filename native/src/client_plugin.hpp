#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

// Ezz BOIII plugin rules, kept free of Windows calls so they can be tested
// offline. Ezz v3.0.0 returns a stub for every mod's package.loadlib, so the
// mod's Lua bootstrap cannot load bo3_stack.dll there. Ezz loads native plugins
// from its plugins folders itself; the Workshop Stack plugin uses that to start
// Stack after the player activates Workshop Stack in MODS.
namespace client_plugin {
// The exact client the plugin was validated with. Another Ezz build may patch
// the engine differently; the plugin then explains and does not start Stack.
inline constexpr std::string_view ezz_launcher_sha256="e6c49cc3ecb145a05f92bd1051ebcafd9b201cf8c522b26308cce18156491a62";
inline constexpr std::string_view ezz_version="Ezz BOIII v3.0.0";
// Workshop Stack's own installed copies only: the Steam Workshop item and a
// manual install under mods/. Never a bo3_stack.dll another mod happens to ship.
inline constexpr std::array<std::string_view,2> stack_ids{"3798094543","bo3_workshop_stack"};
// Mod switch state. The engine sets LOADING while it switches and returns to
// IDLE (observed live) or COMPLETE afterwards; any other value is unknown.
inline constexpr uint32_t load_idle=0,load_loading=1,load_complete=2;
// Engine ActiveMod (24784313 data RVA 0x1670dd20): installed-mod record plus
// the mod switch state.
struct ActiveMod {
    char title[100],internal_name[32],publisher_id[32],description[256];
    char content_path[260],content_directory[260],zone_directory[260];
    uint32_t version,padding;
    uint64_t publisher_number;
    uint32_t publisher_hash,type;
    uint32_t load_state,state_padding;
};
static_assert(sizeof(ActiveMod)==0x4d0);
static_assert(offsetof(ActiveMod,publisher_id)==0x84);
static_assert(offsetof(ActiveMod,content_directory)==0x2a8);
static_assert(offsetof(ActiveMod,zone_directory)==0x3ac);
static_assert(offsetof(ActiveMod,load_state)==0x4c8);

inline std::string bounded(const char* text,size_t size){return std::string(text,strnlen(text,size));}
inline bool stack_mod(const ActiveMod& mod) {
    const auto id=bounded(mod.publisher_id,sizeof(mod.publisher_id));
    for(const auto known:stack_ids)if(id==known)return true;
    return false;
}
// An absolute local or UNC folder without parent references.
inline bool plain_folder(std::string_view path) {
    const bool drive=path.size()>=3 && ((path[0]|0x20)>='a' && (path[0]|0x20)<='z') && path[1]==':' && (path[2]=='\\' || path[2]=='/');
    const bool unc=path.size()>=3 && path[0]=='\\' && path[1]=='\\';
    return (drive || unc) && path.find("..")==path.npos;
}
// The DLL in the active mod's folder, once its mod switch has finished. Same
// folders as bootstrap.lua: the zone folder (manual installs keep zone/) and
// the content folder (the Workshop item root).
template<class Exists> std::optional<std::string> stack_dll(const ActiveMod& mod,Exists&& exists) {
    if((mod.load_state!=load_idle && mod.load_state!=load_complete) || !stack_mod(mod))return {};
    for(const auto folder:{&mod.zone_directory,&mod.content_directory}) {
        auto path=bounded(*folder,sizeof(*folder));
        if(!plain_folder(path))continue;
        if(path.back()!='\\' && path.back()!='/')path+='\\';
        path+="bo3_stack.dll";
        if(exists(path))return path;
    }
    return {};
}
// Start only after the same DLL has been seen for `needed` consecutive polls,
// so a record that is still being written or a switch that is still settling
// never starts Stack.
struct Settle {
    std::string last;
    unsigned seen=0;
    bool observe(const std::optional<std::string>& candidate,unsigned needed) {
        if(!candidate){last.clear();seen=0;return false;}
        if(*candidate!=last){last=*candidate;seen=0;}
        return ++seen>=needed;
    }
};
}
