#pragma once
#include "asset_priority.hpp"
#include <cstdint>
#include <cstring>
#include <span>

namespace map_entry {
inline uint32_t word(std::span<const unsigned char> bytes,size_t offset) {
    uint32_t value{};if(offset<=bytes.size() && bytes.size()-offset>=4)memcpy(&value,bytes.data()+offset,4);return value;
}
inline bool header(std::span<const unsigned char> bytes) {
    constexpr unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};
    return bytes.size()>=72 && !memcmp(bytes.data(),magic,8);
}
// A compiler-generated empty file has no code, exports, imports, strings,
// includes or animation references. Do not confuse it with a no-op main(),
// an intentionally disabled system function, or an engine default asset.
inline bool empty(std::span<const unsigned char> bytes,std::string_view name) {
    if(!header(bytes) || bytes.size()!=73+name.size() || word(bytes,8) || word(bytes,48) ||
       word(bytes,52)!=72 || word(bytes,56) || word(bytes,60) || word(bytes,64) || word(bytes,68)!=0x20000)return false;
    for(size_t at=12;at<=44;at+=4)if(word(bytes,at)!=bytes.size())return false;
    return !memcmp(bytes.data()+72,name.data(),name.size()) && bytes.back()==0;
}
inline bool executable(std::span<const unsigned char> bytes) {
    return header(bytes) && word(bytes,48)>0 && (word(bytes,56)>>16)>0;
}
// Zombie framework scripts share globals, field layouts and initialization
// state.  They are a scope rather than independent menu assets.  Keep this
// classification structural: it follows the engine namespace and file type,
// never a workshop id or a known mod's filename.
inline bool shared_script(std::string_view name) {
    return name.starts_with("scripts/zm/") &&
        (name.ends_with(".gsc") || name.ends_with(".csc"));
}
// A selected map provider owns only the shared zombie scripts it actually
// supplied.  This keeps the rule independent of workshop IDs and allows
// unrelated UI/menu scripts to continue following the normal stack order.
inline bool provider_scope(std::string_view name,std::string_view provider,
                           std::string_view candidate) {
    return !provider.empty() && candidate==provider && shared_script(name);
}
inline bool matching_map(std::string_view selected,std::string_view zone,std::string_view name) {
    if(!selected.starts_with("zm_") || selected=="zm_mod" || selected=="zm_common" ||
       selected=="zm_frontend" || selected.find('/')!=selected.npos || selected.find('\\')!=selected.npos ||
       asset_priority::base_zone(zone)!=selected)return false;
    const auto stem="scripts/zm/"+std::string(selected);
    return name==stem+".gsc" || name==stem+".csc";
}
}
