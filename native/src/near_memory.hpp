#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdint>

// Storage and code that verified instructions address with signed 32-bit
// displacements must stay near the game image. Every caller names its exact
// window: the allocation starts in [low, high) and ends at or below limit.
//
// The first pass is the historical first-fit scan, so placement on Windows is
// unchanged whenever it succeeds. Wine/Proton can report a region as free
// while a host (Linux) mapping it does not track occupies its first address;
// a fixed VirtualAlloc there fails and the historical scan skipped the whole
// region. The fallbacks let the OS search the same window, then probe it at
// allocation granularity. None of them widens a caller's window.
namespace near_memory {
inline constexpr uintptr_t granularity=0x10000;

struct Stats {
    std::atomic<uint32_t> scanned{},bounded{},probed{},failed{};
};
inline Stats stats;

struct Windows {
    bool query(uintptr_t address,MEMORY_BASIC_INFORMATION& info) const noexcept {
        return VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info))!=0;
    }
    void* fixed(uintptr_t address,size_t bytes,DWORD type) const noexcept {
        return VirtualAlloc(reinterpret_cast<void*>(address),bytes,type,PAGE_READWRITE);
    }
    // VirtualAlloc2 with MEM_ADDRESS_REQUIREMENTS (Windows 10 1803+, Wine).
    // Declared locally so older SDK headers are not required.
    void* bounded(uintptr_t lowest,uintptr_t highest_end,size_t bytes,DWORD type) const noexcept {
        struct Requirements {void* lowest;void* highest;SIZE_T alignment;};
        struct Parameter {DWORD64 type;union {DWORD64 value;void* pointer;};};
        using Alloc2=void*(WINAPI*)(HANDLE,void*,SIZE_T,ULONG,ULONG,Parameter*,ULONG);
        static const auto function=[]() noexcept -> Alloc2 {
            for(const auto* name:{L"kernelbase.dll",L"kernel32.dll"})
                if(const auto module=GetModuleHandleW(name))
                    if(const auto address=GetProcAddress(module,"VirtualAlloc2"))return reinterpret_cast<Alloc2>(address);
            return nullptr;
        }();
        if(!function)return nullptr;
        Requirements requirements{reinterpret_cast<void*>(lowest),reinterpret_cast<void*>(highest_end),0};
        Parameter parameter{1,{}};parameter.pointer=&requirements; // MemExtendedParameterAddressRequirements
        return function(GetCurrentProcess(),nullptr,bytes,type,PAGE_READWRITE,&parameter,1);
    }
    void release(void* memory) const noexcept{VirtualFree(memory,0,MEM_RELEASE);}
};

template<class Os> void* allocate_with(const Os& os,uintptr_t low,uintptr_t high,uintptr_t limit,size_t bytes,DWORD type) noexcept {
    const auto fail=[]() noexcept -> void* {stats.failed.fetch_add(1);return nullptr;};
    if(!bytes || low>=high || limit<=low || bytes>limit-low)return fail();
    // Pass 1: historical first-fit scan (first aligned address of each free region).
    for(uintptr_t address=low;address<high;) {
        MEMORY_BASIC_INFORMATION info{};
        if(!os.query(address,info))break;
        const auto begin=reinterpret_cast<uintptr_t>(info.BaseAddress);
        if(info.RegionSize>UINTPTR_MAX-begin)break;
        const auto end=std::min(begin+info.RegionSize,limit);
        const auto aligned=(address+granularity-1)&~(granularity-1);
        if(info.State==MEM_FREE && aligned<high && end>=aligned && end-aligned>=bytes)
            if(auto* memory=os.fixed(aligned,bytes,type)){stats.scanned.fetch_add(1);return memory;}
        if(end<=address)break;
        address=end;
    }
    // Pass 2: let the OS search the identical window.
    const auto span=(bytes+0xfff)&~size_t{0xfff};
    if(span<bytes || span>limit-low)return fail();
    const auto lowest=(low+granularity-1)&~(granularity-1);
    const auto last_start=std::min(high-1,limit-span)&~(granularity-1);
    if(lowest>last_start)return fail();
    if(auto* memory=os.bounded(lowest,last_start+span-1,bytes,type)) {
        const auto at=reinterpret_cast<uintptr_t>(memory);
        if(at>=low && at<high && at<=limit-span){stats.bounded.fetch_add(1);return memory;}
        os.release(memory);
    }
    // Pass 3: probe every aligned address the OS reports free, stepping past
    // fixed-address refusals instead of skipping the remaining region.
    uint32_t refusals=0;
    for(uintptr_t address=lowest;address<=last_start && refusals<0x10000;) {
        MEMORY_BASIC_INFORMATION info{};
        if(!os.query(address,info))break;
        const auto begin=reinterpret_cast<uintptr_t>(info.BaseAddress);
        if(info.RegionSize>UINTPTR_MAX-begin)break;
        const auto end=begin+info.RegionSize;
        if(info.State==MEM_FREE && end>address && end-address>=span) {
            if(auto* memory=os.fixed(address,bytes,type)){stats.probed.fetch_add(1);return memory;}
            ++refusals;address+=granularity;continue;
        }
        if(end<=address)break;
        address=(end+granularity-1)&~(granularity-1);
    }
    return fail();
}

inline void* allocate(uintptr_t low,uintptr_t high,uintptr_t limit,size_t bytes,DWORD type=MEM_RESERVE|MEM_COMMIT) noexcept {
    return allocate_with(Windows{},low,high,limit,bytes,type);
}
}
