#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// ui/uieditor/clientfieldmodels is the engine's UI model registry: each mod
// that ships one declares its clientfield models and creates the plain models
// its own HUD subscribes to (AAE: hudItems.aaeIntroBlack, set later from its
// client scripts). Only the highest-priority copy runs, so another provider's
// HUD subscribes to models that do not exist yet; Engine.GetModel returns nil,
// the subscription is lost, and AAE's intro overlay never fades (black world).
//
// After the linked copy runs, every other selected provider's copy (in load
// order, then stock) runs in a private environment that only fills gaps:
// - models are created when missing; values are set only when still nil;
// - Engine.RegisterClientUIModelField creates the field's model under each
//   controller instead of declaring the field. The client's clientfield
//   declarations stay the linked copy's, and fields its server registered are
//   declared from the server's own definitions (clientfield_ui_models.hpp), so
//   the checksum cannot change;
// - CoD entries and globals it defines are published only where still nil.
// Nothing public is replaced and the linked module runs as normal. No mod IDs.
namespace lua_model_registry {
inline constexpr std::string_view module="ui/uieditor/clientfieldmodels";
struct Copy {std::string provider,digest;};
// The copies to replay: selected providers' in load order, then stock, skipping
// the linked copy and repeated contents.
inline std::vector<Copy> replays(const std::vector<Copy>& selected,const std::optional<Copy>& stock,const std::string& linked_digest) {
    std::vector<Copy> result;
    std::vector<std::string> seen{linked_digest};
    const auto add=[&](const Copy& copy) {
        if(copy.digest.empty())return;
        for(const auto& digest:seen)if(digest==copy.digest)return;
        seen.push_back(copy.digest);
        result.push_back(copy);
    };
    for(const auto& copy:selected)add(copy);
    if(stock)add(*stock);
    return result;
}
inline constexpr std::string_view environment_source=R"lua(
local s=BO3StackModelRegistryRequest
assert(type(s)=="table" and type(Engine)=="table" and type(CoD)=="table")
local created=0
local function controllers()
    local count=4
    if type(Engine.GetMaxControllerCount)=="function" then
        local ok, n=pcall(Engine.GetMaxControllerCount)
        if ok and type(n)=="number" and n>=1 and n<=16 then count=n end
    end
    return count
end
local function create(parent, name)
    if Engine.GetModel(parent, name)==nil then created=created+1 end
    return Engine.CreateModel(parent, name)
end
local engine={}
engine.RegisterClientUIModelField=function(name)
    if type(name)~="string" or name=="" then return end
    for controller=0, controllers()-1 do
        local ok, root=pcall(Engine.GetModelForController, controller)
        if ok and root then create(root, name) end
    end
end
engine.CreateModel=function(parent, name, ...)
    if parent~=nil and type(name)=="string" and Engine.GetModel(parent, name)==nil then created=created+1 end
    return Engine.CreateModel(parent, name, ...)
end
engine.SetModelValue=function(model, ...)
    if model~=nil and Engine.GetModelValue(model)==nil then return Engine.SetModelValue(model, ...) end
end
local e=setmetatable({}, {__index=_G})
e._G=e
e.CoD=setmetatable({}, {__index=CoD})
e.Engine=setmetatable(engine, {__index=Engine})
s.environment=e
s.created=function() return created end
)lua";
inline constexpr std::string_view publish_source=R"lua(
local s=BO3StackModelRegistryRequest
local published=0
for key, value in pairs(s.environment.CoD) do
    if rawget(CoD, key)==nil then rawset(CoD, key, value); published=published+1 end
end
for key, value in pairs(s.environment) do
    if key~="_G" and key~="CoD" and key~="Engine" and rawget(_G, key)==nil then rawset(_G, key, value); published=published+1 end
end
s.published=published
s.models=s.created()
)lua";
}
