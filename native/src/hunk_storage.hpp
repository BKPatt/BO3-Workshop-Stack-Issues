#pragma once
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

namespace hunk_storage {
inline constexpr uintptr_t headers_rva=0x166eae10;
inline constexpr size_t header_size=0xf68,header_count=11,inline_records=80,records_offset=0x40;
inline constexpr uint32_t maximum_records=std::numeric_limits<int32_t>::max();
inline constexpr size_t granularity=0x10000;
struct Record {uintptr_t name;std::array<uint64_t,5> allocations;};
static_assert(sizeof(Record)==48);
inline constexpr size_t round_pages(size_t bytes){return (bytes+granularity-1)&~(granularity-1);}
inline constexpr size_t reservation_size=round_pages(size_t{maximum_records}*sizeof(Record));

class Pool {
    Record* data_{};
    size_t committed_{};
public:
    Pool()=default;
    Pool(const Pool&)=delete;
    ~Pool(){if(data_)VirtualFree(data_,0,MEM_RELEASE);}
    bool prepare() {
        if(data_)return false;
        data_=static_cast<Record*>(VirtualAlloc(nullptr,reservation_size,MEM_RESERVE,PAGE_READWRITE));
        if(!data_)return false;
        if(!VirtualAlloc(data_,granularity,MEM_COMMIT,PAGE_READWRITE)) {
            VirtualFree(data_,0,MEM_RELEASE);data_=nullptr;return false;
        }
        committed_=granularity;return true;
    }
    Record* data() const{return data_;}
    size_t committed() const{return committed_;}
    template<class Commit> bool ensure(uint64_t index,Commit commit) {
        if(!data_ || index>=maximum_records || index>committed_/sizeof(Record))return false;
        const auto needed=round_pages((static_cast<size_t>(index)+1)*sizeof(Record));
        if(needed>committed_) {
            if(!commit(reinterpret_cast<unsigned char*>(data_)+committed_,needed-committed_))return false;
            committed_=needed;
        }
        return true;
    }
    bool ensure(uint64_t index) {
        return ensure(index,[](void* address,size_t bytes){return VirtualAlloc(address,bytes,MEM_COMMIT,PAGE_READWRITE)!=nullptr;});
    }
};

class Storage {
    std::array<Pool,header_count> pools_;
    std::array<Record*,header_count> pointers_{};
    uintptr_t headers_{};
    bool captured_{};
public:
    bool prepare(uintptr_t image) {
        headers_=image+headers_rva;
        for(size_t i=0;i<header_count;++i) {
            if(!pools_[i].prepare())return false;
            pointers_[i]=pools_[i].data();
        }
        return true;
    }
    uintptr_t headers() const{return headers_;}
    const auto& pointers() const{return pointers_;}
    const Pool& pool(size_t index) const{return pools_[index];}
    size_t committed() const {size_t total{};for(const auto& pool:pools_)total+=pool.committed();return total;}
    template<class Read> bool capture(Read read) {
        captured_=false;
        // Copy only the tracking records. Native headers, counts, allocators,
        // heap addresses and TLS ownership stay at their original addresses.
        std::array<unsigned char,header_count*header_size> snapshot{};
        if(!headers_ || !read(headers_,snapshot.data(),snapshot.size()))return false;
        for(size_t i=0;i<header_count;++i) {
            uint32_t count{};memcpy(&count,snapshot.data()+i*header_size+0x38,4);
            if(count>inline_records || !pointers_[i])return false;
        }
        for(size_t i=0;i<header_count;++i)
            memcpy(pointers_[i],snapshot.data()+i*header_size+records_offset,inline_records*sizeof(Record));
        captured_=true;return true;
    }
    template<class Commit> bool begin(void* header,uintptr_t name,Commit commit) {
        const auto address=reinterpret_cast<uintptr_t>(header);
        if(!captured_ || address<headers_ || address-headers_>=header_count*header_size ||
           (address-headers_)%header_size)return false;
        const auto slot=(address-headers_)/header_size;
        auto* bytes=static_cast<unsigned char*>(header);
        uint32_t count{};memcpy(&count,bytes+0x38,4);
        if(!pools_[slot].ensure(count,commit))return false;
        Record record{name,{}};memcpy(record.allocations.data(),bytes+0x10,sizeof(record.allocations));
        pointers_[slot][count]=record;
        memcpy(bytes,&name,8);++count;memcpy(bytes+0x38,&count,4);
        return true;
    }
    bool begin(void* header,uintptr_t name) {
        return begin(header,name,[](void* address,size_t bytes){return VirtualAlloc(address,bytes,MEM_COMMIT,PAGE_READWRITE)!=nullptr;});
    }
};
}
