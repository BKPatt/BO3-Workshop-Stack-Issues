#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

// BO3 backs a package's page-pool block (allocator kind 0) with plain reserved
// address space. PMem_Alloc only advances the arena cursor; BO3 later commits
// and decommits the block's 64 KiB pages through a queue that finds the owning
// allocator by address (lookup_rva) and keeps them in that allocator's page
// hash. When the permanent package arena's page-pool allocator is full, a
// separate reservation with a copy of the native allocator record takes the
// block and the queue's owner lookup is extended to it. The native records,
// cursors, registered list and page pool are never moved or resized.
namespace page_arena {
inline constexpr uint32_t lookup_rva=0x1cf7ed0;
// Native allocator record: +0 kind, +0x10 base, +0x18 capacity, +0x20 page
// pool, +0x24 memory type, +0x28 committed pages, +0x2c page-hash buckets.
// The queue passes record+8 to the page functions.
inline constexpr size_t record_size=0x1038,owner_offset=8,base_offset=0x10,capacity_offset=0x18,
    committed_offset=0x28,buckets_offset=0x2c,buckets=1024;
inline constexpr uint32_t empty_bucket=0x7ffff;
inline constexpr size_t page=0x10000;
// Native page descriptors store a 19-bit page index relative to the base.
inline constexpr size_t maximum_capacity=size_t{0x7ffff}*page;
inline constexpr size_t default_capacity=size_t{24}<<30;
// The complete owner lookup; only the contains-check call differs (PMem code
// moved by 0x6c0 between the two Steam builds).
inline constexpr std::array<unsigned char,0x6d> lookup(bool legacy) {
    std::array<unsigned char,0x6d> bytes{
        0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0x05,0x3a,0x9e,
        0x99,0x0e,0x48,0x8d,0x1d,0x13,0x9e,0x99,0x0e,0x48,0x8b,0xf1,0x48,0x8d,0x3c,0xc3,0x48,0x3b,0xdf,0x74,
        0x1f,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00,0x48,0x8b,0x0b,0x48,0x8b,0xd6,0xe8,0xb5,0xbb,0x3c,0x00,0x84,
        0xc0,0x75,0x1b,0x48,0x83,0xc3,0x08,0x48,0x3b,0xdf,0x75,0xe8,0x33,0xc0,0x48,0x8b,0x5c,0x24,0x30,0x48,
        0x8b,0x74,0x24,0x38,0x48,0x83,0xc4,0x20,0x5f,0xc3,0x48,0x8b,0x03,0x48,0x8b,0x74,0x24,0x38,0x48,0x8b,
        0x5c,0x24,0x30,0x48,0x83,0xc4,0x20,0x5f,0xc3};
    if(legacy){bytes[55]=0x75;bytes[56]=0xc2;}
    return bytes;
}

class Arena {
    struct Block {uint32_t hunk;size_t begin,end;};
    std::mutex mutex;
    unsigned char* record{}; // Never freed: a queued page request may still name it.
    std::atomic<uintptr_t> base_{},end_{};
    size_t cursor{};
    std::vector<Block> blocks;
public:
    // The first block creates the reservation from the overflowed native
    // record, which must be a page-pool allocator. Blocks follow the native
    // hunk stack and are returned by retire() after their hunk is popped.
    template<class Reserve>
    uintptr_t allocate(uint32_t count,size_t bytes,const unsigned char* native,size_t capacity,Reserve reserve) {
        if(!count || !bytes || !native)return 0;
        std::lock_guard lock(mutex);
        if(!record) {
            uint32_t kind{};memcpy(&kind,native,4);
            if(kind || !capacity || capacity>maximum_capacity || capacity%page)return 0;
            auto* copy=new(std::nothrow) unsigned char[record_size];
            if(!copy)return 0;
            void* address=reserve(capacity);
            if(!address || reinterpret_cast<uintptr_t>(address)%page) {delete[] copy;return 0;}
            memcpy(copy,native,record_size);
            const auto start=reinterpret_cast<uintptr_t>(address);
            const uint32_t none{};
            memcpy(copy+base_offset,&start,8);memcpy(copy+capacity_offset,&capacity,8);memcpy(copy+committed_offset,&none,4);
            for(size_t i=0;i<buckets;++i)memcpy(copy+buckets_offset+i*4,&empty_bucket,4);
            record=copy;
            end_.store(start+capacity,std::memory_order_release);
            base_.store(start,std::memory_order_release);
        }
        size_t size{};memcpy(&size,record+capacity_offset,8);
        const auto begin=(cursor+page-1)&~(page-1);
        if(begin>size || bytes>size-begin)return 0;
        try {blocks.push_back({count-1,begin,begin+bytes});}
        catch(...) {return 0;}
        cursor=begin+bytes;
        return base_.load(std::memory_order_relaxed)+begin;
    }
    size_t retire(uint32_t count) {
        std::lock_guard lock(mutex);
        size_t released{};
        for(auto it=blocks.begin();it!=blocks.end();) {
            if(it->hunk>=count){released+=it->end-it->begin;it=blocks.erase(it);}
            else ++it;
        }
        cursor=0;
        for(const auto& block:blocks)cursor=(std::max)(cursor,block.end);
        return released;
    }
    // The record the native page functions expect for an address in this
    // reservation, or 0.
    uintptr_t owner(uintptr_t address) const {
        const auto start=base_.load(std::memory_order_acquire);
        if(!start || address<start || address>=end_.load(std::memory_order_acquire))return 0;
        return reinterpret_cast<uintptr_t>(record)+owner_offset;
    }
    size_t used() {std::lock_guard lock(mutex);return cursor;}
};
}
