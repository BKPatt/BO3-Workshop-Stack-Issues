#pragma once
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <cstdio>
#include <span>
#include <string>

namespace capacity_guard_read {
struct Manifest {
    std::span<const weapon_patch::Edit> edits;
    const weapon_patch::Transaction* transaction;
};

// Full-routine guards may overlap; actual instruction edits may not. Reject a
// collision before either component can publish a different table layout.
inline bool disjoint(std::span<const Manifest> manifests) {
    for(const auto& manifest:manifests)
        if(!manifest.transaction || !weapon_patch::Transaction::valid(manifest.edits))return false;
    for(size_t a=0;a<manifests.size();++a)for(size_t b=a+1;b<manifests.size();++b) {
        const auto first=manifests[a].edits,second=manifests[b].edits;
        size_t i=0,j=0;
        while(i<first.size() && j<second.size()) {
            if(uint64_t{first[i].rva}+first[i].size<=second[j].rva)++i;
            else if(uint64_t{second[j].rva}+second[j].size<=first[i].rva)++j;
            else return false;
        }
    }
    return true;
}
// Describe the first conflict `disjoint` rejects, for the startup log.
inline std::string conflict(std::span<const Manifest> manifests) {
    for(size_t a=0;a<manifests.size();++a)
        if(!manifests[a].transaction || !weapon_patch::Transaction::valid(manifests[a].edits))return "invalid manifest "+std::to_string(a);
    char text[160]{};
    for(size_t a=0;a<manifests.size();++a)for(size_t b=a+1;b<manifests.size();++b) {
        const auto first=manifests[a].edits,second=manifests[b].edits;
        size_t i=0,j=0;
        while(i<first.size() && j<second.size()) {
            if(uint64_t{first[i].rva}+first[i].size<=second[j].rva)++i;
            else if(uint64_t{second[j].rva}+second[j].size<=first[i].rva)++j;
            else {
                std::snprintf(text,sizeof(text),"manifests %zu/%zu overlap at rva %x+%zu and %x+%zu",a,b,
                    first[i].rva,static_cast<size_t>(first[i].size),second[j].rva,static_cast<size_t>(second[j].size));
                return text;
            }
        }
    }
    return {};
}

// Two capacity components can guard the same native function while changing
// distinct instructions inside it. Present original bytes only for edits we
// still demonstrably own; every other byte is read unchanged from the process.
// Verify the entire edit even when a guard chunk overlaps only part of it.
template<class Read>
bool original(uint32_t rva,void* destination,size_t bytes,std::span<const Manifest> manifests,Read& read) {
    if(bytes>uint64_t{UINT32_MAX}+1-rva || !read(rva,destination,bytes))return false;
    const auto end=uint64_t{rva}+bytes;
    for(const auto& manifest:manifests) {
        if(!manifest.transaction)return false;
        const auto& owned=manifest.transaction->owned;
        if(owned.size()<manifest.edits.size())return false;
        for(size_t i=0;i<manifest.edits.size();++i) {
            const auto& edit=manifest.edits[i];
            if(!owned[i] || rva>=uint64_t{edit.rva}+edit.size || end<=edit.rva)continue;
            std::array<unsigned char,15> actual{};
            if(!edit.size || edit.size>actual.size() || !read(edit.rva,actual.data(),edit.size) ||
                std::memcmp(actual.data(),edit.replacement.data(),edit.size))return false;
            const auto first=std::max<uint64_t>(rva,edit.rva);
            const auto last=std::min<uint64_t>(end,uint64_t{edit.rva}+edit.size);
            std::memcpy(static_cast<unsigned char*>(destination)+first-rva,
                edit.original.data()+first-edit.rva,static_cast<size_t>(last-first));
        }
    }
    return true;
}
}
