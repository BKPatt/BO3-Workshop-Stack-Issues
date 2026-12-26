#pragma once
#include "lua_module_exports.hpp"
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

// A selected mod's in-game HUD menu is built against stock widgets (or its
// own copies). When another mod replaced one of those stock-named widgets,
// the replacement can depend on its own provider's HUD flow having run (for
// example state that only that provider's HUD entry creates), and building
// the foreign HUD with it fails. While a selected provider's HUD menu is
// constructed, each stock-named widget it requires that another provider
// replaced resolves to the version the HUD was built against: the HUD
// provider's own copy, else stock. Outside that construction, and for stock
// or map HUDs, ordinary priority is unchanged. No mod IDs.
namespace hud_widget_bindings {
inline bool hud_menu(std::string_view path) {return path.starts_with("ui/uieditor/menus/hud/");}
// Each menu a HUD's module tree defines belongs to the innermost module that
// defined it: the HUD provider's own modules, stock modules, or another
// provider's. Only the HUD provider's own design was built against the bound
// widgets. Another provider's menus keep the public classes, and a HUD module
// whose tree defines no menu of its own (a copied stock require list) binds
// none, so it cannot turn another provider's HUD back to stock widgets.
enum class MenuOrigin {own,stock,foreign};
inline MenuOrigin menu_origin(const std::string& hud_provider,const std::optional<std::string>& linked) {
    if(!linked)return MenuOrigin::stock;
    return *linked==hud_provider?MenuOrigin::own:MenuOrigin::foreign;
}
inline std::string_view origin_name(MenuOrigin origin) {
    return origin==MenuOrigin::own?"own":origin==MenuOrigin::stock?"stock":"foreign";
}
// `key` is the module path as a quoted Lua string.
inline std::string mark_source(std::string_view key) {
    return std::string(R"lua(
local s=rawget(_G,"BO3StackHudBindRequest")
if type(s)=="table" and type(LUI)=="table" and type(LUI.createMenu)=="table" then
    local k={}
    for name, value in pairs(LUI.createMenu) do k[name]=value end
    s.marks=s.marks or {}
    s.marks[)lua")+std::string(key)+"]=k\nend\n";
}
inline std::string attribute_source(std::string_view key,MenuOrigin origin) {
    return "local key="+std::string(key)+"\nlocal origin=\""+std::string(origin_name(origin))+"\"\n"+R"lua(
local s=rawget(_G,"BO3StackHudBindRequest")
local k=type(s)=="table" and type(s.marks)=="table" and s.marks[key]
if k then
    s.marks[key]=nil
    s.origins=s.origins or {}
    if type(LUI)=="table" and type(LUI.createMenu)=="table" then
        for name, value in pairs(LUI.createMenu) do
            if k[name]~=value and s.origins[name]==nil then s.origins[name]=origin end
        end
    end
end
)lua";
}
// Returns the provider whose copy the HUD should use ("" for stock), or
// nothing to keep the linked version.
inline std::optional<std::string> owner(const std::string& hud_provider,const std::string& linked,
    bool hud_provider_ships,bool stock_ships) {
    if(hud_provider.empty() || linked.empty() || linked==hud_provider)return {};
    if(hud_provider_ships)return hud_provider;
    if(stock_ships)return std::string();
    return {};
}
// Widget classes a module reads as CoD.<Name> in any of its functions. Stock
// widgets use some classes without requiring their modules (a list's row
// type, for example), so require lists alone miss them.
inline std::optional<std::set<std::string>> class_references(std::string_view bytes) {
    using lua_module_exports::Function;
    try {
        lua_require_dependencies::Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(memcmp(r.take(sizeof(header)).data(),header,sizeof(header)))return {};
        const auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();const auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;
        const auto main=lua_module_exports::read_function(r,remaining);
        if(r.at!=bytes.size())return {};
        std::set<std::string> names;
        std::vector<const Function*> pending{&main};
        while(!pending.empty()) {
            const auto& f=*pending.back();pending.pop_back();
            for(const auto& child:f.children)pending.push_back(&child);
            const auto text=[&](unsigned n)->const std::string* {return n<f.strings.size() && f.strings[n]?&*f.strings[n]:nullptr;};
            std::vector<bool> cod(256);
            std::vector<const std::string*> key(256); // Registers holding a string constant.
            const auto add=[&](const std::string* name){if(name && !name->empty() && names.size()<4096)names.insert(*name);};
            for(const auto& i:f.code) {
                if(i.op==84)continue; // Field-cache and capture data words.
                if(i.op==0 || i.op==81) {
                    if(cod[i.b])add(text(i.c));
                    cod[i.a]=false;key[i.a]=nullptr;
                } else if(i.op==10) { // GETTABLE: CoD[register or constant key].
                    if(cod[i.b])add(i.c&0x100?text(i.c&0xff):key[i.c&0xff]);
                    cod[i.a]=false;key[i.a]=nullptr;
                } else if(i.op==25) { // LOADK
                    cod[i.a]=false;key[i.a]=text(i.bx);
                } else if(i.op==6) {
                    const auto name=text(i.bx);
                    cod[i.a]=name && *name=="CoD";key[i.a]=nullptr;
                } else {cod[i.a]=false;key[i.a]=nullptr;}
            }
        }
        return names;
    } catch(const std::exception&) {return {};}
}
// CoD.<Name> entries a module's main chunk assigns (CoD.Loading = {}).
inline std::optional<std::set<std::string>> class_definitions(std::string_view bytes) {
    try {
        lua_require_dependencies::Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(memcmp(r.take(sizeof(header)).data(),header,sizeof(header)))return {};
        const auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();const auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;
        const auto main=lua_module_exports::read_function(r,remaining);
        if(r.at!=bytes.size())return {};
        std::set<std::string> names;
        std::vector<bool> cod(256);
        const auto text=[&](unsigned n)->const std::string* {return n<main.strings.size() && main.strings[n]?&*main.strings[n]:nullptr;};
        for(const auto& i:main.code) {
            if(i.op==84)continue;
            if(i.op==15) { // SETFIELD: A table, B key constant, C value.
                if(cod[i.a])if(const auto name=text(i.b))if(!name->empty() && names.size()<4096)names.insert(*name);
                continue;
            }
            if(i.op==6) {
                const auto name=text(i.bx);
                cod[i.a]=name && *name=="CoD";
            } else cod[i.a]=false;
        }
        return names;
    } catch(const std::exception&) {return {};}
}
// CoD.<Name> tables whose fields a module's main chunk assigns
// (CoD.PowerUps.ClientFieldNames = {...} on a table another module created).
inline std::optional<std::set<std::string>> class_field_writes(std::string_view bytes) {
    try {
        lua_require_dependencies::Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(memcmp(r.take(sizeof(header)).data(),header,sizeof(header)))return {};
        const auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();const auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;
        const auto main=lua_module_exports::read_function(r,remaining);
        if(r.at!=bytes.size())return {};
        std::set<std::string> names;
        std::vector<bool> cod(256);
        std::vector<const std::string*> member(256); // Registers holding CoD.<Name>.
        const auto text=[&](unsigned n)->const std::string* {return n<main.strings.size() && main.strings[n]?&*main.strings[n]:nullptr;};
        for(const auto& i:main.code) {
            if(i.op==84)continue;
            if(i.op==15 || i.op==82) { // SETFIELD forms: A table, B key constant, C value.
                if(member[i.a] && !member[i.a]->empty() && names.size()<4096)names.insert(*member[i.a]);
                continue;
            }
            const std::string* field=nullptr;
            if((i.op==0 || i.op==81) && cod[i.b])field=text(i.c);
            else if(i.op==10 && cod[i.b] && (i.c&0x100))field=text(i.c&0xff);
            const auto global=i.op==6?text(i.bx):nullptr;
            cod[i.a]=global && *global=="CoD";
            member[i.a]=field;
        }
        return names;
    } catch(const std::exception&) {return {};}
}
// The widget module that defines a class, by the UI editor's naming: the
// module's file name is the class name in lower case. Ambiguous names match
// nothing.
using ClassIndex=std::map<std::string,std::optional<std::string>,std::less<>>;
inline ClassIndex class_index(const std::set<std::string>& paths) {
    ClassIndex index;
    for(const auto& path:paths) {
        if(!path.starts_with("ui/uieditor/widgets/"))continue;
        const auto name=path.substr(path.rfind('/')+1);
        const auto [found,added]=index.emplace(name,path);
        if(!added)found->second.reset();
    }
    return index;
}
inline std::optional<std::string> class_module(std::string_view name,const ClassIndex& index) {
    std::string lower(name);
    for(auto& c:lower)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
    const auto found=index.find(lower);
    if(found==index.end())return {};
    return found->second;
}
// Records the HUD menus that exist before the HUD module runs.
inline constexpr std::string_view begin_source=R"lua(
local previous=rawget(_G,"BO3StackHudBindRequest")
local before={}
if type(LUI)=="table" and type(LUI.createMenu)=="table" then
    for name, value in pairs(LUI.createMenu) do before[name]=value end
