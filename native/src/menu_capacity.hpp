#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include "address_range.hpp"
#include "far_access.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"

// Script-menu precache: 127 usable IDs per instance instead of 63 (fatal
// "BG_Cache_GetIndexInternal - Exceeded '64' items for type 'menu'").
// Mods with their own menus quickly add up once several are combined.
//
// The SCRIPT_MENU rows live in each BG-cache instance (server, client) at
// offset 0x51930 with a 0x45fe00 instance stride. The rows move to far
// storage that keeps that stride; every native instruction that addressed
// them becomes a call to a near stub (far_access). Instructions that add the
// row offset to a live instance base keep that base and add a 64-bit delta,
// so the server/client arithmetic is unchanged. Reserved ID zero, hashing,
// reference counts and the textual 32-bit menu commands are unchanged. LUI
// registration also takes a SCRIPT_MENU row; the separate LUI_MENU pool is
// not changed. If anything cannot be prepared, native capacity is kept.
namespace menu_capacity {
inline constexpr unsigned original_slots=64;
inline constexpr unsigned slots=128;
inline constexpr size_t bank_stride=0x45fe00;
inline constexpr uintptr_t original_root=0x36051f0;
inline constexpr uintptr_t original_menus=0x3656b20;
struct Row {
    char name[1024];
    uint32_t name_hash;
    uint8_t references;
    uint8_t padding[3];
};
static_assert(sizeof(Row)==0x408 && offsetof(Row,name_hash)==0x400 && offsetof(Row,references)==0x404);
static_assert(original_menus-original_root==0x51930);
inline constexpr size_t storage_size=bank_stride+slots*sizeof(Row);
static_assert(slots*sizeof(Row)<bank_stride);

// Both hash-selected Steam profiles have identical bytes at these sites.
struct Relocation {
    uint32_t rva;
    std::array<unsigned char,7> original;
    bool relative;           // RIP-relative; otherwise relative to the instance base register
    uint32_t storage_offset;
};
inline constexpr Relocation relocations[]{
    {0xa3de6,{0x48,0x8d,0x05,0x33,0x2d,0x5b,0x03},true,0}, // register
    {0xa3e39,{0x4c,0x8d,0x05,0xe0,0x2c,0x5b,0x03},true,0}, // unregister
    {0xa433a,{0x4c,0x8d,0x85,0x30,0x19,0x05,0x00},false,0}, // LUI register
    {0xa4411,{0x49,0x8d,0x9e,0x30,0x19,0x05,0x00},false,0}, // LUI unregister
    {0xa73bc,{0x48,0x8d,0x9e,0x30,0x1d,0x05,0x00},false,0x400}, // checksum
    {0xa7da7,{0x48,0x8d,0x05,0x72,0xed,0x5a,0x03},true,0}, // index
    {0xa7df7,{0x48,0x8d,0x0d,0x22,0xed,0x5a,0x03},true,0}, // name
    {0xa8c93,{0x4c,0x8d,0x05,0x86,0xdc,0xa0,0x03},true,bank_stride}, // compare client
    {0xa8c9a,{0x48,0x8d,0x15,0x7f,0xde,0x5a,0x03},true,0}, // compare server
    {0xa937a,{0x4c,0x8d,0x8d,0x30,0x19,0x05,0x00},false,0}, // dump instance
};
// Row-count bounds (64 -> 128) and the two command ID checks (63 -> 127).
inline constexpr weapon_patch::Edit fixed[]{
    {0xa3df4,4,{0x44,0x8d,0x4a,0x2f},{0x44,0x8d,0x4a,0x6f}},
    {0xa3e40,6,{0x41,0xb9,0x40,0,0,0},{0x41,0xb9,0x80,0,0,0}},
    {0xa3e50,4,{0x41,0x8d,0x51,0xd1},{0x41,0x8d,0x51,0x91}}, // keep type 17
    {0xa4343,4,{0x44,0x8d,0x4a,0x2f},{0x44,0x8d,0x4a,0x6f}},
    {0xa440b,6,{0x41,0xb9,0x40,0,0,0},{0x41,0xb9,0x80,0,0,0}},
    {0xa441d,4,{0x41,0x8d,0x51,0xd1},{0x41,0x8d,0x51,0x91}},
    // Consume only existing alignment padding, retaining every branch target.
    // An immediate count avoids depending on another category's live register.
    {0xa73c3,13,{0x49,0x8b,0xfe,0x66,0x66,0x0f,0x1f,0x84,0,0,0,0,0},
        {0xbf,0x80,0,0,0,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90}},
    {0xa7dc4,4,{0x44,0x8d,0x4a,0x2f},{0x44,0x8d,0x4a,0x6f}},
    {0xa8ca8,6,{0x41,0xb9,0x40,0,0,0},{0x41,0xb9,0x80,0,0,0}},
    {0xa938a,8,{0xc7,0x44,0x24,0x20,0x40,0,0,0},{0xc7,0x44,0x24,0x20,0x80,0,0,0}},
    {0xf8398b,3,{0x83,0xf8,0x3f},{0x83,0xf8,0x7f}}, // client command ID bound
    {0x195f1c6,3,{0x83,0xf8,0x3f},{0x83,0xf8,0x7f}}, // server response ID bound
};
inline constexpr size_t edit_count=std::size(fixed)+std::size(relocations);

struct State {
    native_bridge::Code code;
    unsigned char* storage{};
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    bool active{};
    const char* failure{};

