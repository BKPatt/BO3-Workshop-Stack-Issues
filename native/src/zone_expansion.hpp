#pragma once
#include "native_bridge.hpp"
#include "weapon_patch_transaction.hpp"
#include "zone_index_migration.hpp"
#include "zone_profile.hpp"
#include <atomic>

namespace zone_expansion {
inline constexpr uint32_t capacity=65535;
struct Table {uint32_t original,old_bytes,bytes,offset;};
inline constexpr auto tables=[] {
    std::array<Table,5> result{{
        {0x9910b80,65*96,(capacity+1)*96,0},
        {0x99123e0,64*176,capacity*176,0},
        {0x9914fe0,64*65,capacity*65,0},
        {0x9916020,64*88,capacity*88,0},
        {0,0,capacity*16,0}
    }};
    uint32_t offset=0;
    for(auto& table:result){table.offset=offset;offset=(offset+table.bytes+63)&~63u;}
    return result;
}();
inline constexpr size_t storage_size=(tables.back().offset+tables.back().bytes+63)&~size_t{63};

inline void relative(weapon_patch::Edit& edit,unsigned offset,uintptr_t target,uintptr_t end) {
    const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(end);
    if(offset+4>edit.size || delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Zone instruction out of relative reach");
    const auto value=static_cast<int32_t>(delta);memcpy(edit.replacement.data()+offset,&value,4);
}
template<class Os>
unsigned char* allocate_storage_with(const Os& os,uintptr_t image,bool legacy=false) noexcept {
    if(!image)return nullptr;
    if(image<=UINTPTR_MAX-uintptr_t(INT32_MAX)) {
        const auto preferred_limit=std::min(image+uintptr_t{0x70000000}+storage_size,image+uintptr_t(INT32_MAX));
        if(auto* memory=static_cast<unsigned char*>(
                near_memory::allocate_with(os,image+0x20000000,image+0x70000000,preferred_limit,
                                           storage_size,MEM_RESERVE|MEM_COMMIT))) {
            return memory;
        }
    }
    // Every Kind::image_relative instruction uses a 64-bit base register
    // holding `image`, where x86_64 sign-extends disp32 to 64 bits. Keep every
    // table byte within signed 32-bit reach of both `image` and every RIP site.
    uintptr_t max_end_rva=15;
    for(const auto& site:zone_profile::sites) {
        const uintptr_t rva=legacy?site.legacy:site.current;
        if(rva+15>max_end_rva)max_end_rva=rva+15;
    }
    if(image>UINTPTR_MAX-max_end_rva)return nullptr;
    const uintptr_t origin_min=image;
    const uintptr_t origin_max=image+max_end_rva;
    constexpr uintptr_t reach=0x7ff00000;
    const uintptr_t low=origin_max>reach
        ?std::max<uintptr_t>(near_memory::granularity,origin_max-reach)
        :near_memory::granularity;
    const uintptr_t limit=origin_min<=UINTPTR_MAX-reach
        ?origin_min+reach
        :(UINTPTR_MAX&~(near_memory::granularity-1));
    const size_t span=(storage_size+0xfff)&~size_t{0xfff};
    if(limit<=low || span>=limit-low)return nullptr;
    return static_cast<unsigned char*>(
        near_memory::allocate_with(os,low,limit-storage_size,limit,storage_size,MEM_RESERVE|MEM_COMMIT));
}

inline unsigned char* allocate_storage(uintptr_t image,bool legacy=false) noexcept {
    return allocate_storage_with(near_memory::Windows{},image,legacy);
}
// Same RVA in both supported builds.
inline constexpr uint32_t allocator_site=0x14251df;
inline uintptr_t comparison(native_bridge::Code& code,uint8_t modrm,uintptr_t taken,const uint32_t* limit) {
    // Original CMP r32,65 / JB bounds a scan over the slot table. Those scans
    // run many times per frame and only ever match a slot that was claimed, so
    // they stop at the scan limit (one past the highest index the allocator
    // has reached) instead of walking all 65,535 slots. At exit r32 equals the
    // limit, which leaves the flags the native CMP left. The bridge changes
    // the CALL return address only on the taken native branch; R11 and the
    // stack are preserved.
    if((modrm&0xf8)!=0xf8)throw std::runtime_error("Unrecognized native zone comparison");
    const auto operand=static_cast<unsigned char>((modrm&7)<<3|3);
    native_bridge::Bytes out;out.add({0x41,0x53,0x49,0xbb});out.number(reinterpret_cast<uintptr_t>(limit));
    out.add({0x41,0x3b,operand,0x72,3,0x41,0x5b,0xc3,0x49,0xbb});out.number(taken);
    out.add({0x4c,0x89,0x5c,0x24,8,0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
inline uintptr_t allocator_comparison(native_bridge::Code& code,uint8_t modrm,uintptr_t taken,uint32_t* limit) {
    // The allocator keeps the full-width comparison and raises the scan limit
    // past every index it is about to examine, before a slot there can be
    // claimed. Flags are those of the full-width CMP on both paths.
    if((modrm&0xf8)!=0xf8)throw std::runtime_error("Unrecognized native zone comparison");
    const auto operand=static_cast<unsigned char>((modrm&7)<<3|3);
    native_bridge::Bytes out;out.add({0x41,0x53,0x81,modrm});out.number<uint32_t>(capacity+1);
    out.add({0x73,42,0x49,0xbb});out.number(reinterpret_cast<uintptr_t>(limit));
    out.add({0x41,0x3b,operand,0x72,6,0x41,0x89,operand,0x41,0xff,3,0x81,modrm});out.number<uint32_t>(capacity+1);
    out.add({0x49,0xbb});out.number(taken);
    out.add({0x4c,0x89,0x5c,0x24,8,0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
inline uintptr_t schedule_comparison(native_bridge::Code& code,uintptr_t count) {
    native_bridge::Bytes out;out.add({0x41,0x53,0x49,0xbb});out.number(count);
    out.add({0x41,0x81,0x3b});out.number<uint32_t>(capacity);out.add({0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
inline uintptr_t diagnostic_producer(native_bridge::Code& code,uintptr_t buffer,uintptr_t original) {
    native_bridge::Bytes out;out.add({0xb9});out.number<uint32_t>(capacity);
    out.absolute(2,buffer);out.absolute(0,original);out.add({0xff,0xe0});
    return code.function(out);
}
inline uintptr_t worker_refresh(native_bridge::Code& code,uintptr_t scheduled,uintptr_t continuation) {
    native_bridge::Bytes out;out.add({0x41,0x53,0x49,0xbe});out.number(scheduled+64);
    out.add({0x49,0xbf});out.number(scheduled);
    out.add({0x49,0xbb});out.number(continuation);
    out.add({0x4c,0x89,0x5c,0x24,8,0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
struct State {
    native_bridge::Code code;
    unsigned char* storage{};
    zone_index_migration::Migration migration;
    std::vector<weapon_patch::Edit> edits;
    std::array<unsigned char,65*96+64*176+64*65+64*88> original_tables{};
    uint32_t initial_loaded{},initial_scheduled{};
    // One past the highest slot index the native allocator has reached.
    uint32_t scan_limit{65};
    bool captured{};
    const uint32_t* native_loaded{};
    weapon_patch::Transaction transaction;
    std::atomic<bool> active{};
    State()=default;
    State(const State&)=delete;
    ~State(){if(storage)VirtualFree(storage,0,MEM_RELEASE);}
    uintptr_t table(unsigned index) const{return reinterpret_cast<uintptr_t>(storage)+tables[index].offset;}
    bool room_for_batch(uint32_t count) const {
        return native_loaded && *native_loaded<=capacity && count<=capacity-*native_loaded;
    }
    template<class Read> bool capture(uintptr_t image,Read& read) {
        captured=false;scan_limit=65;
        if(active.load() || !storage || !read(0x939197c,&initial_loaded,4) || initial_loaded>64 ||
            !read(0x9917620,&initial_scheduled,4) || initial_scheduled>64 ||
            !read(tables[0].original,original_tables.data(),original_tables.size()))return false;
        for(uint32_t i=0;i<initial_loaded;++i) {
            uint16_t index{};memcpy(&index,original_tables.data()+tables[0].old_bytes+i*176,2);
            if(!index || index>64)return false;
        }
        uintptr_t head{};uint32_t allocated{};
        if(!read(zone_index_migration::free_head_rva,&head,8) || !read(zone_index_migration::allocated_rva,&allocated,4))return false;
        const auto* entries=reinterpret_cast<const unsigned char*>(image+zone_index_migration::pool_rva);
        // The pinned writable pool is retained in place; only its live-entry
        // padding is repurposed, and free-list pointers are never moved.
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(entries,&region,sizeof(region)) || region.State!=MEM_COMMIT ||
            (region.Protect&(PAGE_NOACCESS|PAGE_GUARD)) || reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize<
            reinterpret_cast<uintptr_t>(entries)+zone_index_migration::original_slots*zone_index_migration::entry_size ||
            !migration.capture({entries,zone_index_migration::original_slots*zone_index_migration::entry_size},
                reinterpret_cast<uintptr_t>(entries),head,allocated))return false;
        size_t offset=0;
        for(unsigned i=0;i<4;++i) {
            memset(reinterpret_cast<void*>(table(i)),0,tables[i].bytes);
            memcpy(reinterpret_cast<void*>(table(i)),original_tables.data()+offset,tables[i].old_bytes);offset+=tables[i].old_bytes;
        }
        captured=true;return true;
    }
    bool activate(uintptr_t image) {
        if(!captured || active.load() || !migration.activate({reinterpret_cast<unsigned char*>(image+zone_index_migration::pool_rva),
            zone_index_migration::original_slots*zone_index_migration::entry_size}))return false;
        active.store(true);return true;
    }
    bool initial_restore(uintptr_t image) {
        if(!active.load() || !migration.restore({reinterpret_cast<unsigned char*>(image+zone_index_migration::pool_rva),
            zone_index_migration::original_slots*zone_index_migration::entry_size}))return false;
        active.store(false);return true;
    }
    bool prepare(uintptr_t image,bool legacy) {
        if(storage || !code.prepare(image) || !migration.prepare())return false;
        storage=allocate_storage(image,legacy);
        if(!storage)return false;
        native_loaded=reinterpret_cast<const uint32_t*>(image+0x939197c);
        edits.reserve(std::size(zone_profile::sites));
        for(const auto& site:zone_profile::sites) {
            weapon_patch::Edit edit{legacy?site.legacy:site.current,site.size,
                legacy?site.legacy_original:site.original,legacy?site.legacy_replacement:site.replacement};
            uintptr_t bridge{};
            switch(site.kind) {
            case zone_profile::Kind::fixed:break;
            case zone_profile::Kind::relative:
                relative(edit,site.operand,table(site.table)+site.field,image+edit.rva+edit.size);break;
            case zone_profile::Kind::image_relative: {
                const auto delta=static_cast<int64_t>(table(site.table)+site.field)-static_cast<int64_t>(image);
                if(delta<INT32_MIN || delta>INT32_MAX || site.operand+4>edit.size)return false;
                const auto value=static_cast<int32_t>(delta);
                memcpy(edit.replacement.data()+site.operand,&value,4);
                break;
            }
            case zone_profile::Kind::comparison:
                bridge=edit.rva==allocator_site?allocator_comparison(code,site.operand,image+site.target,&scan_limit):
                    comparison(code,site.operand,image+site.target,&scan_limit);
                break;
            case zone_profile::Kind::schedule_comparison:bridge=schedule_comparison(code,image+site.target);break;
            case zone_profile::Kind::diagnostic_producer:bridge=diagnostic_producer(code,table(site.table),image+site.target);break;
            case zone_profile::Kind::diagnostic_consumer:
                relative(edit,3,table(site.table),image+edit.rva+7);break;
            case zone_profile::Kind::worker_refresh:bridge=worker_refresh(code,table(site.table),image+site.target);break;
            }
            if(bridge) {
                std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));edit.replacement[0]=0xe8;
                relative(edit,1,bridge,image+edit.rva+5);
            }
            edits.push_back(edit);
        }
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
