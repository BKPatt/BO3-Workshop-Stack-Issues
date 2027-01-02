#pragma once
#include "asset_capacity.hpp"
#include <windows.h>
#include <span>
#include <cstring>

namespace material_capacity {
inline constexpr uint32_t original_slots=22528,maximum_slots=65535,header_size=672;
inline constexpr uint32_t pool_rva=0x661b900,distance_rva=0x106ae100;
inline constexpr size_t granularity=0x10000;
inline constexpr size_t round_pages(size_t bytes) {return (bytes+granularity-1)&~(granularity-1);}

// Additional headers have a stable reservation. Original headers and IDs never
// move. The complete coordinated reader patch must be active before grow().
class Storage {
    unsigned char* original_{};
    unsigned char* extra_{};
    uint32_t* distance_{};
    size_t committed_{};
    uint32_t capacity_{};
public:
    Storage()=default;
    Storage(const Storage&)=delete;
    ~Storage() {
        if(extra_)VirtualFree(extra_,0,MEM_RELEASE);
        if(distance_)VirtualFree(distance_,0,MEM_RELEASE);
    }
    bool prepare(std::span<unsigned char> original,std::span<const uint32_t> distances) {
        if(original_ || !original.data() || !distances.data() || original.size()!=size_t{original_slots}*header_size ||
           distances.size()!=original_slots || reinterpret_cast<uintptr_t>(original.data())%8)return false;
        auto extra=static_cast<unsigned char*>(VirtualAlloc(nullptr,round_pages(size_t{maximum_slots-original_slots}*header_size),
            MEM_RESERVE,PAGE_READWRITE));
        if(!extra)return false;
        auto values=static_cast<uint32_t*>(VirtualAlloc(nullptr,round_pages(size_t{maximum_slots}*4),
            MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!values){VirtualFree(extra,0,MEM_RELEASE);return false;}
        memset(values,0x7f,size_t{maximum_slots}*4);
        memcpy(values,distances.data(),distances.size_bytes());
        original_=original.data();extra_=extra;distance_=values;capacity_=original_slots;
        return true;
    }
    unsigned char* original() const {return original_;}
    unsigned char* extra() const {return extra_;}
    uint32_t* distances() const {return distance_;}
    uint32_t capacity() const {return capacity_;}
    const uint32_t* capacity_address() const {return &capacity_;}
    size_t committed() const {return committed_;}
    void* at(uint32_t index) const {
        if(index>=capacity_)return nullptr;
        return index<original_slots?original_+size_t{index}*header_size:extra_+size_t{index-original_slots}*header_size;
    }
    uint32_t index_of(const void* pointer) const {
        const auto address=reinterpret_cast<uintptr_t>(pointer);
        for(const bool added:{false,true}) {
            const auto start=reinterpret_cast<uintptr_t>(added?extra_:original_);
            const auto count=added?capacity_-original_slots:original_slots;
            if(start && address>=start && address-start<size_t{count}*header_size && (address-start)%header_size==0)
                return (added?original_slots:0)+static_cast<uint32_t>((address-start)/header_size);
        }
        return UINT32_MAX;
    }
    template<class Commit>
    bool grow(asset_capacity::Pool& pool,uint64_t physical,uint64_t commit,uint64_t total,Commit reserve) {
        (void)physical;
        if(!extra_ || pool.original!=original_ || pool.item_size!=header_size || pool.singleton || pool.free_head ||
           pool.capacity!=static_cast<int32_t>(capacity_) || pool.allocated!=pool.capacity || capacity_>=maximum_slots)return false;
        // MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file
        // cache and routinely drops below 1 GiB during .ff/.xpak streaming even
        // when several GiB of Standby RAM and commit charge remain available.
        const auto headroom=std::min<uint64_t>(1024ull*1024*1024,total/8);
        if(commit<=headroom)return false;
        const auto budget=(commit-headroom)/8;
        auto count=static_cast<uint32_t>(std::min<uint64_t>({std::max<uint32_t>(128,capacity_/2),
            budget/header_size,maximum_slots-capacity_}));
        for(;count;count=count==1?0:std::max<uint32_t>(1,count/2)) {
            const auto next=capacity_+count;
            const auto bytes=round_pages(size_t{next-original_slots}*header_size);
            if(bytes-committed_>budget || (bytes>committed_ && !reserve(extra_+committed_,bytes-committed_)))continue;
            auto first=extra_+size_t{capacity_-original_slots}*header_size;
            memset(first,0,size_t{count}*header_size);
            for(uint32_t i=0;i<count;++i)*reinterpret_cast<void**>(first+size_t{i}*header_size)=
                i+1<count?first+size_t{i+1}*header_size:nullptr;
            // Publish reader capacity before native allocation can hand out a
            // new ID. The caller owns native DB serialization at exhaustion.
            committed_=bytes;
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&capacity_),static_cast<LONG>(next));
            pool.capacity=static_cast<int32_t>(next);pool.free_head=first;
            return true;
        }
        return false;
    }
    // Diagnostic only: publish `count` added headers ahead of the remaining
    // native free list, so ordinary loads use extended IDs. Same rules as grow().
    bool grow_front(asset_capacity::Pool& pool,uint32_t count) {
        if(!extra_ || pool.original!=original_ || pool.item_size!=header_size || pool.singleton ||
           pool.capacity!=static_cast<int32_t>(capacity_) || capacity_!=original_slots || committed_ ||
           !count || count>maximum_slots-capacity_)return false;
        const auto bytes=round_pages(size_t{count}*header_size);
        if(VirtualAlloc(extra_,bytes,MEM_COMMIT,PAGE_READWRITE)!=extra_)return false;
        memset(extra_,0,size_t{count}*header_size);
        for(uint32_t i=0;i<count;++i)*reinterpret_cast<void**>(extra_+size_t{i}*header_size)=
            i+1<count?extra_+size_t{i+1}*header_size:pool.free_head;
        committed_=bytes;
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&capacity_),static_cast<LONG>(capacity_+count));
        pool.capacity=static_cast<int32_t>(capacity_);pool.free_head=extra_;
        return true;
    }
    bool grow(asset_capacity::Pool& pool,uint64_t physical,uint64_t commit,uint64_t total) {
        return grow(pool,physical,commit,total,[](void* at,size_t bytes) {
            return VirtualAlloc(at,bytes,MEM_COMMIT,PAGE_READWRITE)==at;
        });
    }
};
}
