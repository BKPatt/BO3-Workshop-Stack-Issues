#pragma once
#include "xpak_candidate_profile.hpp"
#include "address_range.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>

// When an XPAK registers, BO3's reindex (one routine) clears the location of
// every streamed image part, appends one (asset index, type) candidate per
// streamed image part, mesh and wrapped entry to a native list, sorts it and
// resolves the candidates from the registered XPAK indexes. The list holds
// 232,449 rows: 49,152 images x 4 parts + 35,840 meshes + 1. Nothing bounds
// the append. With the image and mesh pools expanded, a large stack appends
// more rows than that, and the overflow lands on the reindex's own file
// controls and status cells, which follow the list. Candidates then fail to
// resolve, their image parts keep no location, and the native missing-XPAK
// path later empties those images (seen as a warm map load that never leaves
// the loading screen).
//
// Only the temporary candidate list moves, to owned rows sized for the
// expanded pools. Native file controls, read buffers, status cells and the
// sort/resolve logic stay where they are. The guard covers the complete
// routine; activation requires the routine idle (native depth counter zero)
// and no paused thread inside it.
namespace xpak_candidates {
inline constexpr uint32_t original_rva=0x19982a28,original_rows=232449,depth_rva=0x1997e9f8;
// Expanded image parts (65,280 x 4) + mesh slots + wrapped indexes.
inline constexpr uint32_t maximum_rows=261120+65535+16384;
static_assert(original_rva+original_rows*8==0x19b48a30);

inline void relative(unsigned char* destination,uintptr_t target,uintptr_t origin) {
    const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(origin);
    if(delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("XPAK candidate bridge outside relative reach");
    const auto value=static_cast<int32_t>(delta);
    std::memcpy(destination,&value,sizeof(value));
}

struct State {
    native_bridge::Code code;
    std::unique_ptr<uint64_t[]> rows;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    std::array<native_compat::AddressRange,1> ranges{};
    bool prepare(uintptr_t base,bool old) {
        if(image || !base || !code.prepare(base))return false;
        rows.reset(new(std::nothrow) uint64_t[maximum_rows]{});
        if(!rows)return false;
        image=base;legacy=old;
        const auto& guard=legacy?xpak_candidate_profile::guard_21201493:xpak_candidate_profile::guard_24784313;
        ranges[0]={base+guard.rva,base+guard.rva+guard.size};
        const auto owned=reinterpret_cast<uintptr_t>(rows.get());
        for(const auto& site:xpak_candidate_profile::sites) {
            weapon_patch::Edit edit{legacy?site.old_rva:site.rva,site.size,legacy?site.old_bytes:site.bytes,{}};
            if(site.kind==0) {
                // LEA R14,[list] -> MOV R14,[cell holding the owned rows].
                edit.replacement=edit.original;edit.replacement[1]=0x8b;
                relative(edit.replacement.data()+3,code.pointer(owned),base+edit.rva+7);
            } else {
                // The three appends: index to row+0 and type (or ESI) to row+4.
                native_bridge::Bytes out;out.add({0x41,0x53,0x49,0xbb});out.number(owned);
                if(site.kind==1)out.add({0x41,0x89,0x04,0xcb,0x41,0x89,0x74,0xcb,0x04});
                else {
                    out.add({0x41,0x89,static_cast<unsigned char>(site.kind==2?0x3c:0x1c),0xc3,0x41,0xc7,0x44,0xc3,0x04});
                    out.number<uint32_t>(site.kind==2?1:2);
                }
                out.add({0x41,0x5b,0xc3});
                const auto function=code.function(out,{{2,2}});
                std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));
                edit.replacement[0]=0xe8;
                relative(edit.replacement.data()+1,function,base+edit.rva+5);
            }
            edits.push_back(edit);
        }
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
    // read(absolute address, out, size); other components' owned edits may be
    // presented as their original bytes by the caller.
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        const auto& guard=legacy?xpak_candidate_profile::guard_21201493:xpak_candidate_profile::guard_24784313;
        const auto& bytes=legacy?xpak_candidate_profile::guard_bytes_21201493:xpak_candidate_profile::guard_bytes_24784313;
        static_assert(xpak_candidate_profile::guard_bytes_21201493.size()<=4096 && xpak_candidate_profile::guard_bytes_24784313.size()<=4096);
        std::array<unsigned char,4096> scratch{};
        if(guard.size!=bytes.size() || !read(image+guard.rva,scratch.data(),guard.size) ||
           memcmp(scratch.data(),bytes.data(),guard.size)) {failed_guard=guard.rva;return false;}
        return image && edits.size()==xpak_candidate_profile::sites.size();
    }
    // The reindex increments this counter on entry; zero means no reindex is
    // in progress, so no row of the native list is live.
    template<class Read> bool idle(Read& read) const {
        uint32_t depth=1;
        return image && read(image+depth_rva,&depth,sizeof(depth)) && !depth;
    }
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write) {
        if(active.load() || !validate_guards(absolute) || !transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(!transaction.restore(edits,read,write))return false;
        active.store(false);return true;
    }
    uintptr_t address() const noexcept{return reinterpret_cast<uintptr_t>(rows.get());}
};
}
