#pragma once
#include <algorithm>
#include <cstddef>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "stack_logic.hpp"

namespace stack_logic {
// BO3 refuses every mod package while it has no mod active: "Could not find
// zone 'en_zm_mod'" is a fatal error, raised before the package's path is
// looked up, so Workshop Stack cannot route it to its provider. BO3 always has
// a mod active when it asks for a mod package itself. An applied stack can be
// waiting for its settings mod, though: after the stock unload, the lobby can
// drop the second LoadMod and enter the Zombies lobby with no mod (GitHub #46).
// Until a mod is active, plan BO3's own packages only.
template<class Mod>
std::vector<Mod> loadable_selection(std::vector<Mod> selected,std::string_view active_mod) {
    if(active_mod.empty())selected.clear();
    return selected;
}

struct ZoneInfo {
    const char* name;
    int alloc_flags, free_flags, alloc_slot, free_slot;
    const void* buffer;
    size_t buffer_size;
};
static_assert(sizeof(ZoneInfo)==0x28);

inline constexpr int stock_levelcommon_alloc_flags=0x8000;
inline constexpr int companion_zone_alloc_flags=0x8040;

inline bool needs_zm_levelcommon(std::string_view map_base) {
    for(const std::string_view classic:{
        "zm_prototype","zm_asylum","zm_sumpf","zm_giant","zm_coast",
        "zm_nuked","zm_die","zm_pentagon","zm_prison","zm_buried"})
        if(map_base==classic)return true;
    return false;
}

inline bool is_zombies_map_zone(std::string_view clean_name) {
    return clean_name.starts_with("zm_") && !routable_mod_zone(clean_name) &&
        clean_name!="zm_common" && clean_name!="zm_levelcommon";
}

// Package-name pointers must survive growth of the plan, including short names
// stored inside std::string itself. Deque preserves each string's address.
class ZonePlan {
    std::deque<std::string> names;
    void append(ZoneInfo zone,std::string name) {
        names.push_back(std::move(name));
        zone.name=names.back().c_str();
        zones.push_back(zone);
    }
public:
    std::vector<ZoneInfo> zones;
    template<class Mod,class HasZone,class Id>
    ZonePlan(std::span<const ZoneInfo> requested,const std::vector<Mod>& selected,HasZone has_zone,Id id)
        : ZonePlan(requested,selected,has_zone,id,[](const char*){return false;}) {}

    template<class Mod,class HasZone,class Id,class HasStockZone>
    ZonePlan(std::span<const ZoneInfo> requested,const std::vector<Mod>& selected,HasZone has_zone,Id id,HasStockZone has_stock_zone)
        : ZonePlan(requested,selected,has_zone,id,has_stock_zone,[](const Mod&){return std::vector<std::string>{};}) {}

    template<class Mod,class HasZone,class Id,class HasStockZone,class ExtraCompanions>
    ZonePlan(std::span<const ZoneInfo> requested,const std::vector<Mod>& selected,HasZone has_zone,Id id,
        HasStockZone has_stock_zone,ExtraCompanions extra_companions) {
        zones.reserve(requested.size());
        bool zombies_map_load=false;
        std::string_view zombies_map_base;
        int level_alloc_slot=0;
        for(auto original:requested) {
            if(!original.name && original.alloc_flags==0x40 &&
               std::any_of(selected.begin(),selected.end(),[&](const auto& m){return has_zone(m,"core_mod");}))
                original.name="core_mod";
            if((original.free_flags&0x800)!=0 && (!original.name || !mod_zone(original.name)))
                original.free_flags|=0x8000;
            if(!zombies_map_load && original.name && (original.alloc_flags&0x800)!=0) {
                const auto map_clean=strip_language_and_patch(original.name);
                if(is_zombies_map_zone(map_clean)) {
                    zombies_map_load=true;
                    zombies_map_base=map_clean;
                    level_alloc_slot=original.alloc_slot;
                }
            }
            zones.push_back(original);
            if(!original.name || !mod_zone(original.name))continue;
            bool first=true;
            for(const auto& mod:selected) {
                if(!has_zone(mod,original.name))continue;
                if(first){first=false;continue;}
                auto extra=original;
                extra.free_flags=0;extra.free_slot=0;
                append(extra,"mm"+std::string(id(mod))+"_"+original.name);
            }
        }
        const auto contains=[&](std::string_view name) {
            return std::any_of(zones.begin(),zones.end(),[&](const auto& z){return z.name && name==z.name;});
        };
        const auto contains_clean=[&](std::string_view clean) {
            return std::any_of(zones.begin(),zones.end(),
                [&](const auto& z){return z.name && strip_language_and_patch(z.name)==clean;});
        };
        const auto restore_mode=[&](const char* common,const char* mode_zone,int alloc_mask,int unload_mask) {
            if(contains(mode_zone) || !contains(common))return;
            bool first=true;
            for(const auto& mod:selected) {
                if(!has_zone(mod,mode_zone))continue;
                append(ZoneInfo{nullptr,alloc_mask,first?unload_mask:0,0,0,nullptr,0},
                    first?std::string(mode_zone):"mm"+std::string(id(mod))+"_"+mode_zone);
                first=false;
            }
        };
        restore_mode("core_common","core_mod",0x40,0);
        // BO3 consults only the last selected mod and omits the mode mod zone
        // when that provider has no package for the active mode. Restore the
        // observed Com_LoadModeCommon record (alloc=0x100, free=0x80).
        restore_mode("zm_common","zm_mod",0x100,0x80);
        restore_mode("mp_common","mp_mod",0x100,0x80);
        restore_mode("cp_common","cp_mod",0x100,0x80);

        if(zombies_map_load && !selected.empty()) {
            std::vector<std::pair<std::string,std::string>> scheduled_companions;
            bool any_companion_pool=false;
            for(const auto& mod:selected) {
                const std::string provider(id(mod));
                std::vector<std::string> mod_companions;
                for(const char* cz:standard_companion_zones) {
                    if(has_zone(mod,cz))mod_companions.emplace_back(cz);
                }
                for(const auto& extra_cz:extra_companions(mod)) {
                    if(!companion_zone(extra_cz))continue;
                    if(std::find(mod_companions.begin(),mod_companions.end(),extra_cz)!=mod_companions.end())continue;
                    if(has_zone(mod,extra_cz.c_str()))mod_companions.push_back(extra_cz);
                }
                for(auto& cz:mod_companions) {
                    if(companion_pool_zone(cz))any_companion_pool=true;
                    scheduled_companions.emplace_back(provider,std::move(cz));
                }
            }
            if(any_companion_pool && needs_zm_levelcommon(zombies_map_base) &&
               !contains_clean("zm_levelcommon") && has_stock_zone("zm_levelcommon")) {
                append(ZoneInfo{nullptr,stock_levelcommon_alloc_flags,0,level_alloc_slot,0,nullptr,0},"zm_levelcommon");
            }
            for(const auto& [provider,cz]:scheduled_companions) {
                const auto aliased="mm"+provider+"_"+cz;
                if(!contains(aliased)) {
                    append(ZoneInfo{nullptr,companion_zone_alloc_flags,0,level_alloc_slot,0,nullptr,0},aliased);
                }
            }
        }
    }
    // A copy would retain pointers into the source plan's name storage.
    ZonePlan(const ZonePlan&)=delete;
    ZonePlan& operator=(const ZonePlan&)=delete;
};
}
