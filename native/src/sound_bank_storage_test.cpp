#include "sound_bank_storage.hpp"
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
int main() {
    using namespace sound_bank_storage;
    constexpr uint64_t gib=1024ull*1024*1024;
    std::vector<Record> native(original_records);
    std::memset(native.data(),0x5a,native.size()*sizeof(Record));
    const auto before=native;
    const auto commit=[](void* address,size_t bytes) {
        return VirtualAlloc(address,bytes,MEM_COMMIT,PAGE_READWRITE)!=nullptr;
    };
    Storage storage;
    check(!storage.prepare({}) && !storage.prepare({native.data(),31}),"Wrong native record table accepted");
    check(storage.prepare(native) && !storage.prepare(native),"Storage initialization/ownership failed");
    check(storage.capacity()==32 && !storage.committed() && storage.find_free()==invalid_index &&
        *storage.last_address()==&native.back(),
        "Preparation changed occupied native records or committed extra memory");
    check(!storage.at(32) && storage.index_of(storage.extra())==invalid_index,
        "Uncommitted extension records became visible");
    check(storage.index_of(nullptr)==invalid_index &&
        storage.index_of(reinterpret_cast<Record*>(reinterpret_cast<unsigned char*>(native.data())+1))==invalid_index,
        "Misaligned record was assigned an index");
    bool original_sort=false;
    check(storage.sort(+[](const void*,const void*){return 0;},[&](void* base,size_t count,size_t stride,Storage::Compare compare) {
        original_sort=base==native.data() && count==32 && stride==record_size;
        std::qsort(base,count,stride,compare);
    }) && original_sort && !storage.sort_bytes() && std::memcmp(native.data(),before.data(),native.size()*record_size)==0,
        "Unexpanded sound sort allocated scratch or changed the native table path");
    const auto last_native=reinterpret_cast<uintptr_t>(&native.back());
    check(storage.advance(last_native)==last_native+record_size,"Unexpanded iterator changed its native end");
    size_t refused{};
    check(!storage.ensure_spare(8*gib,8*gib,16*gib,[&](void*,size_t){++refused;return false;}) &&
        refused==8 && storage.capacity()==32 && !storage.committed() && *storage.last_address()==&native.back(),
        "Commit failure published records or skipped fallback");
    constexpr uint64_t mib=1024ull*1024;
    check(!growth_count(32,8*gib,gib,16*gib) &&
        !growth_count(32,200*mib,512*mib,4*gib) &&
        growth_count(32,200*mib,512*mib+5*record_size*8,4*gib)==5 &&
        growth_count(32,445206528ull,6687375360ull,16*gib)==128 &&
        growth_count(32,445206528ull,gib+5*record_size*8,16*gib)==5,
        "Sound bank growth_count ignored Standby-cache or commit budget");
    check(!storage.ensure_spare(8*gib,gib,16*gib,commit) &&
        !storage.ensure_spare(445206528ull,gib,16*gib,commit) &&
        !storage.ensure_spare(200*mib,512*mib,4*gib,commit),"Commit headroom ignored");
    check(!storage.ensure_spare(8*gib,gib+record_size*8,16*gib,commit) && !storage.committed(),
        "Page rounding exceeded the available commit budget");
    {
        Storage tight;
        check(tight.prepare(native),"Prepare tight commit-budget sound storage");
        constexpr uint64_t minimum_page_budget=granularity+size_t{original_records+1}*record_size;
        check(!tight.ensure_spare(8*gib,gib+minimum_page_budget*8-1,16*gib,commit) && !tight.committed(),
            "Combined page-commit and sort-scratch budget overflowed");
        check(tight.ensure_spare(445206528ull,gib+minimum_page_budget*8,16*gib,commit) &&
            tight.capacity()==original_records+1 && tight.committed()==granularity,
            "Standby-cached physical RAM blocked partial commit-budget sound growth");
    }
    size_t commits{};
    check(!storage.ensure_slots(2,8*gib,8*gib,16*gib,[&](void*,size_t){++commits;return true;},
        [](uint32_t)->Record*{return nullptr;}) && !commits && storage.capacity()==32 &&
        !storage.committed() && !storage.sort_bytes() && std::memcmp(native.data(),before.data(),native.size()*record_size)==0,
        "Sort scratch failure published capacity, committed pages or changed live native state");
    std::vector<Record*> retained;
    while(storage.capacity()<4096) {
        const auto old_capacity=storage.capacity();
        check(storage.ensure_spare(445206528ull,6687375360ull,16*gib,commit),"Demand growth failed");
        check(storage.find_free()==old_capacity,"New free records did not follow occupied records");
        for(uint32_t i=old_capacity;i<storage.capacity();++i) {
            auto* record=storage.at(i);
            check(record && storage.index_of(record)==i,"Segmented index round trip failed");
            for(const auto byte:std::span(reinterpret_cast<const unsigned char*>(record),sizeof(Record)))
                check(byte==0,"New record state was not zero before publication");
            record->bank=0x10000000+static_cast<uintptr_t>(i)*8;
            std::memset(record->state.data(),static_cast<unsigned char>(i),record->state.size());
            retained.push_back(record);
        }
        check(storage.find_free()==invalid_index && !storage.at(storage.capacity()) && storage.sort_bytes()>=size_t{storage.capacity()}*record_size &&
            *storage.last_address()==storage.at(storage.capacity()-1),"Slot visibility exceeded committed capacity");
        for(uint32_t i=0;i<original_records;++i)
            check(storage.at(i)==&native[i],"Growth moved a native record retained by audio I/O");
        for(uint32_t i=original_records;i<storage.capacity();++i) {
            auto* record=storage.at(i);
            check(record==retained[i-original_records] && record->bank==0x10000000+static_cast<uintptr_t>(i)*8,
                "Growth moved or overwrote an occupied extension record");
            for(auto byte:record->state)check(byte==static_cast<unsigned char>(i),"Growth damaged native sound state");
        }
        check(std::memcmp(native.data(),before.data(),native.size()*sizeof(Record))==0,"Growth changed original records");
    }
    for(size_t field:{size_t{0},size_t{8},size_t{0x1268},record_size-1}) {
        check(storage.advance(last_native+field,field)==reinterpret_cast<uintptr_t>(storage.extra())+field,
            "Iterator did not cross the native/extension boundary");
        check(storage.advance(reinterpret_cast<uintptr_t>(storage.at(32))+field,field)==
            reinterpret_cast<uintptr_t>(storage.at(33))+field,"Extension iteration changed the field offset");
        check(storage.retreat(reinterpret_cast<uintptr_t>(storage.at(32))+field,field)==last_native+field &&
            storage.retreat(reinterpret_cast<uintptr_t>(storage.at(33))+field,field)==
                reinterpret_cast<uintptr_t>(storage.at(32))+field,"Reverse iteration crossed the wrong segment");
    }
    check(!storage.advance(last_native,record_size) && !storage.advance(UINTPTR_MAX),"Invalid iterator arithmetic accepted");
    const auto allocated=storage.committed();
    // Simulate completion/unload through addresses retained before growth.
    native[7].bank=0;
    check(storage.find_free()==7 && storage.ensure_spare(0,0,0,commit) && storage.committed()==allocated,
        "Native retained pointer could not release/reuse its original slot");
    native[7]=before[7];
    auto* released=retained[17];released->bank=0;
    check(storage.find_free()==49 && storage.ensure_spare(0,0,0,commit) && storage.at(49)==released &&
        storage.committed()==allocated,"Extension release/reuse moved a live record or grew unnecessarily");
    Storage fallback;
    check(fallback.prepare(native),"Fallback storage preparation failed");
    std::vector<size_t> attempts;
    check(fallback.ensure_spare(8*gib,8*gib,16*gib,[&](void* address,size_t bytes) {
        attempts.push_back(bytes);return bytes<=granularity && commit(address,bytes);
    }),"Smaller commit fallback failed");
    check(attempts.size()==5 && fallback.capacity()==40 && fallback.committed()==granularity,
        "Fallback capacity did not match actually committed zero pages");
    std::vector<Record> paired_native(32);for(auto& record:paired_native)record.bank=1;
    paired_native[17].bank=0;
    Storage paired;check(paired.prepare(paired_native),"Prepare paired allocation table");
    check(paired.ensure_spare(0,0,0,commit) && paired.capacity()==32,"Single free native slot was not reused");
    const auto allocate=[](uint32_t count){return new(std::nothrow) Record[count];};
    check(!paired.ensure_slots(2,0,0,0,commit,allocate) && paired.capacity()==32 && paired.find_free()==17,
        "Failed paired allocation changed existing capacity or free-slot ownership");
    check(paired.ensure_slots(2,8*gib,8*gib,16*gib,commit,allocate) && paired.capacity()==160 && paired.find_free()==17,
        "Paired bank allocation did not reserve both slots");
    paired.at(17)->bank=2;
    check(paired.find_free()==32 && paired.sort_bytes()==size_t{paired.capacity()}*record_size,
        "Paired bank allocation lost its second slot or sort scratch");
    // Compare full-record permutations against native qsort semantics: preserve
    // contents/identity, support duplicate priorities, and cross both segments.
    for(unsigned pass=0;pass<3;++pass) {
        for(uint32_t i=0;i<storage.capacity();++i) {
            auto* record=storage.at(i);record->bank=i+1;
            std::memset(record->state.data(),static_cast<unsigned char>(i),record->state.size());
            const uint32_t priority=pass==0?storage.capacity()-i:pass==1?i:(i*1103515245u+12345u)%17;
            std::memcpy(record->state.data(),&priority,sizeof(priority));
        }
        std::vector<bool> seen(storage.capacity());
        const auto compare=+[](const void* left,const void* right) {
            const auto* a=static_cast<const Record*>(left);const auto* b=static_cast<const Record*>(right);
            uint32_t first{},second{};
            std::memcpy(&first,a->state.data(),4);std::memcpy(&second,b->state.data(),4);
            return first<second?-1:first>second?1:0;
        };
        // A caller supplies the native sorter in production. Use the CRT here
        // and verify its exact complete-record permutation, including ties.
        std::vector<Record> expected;for(uint32_t i=0;i<storage.capacity();++i)expected.push_back(*storage.at(i));
        std::qsort(expected.data(),expected.size(),record_size,compare);
        check(storage.sort(compare,std::qsort),"Segmented native-record sort failed");
        uint32_t previous{};
        for(uint32_t i=0;i<storage.capacity();++i) {
            const auto* record=storage.at(i);const auto identity=record->bank-1;
            check(identity<seen.size() && !seen[identity],"Sort lost or duplicated a complete sound record");
            seen[identity]=true;
            uint32_t priority{};std::memcpy(&priority,record->state.data(),4);
            check(!i || previous<=priority,"Native comparator order not preserved");previous=priority;
            for(size_t field=4;field<record->state.size();++field)
                check(record->state[field]==static_cast<unsigned char>(identity),"Sort separated bank identity from its I/O state");
            check(storage.index_of(record)==i && (i>=32 || record==&native[i]),"Sort moved the storage addresses");
            check(std::memcmp(record,&expected[i],record_size)==0,"Segmented sort changed the supplied sorter's tie permutation");
        }
    }
    check(growth_count(maximum_records-1,8*gib,8*gib,16*gib)==1 &&
        !growth_count(maximum_records,8*gib,8*gib,16*gib) &&
        !growth_count(UINT32_MAX,8*gib,8*gib,16*gib) &&
        !growth_count(0,8*gib,8*gib,16*gib),"Capacity bound arithmetic overflowed");
    std::cout<<"Sound loading storage grew 32 -> "<<storage.capacity()
        <<" records while preserving original/extension addresses, I/O state, segmented iteration, reuse and failure ownership.\n";
}
