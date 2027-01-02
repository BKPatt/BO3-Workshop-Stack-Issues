#include "asset_capacity.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <cstring>
void check(bool v,const char* m){if(!v){std::cerr<<m<<'\n';throw std::runtime_error(m);}}
int main() {
    using namespace asset_capacity;
    constexpr uint64_t gib=1024ull*1024*1024;
    alignas(void*) std::array<unsigned char,48> original{};
    original.fill(0x5a);
    Pool pool{original.data(),24,2,0,2,nullptr};
    const auto before=original;
    Storage storage;
    check(layouts.size()==91 && supported(80,131104) && !supported(80,131072),
        "Verified TTF header layout missing or truncated");
    check(!supported(9,264) && !supported(47,32) && !supported(54,32) && !supported(48,24) &&
        !supported(49,32) && !supported(0,0) && supported(47,24) && supported(54,24) && supported(48,32),"Unsupported type or header layout enabled");
    check(!growth_bytes(pool,8*gib,100,16*gib) && !growth_bytes(pool,8*gib,gib,16*gib) &&
        !growth_bytes(pool,4*gib,gib/2,4*gib),"Low-commit headroom ignored");
    check(growth_bytes(pool,100,8*gib,16*gib)==128*24 &&
        growth_bytes(pool,445206528ull,6687375360ull,16*gib)==128*24,
        "Standby-cached physical RAM refused small-pool growth");
    const auto bytes=growth_bytes(pool,8*gib,8*gib,16*gib);
    check(bytes==128*24,"Small-pool growth policy changed");
    check(!storage.grow(pool,bytes,[](size_t)->void*{return nullptr;}) && !pool.free_head && pool.capacity==2 && !storage.committed,"Allocation failure mutated the pool");
    check(storage.grow(pool,bytes),"First growth failed");
    check(pool.original==original.data() && original==before && pool.allocated==2 && pool.capacity==130,"Growth moved or overwrote live assets");
    check(!growth_bytes(pool,8*gib,8*gib,16*gib) && !storage.grow(pool,bytes),"Non-exhausted pool grew again");
    std::vector<void*> live;
    for(int i=0;i<128;i++) {
        auto item=pool.free_head;check(item!=nullptr,"Free list truncated");
        pool.free_head=*static_cast<void**>(item);++pool.allocated;
        std::memset(item,0x31,24);live.push_back(item);
    }
    check(!pool.free_head && pool.allocated==pool.capacity,"Free-list termination or counts incorrect");
    check(storage.grow(pool,growth_bytes(pool,8*gib,8*gib,16*gib)),"Repeated demand did not grow");
    for(auto item:live)check(static_cast<unsigned char*>(item)[0]==0x31,"Later growth damaged live headers");
    // Model the inspected engine's free-list push/pop without moving headers.
    auto released=live.back();*static_cast<void**>(released)=pool.free_head;pool.free_head=released;--pool.allocated;
    check(pool.free_head==released,"Released extension header not reusable");
    pool.free_head=*static_cast<void**>(released);++pool.allocated;
    Pool singleton{original.data(),24,2,1,2,nullptr};
    check(!growth_bytes(singleton,8*gib,8*gib,16*gib) && !storage.grow(singleton,bytes),"Singleton changed");
    Pool invalid{original.data(),24,2,0,3,nullptr};
    check(!growth_bytes(invalid,8*gib,8*gib,16*gib) && !storage.grow(invalid,bytes),"Corrupt usage count accepted");
    Pool full{original.data(),24,INT32_MAX-16,0,INT32_MAX-16,nullptr};
    check(growth_bytes(full,8*gib,8*gib,16*gib)==16*24 && !storage.grow(full,bytes),"Final representable headers were rejected or capacity arithmetic overflowed");
    Storage final_storage;
    check(final_storage.grow(full,16*24) && full.capacity==INT32_MAX,"Final partial growth failed");
    Pool exhausted{original.data(),24,INT32_MAX,0,INT32_MAX,nullptr};
    check(!growth_bytes(exhausted,8*gib,8*gib,16*gib),"Representational overflow accepted");
    check(storage.committed==2*bytes && original==before,"Committed bytes or original contents changed");
    Storage fallback_storage;
    Pool fallback{original.data(),24,2,0,2,nullptr};
    std::vector<size_t> attempts;
    check(fallback_storage.grow_with_fallback(fallback,128*24,[&](size_t amount)->void* {
        attempts.push_back(amount);
        return amount<=3*24?std::calloc(1,amount):nullptr;
    }),"Smaller available allocation was rejected");
    check(attempts==std::vector<size_t>({128*24,64*24,32*24,16*24,8*24,4*24,2*24}) &&
        fallback.capacity==4 && fallback.allocated==2 && original==before,"Allocation fallback changed live headers or counts");
    // Start at BO3's real stringtable limit, write every byte of every new
    // header, and retain those headers through multiple independently sized
    // extensions. A 24-byte stride would corrupt the next free-list pointer.
    alignas(void*) std::array<unsigned char,220*32> tables{};
    tables.fill(0xa7);
    const auto tables_before=tables;
    Pool strings{tables.data(),32,220,0,220,nullptr};
    Storage string_storage;
    std::vector<void*> string_headers;
    for(const int expected:{348,522,783}) {
        const auto added=expected-strings.capacity;
        const auto growth=growth_bytes(strings,8*gib,8*gib,16*gib);
        check(growth==static_cast<size_t>(added)*32,"Stringtable growth used the wrong stride or count");
        check(!string_storage.grow(strings,growth,[](size_t)->void*{return nullptr;}) &&
            strings.capacity==expected-added && !strings.free_head,"Stringtable allocation failure mutated the pool");
        check(string_storage.grow(strings,growth),"Stringtable growth failed");
        for(int n=0;n<added;n++) {
            auto item=strings.free_head;check(item!=nullptr,"Stringtable free list truncated");
            strings.free_head=*static_cast<void**>(item);++strings.allocated;
            std::memset(item,0x6b,32);string_headers.push_back(item);
        }
        check(strings.capacity==expected && strings.allocated==expected && !strings.free_head,"Stringtable capacity/count mismatch");
        check(strings.original==tables.data() && tables==tables_before,"Stringtable growth moved original headers");
        for(auto header:string_headers)for(size_t n=0;n<32;n++)
            check(static_cast<unsigned char*>(header)[n]==0x6b,"Stringtable growth overlapped or damaged live headers");
    }
    check(string_storage.committed==(783-220)*32,"Stringtable byte accounting used a 24-byte stride");
    const auto retained=string_storage.committed;
    for(auto header:string_headers) {
        *static_cast<void**>(header)=strings.free_head;strings.free_head=header;--strings.allocated;
    }
    for(auto it=string_headers.rbegin();it!=string_headers.rend();++it) {
        check(strings.free_head==*it && !growth_bytes(strings,8*gib,8*gib,16*gib),"Unloaded stringtable header was not reusable");
        strings.free_head=*static_cast<void**>(*it);++strings.allocated;
    }
    check(!strings.free_head && strings.allocated==783 && string_storage.committed==retained,"Stringtable unload/reload grew or lost headers");
    check(!growth_bytes(strings,8*gib,gib,16*gib) && !growth_bytes(strings,445206528ull,gib,16*gib),
        "Stringtable commit reserve ignored");
    check(growth_bytes(strings,445206528ull,6687375360ull,16*gib)==size_t{391}*32 &&
        growth_bytes(strings,gib,8*gib,16*gib)==size_t{391}*32,
        "Standby-cached physical RAM capped or refused stringtable growth");
    const auto budget=gib+128*32*8;
    check(growth_bytes(strings,445206528ull,budget,16*gib)==128*32,"Stringtable commit budget ignored header size");
    check(growth_bytes(strings,445206528ull,budget-1,16*gib)==127*32,"Partial growth ignored the available commit budget");
    check(!string_storage.grow(strings,128*32+1),"Misaligned stringtable allocation accepted");
    for(const uint32_t size:{0u,8u,25u,264u,392u}) {
        auto bad=strings;bad.item_size=size;
        check(!growth_bytes(bad,8*gib,8*gib,16*gib) && !string_storage.grow(bad,4096),"Unknown header layout accepted");
    }
    auto too_large=strings;too_large.capacity=too_large.allocated=INT32_MAX-16;
    check(growth_bytes(too_large,8*gib,8*gib,16*gib)==16*32 && !string_storage.grow(too_large,128*32),"Stringtable final partial growth or overflow guard failed");
    Storage overflow;overflow.committed=std::numeric_limits<size_t>::max()-100;
    check(!overflow.grow(strings,128*32) && !strings.free_head && strings.capacity==783,"Retained-byte overflow mutated the pool");
    check(tables==tables_before && original==before,"Mixed header sizes damaged original assets");
    // Exercise the new strides at actual stock capacities. Storage from all
    // pools coexists, and every byte of each live header survives later growth.
    Storage mixed;
    for(const auto [type,size,initial]:{std::array{3,248,25200},std::array{32,2112,2148},
        std::array{22,16,25600},std::array{49,56,105},
        std::array{55,24,64},std::array{69,48,1024},std::array{70,32,64},
        std::array{85,24,32},std::array{99,24,2048},std::array{23,768,1536},
        std::array{31,544,128},std::array{56,2728,64},std::array{67,4096,32},
        std::array{12,720,2},std::array{13,136,2},std::array{14,80,2},std::array{15,72,2},
        std::array{17,40,32},std::array{18,536,70},std::array{27,1056,5},std::array{58,152,100},
        std::array{37,120,1},std::array{40,168,70},std::array{84,168,532},
        std::array{52,88,2},std::array{57,104,1},std::array{72,488,1},std::array{73,96,1},
        std::array{80,131104,48},std::array{82,576,550},std::array{97,104,2},std::array{98,72,2}}) {
        check(supported(type,size),"Verified metadata layout missing");
        std::vector<uint64_t> old(static_cast<size_t>(size)*initial/8,0x5a5a5a5a5a5a5a5aull);
        Pool metadata{old.data(),static_cast<uint32_t>(size),initial,0,initial,nullptr};
        std::vector<void*> headers;
        for(int pass=0;pass<3;++pass) {
            const auto capacity_before=metadata.capacity;
            const auto added=growth_bytes(metadata,8*gib,8*gib,16*gib);
            const auto retained_before=mixed.committed;
            check(!mixed.grow(metadata,added,[](size_t)->void*{return nullptr;}) &&
                metadata.capacity==capacity_before && !metadata.free_head && mixed.committed==retained_before,
                "Metadata allocation failure changed ownership/state");
            check(mixed.grow_with_fallback(metadata,added,type),"Metadata demand growth failed");
            while(metadata.free_head) {
                auto item=metadata.free_head;
                metadata.free_head=*static_cast<void**>(item);++metadata.allocated;
                for(int n=8;n<size;++n)check(static_cast<unsigned char*>(item)[n]==
                    (type==40 && n==160?2:0),"Typed native constructor defaults changed");
                memset(item,type,size);headers.push_back(item);
            }
            check(metadata.allocated==metadata.capacity && metadata.original==old.data(),"Metadata count/base changed");
            for(auto header:headers)for(int n=0;n<size;++n)
                check(static_cast<unsigned char*>(header)[n]==type,"Metadata stride or later growth damaged a live header");
        }
        const auto retained_before=mixed.committed;
        for(auto header:headers){*static_cast<void**>(header)=metadata.free_head;metadata.free_head=header;--metadata.allocated;}
        for(auto it=headers.rbegin();it!=headers.rend();++it) {
            check(!growth_bytes(metadata,8*gib,8*gib,16*gib) && metadata.free_head==*it,"Metadata release/reuse failed");
            metadata.free_head=*static_cast<void**>(*it);++metadata.allocated;
        }
        check(!metadata.free_head && metadata.allocated==metadata.capacity && mixed.committed==retained_before,"Metadata reload allocated unnecessarily");
        check(std::all_of(old.begin(),old.end(),[](uint64_t value){return value==0x5a5a5a5a5a5a5a5aull;}),"Original metadata changed");
        check(!growth_bytes(metadata,8*gib,gib,16*gib) &&
            growth_bytes(metadata,445206528ull,6687375360ull,16*gib)==growth_bytes(metadata,8*gib,8*gib,16*gib) &&
            growth_bytes(metadata,445206528ull,6687375360ull,16*gib)>0,
            "Metadata commit reserve or Standby-cache policy failed");
        check(!mixed.grow(metadata,128*size+1),"Misaligned metadata stride accepted");
    }
    Pool wrong_type{original.data(),168,2,0,2,nullptr};
    const auto before_wrong_type=mixed.committed;
    check(!mixed.grow_with_fallback(wrong_type,128*168,18) && !wrong_type.free_head &&
        wrong_type.capacity==2 && mixed.committed==before_wrong_type,"Mismatched typed initializer mutated pool");
    check(!allocate_headers(40,169) && !allocate_headers(40,0) && !allocate_headers(9,264),
        "Invalid typed header allocation accepted");
    std::cout<<"Supported header pools passed repeated exhaustion, full-header writes, unload/reuse, memory budgets, allocation fallback, and overflow guards.\n";
}
