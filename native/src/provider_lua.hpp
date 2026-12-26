#pragma once
#include "build_identity.hpp"
#include "lua_require_dependencies.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Fresh copies of every selected provider's UI Lua modules, plus the digest
// of the version the engine actually linked. Menu composition runs a
// provider's lobby catalog, and any of its modules that a higher-priority
// mod displaced, inside that provider's private Lua environment. This keeps
// each provider's added lobby buttons and the menus behind them working
// without editing either mod and without naming any mod.
namespace provider_lua {
inline constexpr std::string_view menus="ui/t6/lobby/lobbymenus";
inline constexpr std::string_view buttons="ui/t6/lobby/lobbymenubuttons";
inline bool catalog(std::string_view path) {return path==menus || path==buttons;}
inline bool ui(std::string_view path) {return path.starts_with("ui/") || path.starts_with("ui_mp/");}
// Every provider Lua module is tracked: ownership is also needed for identity.
inline bool tracked(std::string_view path) {return !path.empty();}
struct Source {std::string provider,path,digest;std::shared_ptr<const std::string> bytes;};
class Storage {
    std::mutex mutex_;
    std::map<std::pair<std::string,std::string>,Source> sources_;
    std::map<std::string,std::string> active_;
    std::set<std::string> shipped_;
    std::map<std::pair<std::string,std::string>,std::optional<std::string>> private_;
    std::map<std::string,Source> pending_;
    size_t pending_bytes_{};
    size_t bytes_{};
    bool exhausted_{};
    uint64_t generation_{}; // Changes whenever the stored copies may have.
public:
    // Fresh copies are bounded; once full, new copies are refused (and the
    // affected provider simply keeps the engine's ordinary behavior).
    static constexpr size_t limit=128ull*1024*1024;
    static constexpr size_t pending_limit=96ull*1024*1024;
    // Stock copies stay as waiting copies: boot-time stock zones (core_ui)
    // are not loaded again when the next stack's sources are collected.
    void clear() {
        std::lock_guard lock(mutex_);
        ++generation_;
        for(auto& [key,source]:sources_) {
            if(!key.first.empty() || pending_.contains(key.second))continue;
            if(pending_bytes_+source.bytes->size()>pending_limit)continue;
            pending_bytes_+=source.bytes->size();
            pending_[key.second]=std::move(source);
        }
        sources_.clear();active_.clear();shipped_.clear();private_.clear();
        bytes_=0;exhausted_=false;
    }
    // Returns false only when a copy was refused for space.
    bool capture(std::string_view provider,std::string_view name,std::string_view bytes,bool active=false) {
        if(!name.ends_with(".lua") || bytes.empty() || bytes.size()>4*1024*1024)return true;
        const auto path=lua_require_dependencies::module_name(name);
        if(!path || !tracked(*path))return true;
        const auto digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()));
        std::lock_guard lock(mutex_);
        private_.clear();++generation_;
        if(active){active_[*path]=digest;return true;}
        // Stock copies (empty provider) are kept only for modules a selected
        // provider also ships: they are what other providers were built against.
        // Stock zones can load before the mod zones (zm_common before zm_mod),
        // so a stock copy waits until a provider ships the same module.
        if(provider.empty() && !shipped_.contains(*path)) {
            if(const auto old=pending_.find(*path);old!=pending_.end()) {
                if(old->second.digest==digest)return true;
                pending_bytes_-=old->second.bytes->size();pending_.erase(old);
            }
            if(pending_bytes_+bytes.size()<=pending_limit) {
                pending_bytes_+=bytes.size();
                pending_[*path]={std::string(),*path,digest,std::make_shared<const std::string>(bytes)};
            }
            return true;
        }
        if(!provider.empty() && shipped_.insert(*path).second)
            if(const auto stock=pending_.find(*path);stock!=pending_.end()) {
                pending_bytes_-=stock->second.bytes->size();
                const auto key=std::pair(std::string(),*path);
                if(!sources_.contains(key) && bytes_+stock->second.bytes->size()<=limit) {
                    bytes_+=stock->second.bytes->size();
                    sources_[key]=std::move(stock->second);
                }
                pending_.erase(stock);
            }
        const auto key=std::pair(std::string(provider),*path);
        if(const auto old=sources_.find(key);old!=sources_.end()) {
            if(old->second.digest==digest)return true;
            bytes_-=old->second.bytes->size();sources_.erase(old);
        }
        if(bytes_+bytes.size()>limit){exhausted_=true;return false;}
        bytes_+=bytes.size();
        sources_[key]={std::string(provider),*path,digest,std::make_shared<const std::string>(bytes)};
        return true;
    }
    std::optional<Source> get(std::string_view provider,std::string_view path) {
        std::lock_guard lock(mutex_);
        const auto found=sources_.find({std::string(provider),std::string(path)});
        if(found==sources_.end())return {};
        return found->second;
    }
    // The stock copy of a module, including one no selected provider ships.
    std::optional<Source> stock(std::string_view path) {
        std::lock_guard lock(mutex_);
        if(const auto found=sources_.find({std::string(),std::string(path)});found!=sources_.end())return found->second;
        if(const auto found=pending_.find(std::string(path));found!=pending_.end())return found->second;
        return {};
    }
    // Every module a selected provider ships or stock loaded.
    std::set<std::string> modules() {
        std::lock_guard lock(mutex_);
        auto result=shipped_;
        for(const auto& [path,_]:pending_)result.insert(path);
        return result;
    }
    // The provider ships its own version and the engine linked a different one.
    bool displaced(std::string_view provider,std::string_view path) {
        std::lock_guard lock(mutex_);
        const auto found=sources_.find({std::string(provider),std::string(path)});
        if(found==sources_.end())return false;
        const auto active=active_.find(std::string(path));
        return active!=active_.end() && active->second!=found->second.digest;
    }
    // Digest of the version the engine linked.
    std::optional<std::string> linked(std::string_view path) {
        std::lock_guard lock(mutex_);
        const auto active=active_.find(std::string(path));
        if(active==active_.end())return {};
        return active->second;
    }
    // The selected provider whose own version of this module the engine linked.
    std::optional<std::string> active_provider(std::string_view path,const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);
        const auto active=active_.find(std::string(path));
        if(active==active_.end())return {};
        for(const auto& id:order) {
            const auto found=sources_.find({id,std::string(path)});
            if(found!=sources_.end() && found->second.digest==active->second)return id;
        }
        return {};
    }
    struct Provider {std::string id;bool active{},menus{};};
    // Selected providers that ship a lobby catalog, in load order. "active"
    // marks the provider whose catalog the engine linked: its rows are
    // already in the public menus and need no private copy. "menus" marks
    // the provider whose own lobbymenus the engine linked, even when another
    // provider's button catalog won.
    std::vector<Provider> catalog_providers(const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);
        std::vector<Provider> result;
        for(const auto& id:order) {
            bool ships=false,active=true,owner=false;
            for(const auto path:{menus,buttons}) {
                const auto found=sources_.find({id,std::string(path)});
                if(found==sources_.end())continue;
                ships=true;
                const auto linked=active_.find(std::string(path));
                const bool own=linked!=active_.end() && linked->second==found->second.digest;
                if(!own)active=false;
                else if(path==menus)owner=true;
            }
            if(ships)result.push_back({id,active,owner});
        }
        return result;
    }
    // Which selected provider ships these exact bytes (diagnostics only).
    std::optional<std::pair<std::string,std::string>> by_digest(std::string_view digest) {
        std::lock_guard lock(mutex_);
        for(const auto& [key,source]:sources_)if(source.digest==digest)return std::pair(source.provider,source.path);
        for(const auto& [path,linked]:active_)if(linked==digest)return std::pair(std::string("<linked>"),path);
        return {};
    }
    // Provider copies whose bytes contain any of these needles (diagnostics).
    std::vector<std::pair<std::string,std::string>> containing(const std::vector<std::string>& needles) {
        std::lock_guard lock(mutex_);
        std::vector<std::pair<std::string,std::string>> result;
        for(const auto& [key,source]:sources_)
            for(const auto& needle:needles)
                if(!needle.empty() && source.bytes->find(needle)!=std::string::npos){result.emplace_back(source.provider,source.path);break;}
        return result;
    }
    // A module that a provider ships only for its own menus: one of that
    // provider's displaced modules requires it, and none of its linked modules
    // does. Returns that displaced consumer.
    std::optional<std::string> private_to_displaced(std::string_view provider,std::string_view path) {
        std::string dotted(path);
        std::replace(dotted.begin(),dotted.end(),'/','.');
        const auto mentions=[&](const std::string& bytes) {
            std::string lower(bytes);
            for(auto& c:lower)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
            return lower.find(dotted)!=std::string::npos || lower.find(path)!=std::string::npos;
        };
        std::lock_guard lock(mutex_);
        const auto cache_key=std::pair(std::string(provider),std::string(path));
        if(const auto cached=private_.find(cache_key);cached!=private_.end())return cached->second;
        std::optional<std::string> consumer;
        for(const auto& [key,source]:sources_) {
            if(key.first!=provider || key.second==path)continue;
            const auto linked=active_.find(key.second);
            if(linked==active_.end())continue;
            if(!mentions(*source.bytes))continue;
            if(linked->second==source.digest){consumer.reset();break;}
            if(!consumer)consumer=key.second;
        }
        private_[cache_key]=consumer;
        return consumer;
    }
    bool exhausted() {std::lock_guard lock(mutex_);return exhausted_;}
    uint64_t generation() {std::lock_guard lock(mutex_);return generation_;}
};
}
