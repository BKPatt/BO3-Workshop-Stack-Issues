#pragma once
#include "stash_marks_profile.hpp"
#include "address_range.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>

// After each zone unload BO3 runs an asset collector. The unload keeps the
// zone's assets that something may still use as orphans (+0x13 set); the
// collector marks (+0x11) every asset a live entry references, then frees the
// orphans nobody marked. Its mark loop visits only the active entry of each
// hash chain. An entry that a later zone overrode keeps its older revisions on
// the entry's stash chain (+0x1c) until that zone unloads, and the collector
// never marks what those stashed revisions reference. An orphan referenced
// only by a stashed revision (for example the per-zone image atlas of a stock
// material whose mod override wins) is freed and its pool slot reused. When
// the overriding zone unloads and the stashed revision becomes active again,
// it points at a freed slot (a crash in the next collection) or at whatever
// reused it (a wrong texture).
//
// This component lets the collector's mark loop visit each stashed revision
// with the same native filter and Mark_XAsset call it applies to the active
// entry. The reference callback, its lookup, the sweep and the unload are
// unchanged; marks only keep assets that a loaded revision still references.
namespace stash_marks {
inline constexpr uint32_t collector_rva=0x1421590,edit_rva=0x1421649,resume_rva=0x142165b,mark_rva=0x141d5b0,
    marking_rva=0x938f840,entries_rva=0x9448b80;
inline constexpr uint32_t stride=32;
// Stash chains hold one revision per loaded duplicate; a longer walk means a
// damaged chain and stops.
inline constexpr uint32_t chain_limit=0x10000;

using MarkAsset=void(__fastcall*)();
struct State;
inline std::atomic<State*> current{};

// The collector's filter: an entry that is not an orphan.
inline bool eligible(uintptr_t entry) {return !reinterpret_cast<const unsigned char*>(entry)[0x13];}
inline uint32_t stash(uintptr_t entry) {return *reinterpret_cast<const uint32_t*>(entry+0x1c);}

struct State {
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    std::array<native_compat::AddressRange,1> ranges{};
    // Native entry points; tests substitute their own.
    MarkAsset mark_asset{};
    uintptr_t* marking{};
    uintptr_t entries{};
    std::atomic<uint64_t> stashed{},truncated{};

    void visit(uintptr_t entry) {*marking=entry;mark_asset();}
    // Replaces the collector's filter and Mark_XAsset call for each active entry.
    static void __fastcall mark(uintptr_t entry) {
        auto* state=current.load(std::memory_order_acquire);
        const auto previous=*state->marking;
        const bool own=eligible(entry);
        if(own)state->visit(entry);
        uint32_t steps{};
        for(auto next=stash(entry);next;) {
            if(++steps>chain_limit){state->truncated.fetch_add(1,std::memory_order_relaxed);break;}
            const auto revision=state->entries+uintptr_t{next}*stride;
            if(eligible(revision)) {
                state->visit(revision);
                state->stashed.fetch_add(1,std::memory_order_relaxed);
            }
            next=stash(revision);
        }
        // The collector leaves the global at the last entry it marked.
        *state->marking=own?entry:previous;
    }

    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
        std::array<unsigned char,1024> scratch{};
        for(const auto& guard:guards) {
            if(guard.size>scratch.size() || !read(image+guard.rva,scratch.data(),guard.size) ||
               memcmp(scratch.data(),bytes.data()+guard.offset,guard.size)) {failed_guard=guard.rva;return false;}
        }
        return image && edits.size()==1;
    }
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write) {
        if(active.load() || !validate_guards(absolute))return false;
        current.store(this,std::memory_order_release);
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(!transaction.restore(edits,read,write))return false;
        active.store(false);return true;
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base || !code.prepare(base))return false;
        image=base;legacy=old;
        mark_asset=reinterpret_cast<MarkAsset>(base+mark_rva);
        marking=reinterpret_cast<uintptr_t*>(base+marking_rva);
        entries=base+entries_rva;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
        ranges[0]={base+guards[0].rva,base+guards[0].rva+guards[0].size};
        native_bridge::Bytes out;out.absolute(0,reinterpret_cast<uintptr_t>(&State::mark));out.add({0xff,0xe0});
        const auto bridge=code.function(out);
        const auto call_end=base+edit_rva+8;
        const auto delta=static_cast<intptr_t>(bridge)-static_cast<intptr_t>(call_end);
        if(!bridge || delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Stash-mark bridge outside relative reach");
        // cmp [rdi+13h],0; jne; mov [marking],rdi -> mov rcx,rdi; call bridge; jmp resume
        weapon_patch::Edit edit{};edit.rva=edit_rva;edit.size=13;
        std::copy_n(bytes.begin()+guards[0].offset+(edit_rva-collector_rva),edit.size,edit.original.begin());
        const unsigned char head[]{0x48,0x8b,0xcf,0xe8};
        std::copy(std::begin(head),std::end(head),edit.replacement.begin());
        const auto relative=static_cast<int32_t>(delta);
        memcpy(edit.replacement.data()+4,&relative,4);
        edit.replacement[8]=0xeb;edit.replacement[9]=static_cast<unsigned char>(resume_rva-(edit_rva+10));
        std::fill_n(edit.replacement.begin()+10,3,static_cast<unsigned char>(0x90));
        edits={edit};
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
