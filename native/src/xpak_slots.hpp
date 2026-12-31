#pragma once
#include <windows.h>
#include "near_memory.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

// BO3 opens streamed data from at most 64 XPAK files at once (table of 64
// rows of 0x78 bytes at 0x1997cbf0, refcount at +0x74, file handle at +0x70).
// The base game alone keeps 38 of them open (initial, base, base_patch_tu*,
// core_specialists) and a map adds its own, so about 20 mod XPAKs fit; a large
// stack then stops with "no free xpak slots loading pak ...". This raises the
// table to 128 rows.
//
// Every streamed item (image part, mesh, wrapped entry) records its XPAK slot
// in the low 6 bits of a 64-bit location word (+0x18): bits 0-5 slot, 6 a
// flag, 7 valid, 8-49 neighbour links. Bits 50-63 are never read or written
// by the engine (every reset and link mask keeps them), so bit 50 carries the
// seventh slot bit. The one writer (the reindex) and every reader that uses
// the slot to pick a file or to group items are widened together:
//  - the slot getter used by the only file read (stream reader),
//  - the reindex's sort comparator and same-slot link test,
//  - the per-slot invalidation (images and meshes).
// The XPAK read-order key (slot << 26 in 32 bits) still takes 6 bits; it only
// orders requests. The table moves to owned storage with its 64 live rows.
namespace xpak_slots {
inline constexpr uint32_t table_rva=0x1997cbf0,row_size=0x78,depth_rva=0x1997e9f8;
inline constexpr unsigned original_slots=64,slots=128;
inline constexpr unsigned slot_bit=50;
static_assert(slots==2*original_slots,"one extra slot bit");
// The XPAK module moved by -0x6c0 on 24784313; the stream reader did not.
inline constexpr uint32_t module_shift=0x6c0;
inline constexpr uint32_t reader_rva=0x1cfe2f2;
// Functions threads must be outside: the XPAK module (add, find, getter,
// invalidate, dump, unload, reindex and its comparator) and the stream
// reader's slot lookup.
inline constexpr uint32_t module_begin=0x25d4ad0,module_end=0x25d6300;
inline constexpr uint32_t reader_begin=0x1cfe0c0,reader_end=0x1cfe400;

enum class Kind : uint8_t { table, bytes, encode, link_test, comparator, invalidate_rdx, invalidate_rax, reader };
struct Site {
    uint32_t rva;           // 21201493
    uint8_t size;
    Kind kind;
    uint32_t table_offset;  // Kind::table: row field the LEA addresses
    std::array<unsigned char,29> original,replacement;  // replacement only for Kind::bytes
};

// RIP-relative LEAs of the table (21201493 displacements; 24784313's differ
// by the module shift, checked at prepare).
inline constexpr std::array<Site,28> sites{{
    {0x25d4e5f,7,Kind::table,0x74,{0x48,0x8d,0x0d,0xfe,0x7d,0x3a,0x17},{}},
    {0x25d4e71,3,Kind::bytes,0,{0x83,0xf8,0x40},{0x3c,0x80,0x90}},
    {0x25d4e7c,7,Kind::table,0x00,{0x48,0x8d,0x0d,0x6d,0x7d,0x3a,0x17},{}},
    {0x25d539d,7,Kind::table,0x74,{0x48,0x8d,0x3d,0xc0,0x78,0x3a,0x17},{}},
    {0x25d53a4,5,Kind::bytes,0,{0xb8,0x40,0x00,0x00,0x00},{0xb8,0x80,0x00,0x00,0x00}},
    {0x25d57bf,29,Kind::encode,0,{0x48,0x8b,0x46,0x18,0x48,0xb9,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f,
        0x48,0x33,0x84,0x24,0xc8,0x00,0x00,0x00,0x83,0xe0,0x3f,0x48,0x31,0x46,0x18},{}},
    {0x25d5974,9,Kind::link_test,0,{0x41,0x8b,0xc0,0x83,0xe0,0x3f,0x44,0x3b,0xe0},{}},
    {0x25d5b9c,6,Kind::comparator,0,{0x83,0xe2,0x3f,0x83,0xe1,0x3f},{}},
    {0x25d5d19,7,Kind::table,0x74,{0x48,0x8d,0x3d,0x44,0x6f,0x3a,0x17},{}},
    {0x25d5d20,7,Kind::table,0x00,{0x48,0x8d,0x2d,0xc9,0x6e,0x3a,0x17},{}},
    {0x25d5d48,5,Kind::bytes,0,{0x83,0xfb,0x40,0x7c,0xda},{0x80,0xfb,0x80,0x72,0xda}},
    {0x25d5e03,7,Kind::table,0x00,{0x48,0x8d,0x0d,0xe6,0x6d,0x3a,0x17},{}},
    {0x25d5e41,7,Kind::table,0x50,{0x48,0x8d,0x35,0xf8,0x6d,0x3a,0x17},{}},
    // lea ebp,[r14+0x40]; mov edi,r14d (r14 is zero) -> mov ebp,128; xor edi,edi
    {0x25d5e52,7,Kind::bytes,0,{0x41,0x8d,0x6e,0x40,0x41,0x8b,0xfe},{0xbd,0x80,0x00,0x00,0x00,0x31,0xff}},
    {0x25d5e8f,9,Kind::invalidate_rdx,0,{0x48,0x8b,0xca,0x83,0xe1,0x3f,0x48,0x3b,0xcf},{}},
    {0x25d5ec9,9,Kind::invalidate_rax,0,{0x48,0x8b,0xc8,0x83,0xe1,0x3f,0x48,0x3b,0xcf},{}},
    {0x25d5f54,7,Kind::table,0x74,{0x48,0x8d,0x3d,0x09,0x6d,0x3a,0x17},{}},
    {0x25d5f8f,5,Kind::bytes,0,{0x83,0xfb,0x40,0x7c,0xcc},{0x80,0xfb,0x80,0x72,0xcc}},
    {0x25d5fa3,8,Kind::bytes,0,{0xc7,0x44,0x24,0x20,0x40,0x00,0x00,0x00},{0xc7,0x44,0x24,0x20,0x80,0x00,0x00,0x00}},
    {0x25d6131,7,Kind::table,0x00,{0x4c,0x8d,0x35,0xb8,0x6a,0x3a,0x17},{}},
    {0x25d6138,7,Kind::table,0x74,{0x4c,0x8d,0x3d,0x25,0x6b,0x3a,0x17},{}},
    {0x25d61a6,5,Kind::bytes,0,{0x83,0xfb,0x40,0x7c,0xd5},{0x80,0xfb,0x80,0x72,0xd5}},
    {0x25d6213,5,Kind::bytes,0,{0x83,0xfb,0x40,0x7c,0xda},{0x80,0xfb,0x80,0x72,0xda}},
    // and ecx,0x3f; call getter (after mov ecx,[r13+0x18])
    {reader_rva,8,Kind::reader,0,{0x83,0xe1,0x3f,0xe8,0x06,0x7b,0x8d,0x00},{}},
    // The getter, the add scan and the find loop: unpatched context that must
    // still be the native code (checked, never written).
    {0x25d5e0a,4,Kind::bytes,0,{0x48,0x6b,0xc0,0x78},{}},
    {0x25d4e6d,4,Kind::bytes,0,{0x48,0x83,0xc1,0x78},{}},
    {0x25d5d44,4,Kind::bytes,0,{0x48,0x83,0xc7,0x78},{}},
    {0x1cfe2e6,4,Kind::bytes,0,{0x41,0x8b,0x4d,0x18},{}},
}};

inline uint32_t rva_of(const Site& site,bool legacy) {
    return legacy || site.rva<module_begin?site.rva:site.rva-module_shift;
}
// The 24784313 bytes: RIP displacements to data shift with the code.
inline std::array<unsigned char,29> original_of(const Site& site,bool legacy) {
    auto bytes=site.original;
    if(legacy)return bytes;
    if(site.kind==Kind::table) {
        int32_t displacement{};memcpy(&displacement,bytes.data()+3,4);
        displacement+=int32_t(module_shift);memcpy(bytes.data()+3,&displacement,4);
    } else if(site.kind==Kind::reader) {
        int32_t displacement{};memcpy(&displacement,bytes.data()+4,4);
        displacement-=int32_t(module_shift);memcpy(bytes.data()+4,&displacement,4);
    }
    return bytes;
}
inline bool check_only(const Site& site) {
    return site.kind==Kind::bytes && site.replacement==std::array<unsigned char,29>{};
}
// The extended slot of a location word.
inline uint32_t slot(uint64_t location) {
    return uint32_t(location&0x3f)|uint32_t((location>>(slot_bit-6))&0x40);
}

inline void relative(unsigned char* destination,uintptr_t target,uintptr_t origin) {
    const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(origin);
    if(delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("XPAK slot bridge outside relative reach");
    const auto value=static_cast<int32_t>(delta);
    memcpy(destination,&value,sizeof(value));
}

// Leaf bridges (no stack use, so no unwind data), one per widened site.
inline std::vector<unsigned char> bridge(Kind kind,uintptr_t at,uintptr_t getter) {
    native_bridge::Bytes out;
    switch(kind) {
    case Kind::encode: {
        // loc=(loc & ~(0x3f|bit50)) | (slot & 0x3f) | ((slot & 0x40) << 44);
        // slot is the reindex's qword counter at [rsp+0xc8] (+8 for the call).
        // RAX and RDX are dead here; RCX is reloaded by the caller.
        out.add({0x48,0x8b,0x84,0x24,0xd0,0x00,0x00,0x00});           // mov rax,[rsp+0xd0]
        out.add({0x48,0x8b,0x4e,0x18});                               // mov rcx,[rsi+0x18]
        out.add({0x48,0xba});out.number<uint64_t>(~(uint64_t{0x3f}|(uint64_t{1}<<slot_bit)));  // mov rdx,mask
        out.add({0x48,0x21,0xd1});                                    // and rcx,rdx
        out.add({0x89,0xc2,0x83,0xe2,0x3f});                          // mov edx,eax; and edx,0x3f
        out.add({0x48,0x09,0xd1});                                    // or rcx,rdx
        out.add({0xa8,0x40,0x74,0x0d});                               // test al,0x40; jz +13
        out.add({0x48,0xba});out.number<uint64_t>(uint64_t{1}<<slot_bit);  // mov rdx,bit50
        out.add({0x48,0x09,0xd1});                                    // or rcx,rdx
        out.add({0x48,0x89,0x4e,0x18,0xc3});                          // mov [rsi+0x18],rcx; ret
        break;
    }
    case Kind::link_test:
        // eax=slot(r8); cmp r12d,eax
        out.add({0x44,0x89,0xc0,0x83,0xe0,0x3f,0x49,0x0f,0xba,0xe0,0x32,0x73,0x03,0x83,0xc8,0x40,0x44,0x3b,0xe0,0xc3});
        break;
    case Kind::comparator:
        // edx=slot(rdx); ecx=slot(rcx)
        out.add({0x48,0x0f,0xba,0xe2,0x32,0x73,0x08,0x83,0xe2,0x3f,0x83,0xca,0x40,0xeb,0x03,0x83,0xe2,0x3f,
                 0x48,0x0f,0xba,0xe1,0x32,0x73,0x07,0x83,0xe1,0x3f,0x83,0xc9,0x40,0xc3,0x83,0xe1,0x3f,0xc3});
        break;
    case Kind::invalidate_rdx:
        // rcx=slot(rdx); cmp rcx,rdi
        out.add({0x48,0x8b,0xca,0x83,0xe1,0x3f,0x48,0x0f,0xba,0xe2,0x32,0x73,0x03,0x83,0xc9,0x40,0x48,0x3b,0xcf,0xc3});
        break;
    case Kind::invalidate_rax:
        // rcx=slot(rax); cmp rcx,rdi
        out.add({0x48,0x8b,0xc8,0x83,0xe1,0x3f,0x48,0x0f,0xba,0xe0,0x32,0x73,0x03,0x83,0xc9,0x40,0x48,0x3b,0xcf,0xc3});
        break;
    case Kind::reader: {
        // ecx=slot([r13+0x18]); tail-jump to the getter (returns to the caller).
        out.add({0x49,0x8b,0x4d,0x18,0x48,0x0f,0xba,0xe1,0x32,0x73,0x0b,0x83,0xe1,0x3f,0x83,0xc9,0x40,0xe9});
        out.number<int32_t>(0);
        out.add({0x83,0xe1,0x3f,0xe9});out.number<int32_t>(0);
        // Fixed up by the caller once the bridge address is known.
        break;
    }
    default:break;
    }
    (void)at;(void)getter;
    return std::move(out);
}

template<class Os>
unsigned char* allocate_table_with(const Os& os,uintptr_t base,bool legacy=false) noexcept {
    if(!base)return nullptr;
    constexpr size_t table_bytes=slots*row_size;
    if(base<=UINTPTR_MAX-0x70000000) {
        if(auto* memory=static_cast<unsigned char*>(
                near_memory::allocate_with(os,base+0x20000000,base+0x70000000,base+0x70000000,
                                           table_bytes,MEM_RESERVE|MEM_COMMIT))) {
            return memory;
        }
    }
    uintptr_t min_rel=UINTPTR_MAX;
    uintptr_t max_rel=0;
    for(const auto& site:sites) {
        if(site.kind!=Kind::table)continue;
        const uintptr_t end_rva=uintptr_t{rva_of(site,legacy)}+7;
        if(end_rva<min_rel)min_rel=end_rva;
        if(end_rva>max_rel)max_rel=end_rva;
    }
    if(min_rel==UINTPTR_MAX || base>UINTPTR_MAX-max_rel)return nullptr;
    const uintptr_t origin_min=base+min_rel;
    const uintptr_t origin_max=base+max_rel;
    constexpr uintptr_t reach=0x7ff00000;
    const uintptr_t low=origin_max>reach
        ?std::max<uintptr_t>(near_memory::granularity,origin_max-reach)
        :near_memory::granularity;
    const uintptr_t limit=origin_min<=UINTPTR_MAX-reach
        ?origin_min+reach
        :(UINTPTR_MAX&~(near_memory::granularity-1));
    const size_t span=(table_bytes+0xfff)&~size_t{0xfff};
    if(limit<=low || span>=limit-low)return nullptr;
    return static_cast<unsigned char*>(
        near_memory::allocate_with(os,low,limit-table_bytes,limit,table_bytes,MEM_RESERVE|MEM_COMMIT));
}

inline unsigned char* allocate_table(uintptr_t base,bool legacy=false) noexcept {
    return allocate_table_with(near_memory::Windows{},base,legacy);
}

struct State {
    native_bridge::Code code;
    unsigned char* table{};
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_rva{};
    std::atomic<bool> active{};

    static const Site& site_of(Kind kind) {
        return *std::find_if(sites.begin(),sites.end(),[&](const auto& site){return site.kind==kind;});
    }
    // The getter the stream reader calls, from its verified call.
    uintptr_t getter() const {
        const auto& site=site_of(Kind::reader);
        const auto bytes=original_of(site,legacy);
        int32_t displacement{};memcpy(&displacement,bytes.data()+4,4);
        return image+site.rva+8+intptr_t(displacement);
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base || !code.prepare(base))return false;
        image=base;legacy=old;
        table=allocate_table(base,old);
        if(!table)return false;
        memset(table,0,slots*row_size);
        const auto owned=reinterpret_cast<uintptr_t>(table);
        for(const auto& site:sites) {
            if(check_only(site) || site.kind==Kind::encode)continue;
            const auto rva=rva_of(site,legacy);
            weapon_patch::Edit edit{rva,site.size,{},{}};
            const auto original=original_of(site,legacy);
            std::copy_n(original.begin(),site.size,edit.original.begin());
            if(site.kind==Kind::table) {
                edit.replacement=edit.original;
                relative(edit.replacement.data()+3,owned+site.table_offset,image+rva+7);
            } else if(site.kind==Kind::bytes) {
                std::copy_n(site.replacement.begin(),site.size,edit.replacement.begin());
            } else {
                auto bytes=bridge(site.kind,image+rva,getter());
                uintptr_t function{};
                if(site.kind==Kind::reader) {
                    // Both tail jumps target the getter.
                    function=code.function(bytes);
                    auto* text=const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(function));
                    relative(text+18,getter(),function+22);
                    relative(text+26,getter(),function+30);
                } else function=code.function(bytes);
                std::fill_n(edit.replacement.begin(),site.size,static_cast<unsigned char>(0x90));
                edit.replacement[0]=0xe8;
                relative(edit.replacement.data()+1,function,image+rva+5);
            }
            edits.push_back(edit);
        }
        // The 29-byte encode site: a call plus the RCX reload, then NOPs, as
        // two edits (an edit holds at most 15 bytes).
        {
            const auto& site=site_of(Kind::encode);
            const auto rva=rva_of(site,legacy);
            const auto function=code.function(bridge(Kind::encode,image+rva,0));
            weapon_patch::Edit first{rva,15,{},{}},second{rva+15,14,{},{}};
            std::copy_n(site.original.begin(),15,first.original.begin());
            std::copy_n(site.original.begin()+15,14,second.original.begin());
            const std::array<unsigned char,15> call{0xe8,0,0,0,0,0x48,0xb9,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f};
            first.replacement=call;
            relative(first.replacement.data()+1,function,image+rva+5);
            std::fill_n(second.replacement.begin(),14,static_cast<unsigned char>(0x90));
            edits.push_back(first);edits.push_back(second);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        const auto shift=legacy?0u:module_shift;
        ranges={{image+module_begin-shift,image+module_end-shift},{image+reader_begin,image+reader_end},
                {image+table_rva,image+table_rva+original_slots*row_size}};
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    // Every patched and checked byte must be native.
    template<class Read> bool supported(Read& read) {
        failed_rva=0;
        std::array<unsigned char,29> actual{};
        for(const auto& site:sites) {
            const auto rva=rva_of(site,legacy);
            const auto expected=original_of(site,legacy);
            if(!read(rva,actual.data(),site.size) || memcmp(actual.data(),expected.data(),site.size)){failed_rva=rva;return false;}
        }
        return image && !active.load();
    }
    template<class Read> bool idle(Read& read) const {
        uint32_t depth=1;
        return image && read(depth_rva,&depth,sizeof(depth)) && !depth;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
    // With threads paused: copy the live rows, then patch.
    template<class Read,class Write> bool apply(Read& read,Write& write) {
        if(!table || active.load() || !supported(read) || !idle(read))return false;
        memset(table,0,slots*row_size);
        if(!read(table_rva,table,original_slots*row_size))return false;
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    // Rows from 64 on must be free before the native table is used again.
    bool high_rows_free() const {
        for(unsigned i=original_slots;i<slots;++i) {
            int32_t refcount{};memcpy(&refcount,table+size_t(i)*row_size+0x74,4);
            if(refcount)return false;
        }
        return true;
    }
};
}
