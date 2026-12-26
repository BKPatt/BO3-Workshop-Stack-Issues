#pragma once
#include "lua_require_dependencies.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Several UI mods ship the same public module as a small patch wrapper: its
// straight-line require prefix loads the module's untouched original sibling
// ("<module>og" or "<module>_og"; T6MOD and Girls' Frontline name theirs
// differently) and the body then overrides or adds CoD/LUI/Engine members.
// Another short suffix ("modifyfunctionsund" in the Definitive BO1/BO2
// Character Mods) counts only when the same mod ships that sibling.
// Asset priority keeps only one wrapper, silently discarding the others'
// overrides even though every wrapper targets the same original. When every
// selected version of a module is such a wrapper, run the displaced wrappers
// in priority order before the ordinary require, so the winner still runs last
// and keeps any member both define. Any other module shape is left untouched.
namespace lua_patch_wrappers {
enum class Companion {none,named,shipped};
inline Companion companion(std::string_view path,std::string_view import) {
    if(path.empty() || path.size()>236 || !import.starts_with(path))return Companion::none;
    const auto suffix=import.substr(path.size());
    if(suffix=="og" || suffix=="_og")return Companion::named;
    if(suffix.empty() || suffix.size()>8)return Companion::none;
    for(const char c:suffix)if(!(c>='a' && c<='z') && !(c>='0' && c<='9') && c!='_')return Companion::none;
    return Companion::shipped;
}
// original is set when the wrapper's sibling must be one its own mod ships.
struct Source {std::string provider,digest;std::shared_ptr<const std::string> bytes;bool wrapper{};std::string original;};
struct Step {std::string provider,digest;std::shared_ptr<const std::string> bytes;};
struct Plan {std::string digest;std::vector<Step> steps;};
class Storage {
    std::mutex mutex_;
    std::map<std::pair<std::string,std::string>,Source> sources_;
    std::map<std::string,std::string> active_;
public:
    void clear(){std::lock_guard lock(mutex_);sources_.clear();active_.clear();}
    void capture(std::string_view provider,std::string_view name,std::string_view bytes,bool active=false) {
        if((!active && provider.empty()) || !name.ends_with(".lua") || bytes.empty() || bytes.size()>1024*1024)return;
        const auto path=lua_require_dependencies::module_name(name);
        if(!path || !(path->starts_with("ui/") || path->starts_with("ui_mp/")))return;
        const auto digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()));
        std::lock_guard lock(mutex_);
        if(active){active_[*path]=digest;return;}
        const auto imports=lua_require_dependencies::prefix(bytes);
        bool wrapper{};std::string original;
        if(imports)for(const auto& import:*imports) {
            const auto kind=companion(*path,import);
            if(kind==Companion::named){wrapper=true;original.clear();break;}
            if(kind==Companion::shipped && !wrapper){wrapper=true;original=import;}
        }
        const auto key=std::pair(std::string(provider),*path);
        sources_.erase(key);
        // Bounded, and large enough that a 25-mod stack's UI modules all fit.
        if(sources_.size()>=32768)return;
        sources_[key]={std::string(provider),digest,wrapper?std::make_shared<const std::string>(bytes):nullptr,wrapper,original};
    }
    std::optional<Plan> plan(std::string_view name,const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);
        const auto current=active_.find(std::string(name));if(current==active_.end())return {};
        std::vector<const Source*> selected;
        bool winner_is_wrapper{},winner_is_non_wrapper{};
        for(const auto& provider:order) {
            const auto it=sources_.find({provider,std::string(name)});
            if(it==sources_.end())continue;
            const bool valid_wrapper=it->second.wrapper &&
                (it->second.original.empty() || sources_.contains({provider,it->second.original}));
            if(!valid_wrapper) {
                if(it->second.digest==current->second)winner_is_non_wrapper=true;
                continue;
            }
            selected.push_back(&it->second);
            if(it->second.digest==current->second)winner_is_wrapper=true;
        }
        if(winner_is_wrapper) {
            if(selected.size()<2)return {};
        } else if(winner_is_non_wrapper) {
            if(selected.empty())return {};
        } else {
            return {};
        }
        Plan result;std::string identity=current->second;
        std::vector<std::string> seen{current->second};
        for(auto it=selected.rbegin();it!=selected.rend();++it) {
            const auto& source=**it;
            if(std::find(seen.begin(),seen.end(),source.digest)!=seen.end())continue;
            seen.push_back(source.digest);identity+=source.provider+":"+source.digest;
            result.steps.push_back({source.provider,source.digest,source.bytes});
        }
        if(result.steps.empty())return {};
        result.digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
        return result;
    }
};
}
