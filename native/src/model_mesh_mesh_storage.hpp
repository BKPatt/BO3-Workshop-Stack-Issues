#pragma once
#include "asset_capacity.hpp"
#include <windows.h>
#include "near_memory.hpp"
#include <array>
#include <cstring>

namespace model_mesh_mesh_storage {
inline constexpr uint32_t stride=120,original_slots=35840,slots=65535,table_slots=65536;
inline constexpr uint32_t header_rva=0x6201900,bitmap_rva=0x10a13200,counter_rva=0x10a21580;
inline constexpr uint32_t queue_rva=0x109c4200,stream_rva=0x10698100;
inline constexpr uint32_t scratch_rva=0x10b12810,table_count=19;
inline constexpr size_t bitmap_bytes=table_slots/8,counter_bytes=table_slots*4,queue_bytes=table_slots*2;
// The native merge sorter temporarily stores at most floor(count/2) uint16 IDs.
// Its original scratch is too small for the expanded candidate queue.
inline constexpr size_t scratch_bytes=table_slots;
inline constexpr size_t table_bytes=13*bitmap_bytes+4*counter_bytes+queue_bytes+scratch_bytes;
static_assert((slots/2)*sizeof(uint16_t)<=scratch_bytes);
class Storage {
    unsigned char* tables_{};
    std::unique_ptr<unsigned char[]> extra_;
    uintptr_t image_{};
    uint32_t capacity_=original_slots;
    bool activated_{};
public:
    ~Storage(){if(tables_)VirtualFree(tables_,0,MEM_RELEASE);}
    Storage()=default;
    Storage(const Storage&)=delete;
    static constexpr uint32_t original_rva(unsigned bank) noexcept {
        return bank<13?bitmap_rva+bank*(original_slots/8):
            bank<17?counter_rva+(bank-13)*(original_slots*4):bank==17?queue_rva:bank==18?scratch_rva:0;
    }
    static constexpr size_t original_bytes(unsigned bank) noexcept {
        return bank<13?original_slots/8:bank<17?original_slots*4:bank==17?original_slots*2:bank==18?original_slots:0;
    }
    static constexpr size_t bytes(unsigned bank) noexcept {
        return bank<13?bitmap_bytes:bank<17?counter_bytes:bank==17?queue_bytes:bank==18?scratch_bytes:0;
    }
    uintptr_t table(unsigned bank) const noexcept {
        const auto base=reinterpret_cast<uintptr_t>(tables_);
        return bank<13?base+bank*bitmap_bytes:bank<17?base+13*bitmap_bytes+(bank-13)*counter_bytes:
            bank==17?base+13*bitmap_bytes+4*counter_bytes:
            bank==18?base+13*bitmap_bytes+4*counter_bytes+queue_bytes:0;
    }
    static constexpr size_t rounded_table_bytes=(table_bytes+0xffff)&~size_t{0xffff};
    template<class Os>
    static unsigned char* allocate_tables_with(const Os& os,uintptr_t image) noexcept {
        if(!image)return nullptr;
        if(image<=UINTPTR_MAX-0x70000000) {
            if(auto* memory=static_cast<unsigned char*>(
                    near_memory::allocate_with(os,image+0x20000000,image+0x70000000,image+0x70000000,
                                               rounded_table_bytes,MEM_RESERVE|MEM_COMMIT))) {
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
        if(limit<=low || rounded_table_bytes>=limit-low)return nullptr;
        return static_cast<unsigned char*>(
            near_memory::allocate_with(os,low,limit-rounded_table_bytes,limit,rounded_table_bytes,MEM_RESERVE|MEM_COMMIT));
    }
    bool prepare(uintptr_t image) noexcept {
        if(image_ || !image)return false;
        tables_=allocate_tables_with(near_memory::Windows{},image);
        if(!tables_)return false;
        extra_.reset(new(std::nothrow) unsigned char[(slots-original_slots)*stride]{});
        if(!extra_){VirtualFree(tables_,0,MEM_RELEASE);tables_=nullptr;return false;}
        image_=image;return true;
    }
    bool activate(const asset_capacity::Pool& pool) noexcept {
        if(activated_ || !image_ || reinterpret_cast<uintptr_t>(pool.original)!=original() ||
            pool.capacity!=original_slots || pool.item_size!=stride || pool.singleton ||
            pool.allocated<0 || pool.allocated>pool.capacity)return false;
        for(unsigned bank=0;bank<table_count;++bank) {
            std::memset(reinterpret_cast<void*>(table(bank)),0,bytes(bank));
            std::memcpy(reinterpret_cast<void*>(table(bank)),reinterpret_cast<void*>(image_+original_rva(bank)),original_bytes(bank));
        }
        activated_=true;return true;
    }
    bool grow(asset_capacity::Pool& pool) noexcept {
        if(!activated_ || capacity_!=original_slots || reinterpret_cast<uintptr_t>(pool.original)!=original() ||
            pool.capacity!=original_slots || pool.item_size!=stride || pool.singleton || pool.free_head ||
            pool.allocated!=pool.capacity)return false;
        for(size_t n=0;n<slots-original_slots;++n) {
            auto* header=extra_.get()+n*stride;
            auto* next=n+1<slots-original_slots?header+stride:nullptr;
            std::memcpy(header,&next,sizeof(next));
        }
        capacity_=slots;pool.capacity=slots;pool.free_head=extra_.get();return true;
    }
    bool can_restore(const asset_capacity::Pool& pool) const noexcept {
        return capacity_==original_slots && reinterpret_cast<uintptr_t>(pool.original)==original() &&
            pool.capacity==original_slots && pool.item_size==stride && !pool.singleton;
    }
    void restore_tables() noexcept {
        if(activated_)for(unsigned bank=0;bank<table_count;++bank)
            std::memcpy(reinterpret_cast<void*>(image_+original_rva(bank)),reinterpret_cast<void*>(table(bank)),original_bytes(bank));
        activated_=false;
    }
    uintptr_t original() const noexcept{return image_+header_rva;}
    uintptr_t extra() const noexcept{return reinterpret_cast<uintptr_t>(extra_.get());}
    uint32_t capacity() const noexcept{return capacity_;}
    const uint32_t* capacity_address() const noexcept{return &capacity_;}
    uintptr_t address(uint32_t index) const noexcept {
        if(!image_ || index>=capacity_)return 0;
        return index<original_slots?original()+index*stride:extra()+static_cast<size_t>(index-original_slots)*stride;
    }
    uint32_t index(uintptr_t pointer) const noexcept {
        if(!image_)return UINT32_MAX;
        if(pointer>=original() && pointer-original()<original_slots*stride && (pointer-original())%stride==0)
            return static_cast<uint32_t>((pointer-original())/stride);
        if(pointer>=extra() && pointer-extra()<(capacity_-original_slots)*stride && (pointer-extra())%stride==0)
            return original_slots+static_cast<uint32_t>((pointer-extra())/stride);
        return UINT32_MAX;
    }
};
}
