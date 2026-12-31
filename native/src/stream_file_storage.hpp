#pragma once
#include <windows.h>
#include "near_memory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace stream_file_storage {
inline constexpr uint32_t native_slots=128,maximum_slots=65536,stride=344;
inline constexpr uint32_t records_rva=0x17481b90,cursor_rva=0x17481b7c;
// IDs remain native signed integers. Original records and all additional
// records keep their addresses for the entire streaming lifetime.
class Storage {
    unsigned char* extra_{};
    uintptr_t original_{};
    uint32_t* cursor_{};
    alignas(4) uint32_t capacity_=native_slots;
    alignas(4) uint32_t last_=native_slots-1;
    alignas(8) std::array<uintptr_t,2> ends_{};
public:
    Storage()=default;
    Storage(const Storage&)=delete;
    ~Storage(){if(extra_)VirtualFree(extra_,0,MEM_RELEASE);}
    static constexpr size_t extra_bytes=(maximum_slots-native_slots)*size_t{stride};
    template<class Os>
    static unsigned char* allocate_extra_with(const Os& os,uintptr_t image) noexcept {
        if(!image)return nullptr;
        // Native iterators use pointer `<` comparisons requiring extra_ > original_.
        if(image<=UINTPTR_MAX-0x70000000) {
            if(auto* memory=static_cast<unsigned char*>(
                    near_memory::allocate_with(os,image+0x20000000,image+0x70000000,image+0x70000000,
                                               extra_bytes,MEM_RESERVE))) {
                return memory;
            }
        }
        // Secondary above-image fallback: [image + 0x1fc00000, image + 0x7e000000),
        // then any gap immediately after BlackOps3.exe [image + 0x1d750000, image + 0x20000000).
        if(image<=UINTPTR_MAX-0x7e000000) {
            if(auto* memory=static_cast<unsigned char*>(
                    near_memory::allocate_with(os,image+0x1fc00000,image+0x7e000000-extra_bytes,image+0x7e000000,
                                               extra_bytes,MEM_RESERVE))) {
                return memory;
            }
        }
        if(image<=UINTPTR_MAX-0x20000000) {
            if(auto* memory=static_cast<unsigned char*>(
                    near_memory::allocate_with(os,image+0x1d750000,image+0x20000000-extra_bytes,image+0x20000000,
                                               extra_bytes,MEM_RESERVE))) {
                return memory;
            }
        }
        return nullptr;
    }
    bool prepare(uintptr_t image) noexcept {
        if(original_ || !image)return false;
        extra_=allocate_extra_with(near_memory::Windows{},image);
        if(!extra_)return false;
        original_=image+records_rva;cursor_=reinterpret_cast<uint32_t*>(image+cursor_rva);
        ends_={original_+native_slots*stride+0x108,original_+native_slots*stride+0x128};
        return true;
    }
    uintptr_t original() const noexcept{return original_;}
    uintptr_t extra() const noexcept{return reinterpret_cast<uintptr_t>(extra_);}
    uint32_t capacity() const noexcept{return std::atomic_ref<const uint32_t>(capacity_).load(std::memory_order_acquire);}
    uintptr_t last_address() const noexcept{return reinterpret_cast<uintptr_t>(&last_);}
    uintptr_t end_address(unsigned bank) const noexcept{return bank<2?reinterpret_cast<uintptr_t>(&ends_[bank]):0;}
    uintptr_t address(uint32_t index) const noexcept {
        if(!original_ || index>=capacity())return 0;
        return index<native_slots?original_+size_t{index}*stride:extra()+size_t{index-native_slots}*stride;
    }
    template<class Commit> bool grow(Commit commit) noexcept {
        const auto before=capacity();
        if(!original_ || before>=maximum_slots)return false;
        const auto after=std::min(maximum_slots,before*2);
        // Overlapping committed pages are intentional: 344-byte records cross
        // page boundaries. VirtualAlloc does not clear an already committed page.
        if(!commit(extra_+size_t{before-native_slots}*stride,size_t{after-before}*stride))return false;
        std::atomic_ref<uintptr_t>(ends_[0]).store(extra()+size_t{after-native_slots}*stride+0x108,std::memory_order_release);
        std::atomic_ref<uintptr_t>(ends_[1]).store(extra()+size_t{after-native_slots}*stride+0x128,std::memory_order_release);
        std::atomic_ref<uint32_t>(last_).store(after-1,std::memory_order_release);
        std::atomic_ref<uint32_t>(capacity_).store(after,std::memory_order_release);
        return true;
    }
    static bool commit(void* at,size_t size) noexcept{return VirtualAlloc(at,size,MEM_COMMIT,PAGE_READWRITE)!=nullptr;}
    bool grow() noexcept{return grow(commit);}
    // The unchanged caller holds BO3's streaming-file critical section (0x5c).
    // Keep its next-free cursor and one spare record; grow before consuming it.
    template<class Commit> int allocate(Commit commit) noexcept {
        auto count=capacity();
        if(!cursor_ || *cursor_>=count)return -1;
        const auto current=*cursor_;
        auto* record=reinterpret_cast<unsigned char*>(address(current));
        if(record[0x108])return -1;
        uint32_t next=current;
        for(uint32_t step=1;step<count;++step) {
            const auto index=(current+step)%count;
            if(!*reinterpret_cast<const unsigned char*>(address(index)+0x108)){next=index;break;}
        }
        if(next==current) {
            if(!grow(commit))return -1;
            next=count;
        }
        *cursor_=next;
        constexpr uint64_t invalid=UINT64_MAX,zero=0;
        std::memcpy(record+0x100,&invalid,8);std::memcpy(record+0x110,&zero,8);
        std::memcpy(record+0x118,&zero,8);std::memcpy(record+0x120,&invalid,8);
        record[0x109]=record[0x10a]=record[0x10b]=0;record[0x108]=1;
        return static_cast<int>(current);
    }
    int allocate() noexcept{return allocate(commit);}
    template<class Read> bool validate(Read read) const {
        uint32_t cursor{};std::array<unsigned char,native_slots*stride> records{};
        if(!original_ || capacity()!=native_slots || !read(original_,records.data(),records.size()) ||
            !read(reinterpret_cast<uintptr_t>(cursor_),&cursor,4) || cursor>=native_slots)return false;
        for(uint32_t i=0;i<native_slots;++i)for(unsigned field=0x108;field<=0x10b;++field)
            if(records[i*stride+field]>1)return false;
        return records[cursor*stride+0x108]==0;
    }
};
}