end
rawset(_G,"BO3StackHudBindRequest",{previous=previous, before=before})
)lua";
// One private environment per HUD: bound widgets see each other's bound
// classes, everything else falls through to the public tables.
inline constexpr std::string_view environment_source=R"lua(
local s=BO3StackHudBindRequest
assert(type(s)=="table" and type(CoD)=="table")
local e=setmetatable({}, {__index=_G})
e._G=e
e.CoD=setmetatable({}, {__index=CoD})
if type(DataSources)=="table" then e.DataSources=setmetatable({}, {__index=DataSources}) end
s.environment=e
)lua";
// Wraps the HUD menus this module defined: while one is built, the bound
// classes and the data sources their modules define replace the public ones
// (a list resolves DataSources[name] while it is built), and the public ones
// return afterwards, also when construction fails. The error itself is
// rethrown unchanged; a mod may replace the global error() with one that only
// prints (AAE), so the rethrow never relies on it alone.
inline constexpr std::string_view wrap_source=R"lua(
local s=BO3StackHudBindRequest
local entries={}
for name, value in pairs(s.environment.CoD) do entries[#entries+1]={CoD, name, value} end
if type(DataSources)=="table" and type(s.environment.DataSources)=="table" then
    for name, value in pairs(s.environment.DataSources) do entries[#entries+1]={DataSources, name, value} end
end
local function rethrow(reason)
    error(reason, 0)
    assert(false, reason)
    local unwind=nil
    unwind(reason)
end
local wrapped=0
local origins=s.origins or {}
local own, foreign=false, 0
if type(LUI)=="table" and type(LUI.createMenu)=="table" then
    for name, create in pairs(LUI.createMenu) do
        if type(create)=="function" and s.before[name]~=create then
            if origins[name]=="foreign" then foreign=foreign+1
            elseif origins[name]~="stock" then own=true end
        end
    end
end
s.foreign=foreign
if own and #entries>0 then
    local unpack=unpack or table.unpack
    for name, create in pairs(LUI.createMenu) do
        if type(create)=="function" and s.before[name]~=create and origins[name]~="foreign" then
            LUI.createMenu[name]=function(...)
                local saved={}
                for i, item in ipairs(entries) do saved[i]=rawget(item[1], item[2]); rawset(item[1], item[2], item[3]) end
                local results={pcall(create, ...)}
                for i, item in ipairs(entries) do rawset(item[1], item[2], saved[i]) end
                if not results[1] then rethrow(results[2]) end
                return unpack(results, 2, table.maxn(results))
            end
            wrapped=wrapped+1
        end
    end
end
s.wrapped=wrapped
s.classes=#entries
)lua";
inline constexpr std::string_view finish_source=R"lua(
local s=rawget(_G,"BO3StackHudBindRequest")
if s then rawset(_G,"BO3StackHudBindRequest",s.previous) end
)lua";
}
