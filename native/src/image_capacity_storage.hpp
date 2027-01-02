#pragma once
#include "asset_capacity.hpp"
#include <windows.h>
#include "near_memory.hpp"
#include <array>
#include <cstring>
#include <span>

namespace image_capacity {
inline constexpr uint32_t original_images=49152,maximum_images=65280,header_size=264;
inline constexpr uint32_t original_mips=original_images*4,maximum_mips=maximum_images*4;
inline constexpr uint32_t padded_mips=(maximum_mips+63)&~63u;
inline constexpr uint32_t pool_rva=0x74a9100,globals_rva=0x10698100;
inline constexpr uint32_t invalid_mip=0x3ffff;
static_assert(maximum_mips<invalid_mip);
static_assert(maximum_mips%1024==0); // Native 128-byte bitset and vector loops.
enum class Table : uint8_t {distance,previous_distance,sort_a,sort_b,image_bits,
    mip_bits_0,mip_bits_1,mip_bits_2,mip_bits_3,mip_bits_4,mip_bits_5,mip_bits_6,mip_bits_7,mip_bits_8,mip_bits_9,
    merge_scratch,count};
struct Layout {uint32_t rva,original_bytes,bytes,offset;uint8_t initial;};
inline constexpr auto layouts=[] {
    std::array<Layout,static_cast<size_t>(Table::count)> result{{
        {0x106c4100,original_mips*4,padded_mips*4,0,0x7f},
        {0x10784100,original_mips*4,padded_mips*4,0,0x7f},
        {0x10844100,original_mips*4,padded_mips*4,0,0},
        {0x10904100,(original_mips+64)*4,(padded_mips+64)*4,0,0},
        {0x109d5a00,original_images/8,((maximum_images+31)/32)*4,0,0},
        {0x109d7200,original_mips/8,padded_mips/8,0,0},
        {0x109dd200,original_mips/8,padded_mips/8,0,0},
        {0x109e3200,original_mips/8,padded_mips/8,0,0},
        {0x109e9200,original_mips/8,padded_mips/8,0,0},
        {0x109ef200,original_mips/8,padded_mips/8,0,0},
        {0x109f5200,original_mips/8,padded_mips/8,0,0},
        {0x109fb200,original_mips/8,padded_mips/8,0,0},
        {0x10a01200,original_mips/8,padded_mips/8,0,0},
        {0x10a07200,original_mips/8,padded_mips/8,0,0},
        {0x10a0d200,original_mips/8,padded_mips/8,0,0},
        // Native merge sort temporarily stores at most half the candidate IDs.
        // Keep the original adjacent mesh scratch at 0x10b12810 untouched.
        {0x10ab2800,original_mips/2*4,padded_mips/2*4,0,0},
    }};
    uint32_t offset{};
    for(auto& row:result){row.offset=offset;offset=(offset+row.bytes+63)&~63u;}
    return result;
}();
inline constexpr size_t storage_bytes=(layouts.back().offset+layouts.back().bytes+0xffff)&~size_t{0xffff};
inline constexpr size_t extra_bytes=(size_t{maximum_images-original_images}*header_size+0xffff)&~size_t{0xffff};

// Stable native header IDs and only the image-indexed streaming tables. Table
// relocation is not independently usable: every reader/reset/iterator must be
// patched before this storage can expose headers above the original range.
class Storage {
    unsigned char* original_{};
    unsigned char* extra_{};
    unsigned char* tables_{};
    uintptr_t image_{};
    uint32_t capacity_{};
    bool captured_{};
public:
    Storage()=default;
    Storage(const Storage&)=delete;
    ~Storage(){if(extra_)VirtualFree(extra_,0,MEM_RELEASE);if(tables_)VirtualFree(tables_,0,MEM_RELEASE);}
    template<class Os>
    static unsigned char* allocate_tables_with(const Os& os,uintptr_t image) noexcept {
        if(!image)return nullptr;
        if(image<=UINTPTR_MAX-0x70000000) {
            if(auto* memory=static_cast<unsigned char*>(
                    near_memory::allocate_with(os,image+0x30000000,image+0x70000000,image+0x70000000,
                                               storage_bytes,MEM_RESERVE|MEM_COMMIT))) {
                return memory;
            }
        }
        constexpr uintptr_t image_span=0x1fc00000;
        constexpr uintptr_t reach=0x7e000000;
        if(image>UINTPTR_MAX-image_span)return nullptr;
        const uintptr_t origin_min=image;
        const uintptr_t origin_max=image+image_span;
        const uintptr_t low=origin_max>reach
            ?std::max<uintptr_t>(near_memory::granularity,origin_max-reach)
            :near_memory::granularity;
        const uintptr_t limit=origin_min<=UINTPTR_MAX-reach
            ?origin_min+reach
            :(UINTPTR_MAX&~(near_memory::granularity-1));
        const size_t span=(storage_bytes+0xfff)&~size_t{0xfff};
        if(limit<=low || span>=limit-low)return nullptr;
        return static_cast<unsigned char*>(
            near_memory::allocate_with(os,low,limit-storage_bytes,limit,storage_bytes,MEM_RESERVE|MEM_COMMIT));
    }
    bool prepare(uintptr_t image) {
        if(image_ || !image)return false;
        tables_=allocate_tables_with(near_memory::Windows{},image);
        if(!tables_)return false;
        extra_=static_cast<unsigned char*>(VirtualAlloc(nullptr,extra_bytes,MEM_RESERVE,PAGE_READWRITE));
        if(!extra_){VirtualFree(tables_,0,MEM_RELEASE);tables_=nullptr;return false;}
        image_=image;original_=reinterpret_cast<unsigned char*>(image+pool_rva);capacity_=original_images;
        for(const auto& row:layouts)memset(tables_+row.offset,row.initial,row.bytes);
        return true;
    }
    template<class Read> bool capture(Read& read) {
        captured_=false;
        if(!image_ || capacity_!=original_images)return false;
        asset_capacity::Pool pool{};
        if(!read(image_+0x93883f0+9*32,&pool,sizeof(pool)) || pool.original!=original_ ||
           pool.item_size!=header_size || pool.capacity!=original_images || pool.singleton ||
           pool.allocated<0 || pool.allocated>pool.capacity)return false;
        for(const auto& row:layouts) {
            memset(tables_+row.offset,row.initial,row.bytes);
            if(!read(image_+row.rva,tables_+row.offset,row.original_bytes))return false;
        }
        // The image worklist is filled from both ends. Preserve the published
        // and in-progress tails (including native 64-entry sorting padding) at
        // the new end; the adjacent mesh queue at the old end stays untouched.
        std::array<uint32_t,4> counts{};
        if(!read(image_+0x10ab2720,counts.data(),sizeof(counts)) ||
           uint64_t{counts[0]}+counts[1]>original_mips ||
           uint64_t{counts[2]}+counts[3]>original_mips)return false;
        const auto tail=(std::max(counts[0],counts[2])+63)&~63u;
        const auto& queue=layouts[static_cast<size_t>(Table::sort_b)];
        if(tail && !read(image_+queue.rva+queue.original_bytes-size_t{tail}*4,
            tables_+queue.offset+queue.bytes-size_t{tail}*4,size_t{tail}*4))return false;
        captured_=true;return true;
    }
    uintptr_t original() const{return reinterpret_cast<uintptr_t>(original_);}
    uintptr_t extra() const{return reinterpret_cast<uintptr_t>(extra_);}
    uintptr_t table(Table kind) const {
        return static_cast<size_t>(kind)<layouts.size() && tables_?
            reinterpret_cast<uintptr_t>(tables_)+layouts[static_cast<size_t>(kind)].offset:0;
    }
    uintptr_t remap(uintptr_t native) const {
        if(!image_)return 0;
        for(const auto& row:layouts)if(native>=image_+row.rva && native-image_-row.rva<row.original_bytes)
            return reinterpret_cast<uintptr_t>(tables_)+row.offset+native-image_-row.rva;
        return 0;
    }
    uint32_t capacity() const{return capacity_;}
    const uint32_t* capacity_address() const{return &capacity_;}
    bool captured() const{return captured_;}
    uintptr_t address(uint32_t index) const {
        if(!image_ || index>=capacity_)return 0;
        return index<original_images?original()+size_t{index}*header_size:extra()+size_t{index-original_images}*header_size;
    }
    uint32_t index(uintptr_t pointer) const {
        if(!image_)return UINT32_MAX;
        if(pointer>=original() && pointer-original()<size_t{original_images}*header_size &&
           (pointer-original())%header_size==0)return static_cast<uint32_t>((pointer-original())/header_size);
        if(pointer>=extra() && pointer-extra()<size_t{capacity_-original_images}*header_size &&
           (pointer-extra())%header_size==0)return original_images+static_cast<uint32_t>((pointer-extra())/header_size);
        return UINT32_MAX;
    }
    template<class Commit> bool grow(asset_capacity::Pool& pool,uint64_t physical,uint64_t commit,uint64_t total,Commit allocate) {
        (void)physical;
        // MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file
        // cache and routinely drops below 1 GiB during .ff/.xpak streaming even
        // when several GiB of Standby RAM and commit charge remain available.
        const auto headroom=std::min<uint64_t>(1024ull*1024*1024,total/8);
        if(!captured_ || capacity_!=original_images || pool.original!=original_ || pool.item_size!=header_size ||
           pool.capacity!=original_images || pool.singleton || pool.free_head || pool.allocated!=pool.capacity ||
           commit<=headroom || extra_bytes>(commit-headroom)/8 || !allocate(extra_,extra_bytes))return false;
        memset(extra_,0,extra_bytes);
        for(size_t n=0;n<maximum_images-original_images;++n)*reinterpret_cast<void**>(extra_+n*header_size)=
            n+1<maximum_images-original_images?extra_+(n+1)*header_size:nullptr;
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&capacity_),maximum_images);
        pool.capacity=maximum_images;pool.free_head=extra_;return true;
    }
    bool grow(asset_capacity::Pool& pool,uint64_t physical,uint64_t commit,uint64_t total) {
        return grow(pool,physical,commit,total,[](void* at,size_t bytes){return VirtualAlloc(at,bytes,MEM_COMMIT,PAGE_READWRITE)==at;});
    }
};
}
