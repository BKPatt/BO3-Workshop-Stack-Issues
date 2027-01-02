#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>

namespace sound_bank_storage {
inline constexpr uint32_t original_records=32,maximum_records=65535;
inline constexpr uint32_t invalid_index=UINT32_MAX;
inline constexpr size_t record_size=0x1278,granularity=0x10000;
struct Record {
    uintptr_t bank;
    std::array<unsigned char,record_size-sizeof(uintptr_t)> state;
};
static_assert(sizeof(Record)==record_size && alignof(Record)==8);
inline constexpr size_t round_pages(size_t bytes) {return (bytes+granularity-1)&~(granularity-1);}

// MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file cache
// and routinely drops below 1 GiB during .ff/.xpak streaming even when several
// GiB of Standby RAM and commit charge remain available.
inline uint32_t growth_count(uint32_t capacity,uint64_t physical,uint64_t commit,uint64_t total) {
    (void)physical;
    if(capacity<original_records || capacity>=maximum_records)return 0;
    const auto reserve=std::min<uint64_t>(1024ull*1024*1024,total/8);
    if(commit<=reserve)return 0;
    const auto budget=(commit-reserve)/8;
    return static_cast<uint32_t>(std::min<uint64_t>({std::max<uint32_t>(128,capacity/2),
        budget/record_size,maximum_records-capacity}));
}

// Component for the coordinated sound-bank patch, not independently enabled.
// Native records stay in place because asynchronous audio work can retain their
// addresses. Only additional records use this component's stable reservation.
// Every caller must hold the native sound/database synchronization; this class
// neither acquires that lock nor changes native ownership of individual slots.
class Storage {
    Record* original_{};
    Record* extra_{};
    Record* last_{};
    std::unique_ptr<Record[]> sort_buffer_;
    uint32_t sort_capacity_{};
    size_t committed_{};
    alignas(4) uint32_t capacity_{};
public:
    Storage()=default;
    Storage(const Storage&)=delete;
    Storage& operator=(const Storage&)=delete;
    ~Storage() {if(extra_)VirtualFree(extra_,0,MEM_RELEASE);}
    bool prepare(std::span<Record> records) {
        if(original_ || extra_ || records.size()!=original_records || !records.data() ||
            reinterpret_cast<uintptr_t>(records.data())%alignof(Record) ||
            reinterpret_cast<uintptr_t>(records.data())>UINTPTR_MAX-records.size_bytes())return false;
        auto extra=static_cast<Record*>(VirtualAlloc(nullptr,
            round_pages(size_t{maximum_records-original_records}*record_size),MEM_RESERVE,PAGE_READWRITE));
        if(!extra)return false;
        original_=records.data();extra_=extra;capacity_=original_records;last_=original_+original_records-1;
        return true;
    }
    uint32_t capacity() const {return capacity_;}
    const uint32_t* capacity_address() const {return &capacity_;}
    Record* original() const {return original_;}
    Record* extra() const {return extra_;}
    Record* const* last_address() const {return &last_;}
    size_t committed() const {return committed_;}
    size_t sort_bytes() const {return size_t{sort_capacity_}*record_size;}
    Record* at(uint32_t index) const {
        if(index>=capacity_)return nullptr;
        return index<original_records?original_+index:extra_+(index-original_records);
    }
    uint32_t index_of(const Record* record) const {
        if(!original_ || !record)return invalid_index;
        const auto address=reinterpret_cast<uintptr_t>(record);
        const auto native=reinterpret_cast<uintptr_t>(original_);
        const auto added=reinterpret_cast<uintptr_t>(extra_);
        if(address>=native && address-native<size_t{original_records}*record_size &&
            (address-native)%record_size==0)return static_cast<uint32_t>((address-native)/record_size);
        if(address>=added && address-added<size_t{capacity_-original_records}*record_size &&
            (address-added)%record_size==0)return original_records+static_cast<uint32_t>((address-added)/record_size);
        return invalid_index;
    }
    // Native loops advance fields inside each record. Translate just the
    // original/extension boundary, without moving any original/live record.
    uintptr_t advance(uintptr_t address,size_t field=0) const {
        if(!original_ || field>=record_size || address>UINTPTR_MAX-record_size)return 0;
        const auto next=address+record_size;
        const auto boundary=reinterpret_cast<uintptr_t>(original_)+size_t{original_records}*record_size+field;
        return next==boundary && capacity_>original_records?reinterpret_cast<uintptr_t>(extra_)+field:next;
    }
    uintptr_t retreat(uintptr_t address,size_t field=0) const {
        if(!original_ || field>=record_size || address<record_size)return 0;
        if(capacity_>original_records && address==reinterpret_cast<uintptr_t>(extra_)+field)
            return reinterpret_cast<uintptr_t>(original_)+size_t{original_records-1}*record_size+field;
        return address-record_size;
    }
    // BO3's loader already sorts record contents at a specific lifecycle point.
    // Preserve both its comparator and sorting algorithm, including equal-key
    // permutations. The inspected comparator only reads bank and priority, so
    // staging complete records does not change comparisons. Growth reserves
    // scratch before publishing capacity; sorting never allocates mid-load.
    // The caller still owns native sort timing and locking.
    using Compare=int(*)(const void*,const void*);
    template<class NativeSort> bool sort(Compare compare,NativeSort native_sort) {
        if(!original_ || !compare)return false;
        if(capacity_==original_records) {
            native_sort(original_,capacity_,record_size,compare);
            return true;
        }
        if(sort_capacity_<capacity_)return false;
        for(uint32_t i=0;i<capacity_;++i)std::memcpy(&sort_buffer_[i],at(i),record_size);
        native_sort(sort_buffer_.get(),capacity_,record_size,compare);
        for(uint32_t i=0;i<capacity_;++i)std::memcpy(at(i),&sort_buffer_[i],record_size);
        return true;
    }
    uint32_t find_free() const {
        for(uint32_t i=0;i<capacity_;++i)if(!at(i)->bank)return i;
        return invalid_index;
    }
    template<class Commit,class Allocate>
    bool ensure_slots(uint32_t required,uint64_t physical,uint64_t commit_available,uint64_t total,
        Commit commit,Allocate allocate) {
        if(!original_ || !required || required>2)return false;
        uint32_t free{};
        for(uint32_t i=0;i<capacity_ && free<required;++i)if(!at(i)->bank)++free;
        if(free>=required)return true;
        auto count=growth_count(capacity_,physical,commit_available,total);
        const auto reserve=std::min<uint64_t>(1024ull*1024*1024,total/8);
        const auto page_budget=commit_available>reserve?(commit_available-reserve)/8:0;
        for(;count>=required-free && count;count=count==1?0:count/2) {
            const auto next=capacity_+count;
            const auto needed=round_pages(size_t{next-original_records}*record_size);
            const auto commit_bytes=needed>committed_?needed-committed_:0;
            const auto sort_allocation=size_t{next}*record_size;
            if(sort_allocation>page_budget || commit_bytes>page_budget-sort_allocation)continue;
            std::unique_ptr<Record[]> buffer(allocate(next));
            if(!buffer)continue;
            if(needed>committed_ &&
                !commit(reinterpret_cast<unsigned char*>(extra_)+committed_,needed-committed_))continue;
            committed_=std::max(committed_,needed);
            sort_buffer_=std::move(buffer);sort_capacity_=next;
            last_=extra_+(next-original_records-1);
            // Committed pages are zero before the enlarged bound is visible.
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&capacity_),static_cast<LONG>(next));
            return true;
        }
        return false;
    }
    template<class Commit>
    bool ensure_spare(uint64_t physical,uint64_t commit_available,uint64_t total,Commit commit) {
        return ensure_slots(1,physical,commit_available,total,commit,
            [](uint32_t count){return new(std::nothrow) Record[count];});
    }
    bool ensure_slots(uint32_t required) {
        MEMORYSTATUSEX memory{sizeof(memory)};
        if(!GlobalMemoryStatusEx(&memory))return false;
        return ensure_slots(required,memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys,
            [](void* address,size_t bytes){return VirtualAlloc(address,bytes,MEM_COMMIT,PAGE_READWRITE)!=nullptr;},
            [](uint32_t count){return new(std::nothrow) Record[count];});
    }
    bool ensure_spare() {return ensure_slots(1);}
};
}
