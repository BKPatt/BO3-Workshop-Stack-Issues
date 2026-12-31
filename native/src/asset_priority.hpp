#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include "stack_logic.hpp"

namespace asset_priority {
enum class Kind : uint8_t {
    standard_mod=0,
    fallback_pool=1,
};
struct Rank {
    size_t position;
    std::string provider;
    Kind kind=Kind::standard_mod;
    bool operator==(const Rank&) const=default;
};
using Table=std::map<std::string,Rank,std::less<>>;
inline std::string_view base_zone(std::string_view name) {
    // The native converter adds language and patch variants to a mod zone.
    return stack_logic::strip_language_and_patch(name);
}
inline const Rank* find(const Table& table,std::string_view zone) {
    const auto found=table.find(base_zone(zone));
    return found==table.end()?nullptr:&found->second;
}
inline bool is_companion_audio_zone(std::string_view zone) {
    const auto base=base_zone(zone);
    if(stack_logic::companion_audio_zone(base))return true;
    constexpr std::string_view suffix="_ritz_mod_audio";
    if(!base.starts_with("mm") || !base.ends_with(suffix))return false;
    return stack_logic::valid_id(base.substr(2,base.size()-2-suffix.size()));
}
// Resolves priority when an 0x8040 companion zone (whose native 2-bit
// zone_priority falls through to 0) participates in an asset comparison:
// - mm<id>_ritz_mod_audio (Kind::standard_mod) outranks every stock zone.
// - mm<id>_ritz_pool_* (Kind::fallback_pool) outranks common/base stock zones
//   (core_common, zm_common, zm_levelcommon, patches) while yielding to the
//   active map zone and to every Kind::standard_mod zone.
// - Two Kind::fallback_pool zones (or two standard zones) return std::nullopt
//   so same-provider load order or cross-provider component_ranking decides.
inline std::optional<int> resolve_companion_priority(
    const Rank* incoming,
    const Rank* active,
    std::string_view incoming_zone,
    std::string_view active_zone,
    std::string_view active_map) {
    if(!incoming && !active)return std::nullopt;
    if(bool(incoming)!=bool(active)) {
        const Rank* mod_rank=incoming?incoming:active;
        const std::string_view mod_zone_name=incoming?incoming_zone:active_zone;
        const std::string_view stock_zone_name=incoming?active_zone:incoming_zone;
        const int mod_wins=incoming?1:0;
        const int stock_wins=incoming?0:1;
        if(mod_rank->kind==Kind::fallback_pool) {
            const auto map_clean=base_zone(active_map);
            if(!map_clean.empty() && !stock_zone_name.empty() && base_zone(stock_zone_name)==map_clean)
                return stock_wins;
            return mod_wins;
        }
        if(is_companion_audio_zone(mod_zone_name))return mod_wins;
        return std::nullopt;
    }
    if(incoming->kind!=active->kind)
        return incoming->kind==Kind::standard_mod?1:0;
    return std::nullopt;
}
template<class Mod,class HasZone,class Id>
Table make_table(const std::vector<Mod>& selected,HasZone has_zone,Id id) {
    Table result;
    for(const auto* zone:{"core_mod","zm_mod","mp_mod","cp_mod"}) {
        bool first=true;
        for(size_t i=0;i<selected.size();++i)if(has_zone(selected[i],zone)) {
            const auto provider=std::string(id(selected[i]));
            result.emplace(first?std::string(zone):"mm"+provider+"_"+zone,Rank{i,provider,Kind::standard_mod});
            first=false;
        }
    }
    for(size_t i=0;i<selected.size();++i) {
        const auto provider=std::string(id(selected[i]));
        if(has_zone(selected[i],"ritz_mod_audio"))
            result.emplace("mm"+provider+"_ritz_mod_audio",Rank{i,provider,Kind::standard_mod});
        for(const char* pool:stack_logic::standard_companion_pool_zones)
            if(has_zone(selected[i],pool))
                result.emplace("mm"+provider+"_"+pool,Rank{i,provider,Kind::fallback_pool});
    }
    return result;
}
}
