#pragma once
#include "sound_allocation_storage.hpp"
#include <mutex>
#include <vector>

namespace sound_heap {
// Audio pointers already handed to banks/streaming workers cannot move. Keep
// overflow outside the native first-fit ledger and release it on its exact free.
class Storage {
    std::mutex mutex_;
    std::vector<sound_allocation::Record> rows_;
    size_t bytes_{};
public:
    static bool valid(const sound_allocation::Record& row) noexcept {
        const auto* bytes=reinterpret_cast<const unsigned char*>(row.raw);
        for(uint32_t i=0;i<row.prefix;++i)if(bytes[i]!=0x55)return false;
        for(uint32_t i=0;i<row.suffix;++i)if(bytes[row.prefix+row.requested+i]!=0x66)return false;
        return true;
    }
    static void* commit(size_t bytes) noexcept {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        constexpr uint64_t headroom=1024ull*1024*1024;
        if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<=headroom ||
           bytes>memory.ullAvailPageFile-headroom)return nullptr;
        return VirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    }
    template<class Allocate, class Free>
    uintptr_t allocate(const char* name,uint32_t requested,uint32_t alignment,Allocate alloc,Free free) {
        alignment=std::max(128u,alignment);
        const uint64_t total=uint64_t{requested}+uint64_t{alignment}*2;
        if(total>UINT32_MAX)return 0;
        std::lock_guard lock(mutex_);
        if(rows_.size()>=sound_allocation::maximum_rows || bytes_>SIZE_MAX-total)return 0;
        const auto raw=reinterpret_cast<uintptr_t>(alloc(static_cast<size_t>(total)));
        if(!raw)return 0;
        sound_allocation::Record row{};
        row.raw=raw;row.active=1;row.requested=requested;row.alignment=alignment;
        row.total=static_cast<uint32_t>(total);row.prefix=alignment-static_cast<uint32_t>(raw%alignment);
        row.aligned=raw+row.prefix;row.suffix=row.total-row.prefix-requested;
        if(name)strncpy_s(row.name,sizeof(row.name),name,_TRUNCATE);
        std::memset(reinterpret_cast<void*>(raw),0x55,row.prefix);
        std::memset(reinterpret_cast<void*>(row.aligned),0x33,requested);
        std::memset(reinterpret_cast<void*>(row.aligned+requested),0x66,row.suffix);
        try {rows_.push_back(row);}catch(...) {free(reinterpret_cast<void*>(raw));return 0;}
        bytes_+=row.total;return row.aligned;
    }
    uintptr_t allocate(const char* name,uint32_t bytes,uint32_t alignment) {
        return allocate(name,bytes,alignment,commit,[](void* p){VirtualFree(p,0,MEM_RELEASE);});
    }
    enum class Released { foreign, released, corrupt, failed };
    template<class Free> Released release(uintptr_t pointer,Free free) {
        std::lock_guard lock(mutex_);
        const auto found=std::find_if(rows_.begin(),rows_.end(),[&](const auto& r){return r.aligned==pointer;});
        if(found==rows_.end())return Released::foreign;
        if(!valid(*found))return Released::corrupt;
        if(!free(reinterpret_cast<void*>(found->raw)))return Released::failed;
        bytes_-=found->total;rows_.erase(found);return Released::released;
    }
    Released release(uintptr_t pointer) {
        return release(pointer,[](void* p){return VirtualFree(p,0,MEM_RELEASE)!=FALSE;});
    }
    bool validate() {std::lock_guard lock(mutex_);return std::all_of(rows_.begin(),rows_.end(),valid);}
    size_t bytes() {std::lock_guard lock(mutex_);return bytes_;}
    size_t count() {std::lock_guard lock(mutex_);return rows_.size();}
};

// Match the verified engine's first-fit search, including its interior gaps.
// No native rows or heap globals are changed by this decision.
inline bool fits(const sound_allocation::Record* rows,uint32_t count,uintptr_t base,
                 uint64_t heap_bytes,uint64_t requested) noexcept {
    if(!rows || !count || !base || heap_bytes>UINTPTR_MAX-base)return false;
    if(!rows[0].active)return requested<=heap_bytes;
    uintptr_t end=base;
    for(uint32_t i=0;i<count && rows[i].active;++i) {
        const auto& row=rows[i];
        if(row.raw<end || row.raw<base || row.raw>base+heap_bytes || row.total>base+heap_bytes-row.raw)return false;
        // Native code does not search before its first live row.
        if(i && requested<=row.raw-end)return true;
        end=row.raw+row.total;
    }
    return requested<=base+heap_bytes-end;
}

struct Context {
    Storage overflow;
    sound_allocation::Storage* ledger{};
    uintptr_t image{},allocate_gateway{},free_gateway{},validate_gateway{},error_address{};
    void(*report)(const char*,const char*,size_t,size_t){};
    using Allocate=uintptr_t(*)(const char*,uint32_t,uint32_t);
    using Free=void(*)(uintptr_t);
    using Validate=void(*)();
    using Error=void(*)(const char*,int,int,const char*,...);
    void error(const char* message) const {
        reinterpret_cast<Error>(error_address)("bo3_stack/sound",0,2,"%s",message);
    }
    __declspec(noinline) static uintptr_t allocate(Context* self,const char* name,uint32_t bytes,uint32_t alignment) {
        self->ledger->touched.store(true,std::memory_order_release);
        const auto total=uint64_t{bytes}+uint64_t{std::max(128u,alignment)}*2;
        if(total>UINT32_MAX) {self->error("SOUND: allocation size is not representable");return 0;}
        if(self->ledger->capacity()==sound_allocation::maximum_rows &&
           std::all_of(self->ledger->rows(),self->ledger->rows()+self->ledger->capacity(),[](const auto& r){return r.active!=0;}))
            return reinterpret_cast<Allocate>(self->allocate_gateway)(name,bytes,alignment);
        const auto heap=reinterpret_cast<const uint64_t*>(self->image+0x1809bd80);
        if(fits(self->ledger->rows(),self->ledger->capacity(),heap[0],heap[1],total))
            return reinterpret_cast<Allocate>(self->allocate_gateway)(name,bytes,alignment);
        // Validate the original canaries before extending capacity. Allocation
        // failure and corruption remain terminal; never return an invalid block.
        if(!self->overflow.validate()) {self->error("SOUND: overflow allocation guard overwritten");return 0;}
        reinterpret_cast<Validate>(self->validate_gateway)();
        if(const auto result=self->overflow.allocate(name,bytes,alignment)) {
            if(self->report)self->report("allocate",name,bytes,self->overflow.bytes());
            return result;
        }
        self->error("SOUND: overflow allocation failed (system commit or tracking capacity exhausted)");return 0;
    }
    __declspec(noinline) static void free(Context* self,uintptr_t pointer) {
        self->ledger->touched.store(true,std::memory_order_release);
        const auto result=self->overflow.release(pointer);
        if(result==Storage::Released::foreign)reinterpret_cast<Free>(self->free_gateway)(pointer);
        else if(result==Storage::Released::released) {
            if(self->report)self->report("release","",0,self->overflow.bytes());
            validate(self);
        }
        else self->error(result==Storage::Released::corrupt?"SOUND: overflow allocation guard overwritten":"SOUND: overflow release failed");
    }
    __declspec(noinline) static void validate(Context* self) {
        if(!self->overflow.validate()) {self->error("SOUND: overflow allocation guard overwritten");return;}
        reinterpret_cast<Validate>(self->validate_gateway)();
    }
};
}
