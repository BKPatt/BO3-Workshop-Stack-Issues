#include "page_arena.hpp"
#include <iostream>
#include <stdexcept>
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }

template<class T> T field(const unsigned char* record,size_t offset) {T value{};memcpy(&value,record+offset,sizeof(T));return value;}

int main() try {
    // A native page-pool record: kind 0, pool 0, memory type 0x7e, some
    // committed pages and occupied buckets that must not leak into the copy.
    std::vector<unsigned char> native(page_arena::record_size,0);
    const uint64_t marker=0x7ff79a93eae8,native_base=0x15016790000,native_capacity=0x480000000;
    memcpy(native.data()+8,&marker,8);memcpy(native.data()+page_arena::base_offset,&native_base,8);
    memcpy(native.data()+page_arena::capacity_offset,&native_capacity,8);
    const uint32_t memory_type=0x7e,committed=0x8e,occupied=0x9031;
    memcpy(native.data()+0x24,&memory_type,4);memcpy(native.data()+page_arena::committed_offset,&committed,4);
    for(size_t i=0;i<page_arena::buckets;++i)memcpy(native.data()+page_arena::buckets_offset+i*4,i%3?&page_arena::empty_bucket:&occupied,4);
    const auto original=native;

    std::vector<void*> reserved;
    const auto reserve=[&](size_t size){auto* p=VirtualAlloc(nullptr,size,MEM_RESERVE,PAGE_READWRITE);reserved.push_back(p);return p;};
    {
        page_arena::Arena arena;
        auto kind_two=native;kind_two[0]=2;
        check(!arena.allocate(1,1,kind_two.data(),page_arena::default_capacity,reserve) && reserved.empty(),"A non-page-pool allocator was overflowed");
        check(!arena.allocate(1,1,native.data(),page_arena::maximum_capacity+page_arena::page,reserve) &&
            !arena.allocate(1,1,native.data(),page_arena::page+1,reserve) && !arena.allocate(0,1,native.data(),page_arena::page,reserve) &&
            reserved.empty(),"An unaddressable reservation was accepted");
        check(!arena.owner(0x1000),"Owner reported before any reservation");

        const size_t capacity=size_t{1}<<30;
        const auto first=arena.allocate(44,0x123457,native.data(),capacity,reserve);
        check(first && reserved.size()==1 && first==reinterpret_cast<uintptr_t>(reserved[0]),"First block starts the reservation");
        check(native==original,"Native record changed");
        const auto record=reinterpret_cast<const unsigned char*>(arena.owner(first)-page_arena::owner_offset);
        check(field<uint32_t>(record,0)==0 && field<uint64_t>(record,8)==marker && field<uint32_t>(record,0x24)==memory_type,
            "Native record identity and memory type kept");
        check(field<uint64_t>(record,page_arena::base_offset)==first && field<uint64_t>(record,page_arena::capacity_offset)==capacity &&
            field<uint32_t>(record,page_arena::committed_offset)==0,"Overflow record describes only its own reservation");
        bool empty=true;for(size_t i=0;i<page_arena::buckets;++i)empty&=field<uint32_t>(record,page_arena::buckets_offset+i*4)==page_arena::empty_bucket;
        check(empty,"Overflow page hash starts empty");
        check(arena.owner(first+capacity-1)==arena.owner(first) && !arena.owner(first-1) && !arena.owner(first+capacity),
            "Owner lookup covers exactly the reservation");

        const auto second=arena.allocate(46,0x20000,native.data(),capacity,reserve);
        check(second==first+0x130000 && reserved.size()==1,"Blocks are page aligned and share one reservation");
        check(!arena.allocate(46,capacity,native.data(),capacity,reserve) && arena.used()==0x150000,"Exhausted reservation refused without moving");
        check(arena.retire(45)==0x20000 && arena.used()==0x123457,"Popped hunk released only its block");
        check(arena.allocate(46,1,native.data(),capacity,reserve)==second,"Released range reused");
        check(arena.retire(0)==0x123457+1 && arena.used()==0 && arena.allocate(1,1,native.data(),capacity,reserve)==first,
            "Cleared arena restarts at its base");
        check(arena.owner(first),"Record stays valid after retirement");
    }
    for(auto* p:reserved)VirtualFree(p,0,MEM_RELEASE);

    // Guarded lookup bytes differ only in the contains-check call.
    const auto current=page_arena::lookup(false),legacy=page_arena::lookup(true);
    size_t differences=0;for(size_t i=0;i<current.size();++i)differences+=current[i]!=legacy[i];
    check(differences==2 && current[54]==0xe8 && legacy[54]==0xe8,"Lookup profiles differ outside the contains-check call");
    int32_t current_call{},legacy_call{};memcpy(&current_call,current.data()+55,4);memcpy(&legacy_call,legacy.data()+55,4);
    check(page_arena::lookup_rva+59+current_call==0x20c3ac0 && page_arena::lookup_rva+59+legacy_call==0x20c4180,
        "Lookup calls the native contains check on each build");
    std::cout<<"page arena overflow passed\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<"\n";return 1;
}
