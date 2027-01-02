#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace sound_allocation {
inline constexpr uint32_t original_rva=0x1809bd90,original_rows=128,stride=104,maximum_rows=262144;
struct Record {
    char name[64];
    uintptr_t raw,aligned;
    uint32_t active,requested,alignment,total,prefix,suffix;
};
static_assert(sizeof(Record)==stride && offsetof(Record,active)==0x50 && offsetof(Record,total)==0x5c);
class Storage {
    Record* rows_{};
    alignas(4) uint32_t capacity_=original_rows;
    alignas(8) std::array<uintptr_t,4> ends_{};
    bool captured_{};
public:
    std::atomic<bool> touched{};
    ~Storage(){if(rows_)VirtualFree(rows_,0,MEM_RELEASE);}
    bool prepare() noexcept {
        if(rows_)return false;
        rows_=static_cast<Record*>(VirtualAlloc(nullptr,size_t{maximum_rows}*stride,MEM_RESERVE,PAGE_READWRITE));
        if(!rows_ || !VirtualAlloc(rows_,size_t{original_rows}*stride,MEM_COMMIT,PAGE_READWRITE))return false;
        publish(original_rows);return true;
    }
    void publish(uint32_t count) noexcept {
        const auto end=address()+size_t{count}*stride;
        // Gap search stops at the final raw-pointer field; the other loops
        // compare one-past field addresses without dereferencing them.
        const std::array<uintptr_t,4> values{end-stride+0x40,end+0x5c,end+0x48,end+0x50};
        for(size_t n=0;n<values.size();++n)std::atomic_ref<uintptr_t>(ends_[n]).store(values[n],std::memory_order_release);
        std::atomic_ref<uint32_t>(capacity_).store(count,std::memory_order_release);
    }
    template<class Read> bool capture(uintptr_t image,Read& read) {
        if(!rows_ || captured_ || touched.load() || capacity()!=original_rows)return false;
        std::array<Record,original_rows> original{};std::array<uint64_t,2> heap{};
        if(!read(original_rva,original.data(),sizeof(original)) || !read(0x1809bd80,heap.data(),sizeof(heap)) ||
            !heap[0] || !heap[1] || heap[1]>UINTPTR_MAX-heap[0])return false;
        bool ended=false;uintptr_t previous_end=heap[0];
        for(const auto& row:original) {
            if(row.active>1)return false;
            if(!row.active){ended=true;continue;}
            if(ended || row.alignment<128 || row.raw<previous_end || row.raw<heap[0] || row.raw>heap[0]+heap[1] ||
                row.total>heap[0]+heap[1]-row.raw || uint64_t{row.requested}+uint64_t{row.alignment}*2!=row.total ||
                row.prefix!=row.alignment-row.raw%row.alignment || row.aligned!=row.raw+row.prefix ||
                uint64_t{row.prefix}+row.requested+row.suffix!=row.total)return false;
            previous_end=row.raw+row.total;
        }
        std::memcpy(rows_,original.data(),sizeof(original));captured_=true;(void)image;return true;
    }
    static constexpr bool within_budget(size_t bytes,uint64_t physical,uint64_t commit_available,uint64_t total) noexcept {
        (void)physical;
        // MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file
        // cache and routinely drops below 1 GiB during .ff/.xpak streaming even
        // when several GiB of Standby RAM and commit charge remain available.
        const auto reserve=std::min<uint64_t>(1024ull*1024*1024,total/8);
        if(commit_available<=reserve || bytes>(commit_available-reserve)/8)return false;
        return true;
    }
    static bool commit(void* at,size_t bytes) noexcept {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory) ||
            !within_budget(bytes,memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys))return false;
        return VirtualAlloc(at,bytes,MEM_COMMIT,PAGE_READWRITE)!=nullptr;
    }
    template<class Commit> bool ensure_free(Commit commit_pages) noexcept {
        touched.store(true,std::memory_order_release);
        if(!captured_)return false;
        const auto before=capacity();
        for(uint32_t n=0;n<before;++n)if(!rows_[n].active)return true;
        if(before>=maximum_rows)return false;
        const auto after=std::min(maximum_rows,before*2);
        if(!commit_pages(rows_+before,size_t{after-before}*stride))return false;
        std::memset(rows_+before,0,size_t{after-before}*stride);
        publish(after);return true;
    }
    bool ensure_free() noexcept{return ensure_free(commit);}
    bool reset_capture() noexcept {
        if(touched.load() || capacity()!=original_rows)return false;
        captured_=false;return true;
    }
    uintptr_t address() const noexcept{return reinterpret_cast<uintptr_t>(rows_);}
    Record* rows() const noexcept{return rows_;}
    uint32_t capacity() const noexcept{return std::atomic_ref<const uint32_t>(capacity_).load(std::memory_order_acquire);}
    uintptr_t capacity_address() const noexcept{return reinterpret_cast<uintptr_t>(&capacity_);}
    uintptr_t end_address(unsigned n) const noexcept{return n<ends_.size()?reinterpret_cast<uintptr_t>(&ends_[n]):0;}
    bool captured() const noexcept{return captured_;}
};
}
