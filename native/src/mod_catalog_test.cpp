#include "mod_catalog.hpp"
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Record { char title[100],internal_name[32],publisher_id[32],rest[0x4c8-164]; };
static_assert(sizeof(Record)==0x4c8);
struct Pool { uint32_t count,padding; Record records[64]; };
int main() {
    auto pool=std::make_unique<Pool>();
    const auto fill=[&](uint32_t count) {
        *pool=Pool{};pool->count=count;
        for(uint32_t i=0;i<count;++i)snprintf(pool->records[i].publisher_id,32,"%u",3000000000u+i);
    };
    const auto lookup=[&](const char* id)->const Record* {
        for(uint32_t i=0;i<pool->count;++i)if(!strcmp(pool->records[i].publisher_id,id))return &pool->records[i];
        return nullptr;
    };
    const auto begin=reinterpret_cast<uintptr_t>(pool.get()),end=begin+sizeof(Pool);
    const auto readable=[&](uintptr_t address,size_t size){return address>=begin && address+size<=end;};
    const auto header=reinterpret_cast<uintptr_t>(pool.get());
    size_t cases=0;
    // Any record locates the pool header.
    fill(40);
    for(const uint32_t known:{0u,1u,17u,39u}) {
        check(mod_catalog::locate<Record>(&pool->records[known],40,lookup,readable)==header,"Pool not located from a record");
        ++cases;
    }
    // A count that differs from the stored count (stale or another pool) is refused.
    check(!mod_catalog::locate<Record>(&pool->records[5],41,lookup,readable),"Wrong count accepted");++cases;
    check(!mod_catalog::locate<Record>(&pool->records[5],0,lookup,readable),"Empty count accepted");++cases;
    // A lookup that resolves a record outside this pool is refused.
    Record outside{};
    const auto stray=[&](const char* id)->const Record* {
        if(!strcmp(id,pool->records[7].publisher_id)){strcpy_s(outside.publisher_id,id);return &outside;}
        return lookup(id);
    };
    check(!mod_catalog::locate<Record>(&pool->records[3],40,stray,readable),"Foreign record accepted");++cases;
    // A missing or unterminated id is refused.
    fill(10);pool->records[4].publisher_id[0]=0;
    check(!mod_catalog::locate<Record>(&pool->records[2],10,lookup,readable),"Empty id accepted");++cases;
    fill(10);memset(pool->records[6].publisher_id,'7',32);
    check(!mod_catalog::locate<Record>(&pool->records[2],10,lookup,readable),"Unterminated id accepted");++cases;
    // A duplicate id resolves to its first copy, which is still in the pool.
    fill(10);strcpy_s(pool->records[8].publisher_id,pool->records[3].publisher_id);
    check(mod_catalog::locate<Record>(&pool->records[8],10,lookup,readable)==header,"Duplicate id refused");++cases;
    // Unreadable memory is never read.
    fill(10);
    const auto none=[](uintptr_t,size_t){return false;};
    check(!mod_catalog::locate<Record>(&pool->records[2],10,lookup,none),"Unreadable pool accepted");++cases;
    // A stale count matches no candidate header, including the real one.
    check(!mod_catalog::locate<Record>(&pool->records[2],3,lookup,readable),"Stale count accepted");++cases;
    printf("mod catalog: %zu cases passed\n",cases);
    return 0;
}
