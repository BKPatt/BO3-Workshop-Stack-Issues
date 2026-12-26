#pragma once
#include "lua_module_exports.hpp"
#include <optional>
#include <set>
#include <string>
#include <string_view>

// A provider's replacement of a stock widget can bind its list to a data
// source of its own instead of the stock one: BO2 Character Mod's
// startmenu_gameoptions_zm binds the pause list to ModStartMenuGameOptions,
// where stock binds it to StartMenuGameOptions. Another provider that extends
// the stock source (ZShare wraps StartMenuGameOptions.prepare to add its pause
// rows) then extends a list nobody shows.
//
// The pair comes from the two compiled modules: the one data source the stock
// module binds (`list:setDataSource("Name")`) and the replacement does not,
// and the one the replacement binds, defines itself and stock does not bind.
// The stock source gets a pass-through base before any mod extends it; when
// the replacement's list prepares, the stock source's whole wrapper chain runs
// with the replacement's own prepare as that base. The replacement's rows stay
// its own, other providers' additions follow them. If the chain fails or never
// reaches the base, the replacement's own prepare runs alone. No mod IDs.
namespace lua_datasource_aliases {
using lua_module_exports::Function;
inline std::optional<Function> read(std::string_view bytes) {
    try {
        lua_require_dependencies::Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(memcmp(r.take(sizeof(header)).data(),header,sizeof(header)))return {};
        const auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();const auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;
        auto main=lua_module_exports::read_function(r,remaining);
        if(r.at!=bytes.size())return {};
        return main;
    } catch(const std::exception&) {return {};}
}
// Constant names passed to `<list>:setDataSource("Name")` in any function.
inline std::optional<std::set<std::string>> bound(std::string_view bytes) {
    const auto main=read(bytes);
    if(!main)return {};
    std::set<std::string> names;
    std::vector<const Function*> pending{&*main};
    while(!pending.empty()) {
        const auto& f=*pending.back();pending.pop_back();
        for(const auto& child:f.children)pending.push_back(&child);
        const auto text=[&](unsigned n)->const std::string* {return n<f.strings.size() && f.strings[n]?&*f.strings[n]:nullptr;};
        std::optional<unsigned> method; // SELF register of a pending setDataSource call.
        for(const auto& i:f.code) {
            if(i.op==84)continue; // Field-cache and capture data words.
            if(i.op==8) { // SELF: A object, method name constant in C.
                const auto name=(i.c&0x100)?text(i.c&0xff):nullptr;
                method=name && *name=="setDataSource"?std::optional<unsigned>(i.a):std::nullopt;
                continue;
            }
            if(!method)continue;
            if(i.op==25 && i.a==*method+2) { // LOADK: the first argument.
                if(const auto name=text(i.bx);name && !name->empty() && names.size()<256)names.insert(*name);
                method.reset();
            } else if(i.a<=*method+2)method.reset();
        }
    }
    return names;
}
// DataSources.<Name> entries a module's main chunk assigns.
inline std::optional<std::set<std::string>> definitions(std::string_view bytes) {
    const auto main=read(bytes);
    if(!main)return {};
    std::set<std::string> names;
    std::vector<bool> sources(256);
    const auto text=[&](unsigned n)->const std::string* {return n<main->strings.size() && main->strings[n]?&*main->strings[n]:nullptr;};
    for(const auto& i:main->code) {
        if(i.op==84)continue;
        if(i.op==15 || i.op==82) { // SETFIELD forms: A table, B key constant, C value.
            if(sources[i.a])if(const auto name=text(i.b);name && !name->empty() && names.size()<256)names.insert(*name);
            continue;
        }
        const auto global=i.op==6?text(i.bx):nullptr;
        sources[i.a]=global && *global=="DataSources";
    }
    return names;
}
struct Alias {std::string stock,replacement;auto operator<=>(const Alias&) const=default;};
inline std::optional<Alias> alias(std::string_view stock,std::string_view replacement) {
    const auto original=bound(stock),own=bound(replacement),defined=definitions(replacement);
    if(!original || !own || !defined)return {};
    std::vector<std::string> dropped,added;
    for(const auto& name:*original)if(!own->contains(name))dropped.push_back(name);
    for(const auto& name:*own)if(!original->contains(name) && defined->contains(name))added.push_back(name);
    if(dropped.size()!=1 || added.size()!=1)return {};
    return Alias{dropped.front(),added.front()};
}

// Several selected providers can each replace the same widget and bind its
// list to a data source of their own: AAE's startmenu_gameoptions_zm binds
// StartMenuGameOptionsELMG, Spiritual Invasion's binds
// ModStartMenuGameOptions. Only the winning module runs, so the displaced
// versions' own rows (Spiritual's MOD OPTIONS) never appear. Each displaced
// version whose bound source is its own replacement of the same stock source
// is a donor: its module runs once in a private environment (its CoD and
// DataSources writes stay private; its requires load normally), and the
// winning list gains the donor rows whose text it does not already show,
// ahead of its restart/end/quit rows. No mod IDs; the winner's rows and order
// stay as they are, and a failing donor is skipped.
struct Donor {std::string provider,source;auto operator<=>(const Donor&) const=default;};
struct Merge {std::string module,source;std::vector<Donor> donors;auto operator<=>(const Merge&) const=default;};
// The winning version's list source: its own replacement of the stock source,
// or the stock source itself when it still binds that. Donors bind a
// different replacement of the same stock source.
inline std::optional<std::string> winning_source(std::string_view stock,std::string_view winner) {
    if(const auto own=alias(stock,winner))return own->replacement;
    const auto original=bound(stock),own=bound(winner);
    if(!original || !own || original->size()!=1 || !own->contains(*original->begin()))return {};
    return *original->begin();
}
inline std::optional<std::string> donor_source(std::string_view stock,std::string_view donor,std::string_view winner_source) {
    const auto own=alias(stock,donor);
    if(!own || own->replacement==winner_source)return {};
    const auto original=bound(stock);
    if(!original || !original->contains(own->stock))return {};
    return own->replacement;
}

// Installed once per Lua VM. M.track() makes every later
// ListHelper_SetupDataSource source keep its item function in a box
// (source.bo3stackItems) that forwards to it; M.adopt(environment, name, into)
// records a donor source a private module run defined; M.merge(into) makes
// the winner's box append the donors' new rows.
//
// Differently named modules of two providers can also define the same
// source: Killfeed's pause tab and Weaponry Overhaul's game options both
// assign DataSources.StartMenuGameOptions, and whichever module loads last
// hides the other's rows (Killfeed Settings or Mutators). M.provider names
// the provider whose module is running (set around each fresh provider
// module); a source one provider defines over another provider's source of
// the same name gains the earlier source's new rows the same way. Stock
// definitions (no provider) and a provider redefining its own source are
// left as they are.
inline constexpr std::string_view merge_source=R"lua(
local M=rawget(_G,"BO3StackListMerge")
if type(M)=="table" then return end
M={donors={}}
rawset(_G,"BO3StackListMerge",M)
local combine
M.track=function()
    local setup=rawget(_G,"ListHelper_SetupDataSource")
    if type(setup)~="function" then return false end
    if rawget(_G,"BO3StackListTracked")==setup then return true end
    local tracked=function(name,items,...)
        if type(items)~="function" then return setup(name,items,...) end
        local box={items=items,provider=M.provider}
        local sources=rawget(_G,"DataSources")
        local previous=type(name)=="string" and type(sources)=="table" and rawget(sources,name) or nil
        local prior=type(previous)=="table" and rawget(previous,"bo3stackItems") or nil
        local source=setup(name,function(...) return box.items(...) end,...)
        if type(source)=="table" then rawset(source,"bo3stackItems",box) end
        if type(prior)=="table" and type(prior.items)=="function" and box.provider~=nil and prior.provider~=nil and
           prior.provider~=box.provider then
            box.items=combine(box.items,{prior})
            M.overlaid=M.overlaid or {}
            table.insert(M.overlaid,name..":"..tostring(prior.provider)..">"..tostring(box.provider))
        end
        return source
    end
    rawset(_G,"ListHelper_SetupDataSource",tracked)
    rawset(_G,"BO3StackListTracked",tracked)
    return true
end
M.adopt=function(environment,name,into)
    local shadow=type(environment)=="table" and rawget(environment,"DataSources") or nil
    local source=type(shadow)=="table" and rawget(shadow,name) or nil
    local box=type(source)=="table" and rawget(source,"bo3stackItems") or nil
    if type(box)~="table" or type(box.items)~="function" then return false end
    local list=M.donors[into] or {}
    M.donors[into]=list
    box.source=name
    table.insert(list,box)
    return true
end
local terminal={"RestartGame","QuitGame_MP","QuitGame","SaveAndQuitGame","RestartMission","RestartFromCheckpoint","EndTrainingSim"}
local function ending(row)
    local action=type(row)=="table" and type(row.models)=="table" and row.models.action or nil
    if action==nil then return false end
    for _,name in ipairs(terminal) do
        if action==rawget(_G,name) then return true end
    end
    return false
end
local function key(row)
    local text=type(row)=="table" and type(row.models)=="table" and row.models.displayText or nil
    if type(text)~="string" then return nil end
    -- Rows name their text by localization key; different keys can show the
    -- same words (MENU_RESUME_GAME_CAPS, MENU_RESUMEGAME), so compare what is shown.
    local engine=rawget(_G,"Engine")
    local localize=type(engine)=="table" and engine.Localize or nil
    if type(localize)=="function" then
        local ok,shown=pcall(localize,text)
        if ok and type(shown)=="string" and shown~="" then text=shown end
    end
    local plain=string.gsub(text,"%^[%w]","")
    plain=string.gsub(plain,"%s+","")
    return string.upper(plain)
end
-- The winner's rows in order, then each donor's rows whose text it does not
-- show yet, ahead of its first restart/end/quit row.
combine=function(own,donors)
    return function(...)
        local rows=own(...)
        if type(rows)~="table" then return rows end
        local seen,at={},#rows+1
        for index,row in ipairs(rows) do
            local text=key(row)
            if text then seen[text]=true end
            if at>#rows and ending(row) then at=index end
        end
        for _,donor in ipairs(donors) do
            local ok,extra=pcall(donor.items,...)
            if ok and type(extra)=="table" then
                for _,row in ipairs(extra) do
                    local text=key(row)
                    if text and not seen[text] and not ending(row) then
                        seen[text]=true
                        table.insert(rows,at,row)
                        at=at+1
                    end
                end
            end
        end
        return rows
    end
end
M.merge=function(into)
    local sources=rawget(_G,"DataSources")
    local target=type(sources)=="table" and rawget(sources,into) or nil
    local box=type(target)=="table" and rawget(target,"bo3stackItems") or nil
    local donors=M.donors[into]
    if type(box)~="table" or type(box.items)~="function" or type(donors)~="table" or #donors==0 then return false end
    if rawget(target,"bo3stackMerged") then return true end
    rawset(target,"bo3stackMerged",true)
    M.mirrored=nil
    local own=box.items
    box.items=combine(own,donors)
    -- A donor's list can also be public under its own name: restored for a
    -- menu of the donor's that the winning version does not define (AAE's
    -- pause menu shows StartMenuGameOptionsELMG while Spiritual Invasion's
    -- version wins). That list shows the winner's rows too. Both combine the
    -- original item functions, so neither calls back into the other.
    for _,donor in ipairs(donors) do
        local public=type(donor.source)=="string" and rawget(sources,donor.source) or nil
        local other=type(public)=="table" and rawget(public,"bo3stackItems") or nil
        if type(other)=="table" and other~=box and type(other.items)=="function" and
           not rawget(public,"bo3stackMerged") then
            rawset(public,"bo3stackMerged",true)
            other.items=combine(other.items,{{items=own}})
            M.mirrored=(M.mirrored or 0)+1
        end
    end
    return true
