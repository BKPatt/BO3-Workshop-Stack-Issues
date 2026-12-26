#pragma once
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// A provider's module can be built against a stock module's shared tables:
// T6MOD's ui_mp/t6/hud/migration (its loading screen) fills CoD.Loading,
// which stock ui_mp/t6/hud/loading creates. When another provider's
// replacement of that stock module wins (AAE's loading.lua defines only its
// menu) the table is missing and the consumer fails while loading.
//
// The same holds between providers: AAE's hud.lua builds CoD.AAEPowerUps
// from AAE's own hudpowerupszombie, which another provider's version displaced.
//
// After such a dependency loads for a consumer of another provider, the CoD
// entries the consumer reads that are still nil are taken from the version
// it was built against (its provider's own copy, else stock), run in a
// private environment: its CoD, DataSources and
// LUI.createMenu writes stay private, and only the missing entries are
// published. Nothing public is replaced and the winning module still runs as
// normal. No mod IDs.
namespace lua_stock_tables {
// Returns the consumer's CoD keys to supply, or nothing when not applicable.
// Only entries the stock module itself assigns at top level qualify.
inline std::optional<std::vector<std::string>> wanted(const std::string& consumer_provider,const std::string& linked_provider,
    const std::set<std::string>& stock_defines,const std::set<std::string>& consumer_reads,const std::set<std::string>& public_nil) {
    if(consumer_provider.empty() || linked_provider.empty() || linked_provider==consumer_provider)return {};
    std::vector<std::string> keys;
    for(const auto& key:consumer_reads)if(public_nil.contains(key) && stock_defines.contains(key))keys.push_back(key);
    if(keys.empty())return {};
    return keys;
}
inline constexpr std::string_view environment_source=R"lua(
local s=BO3StackStockTablesRequest
assert(type(s)=="table" and type(CoD)=="table" and type(LUI)=="table")
local e=setmetatable({}, {__index=_G})
e._G=e
e.CoD=setmetatable({}, {__index=CoD})
if type(DataSources)=="table" then e.DataSources=setmetatable({}, {__index=DataSources}) end
local menus=setmetatable({}, {__index=type(LUI.createMenu)=="table" and LUI.createMenu or nil})
e.LUI=setmetatable({createMenu=menus}, {__index=LUI})
s.environment=e
)lua";
inline constexpr std::string_view publish_source=R"lua(
local s=BO3StackStockTablesRequest
local published=0
for _, key in ipairs(s.keys) do
    local value=rawget(s.environment.CoD,key)
    if value~=nil and rawget(CoD,key)==nil then rawset(CoD,key,value); published=published+1 end
end
s.published=published
)lua";
}
