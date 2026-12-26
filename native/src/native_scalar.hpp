#pragma once
#include "native_scalar_profile.hpp"
#include "runtime_scheduler_route.hpp"
#include <atomic>
#include <windows.h>
#include <algorithm>
#include <cstring>

namespace native_scalar {
// Published only after exact retained-game/AAE identity and module pinning.
inline std::atomic<uintptr_t> resident_aae{},owned_server_relay{};
inline constexpr std::array<int,6> profile_ids{-0x49,-0x29,-0x19,7,0x17,0x1b};
// The inspected worker keeps DWORD profiler scope IDs in its persistent frame.
// They are numeric locals, even when their uninitialized padding resembles an
// image-table address. Prove the complete worker, wrapper and waiting frame;
// retain ordinary byte scanning on every other byte and on unknown binaries.
template<class Read> uintptr_t frame(uintptr_t image,const CONTEXT& context,Read&& read) {
    if(!image || context.Rbp!=context.Rsp+0x141)return 0;
    uintptr_t wait{},caller{};
    if(!read(context.Rsp+0xa0,&wait,8) || !read(context.Rbp-0x71,&caller,8))return 0;
    for(const auto* profile:{&profile_21201493,&profile_24784313}) {
        if(wait!=image+profile->wait_return ||
            std::none_of(profile->callers.begin(),profile->callers.end(),[&](auto rva){return caller==image+rva;}))continue;
        std::array<unsigned char,256> bytes{};
        for(const auto& guard:profile->guards)for(size_t offset=0;offset<guard.size;offset+=bytes.size()) {
            const auto size=std::min<size_t>(bytes.size(),guard.size-offset);
            if(!read(image+guard.rva+offset,bytes.data(),size))return 0;
            const auto* expected=profile->bytes.data()+guard.offset+offset;
            if(memcmp(bytes.data(),expected,size)) {
                const auto site=runtime_scheduler::site_rva;
                const auto at=guard.rva+offset;
                if(profile!=&profile_21201493 || uint64_t{at}+size<=site || at>=site+5)return 0;
                const auto route=runtime_scheduler::inspect(image,resident_aae.load(),read,owned_server_relay.load());
                if(!route)return 0;
                for(size_t i=0;i<size;++i)if(at+i>=site && at+i<site+5) {
                    if(bytes[i]!=route->original[at+i-site])return 0;
                    bytes[i]=expected[i];
                }
                if(memcmp(bytes.data(),expected,size))return 0;
            }
        }
        return context.Rbp;
    }
    return 0;
}
inline bool overlaps_id(uintptr_t address,uintptr_t frame) {
    if(!frame)return false;
    for(const auto offset:profile_ids) {
        const auto slot=frame+offset;
        if(address<slot+4 && address+8>slot)return true;
    }
    return false;
}
}
