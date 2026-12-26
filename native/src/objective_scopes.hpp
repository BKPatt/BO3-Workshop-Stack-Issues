#pragma once
#include "lua_require_dependencies.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// BO3 publishes every new waypoint objective to one shared UI model. Each HUD
// that draws waypoints subscribes to it and resolves the objective with
// Engine.GetObjectiveName, so with several mods loaded every objective handler
// also receives the other mods' objectives. A handler written for its own
// objective set then fails on a foreign one (T6MOD's HUD on Cold War Health
// Bar's health-bar objectives), and each failed update leaks a waypoint widget.
//
// Each mod declares its objectives in gamedata/tables/common/objectives.json.
// When another selected mod defines objectives that are neither stock nor in
// this mod's own table, and that mod has its own active objective handler,
// this mod's objective-handling modules run in an environment whose
// Engine.GetObjectiveName returns nil for those names. Both the stock handler
// pattern and the inspected mods treat a nil name as "not my objective".
// Nothing else in the environment differs from _G.
namespace objective_scopes {
inline constexpr std::string_view table_name="gamedata/tables/common/objectives.json";
inline constexpr std::string_view handler_marker="GetObjectiveName";
inline constexpr size_t maximum_tokens=65536,maximum_hidden=4096,maximum_token=256;

// Every string literal in a JSON document (keys and values). A superset of the
// defined objective ids is safe: an extra token only hides less.
inline std::set<std::string> json_tokens(std::string_view text) {
    std::set<std::string> tokens;
    for(size_t at=0;at<text.size() && tokens.size()<maximum_tokens;++at) {
        if(text[at]!='"')continue;
        std::string token;bool closed=false;
        for(++at;at<text.size();++at) {
            const auto c=text[at];
            if(c=='"'){closed=true;break;}
            if(c=='\\' && at+1<text.size()){token.push_back(text[++at]);continue;}
            token.push_back(c);
        }
        if(closed && !token.empty() && token.size()<=maximum_token)tokens.insert(std::move(token));
    }
    return tokens;
}

inline bool handler(std::string_view bytes) {return bytes.find(handler_marker)!=bytes.npos;}

struct Plan {
    std::string provider,path,digest,environment_key,loaded_key;
    std::shared_ptr<const std::string> bytes;
    std::vector<std::string> hidden;
};

class Storage {
    struct Module {std::string digest;std::shared_ptr<const std::string> bytes;};
    std::mutex mutex_;
    std::map<std::string,std::set<std::string>> tables_;       // provider -> table tokens
    std::optional<std::set<std::string>> stock_;
    std::map<std::pair<std::string,std::string>,Module> handlers_; // (provider, module) -> handler source
    std::map<std::string,std::string> active_;                  // module -> active digest
public:
    // Stack changes reload every provider zone. Stock tables are linked before
    // Workshop Stack starts and are kept.
    void clear_providers(){std::lock_guard lock(mutex_);tables_.clear();handlers_.clear();active_.clear();}
    void capture_table(std::string_view provider,std::set<std::string> tokens) {
        std::lock_guard lock(mutex_);
        if(provider.empty()) {
            if(!stock_)stock_.emplace();
            stock_->insert(tokens.begin(),tokens.end());
        } else if(tables_.size()<1024)tables_[std::string(provider)]=std::move(tokens);
    }
    bool stock_known(){std::lock_guard lock(mutex_);return stock_.has_value();}
    void capture_module(std::string_view provider,std::string_view name,std::string_view bytes,bool active=false) {
        if((!active && provider.empty()) || !name.ends_with(".lua") || bytes.empty() || bytes.size()>4*1024*1024)return;
        const auto path=lua_require_dependencies::module_name(name);
        if(!path || !path->starts_with("ui/"))return;
        const auto digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()));
        std::lock_guard lock(mutex_);
        if(active){if(active_.size()<65536 || active_.contains(*path))active_[*path]=digest;return;}
        const auto key=std::pair(std::string(provider),*path);
        handlers_.erase(key);
        if(!handler(bytes) || handlers_.size()>=4096)return;
        handlers_[key]={digest,std::make_shared<const std::string>(bytes)};
    }
    // Whether any provider's copy of this module resolves objectives.
    bool handled(std::string_view name) {
        std::lock_guard lock(mutex_);
        for(const auto& [key,_]:handlers_)if(key.second==name)return true;
        return false;
    }
    std::optional<Plan> plan(std::string_view name,const std::vector<std::string>& order,std::string* reason=nullptr) {
        const auto fail=[&](const char* why)->std::optional<Plan>{if(reason)*reason=why;return {};};
        std::lock_guard lock(mutex_);
        const auto current=active_.find(std::string(name));
        if(current==active_.end())return fail("module is not active");
        if(!stock_)return fail("stock objectives are unknown");
        // The active module must be exactly one selected provider's handler.
        const Module* owned{};std::string owner;
        for(const auto& provider:order) {
            const auto it=handlers_.find({provider,std::string(name)});
            if(it==handlers_.end() || it->second.digest!=current->second)continue;
            if(owned)return fail("several selected mods ship the active copy");
            owned=&it->second;owner=provider;
        }
        if(!owned)return fail("no selected mod ships the active copy");
        const auto own=tables_.find(owner);
        const auto active_handler=[&](const std::string& provider) {
            for(const auto& [key,module]:handlers_) {
                if(key.first!=provider)continue;
                const auto active=active_.find(key.second);
                if(active!=active_.end() && active->second==module.digest)return true;
            }
            return false;
        };
        std::set<std::string> hidden;
        for(const auto& provider:order) {
            if(provider==owner)continue;
            const auto table=tables_.find(provider);
            // Objectives of a mod without its own active handler stay shared:
            // whichever HUD is loaded remains responsible for drawing them.
            if(table==tables_.end() || !active_handler(provider))continue;
            for(const auto& token:table->second)
                if(!stock_->contains(token) && (own==tables_.end() || !own->second.contains(token)))hidden.insert(token);
        }
        if(hidden.empty())return fail("no other selected mod with an active handler declares its own objectives");
        if(hidden.size()>maximum_hidden)return fail("too many objectives to hide");
        Plan result{owner,std::string(name),{},{},{},owned->bytes,{hidden.begin(),hidden.end()}};
        std::string identity=owner+":"+std::string(name)+":"+current->second;
        for(const auto& token:result.hidden)identity+="\n"+token;
        result.digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
        // Both keys stay below the native 95-character lookup bound.
        result.environment_key="BO3StackObjectiveScope_"+result.digest;
        result.loaded_key="BO3StackObjectiveLoaded_"+result.digest;
        return result;
    }
};