end
)lua";
// A donor module's private run: reads fall through to the live globals;
// CoD and DataSources assignments stay in the environment.
inline constexpr std::string_view donor_environment_source=R"lua(
local e=setmetatable({}, {__index=_G})
e._G=e
e.CoD=setmetatable({}, {__index=CoD})
e.DataSources=setmetatable({}, {__index=DataSources})
rawset(_G,"BO3StackListDonorEnvironment",e)
)lua";

// Installed once per Lua VM. A.base(name) puts the pass-through base under a
// stock source; A.link(stock, replacement) runs other providers' extensions
// of the stock source on the replacement's list. Both mark the source tables
// (bo3stackBase, bo3stackAlias), also when they decline, so each runs once.
inline constexpr std::string_view runtime_source=R"lua(
local A=rawget(_G,"BO3StackDataSourceAlias")
if type(A)=="table" then return end
A={}
rawset(_G,"BO3StackDataSourceAlias",A)
A.base=function(name)
    local sources=rawget(_G,"DataSources")
    local source=type(sources)=="table" and rawget(sources,name) or nil
    if type(source)~="table" or rawget(source,"bo3stackBase")~=nil then return false end
    local base=rawget(source,"prepare")
    if type(base)~="function" then rawset(source,"bo3stackBase",false) return false end
    local proxy=function(controller,list,filter)
        local inner=rawget(source,"bo3stackInner")
        if inner==nil then return base(controller,list,filter) end
        -- Once per chain: a nested prepare of the stock source is stock.
        rawset(source,"bo3stackInner",nil)
        rawset(source,"bo3stackRan",true)
        return inner(controller,list,filter)
    end
    rawset(source,"bo3stackBase",base)
    rawset(source,"bo3stackProxy",proxy)
    rawset(source,"prepare",proxy)
    return true
