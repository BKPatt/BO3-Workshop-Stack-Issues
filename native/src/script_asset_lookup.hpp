#pragma once
#include <cstdint>
#include <string_view>
#include <array>
#include <set>
#include <cstring>

namespace script_asset_lookup {
// The native name hash is seeded with the asset type.
inline uint32_t bucket(std::string_view name,uint32_t kind=54) {
    uint32_t h=kind;
    for(unsigned char c:name) {if(c=='\\')c='/';if(c>='A' && c<='Z')c+=32;h=h*0x1003f+c;}
    return h%0x26400;
}
// Read the active hash chain, never the stash chain. The supplied address
// function accepts only indices backed by native or extension-owned storage.
template<class Read,class Address>
uintptr_t find(std::string_view name,uintptr_t buckets,Read read,Address address,uint32_t wanted=54) {
    if(name.size()>239)return 0;
    uint32_t index{};if(!read(buckets+bucket(name,wanted)*4,&index,4))return 0;
    std::set<uint32_t> seen;
    while(index && seen.size()<4096 && seen.insert(index).second) {
        const auto entry=address(index);if(!entry)return 0;
        std::array<unsigned char,32> row{};if(!read(entry,row.data(),row.size()))return 0;
        uint32_t kind{},next{};uintptr_t header{};memcpy(&kind,row.data(),4);memcpy(&header,row.data()+8,8);memcpy(&next,row.data()+20,4);
        if(kind==wanted && header) {
            uintptr_t text{};std::array<char,240> actual{};
            if(read(header,&text,8) && text && read(text,actual.data(),name.size()+1) && actual[name.size()]==0 &&
               std::string_view(actual.data(),name.size())==name)return entry;
        }
        index=next;
    }
    return 0;
}
}
