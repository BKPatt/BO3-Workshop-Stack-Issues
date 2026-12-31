#include "zone_expansion.hpp"
#include "zone_quiescence.hpp"
#include "weapon_expansion.hpp"
#include "game_build.hpp"
#include "compat_transaction.hpp"
#include <bit>
#include <iostream>

namespace {
void check(bool value,const char* message){if(!value){std::cerr<<message<<'\n';throw std::runtime_error(message);}}
struct Image {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1e000000,MEM_RESERVE,PAGE_READWRITE));
    ~Image(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
    uintptr_t base() const{return reinterpret_cast<uintptr_t>(memory);}
    void write(uintptr_t rva,const void* bytes,size_t size) {
        check(VirtualAlloc(memory+rva,size,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=nullptr,"Commit native fixture");
        memcpy(memory+rva,bytes,size);FlushInstructionCache(GetCurrentProcess(),memory+rva,size);
    }
    void bytes(uintptr_t rva,std::initializer_list<unsigned char> bytes){write(rva,bytes.begin(),bytes.size());}
};
struct Probe {uint64_t input,rax,rbx,rcx,rdx,rdi,r11,branch,flags;};
constexpr uint64_t sentinel=0xabc123456789def0;
uintptr_t wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes out;
    out.add({0x53,0x57,0x41,0x57,0x49,0x89,0xcf}); // Save caller's RBX,RDI,R15; R15=probe.
    out.add({0x49,0x8b,7,0x48,0x89,0xc3,0x48,0x89,0xc1,0x48,0x89,0xc2,0x48,0x89,0xc7});
    out.add({0x49,0xbb});out.number(sentinel);
    out.add({0x49,0xba});out.number(sentinel);
    out.add({0xff,0x15,2,0,0,0,0xeb,8});out.number(target);
    out.add({0x9c,0x41,0x59});
    out.add({0x49,0x89,0x47,8,0x49,0x89,0x5f,16,0x49,0x89,0x4f,24,0x49,0x89,0x57,32,
             0x49,0x89,0x7f,40,0x4d,0x89,0x5f,48,0x4d,0x89,0x57,56,0x4d,0x89,0x4f,64});
    out.add({0x41,0x5f,0x5f,0x5b,0xc3});return code.function(out);
}
uintptr_t worker_wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes out;out.add({0x41,0x55,0x41,0x56,0x41,0x57,0x49,0x89,0xcd});
    for(const unsigned char reg:{uint8_t{0xbe},uint8_t{0xbf},uint8_t{0xbb}}){out.add({0x49,reg});out.number(sentinel);}
    out.add({0x68,0x02,0x02,0,0,0x9d,0xff,0x15,2,0,0,0,0xeb,8});out.number(target);
    out.add({0x9c,0x41,0x59,0x4d,0x89,0x75,0,0x4d,0x89,0x7d,8,0x4d,0x89,0x5d,16,0x4d,0x89,0x4d,24,
             0x41,0x5f,0x41,0x5e,0x41,0x5d,0xc3});
    return code.function(out);
}
uint64_t flags(uint32_t a,uint32_t b) {
    const auto result=a-b;
    return (a<b?1ull:0ull)|(result==0?0x40ull:0ull)|(result>>31?0x80ull:0ull)|
        (((a^b)&(a^result))>>31?0x800ull:0ull)|((a^b^result)&16)|
        ((std::popcount(static_cast<unsigned char>(result))%2)==0?4ull:0ull);
}
void migration_cases() {
    using namespace zone_index_migration;
    Migration migration;check(migration.prepare(),"Prepare native entry migration");
    std::vector<unsigned char> pool(original_slots*entry_size,0x6d);
    const uintptr_t address=0x149448b80;
    uintptr_t head{};uint32_t allocated=0;
    for(size_t index=original_slots;--index;) {
        auto* record=pool.data()+index*entry_size;
        if(index%3) {
            memcpy(record,&head,8);head=address+index*entry_size;
        } else {
            const uint32_t type=static_cast<uint32_t>(index%103),padding=1;
            const auto header=address+0x1000000+index*8;
            memcpy(record,&type,4);memcpy(record+4,&padding,4);memcpy(record+8,&header,8);
            record[16]=static_cast<unsigned char>(index%65);++allocated;
        }
    }
    const auto original=pool;
    check(migration.capture(pool,address,head,allocated) && migration.entries().size()==allocated,"Mixed allocated/free pool rejected");
    check(migration.activate(pool),"Activate live zone indices");
    for(size_t index=0;index<original_slots;++index) {
        const auto* before=original.data()+index*32;const auto* after=pool.data()+index*32;
        if(!index || index%3)check(!memcmp(before,after,32),"Migration changed sentinel or free-list link");
        else {
            uint32_t zone{};memcpy(&zone,after+4,4);
            check(zone==index%65 && !memcmp(before,after,4) && !memcmp(before+8,after+8,24),"Migration changed native flags/header/link metadata");
        }
    }
    const auto migrated=pool;
    pool[3*32+17]^=1;
    const auto foreign=pool;
    check(!migration.restore(pool) && pool==foreign,"Rollback overwrote a modified native record");
    pool=migrated;
    check(migration.restore(pool) && pool==original,"Initial migration did not roll back exactly");
    const auto rejects=[&](uintptr_t pointer,uint32_t count) {
        const auto before=pool;
        check(!migration.capture(pool,address,pointer,count) && before==pool,"Malformed free list accepted or mutated");
        check(!migration.activate(pool),"Failed capture remained activatable");
    };
    rejects(head+1,allocated);rejects(address+pool.size(),allocated);rejects(head,allocated+1);
    memcpy(pool.data()+(head-address),&head,8);rejects(head,allocated);pool=original;
    pool[3*32+16]=65;rejects(head,allocated);pool=original;
    const uint32_t bad_type=103;memcpy(pool.data()+3*32,&bad_type,4);rejects(head,allocated);pool=original;
    check(migration.capture(pool,address,head,allocated),"Recapture after rejected input failed");
    pool.back()^=1;
    check(!migration.activate(pool),"Activation ignored changed snapshot");
}
void wine_below_image_cases() {
    struct WineOs {
        struct Region {uintptr_t begin,end;DWORD state;};
        std::vector<Region> regions;
        bool query(uintptr_t address,MEMORY_BASIC_INFORMATION& info) const noexcept {
            for(const auto& r:regions)if(address>=r.begin && address<r.end) {
                const auto page=address&~uintptr_t{0xfff};
                info={};info.BaseAddress=reinterpret_cast<void*>(page);
                info.RegionSize=r.end-page;info.State=r.state;return true;
            }
            return false;
        }
        bool available(uintptr_t at,size_t bytes) const noexcept {
            const auto end=at+((bytes+0xfff)&~size_t{0xfff});
            for(const auto& r:regions)if(at>=r.begin && end<=r.end && r.state==MEM_FREE)return true;
            return false;
        }
        void* fixed(uintptr_t at,size_t bytes,DWORD) const noexcept {
            return (at%near_memory::granularity)==0 && available(at,bytes)?reinterpret_cast<void*>(at):nullptr;
        }
        void* bounded(uintptr_t lowest,uintptr_t highest_end,size_t bytes,DWORD) const noexcept {
            const auto span=(bytes+0xfff)&~size_t{0xfff};
            for(auto at=lowest;at+span-1<=highest_end;at+=near_memory::granularity)
                if(available(at,bytes))return reinterpret_cast<void*>(at);
            return nullptr;
        }
        void release(void*) const noexcept {}
    };

    // 1. Exact Wine 0x140000000 layout simulation with [0x140000000, 0x1c0000000) blocked.
    constexpr uintptr_t wine_base=0x140000000ull;
    WineOs os;
    os.regions={
        {0x00010000ull,0x100000000ull,MEM_COMMIT},
        {0x100000000ull,wine_base,MEM_FREE},
        {wine_base,wine_base+0x80000000ull,MEM_COMMIT},
    };
    for(const bool legacy:{false,true}) {
        const auto* storage=zone_expansion::allocate_storage_with(os,wine_base,legacy);
        const auto storage_va=reinterpret_cast<uintptr_t>(storage);
        check(storage!=nullptr && storage_va>=0x100000000ull && storage_va+zone_expansion::storage_size<=wine_base,
            "Wine 0x140000000 below-image zone storage placement failed");
        for(const auto& site:zone_profile::sites) {
            if(site.kind==zone_profile::Kind::image_relative) {
                const auto target=storage_va+zone_expansion::tables[site.table].offset+site.field;
                const auto delta=static_cast<int64_t>(target)-static_cast<int64_t>(wine_base);
                check(delta>=INT32_MIN && delta<0,"Wine below-image zone image_relative delta out of negative int32 range");
                const auto disp32=static_cast<int32_t>(delta);
                check(static_cast<int64_t>(wine_base)+disp32==static_cast<int64_t>(target),
                    "Wine below-image zone image_relative disp32 failed round-trip");
            } else if(site.kind==zone_profile::Kind::relative || site.kind==zone_profile::Kind::diagnostic_consumer) {
                const auto rva=legacy?site.legacy:site.current;
                const auto end=wine_base+rva+(site.kind==zone_profile::Kind::diagnostic_consumer?7u:site.size);
                const auto target=storage_va+zone_expansion::tables[site.table].offset+
                    (site.kind==zone_profile::Kind::diagnostic_consumer?0u:site.field);
                const auto delta=static_cast<int64_t>(target)-static_cast<int64_t>(end);
                check(delta>=INT32_MIN && delta<0,"Wine below-image zone RIP delta out of negative int32 range");
                const auto disp32=static_cast<int32_t>(delta);
                check(static_cast<int64_t>(end)+disp32==static_cast<int64_t>(target),
                    "Wine below-image zone RIP disp32 failed round-trip");
            }
        }
    }

    // 2. End-to-end Win32 State::prepare with [image, image + 0x80000000) blocked in real virtual memory.
    constexpr size_t below_window=0x40000000;
    constexpr size_t image_span=0x1e000000;
    constexpr size_t above_block=0x62000000; // image_span + above_block == 0x80000000 (2 GiB)
    unsigned char* image_mem=nullptr;
    void* blocker=nullptr;
    for(int attempt=0;attempt<4 && !image_mem;++attempt) {
        auto* probe=static_cast<unsigned char*>(VirtualAlloc(nullptr,below_window+image_span+above_block,MEM_RESERVE,PAGE_NOACCESS));
        check(probe!=nullptr,"Reserve 3 GiB virtual probe arena");
        const uintptr_t candidate=reinterpret_cast<uintptr_t>(probe)+below_window;
        VirtualFree(probe,0,MEM_RELEASE);
        image_mem=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(candidate),image_span,MEM_RESERVE,PAGE_READWRITE));
        if(!image_mem)continue;
        blocker=VirtualAlloc(reinterpret_cast<void*>(candidate+image_span),above_block,MEM_RESERVE,PAGE_NOACCESS);
        if(!blocker){VirtualFree(image_mem,0,MEM_RELEASE);image_mem=nullptr;}
    }
    check(image_mem!=nullptr && blocker!=nullptr,"Construct blocked-above-image Win32 arena");
    const uintptr_t base=reinterpret_cast<uintptr_t>(image_mem);
    // Populate minimal valid PE64 header so native_bridge::Code::prepare also exercises its below-image fallback.
    check(VirtualAlloc(image_mem,0x1000,MEM_COMMIT,PAGE_READWRITE)!=nullptr,"Commit PE header page");
    auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(image_mem);
    dos->e_magic=IMAGE_DOS_SIGNATURE;
    dos->e_lfanew=0x80;
    auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image_mem+0x80);
    nt->Signature=IMAGE_NT_SIGNATURE;
    nt->OptionalHeader.SizeOfImage=0x1d75bc00;

    for(const bool legacy:{false,true}) {
        zone_expansion::State state;
        check(state.prepare(base,legacy) && state.edits.size()==135,"End-to-end below-image zone_expansion::State::prepare failed");
        check(reinterpret_cast<uintptr_t>(state.storage)<base,"zone_expansion::State::prepare did not place storage below image");
        check(reinterpret_cast<uintptr_t>(state.code.data())<base,"native_bridge::Code::prepare did not place code below image");
        for(size_t i=0;i<state.edits.size();++i) {
            const auto& edit=state.edits[i];
            const auto& site=zone_profile::sites[i];
            if(site.kind==zone_profile::Kind::image_relative) {
                int32_t disp32{};
                memcpy(&disp32,edit.replacement.data()+site.operand,4);
                check(disp32<0,"Below-image zone image_relative disp32 must be negative");
                check(static_cast<int64_t>(base)+disp32==static_cast<int64_t>(state.table(site.table)+site.field),
                    "Below-image zone image_relative disp32 did not resolve to table + field");
            } else if(site.kind==zone_profile::Kind::relative || site.kind==zone_profile::Kind::diagnostic_consumer) {
                const unsigned op_off=site.kind==zone_profile::Kind::diagnostic_consumer?3u:site.operand;
                const uintptr_t origin=base+edit.rva+(site.kind==zone_profile::Kind::diagnostic_consumer?7u:edit.size);
                const uintptr_t expected=state.table(site.table)+(site.kind==zone_profile::Kind::diagnostic_consumer?0u:site.field);
                int32_t disp32{};
                memcpy(&disp32,edit.replacement.data()+op_off,4);
                check(disp32<0,"Below-image zone RIP disp32 must be negative");
                check(static_cast<int64_t>(origin)+disp32==static_cast<int64_t>(expected),
                    "Below-image zone RIP disp32 did not resolve to table + field");
            }
        }
    }
    VirtualFree(blocker,0,MEM_RELEASE);
    VirtualFree(image_mem,0,MEM_RELEASE);
}
}
int main() {
    migration_cases();wine_below_image_cases();size_t cases=0;
    for(bool legacy:{false,true}) {
        Image image;check(image.memory!=nullptr,"Reserve pinned image fixture");
        zone_expansion::State state;
        check(state.prepare(image.base(),legacy) && state.edits.size()==135,"Prepare complete zone profile");
        native_bridge::Code callers;check(callers.prepare(image.base()),"Prepare zone bridge callers");
        weapon_expansion::State weapons;check(weapons.prepare(image.base(),legacy),"Prepare weapon coexistence fixture");
        const auto overlap=[](uint32_t a,size_t an,uint32_t b,size_t bn){return uint64_t{a}<uint64_t{b}+bn && uint64_t{b}<uint64_t{a}+an;};
        for(const auto& edit:state.edits) {
            image.write(edit.rva,edit.original.data(),edit.size);
            for(const auto& other:weapons.edits)check(!overlap(edit.rva,edit.size,other.rva,other.size),"Zone/weapon profiles overlap");
            for(const auto& other:(legacy?game_build::legacy:game_build::updated).sites)
                check(!overlap(edit.rva,edit.size,other.rva,native_compat::length(other.kind)),"Zone/T7 compatibility profiles overlap");
        }
        auto read=[&](unsigned rva,void* out,size_t size){memcpy(out,image.memory+rva,size);return true;};
        auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){image.write(rva,bytes,size);return true;};
        const auto& event_profile=zone_profile::event_profiles[legacy?1:0];
        image.write(event_profile.creation,event_profile.original.data(),event_profile.original.size());
        image.write(0x1424f00,event_profile.worker.data(),event_profile.worker.size());
        image.write(event_profile.sleep,event_profile.sleep_original.data(),event_profile.sleep_original.size());
        const auto sleep=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"Sleep"));
        image.write(event_profile.sleep_iat,&sleep,sizeof(sleep));
        const auto worker_id=GetCurrentThreadId();const auto worker_function=image.base()+0x1424f00;
        image.write(0x1753f6b8,&worker_id,4);image.write(0x1753f778,&worker_function,8);
        const auto create_event=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"CreateEventA"));
        image.write(event_profile.create_event_iat,&create_event,sizeof(create_event));
        const std::array<HANDLE,3> events{CreateEventW(nullptr,TRUE,FALSE,nullptr),CreateEventW(nullptr,TRUE,TRUE,nullptr),CreateEventW(nullptr,TRUE,TRUE,nullptr)};
        check(events[0] && events[1] && events[2],"Create native notification fixture");
        image.write(0x1753f8a0,events.data(),sizeof(events));
        zone_expansion::Quiescence gate;
        check(gate.prepare(image.base(),legacy) && gate.idle() && gate.idle(),"Verified manual-reset events were not observational");
        SetEvent(events[0]);check(!gate.idle(),"Pending native work was accepted as idle");ResetEvent(events[0]);
        ResetEvent(events[1]);check(!gate.idle(),"Unfinished database work was accepted as idle");SetEvent(events[1]);
        ResetEvent(events[2]);check(!gate.idle(),"Unfinished secondary database work was accepted as idle");SetEvent(events[2]);
        image.memory[event_profile.creation]^=1;
        zone_expansion::Quiescence unknown;check(!unknown.prepare(image.base(),legacy),"Unknown event creation bytes accepted");
        image.memory[event_profile.creation]^=1;
        for(auto event:events)CloseHandle(event);

        std::vector<unsigned char> original_pool(zone_index_migration::original_slots*32);
        uintptr_t head{};
        for(size_t index=zone_index_migration::original_slots;--index;) {
            if(index==3)continue;
            memcpy(original_pool.data()+index*32,&head,8);head=image.base()+zone_index_migration::pool_rva+index*32;
        }
        const uint32_t type=23,padding=0x71,allocated=1,loaded=12,scheduled=17;
        const auto header=image.base()+0x30000;
        memcpy(original_pool.data()+3*32,&type,4);memcpy(original_pool.data()+3*32+4,&padding,4);
        memcpy(original_pool.data()+3*32+8,&header,8);original_pool[3*32+16]=12;
        image.write(zone_index_migration::pool_rva,original_pool.data(),original_pool.size());
        image.write(zone_index_migration::free_head_rva,&head,8);image.write(zone_index_migration::allocated_rva,&allocated,4);
        image.write(0x939197c,&loaded,4);image.write(0x9917620,&scheduled,4);
        check(state.room_for_batch(65523) && !state.room_for_batch(65524) && !state.room_for_batch(UINT32_MAX),
            "Native scheduler accepted a batch beyond the remaining table slots");
        std::vector<unsigned char> original_tables(state.original_tables.size(),0x5a);
        for(uint16_t index=1;index<=loaded;++index)
            memcpy(original_tables.data()+zone_expansion::tables[0].old_bytes+(index-1)*176,&index,2);
        image.write(zone_expansion::tables[0].original,original_tables.data(),original_tables.size());
        check(state.capture(image.base(),read),"Capture native tables and entry pool");
        size_t original_offset=0;
        for(unsigned i=0;i<4;++i) {
            const auto& table=zone_expansion::tables[i];
            check(!memcmp(reinterpret_cast<void*>(state.table(i)),original_tables.data()+original_offset,table.old_bytes),"Existing zone table prefix changed");
            const auto* added=reinterpret_cast<const unsigned char*>(state.table(i))+table.old_bytes;
            check(std::all_of(added,added+table.bytes-table.old_bytes,[](auto value){return value==0;}),"Expanded table suffix was not empty");
            original_offset+=table.old_bytes;
        }
        check(state.transaction.apply(state.edits,read,write),"Apply complete zone profile transaction");
        check(state.activate(image.base()),"Activate coordinated native zone layout");
        check(state.active.load() && *reinterpret_cast<uint32_t*>(image.memory+zone_index_migration::pool_rva+3*32+4)==12,
            "Native zone layout did not migrate live entry");
        std::vector<std::pair<const zone_profile::Site*,uintptr_t>> functions;
        uintptr_t refresh{};
        for(size_t i=0;i<state.edits.size();++i) {
            const auto& edit=state.edits[i];const auto& site=zone_profile::sites[i];
            using zone_profile::Kind;
            if(site.kind==Kind::worker_refresh) {
                image.bytes(site.target,{0xc3});refresh=worker_wrapper(callers,image.base()+edit.rva);
                int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);DWORD64 function_base{};
                check(RtlLookupFunctionEntry(image.base()+edit.rva+5+delta,&function_base,nullptr)!=nullptr,"Worker refresh lacks unwind metadata");
            }
            if(site.kind==Kind::relative || site.kind==Kind::image_relative || site.kind==Kind::diagnostic_consumer) {
                int32_t offset{};memcpy(&offset,edit.replacement.data()+site.operand,4);
                const auto target=image.base()+offset+(site.kind==Kind::relative?edit.rva+edit.size:
                    site.kind==Kind::diagnostic_consumer?edit.rva+7:0);
                check(target==state.table(site.table)+site.field,"Zone table operand addresses wrong storage");
            }
            if(site.kind!=Kind::comparison && site.kind!=Kind::schedule_comparison)continue;
            int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);
            DWORD64 lookup_base{};
            check(RtlLookupFunctionEntry(image.base()+edit.rva+5+delta,&lookup_base,nullptr)!=nullptr,"Zone bridge lacks Windows unwind metadata");
            if(site.kind==Kind::comparison) {
                image.bytes(site.target,{0x41,0xb2,1,0xc3});
                image.bytes(edit.rva+edit.size,{0x41,0xb2,0,0xc3});
            } else {
                image.bytes(edit.rva+edit.size,{0xc3});image.bytes(site.target,{0,0,0,0});
            }
            functions.emplace_back(&site,wrapper(callers,image.base()+edit.rva));
        }
        check(callers.seal(),"Seal zone bridge callers");
        std::array<uint64_t,4> worker_result{};check(refresh!=0,"Worker refresh is missing from the profile");
        reinterpret_cast<void(*)(void*)>(refresh)(worker_result.data());
        check(worker_result[0]==state.table(3)+64 && worker_result[1]==state.table(3) && worker_result[2]==sentinel &&
            !(worker_result[3]&0x8d5),"Worker refresh corrupted its scheduling pointers, scratch register or flags");
        bool allocator_seen=false;
        for(const auto [site,address]:functions) {
            const bool schedule=site->kind==zone_profile::Kind::schedule_comparison;
            const bool allocator=!schedule && (legacy?site->legacy:site->current)==zone_expansion::allocator_site;
            allocator_seen|=allocator;
            // Scans stop at the scan limit; the allocator sees every slot and
            // raises the limit past each index it is about to examine.
            for(const uint32_t limit:{65u,300u,65536u}) {
                if(schedule && limit!=65)continue;
                for(uint32_t n=0;n<65542;++n) {
                    const auto value=n<65539?n:n==65539?0x7fffffffu:n==65540?0x80000000u:UINT32_MAX;
                    Probe probe{0x1234000000000000ull|value};
                    if(schedule)memcpy(image.memory+site->target,&value,4);
                    state.scan_limit=limit;
                    reinterpret_cast<void(*)(Probe*)>(address)(&probe);
                    check(probe.r11==sentinel && probe.rax==probe.input && probe.rbx==probe.input && probe.rcx==probe.input &&
                        probe.rdx==probe.input && probe.rdi==probe.input,"Zone bridge changed a native register");
                    const auto bound=schedule?65535u:allocator?65536u:limit;
                    check((probe.flags&0x8d5)==flags(value,bound),"Zone comparison flags differ");
                    check(probe.branch==(schedule?sentinel:(sentinel&~uint64_t{255})|uint64_t{value<bound}),"Zone branch chose wrong continuation");
                    check(state.scan_limit==(allocator && value<65536 && value>=limit?value+1:limit),"Zone scan limit is wrong");++cases;
                }
            }
        }
        check(allocator_seen,"Zone slot allocator is missing from the profile");
        state.scan_limit=65;
        check(state.initial_restore(image.base()) && !memcmp(image.memory+zone_index_migration::pool_rva,original_pool.data(),original_pool.size()),
            "Coordinated zone migration rollback changed native data");
        check(state.transaction.restore(state.edits,read,write),"Restore zone profile transaction");
        for(const auto& edit:state.edits)check(!memcmp(image.memory+edit.rva,edit.original.data(),edit.size),"Zone profile failed exact rollback");
        VirtualFree(weapons.storage,0,MEM_RELEASE);
    }
    std::cout<<cases<<" native zone branch cases passed both profiles; live-record migration, free-list preservation, relocation, flags, registers, unwind and rollback passed.\n";
}