end
A.link=function(stock,name)
    local sources=rawget(_G,"DataSources")
    if type(sources)~="table" then return false end
    local source,target=rawget(sources,stock),rawget(sources,name)
    if type(source)~="table" or type(target)~="table" or rawget(target,"bo3stackAlias")~=nil then return false end
    local own=rawget(target,"prepare")
    if type(rawget(source,"bo3stackBase"))~="function" or type(own)~="function" then
        rawset(target,"bo3stackAlias",false)
        return false
    end
    rawset(target,"bo3stackAlias",stock)
    rawset(target,"prepare",function(controller,list,filter)
        local chain=source.prepare
        -- Nothing extends the stock source, or this is a nested prepare.
        if chain==rawget(source,"bo3stackProxy") or rawget(source,"bo3stackInner")~=nil then
            return own(controller,list,filter)
        end
        rawset(source,"bo3stackInner",own)
        rawset(source,"bo3stackRan",nil)
        local ok,failure=pcall(chain,controller,list,filter)
        local ran=rawget(source,"bo3stackRan")
        rawset(source,"bo3stackInner",nil)
        rawset(source,"bo3stackRan",nil)
        if ok and ran then return end
        if not rawget(target,"bo3stackFailed") then
            rawset(target,"bo3stackFailed",ok and "the stock source's extensions replaced its list" or tostring(failure))
        end
        return own(controller,list,filter)
    end)
    return true
end
)lua";
}
