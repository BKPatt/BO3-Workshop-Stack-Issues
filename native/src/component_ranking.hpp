#pragma once
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include "stack_logic.hpp"

// Per-component load order. Each component group can rank the selected mods
// independently (e.g. weapons from mod B first, then A, then C); mods a group
// does not name follow in the numbered stack order. The result is a strict
// total order per asset type, so the engine's sequential comparisons, stash
// sorting and unload promotion stay consistent.
//
// Ranking never removes a mod's assets: uniquely named assets from every mod
// always load, BG_CACHE precache lists are merged, and same-named scripts are
// composed (lower-ranked mods' added statements, functions and includes are
// kept). A ranking only decides which version of a same-named asset is active.
namespace component_ranking {
struct Descriptor {std::string_view key,label,description;};
inline constexpr std::array descriptors{
    Descriptor{"characters","Characters","Character and player-character definitions."},
    Descriptor{"weapons","Weapons","Weapons, attachments and camos (their models, sounds and scripts are separate groups)."},
    Descriptor{"models","Models","Models and meshes shared by characters, weapons and scenery."},
    Descriptor{"animations","Animations","Animation clips, selectors, mappings and state machines."},
    Descriptor{"materials","Materials","Materials, shader sets and techniques."},
    Descriptor{"textures","Textures","Images, texture lists and texture combinations."},
    Descriptor{"audio","Audio","Sound banks and sound tables. Banks from every mod stay loaded; this picks which alias wins."},
    Descriptor{"effects","Effects","Particles, impacts, tracers, beams and shellshock."},
    Descriptor{"interface","UI assets","Fonts, icons, frontend images and media."},
    Descriptor{"localization","Text","Localized text entries."},
    Descriptor{"scripts","Scripts","Same-named GSC/CSC scripts are composed: lower-ranked mods' additions are kept."},
    Descriptor{"rawfiles","Lua and raw files","Lua menus and raw files. Required Lua modules of other mods are kept."},
    Descriptor{"data","Tables","String/structured tables, medals and objectives."},
    Descriptor{"world","World","Map entities, lighting, navigation and barriers."},
    Descriptor{"vehicles","Vehicles","Vehicle definitions and their sound definitions."},
    Descriptor{"ai","AI","AI types, behavior trees and state machines."},
    Descriptor{"physics","Physics","Physics, destruction, penetration, damage and aim tables."},
    Descriptor{"customization","Customization","Customization definitions and color tables."},
    Descriptor{"camera","Cameras","Camera animations and controller rumble."}
};
inline std::optional<size_t> group_index(std::string_view key) {
    for(size_t i=0;i<descriptors.size();++i)if(descriptors[i].key==key)return i;
    return std::nullopt;
}
// Native resource categories, not guesses about an asset's purpose.
inline std::string_view category(int type) {
    switch(type) {
    case 43: case 45: return "characters";
    case 23: case 31: case 32: case 33: case 89: return "weapons";
    case 4: case 5: case 46: return "models";
    case 3: case 75: case 76: case 77: case 81: return "animations";
    case 6: case 7: case 8: return "materials";
    case 9: case 53: case 86: return "textures";
    case 10: case 11: case 28: case 30: case 37: case 42: case 61: case 62: case 64: return "audio";
    case 18: case 29: case 38: case 39: case 40: case 41: case 58: case 59: case 60:
    case 63: case 66: case 83: case 87: case 100: case 101: return "effects";
    case 20: case 21: case 27: case 35: case 80: case 99: return "interface";
    case 22: return "localization";
    case 54: case 69: case 70: return "scripts";
    case 47: return "rawfiles";
    case 48: case 49: case 50: case 51: case 55: case 88: case 92: case 93: case 94: case 95: return "data";
    case 12: case 13: case 14: case 15: case 16: case 17: case 57: case 65: case 82: case 90: case 91: case 97: case 98: return "world";
    case 56: case 67: return "vehicles";
    case 44: case 78: case 79: return "ai";
    case 0: case 1: case 2: case 52: case 72: case 73: case 74: return "physics";
    case 34: case 36: return "customization";
    case 71: case 84: return "camera";
    default: return {}; // Includes BG_CACHE: every provider's requests survive.
    }
}
using Ranking=std::vector<std::string>;
struct Config {
    std::map<std::string,Ranking,std::less<>> groups;
    bool operator==(const Config&) const=default;
    bool empty() const {return groups.empty();}
};
inline constexpr size_t max_encoded=64*1024;

// Wire/preset format: "v2;<group>,<id>+<id>+...;..." in descriptor order.
// "v1;c,<group>,<id>" (one winner) and its asset rows are still accepted;
// asset rows are ignored because ranking is per group.
inline std::string encode(const Config& config) {
    std::string out="v2";
    for(const auto& descriptor:descriptors) {
        const auto found=config.groups.find(descriptor.key);
        if(found==config.groups.end() || found->second.empty())continue;
        out+=";";out+=descriptor.key;out+=",";
        for(size_t i=0;i<found->second.size();++i){if(i)out+="+";out+=found->second[i];}
    }
    return out;
}
inline std::optional<Config> decode(std::string_view text) {
    if(text.empty())return Config{};
    if(text.size()>max_encoded)return std::nullopt;
    const auto version=text.substr(0,text.find(';'));
    if(version!="v1" && version!="v2")return std::nullopt;
    Config result;
    size_t at=version.size();
    while(at<text.size()) {
        if(text[at]!=';')return std::nullopt;
        ++at;
        const auto end=std::min(text.find(';',at),text.size());
        auto row=text.substr(at,end-at);at=end;
        if(version=="v1") {
            if(row.starts_with("a,"))continue; // Individual asset rules are not used.
            if(!row.starts_with("c,"))return std::nullopt;
            row.remove_prefix(2);
        }
        const auto comma=row.find(',');
        if(comma==row.npos)return std::nullopt;
        const auto group=row.substr(0,comma);
        if(!group_index(group) || result.groups.contains(group))return std::nullopt;
        Ranking ranking;
        auto ids=row.substr(comma+1);
        while(true) {
            const auto plus=ids.find('+');
            const auto id=ids.substr(0,plus);
            if(!stack_logic::valid_id(id) || std::find(ranking.begin(),ranking.end(),id)!=ranking.end())return std::nullopt;
            ranking.emplace_back(id);
            if(plus==ids.npos)break;
            ids.remove_prefix(plus+1);
        }
        result.groups.emplace(std::string(group),std::move(ranking));
    }
    return result;
}
// Keep only selected providers, in their ranked order. Empty rankings and
// rankings equal to the plain stack order (a no-op) are dropped.
inline Config prune(Config config,const std::vector<std::string>& stack) {
    for(auto it=config.groups.begin();it!=config.groups.end();) {
        auto& ranking=it->second;
        std::erase_if(ranking,[&](const auto& id){return std::find(stack.begin(),stack.end(),id)==stack.end();});
        // A ranking that repeats the start of the stack order changes nothing.
        const bool plain=ranking.size()<=stack.size() && std::equal(ranking.begin(),ranking.end(),stack.begin());
        if(ranking.empty() || plain)it=config.groups.erase(it);else ++it;
    }
    return config;
}
// Lower key wins. Ranked providers first, in ranked order; the rest follow in
// the numbered stack order.
inline std::pair<size_t,size_t> key(const Config& config,int type,std::string_view provider,size_t position) {
    const auto group=category(type);
    if(!group.empty())if(const auto found=config.groups.find(group);found!=config.groups.end()) {
        const auto& ranking=found->second;
        const auto index=std::find(ranking.begin(),ranking.end(),provider);
        if(index!=ranking.end())return {size_t(index-ranking.begin()),position};
        return {ranking.size(),position};
    }
    return {0,position};
}
inline bool incoming_wins(const Config& config,int type,std::string_view incoming,size_t incoming_position,
    std::string_view active,size_t active_position) {
    return key(config,type,incoming,incoming_position)<key(config,type,active,active_position);
}
}
