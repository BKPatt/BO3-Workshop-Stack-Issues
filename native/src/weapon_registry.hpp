#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace weapon_registry {
inline constexpr unsigned slots=512;
// Partial layouts used by the inspected native weapon cleanup on both builds.
struct Definition {
    unsigned char prefix[0x7c];
    int type;
};
struct UniqueAttachment {
    const char* name;
    unsigned char prefix[0x40];
    unsigned alternate;
    unsigned char middle[0xc];
    unsigned dual_wield;
};
struct Header {
    const char* name;
    const char* root;
    int mode,alternate_offset;
    Definition* definition;
    void* unknown20;
    const char* dual_wield;
    void* unknown30;
    void* attachments;
    UniqueAttachment** unique_attachments;
};
static_assert(offsetof(Definition,type)==0x7c);
static_assert(offsetof(UniqueAttachment,alternate)==0x48);
static_assert(offsetof(UniqueAttachment,dual_wield)==0x58);
static_assert(offsetof(Header,definition)==0x18);
static_assert(offsetof(Header,attachments)==0x38);
static_assert(offsetof(Header,unique_attachments)==0x40);

// Native cleanup uses a packed Weapon as its loop counter. At last_index 511,
// incrementing it wraps to zero, which is always below last_index+1. Retain its
// attachment-reset behavior, using an ordinary bounded integer for iteration.
inline void clear_full(std::span<Header*> registry,unsigned last_index) {
    if(registry.empty())return;
    const auto none=registry[0];
    if(!none)return;
    const auto reset=[&](unsigned index) {
        if(!index || index>=registry.size() || !registry[index])return;
        registry[index]->attachments=none->attachments;
        registry[index]->unique_attachments=none->unique_attachments;
    };
    for(unsigned i=1;i<=std::min<size_t>(last_index,registry.size()-1);++i) {
        const auto weapon=registry[i];
        if(!weapon || !weapon->definition)continue;
        if(weapon->definition->type!=3 && weapon->unique_attachments)
            for(unsigned j=0;j<128;++j) {
                const auto attachment=weapon->unique_attachments[j];
                if(attachment)reset(attachment->alternate);
            }
        // Re-read the array each iteration, as native cleanup does: an earlier
        // alternate can change the active header's shared attachment tables.
        if(weapon->unique_attachments)
            for(unsigned j=0;j<128;++j) {
                const auto attachment=weapon->unique_attachments[j];
                if(attachment)reset(attachment->dual_wield);
            }
    }
}
}