    Row* rows(unsigned bank) const {return reinterpret_cast<Row*>(storage+bank*bank_stride);}

    // The stub for one site; target is the far address the site must produce
    // (for a base-relative site: relative to the instance-0 base).
    std::optional<far_access::Stub> stub(uintptr_t image,const Relocation& site) const {
        const auto target=reinterpret_cast<uintptr_t>(storage)+site.storage_offset;
        if(site.relative)return far_access::stub({site.original.data(),site.original.size()},target);
        return far_access::based_stub({site.original.data(),site.original.size()},
            static_cast<int64_t>(target-(image+original_root)));
    }

    bool prepare(uintptr_t image,bool legacy) {
        if(storage)return false;
        if(!code.prepare(image)){failure="no near code memory";return false;}
        // Far storage keeps the native instance stride; the gap between the
        // two row banks is unused, not another cache.
        storage=static_cast<unsigned char*>(VirtualAlloc(nullptr,storage_size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!storage){failure="storage allocation failed";return false;}
        edits.assign(std::begin(fixed),std::end(fixed));
        for(const auto& site:relocations) {
            weapon_patch::Edit edit{site.rva,7,{},{}};
            std::copy(site.original.begin(),site.original.end(),edit.original.begin());
            const auto built=stub(image,site);
            if(!built){failure="unsupported instruction form";return false;}
            std::vector<native_bridge::Code::Unwind> unwind;
            if(built->push_length)unwind.push_back({built->push_length,2});
            const auto address=code.function(built->code,std::move(unwind));
            const auto call=far_access::call_site(image+site.rva,7,address);
            if(!call){failure="stub out of call reach";return false;}
            edit.replacement=*call;
            edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(edits)){failure="overlapping edits";return false;}
        if(!code.seal()){failure="code arena could not be sealed";return false;}
        native_rows=reinterpret_cast<unsigned char*>(image+original_menus);
        for(unsigned bank=0;bank<2;++bank) {
            const auto start=image+original_menus+bank*bank_stride;
            ranges.push_back({start,start+original_slots*sizeof(Row)});
        }
        // The whole native BG-cache implementation, including generic helpers,
        // reset, checksum and diagnostic callers: a sleeping caller could
        // otherwise resume with an original row pointer on its stack.
        ranges.push_back({image+0xa3000,image+0xaa600});
        const auto shift=legacy?0u:0x6c0u;
        for(const auto [start,end]:std::array<std::pair<uint32_t,uint32_t>,4>{{
                {0xf838f0,0xf83b00},{0x195ef00,0x1960f60},
                {0x1a878d0,0x1a87910},{0x1f46040-shift,0x1f46110-shift}}})
            ranges.push_back({image+start,image+end});
        for(const auto [start,end]:std::array<std::pair<uint32_t,uint32_t>,3>{{
                {0x1f87700,0x1f87890},{0x21f9c00,0x21f9e60},{0x272aa00,0x272aad0}}})
            ranges.push_back({image+start-shift,image+end-shift});
        return true;
    }

    bool quiescent(native_compat::PausedThreads& threads) const {
        return storage && !ranges.empty() && threads.outside(ranges,true);
    }

    // Every site, the native getter entry and the checksum count must be the
    // original bytes: another runtime that already replaced them keeps its
    // own behavior and native capacity stays in use.
    template<class Read> bool supported(Read& read) const {
        if(!storage || active || edits.size()!=edit_count)return false;
        std::array<unsigned char,15> bytes{};
        for(const auto& edit:edits)
            if(!read(edit.rva,bytes.data(),edit.size) ||
               memcmp(bytes.data(),edit.original.data(),edit.size))return false;
        constexpr std::array<unsigned char,6> getter{0x48,0x63,0xc1,0x48,0x63,0xca};
        constexpr std::array<unsigned char,6> checksum_count{0x41,0xbc,0x80,0,0,0};
        return read(0xa7de0,bytes.data(),getter.size()) && !memcmp(bytes.data(),getter.data(),getter.size()) &&
            read(0xa7209,bytes.data(),checksum_count.size()) && !memcmp(bytes.data(),checksum_count.data(),checksum_count.size());
    }

    // Call only while engine threads are paused.
    template<class Read> bool capture(Read& read) {
        if(active || !supported(read))return false;
        // A startup retry captures again: clear anything beyond the native prefix.
        for(unsigned bank=0;bank<2;++bank) {
            memset(rows(bank),0,slots*sizeof(Row));
            if(!read(original_menus+bank*bank_stride,rows(bank),original_slots*sizeof(Row)))return false;
        }
        return true;
    }
    void reset(int bank) {
        if(active && bank>=0 && bank<2)memset(rows(static_cast<unsigned>(bank)),0,slots*sizeof(Row));
    }
    // Other runtimes (T7Overcharged-based mods among them) replace the native
    // name getter with their own copy that reads the original rows directly.
    // Keep the original rows equal to the far rows for the native ID range, so
    // such readers keep working; IDs past it exist only in far storage.
    unsigned char* native_rows{};
    void mirror(int bank) const {
        if(active && native_rows && bank>=0 && bank<2)
            memcpy(native_rows+static_cast<unsigned>(bank)*bank_stride,rows(static_cast<unsigned>(bank)),original_slots*sizeof(Row));
    }
};
}