inline std::string quote(std::string_view text) {
    std::string out="\"";
    for(const unsigned char c:text) {
        if(c=='\\' || c=='"'){out+='\\';out+=static_cast<char>(c);}
        else if(c<32 || c>126){char buffer[8];snprintf(buffer,sizeof(buffer),"\\%03u",c);out+=buffer;}
        else out+=static_cast<char>(c);
    }
    return out+"\"";
}
inline std::string request_source(const Plan& plan) {
    std::string source="rawset(_G,'BO3StackObjectiveScopeRequest',{key="+quote(plan.environment_key)+",hidden={";
    for(const auto& token:plan.hidden)source+=quote(token)+",";
    return source+"}})";
}
inline constexpr std::string_view environment_source=R"lua(
local request = rawget(_G, "BO3StackObjectiveScopeRequest")
rawset(_G, "BO3StackObjectiveScopeRequest", nil)
assert(type(request) == "table" and type(request.key) == "string" and type(request.hidden) == "table", "Invalid objective scope request")
assert(type(Engine) == "table" and type(Engine.GetObjectiveName) == "function", "Engine.GetObjectiveName is unavailable")
local hidden = {}
for _, name in ipairs(request.hidden) do hidden[name] = true end
-- Reads and writes other than GetObjectiveName reach the real Engine table.
local engine = setmetatable({}, {
    __index = function(_, key) return rawget(_G, "Engine")[key] end,
    __newindex = function(_, key, value) rawget(_G, "Engine")[key] = value end})
rawset(engine, "GetObjectiveName", function(...)
    local name = rawget(_G, "Engine").GetObjectiveName(...)
    if name ~= nil and hidden[name] then return nil end
    return name
end)
rawset(_G, request.key, setmetatable({Engine = engine}, {__index = _G, __newindex = _G}))
)lua";
inline std::string loaded_source(const Plan& plan,std::string_view module) {
    return "rawset(_G,"+quote(plan.loaded_key)+",true)\nlocal p=rawget(_G,'package')\nif type(p)=='table' and type(p.loaded)=='table' and p.loaded["+
        quote(module)+"]==nil then p.loaded["+quote(module)+"]=true end";
}
}
