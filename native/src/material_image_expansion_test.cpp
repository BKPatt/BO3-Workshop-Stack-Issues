#include "material_image_expansion.hpp"
#include <iostream>
#include <filesystem>
#include <fstream>
#include <map>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Memory {
    std::map<uint32_t,std::vector<unsigned char>> rows;
    unsigned char* at(uint32_t rva,size_t size) {
        auto it=rows.upper_bound(rva);if(it==rows.begin())return nullptr;--it;
        const auto offset=uint64_t{rva}-it->first;
        return offset+size<=it->second.size()?it->second.data()+offset:nullptr;
    }
    bool read(uint32_t rva,void* out,size_t size) {
        auto* source=at(rva,size);if(!source)return false;
        memcpy(out,source,size);return true;
    }
    bool write(uint32_t rva,const void* in,size_t size) {
        auto* destination=at(rva,size);if(!destination)return false;
        memcpy(destination,in,size);return true;
    }
};
std::string hex(std::span<const unsigned char> bytes) {
    const char* digits="0123456789abcdef";std::string result;
    for(auto byte:bytes){result+=digits[byte>>4];result+=digits[byte&15];}return result;
}
struct Reservation {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,material_capacity::round_pages(
        size_t{material_capacity::original_slots}*material_capacity::header_size),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    ~Reservation(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
};
size_t check_unwind(const material_capacity::State& state) {
    size_t cases{};
    const auto& sites=state.legacy?material_capacity::profile::sites_21201493:material_capacity::profile::sites_24784313;
    for(size_t i=0;i<sites.size();++i) {
        const auto& site=sites[i];
        const auto& edit=*std::find_if(state.edits.begin(),state.edits.end(),[&](const auto& e){return e.rva==site.rva;});
        if(edit.replacement[0]!=0xe8)continue;
        int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);
        const auto target=state.image+site.rva+5+static_cast<intptr_t>(delta);
        DWORD64 image{};const auto fn=RtlLookupFunctionEntry(target,&image,nullptr);
        check(fn!=nullptr,"Material bridge lacks Windows unwind metadata");
        const size_t size=fn->EndAddress-fn->BeginAddress;
        std::vector<std::pair<size_t,size_t>> points;
        using Kind=material_capacity::profile::Kind;
        if(site.kind==Kind::step)points={{0,0},{2,8},{9,8},{10,16},{size-4,16},{size-3,8},{size-1,0}};
        else if(site.kind==Kind::reverse)points={{0,0},{1,8},{size-2,8},{size-1,0}};
        else points={{0,0},{2,8},{size-3,8},{size-1,0}};
        for(auto [offset,used]:points) {
            alignas(16) std::array<uint64_t,64> stack{};stack[40]=0x123456789abcdef0;
            CONTEXT context{};context.ContextFlags=CONTEXT_FULL;context.Rip=target+offset;
            context.Rsp=reinterpret_cast<uintptr_t>(&stack[40])-used;
            context.Rbx=0x11223344;context.Rbp=0x55667788;context.R15=0x99aabbcc;
            void* handler{};DWORD64 frame{};
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,image,context.Rip,fn,&context,&handler,&frame,nullptr);
            check(context.Rip==stack[40] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[41]) &&
                context.Rbx==0x11223344 && context.Rbp==0x55667788 && context.R15==0x99aabbcc,
                "Material bridge unwind changed the parent frame");++cases;
        }
    }
    return cases;
}
size_t check_quiescence(const material_capacity::State& state) {
    struct Probe {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};uintptr_t continuation{};};
    static_assert(offsetof(Probe,stop)==8 && offsetof(Probe,ready)==12);
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x48,0x8b,0x41,16,0x48,0x89,0x44,0x24,16,0x31,0xc0,
        0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    struct Code {
        unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        ~Code(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
    } code;
    check(code.memory!=nullptr,"Reserve quiescence fixture");memcpy(code.memory,bytes,sizeof(bytes));
    DWORD previous{};check(VirtualProtect(code.memory,4096,PAGE_EXECUTE_READ,&previous)!=FALSE,"Seal quiescence fixture");
    FlushInstructionCache(GetCurrentProcess(),code.memory,sizeof(bytes));
    std::vector<uintptr_t> pointers;
    for(const auto& range:state.ranges){pointers.push_back(range.begin);pointers.push_back(range.end-1);}
    pointers.push_back(state.image+material_capacity::distance_rva+size_t{material_capacity::original_slots}*4-1);
    pointers.push_back(reinterpret_cast<uintptr_t>(state.storage.distances()));
    size_t cases{};
    for(const auto pointer:pointers) {
        Probe probe{pointer};
        struct Worker {
            HANDLE handle{};Probe& probe;
            ~Worker(){probe.stop.store(1);if(handle){WaitForSingleObject(handle,5000);CloseHandle(handle);}}
        } worker{CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(code.memory),&probe,0,nullptr),probe};
        check(worker.handle!=nullptr,"Start quiescence fixture");
        const auto deadline=GetTickCount64()+5000;
        while(!probe.ready.load() && GetTickCount64()<deadline)SwitchToThread();
        check(probe.ready.load()!=0,"Quiescence fixture failed to enter known loop");
        {
            native_compat::PausedThreads paused;check(paused.pause(true),"Suspend material fixture with full contexts");
            const bool allowed=pointer==reinterpret_cast<uintptr_t>(state.storage.distances());
            check(state.quiescent(paused)==allowed,"Material migration did not reject an old stack reference");
            if(!allowed)check(paused.rejected_address==pointer,"Material migration reported the wrong retained pointer");
        }
        ++cases;
    }
    native_compat::PausedThreads no_contexts;
    check(!state.quiescent(no_contexts),"Material migration accepted missing register/stack inspection");
    return cases+1;
}
void export_state(const std::filesystem::path& directory,const material_capacity::State& state) {
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(state.legacy?"material-production-21201493.json":"material-production-24784313.json"));
    out<<"{\"build\":\""<<(state.legacy?"21201493":"24784313")<<"\",\"image\":"<<state.image
        <<",\"original\":"<<reinterpret_cast<uintptr_t>(state.storage.original())
        <<",\"extra\":"<<reinterpret_cast<uintptr_t>(state.storage.extra())
        <<",\"distance\":"<<reinterpret_cast<uintptr_t>(state.storage.distances())
        <<",\"capacity_address\":"<<reinterpret_cast<uintptr_t>(state.storage.capacity_address())
        <<",\"capacity\":"<<state.storage.capacity()<<",\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(state.code.data())
        <<",\"bytes\":\""<<hex({state.code.data(),state.code.size()})<<"\"},\"edits\":[";
    bool comma=false;
    for(const auto& edit:state.edits) {
        if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
            <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";check(out.good(),"Write private material bridge export");
}
}
int main(int argc,char** argv) try {
    using namespace material_capacity;
    constexpr uint64_t gib=1024ull*1024*1024;
    size_t guards_checked{},refusals{},rollbacks{},foreign{},headers{},unwinds{},quiescence{},sorted_sites{};
    for(bool legacy:{false,true}) {
        Reservation native;check(native.memory!=nullptr,"Reserve original material headers");
        memset(native.memory,0x5a,size_t{original_slots}*header_size);
        const std::vector<unsigned char> before(native.memory,native.memory+size_t{original_slots}*header_size);
        std::vector<uint32_t> distances(original_slots);
        for(uint32_t i=0;i<original_slots;++i)distances[i]=0x3f000000+i;
        State state;
        check(state.prepare(reinterpret_cast<uintptr_t>(native.memory)-pool_rva,legacy,
            {native.memory,size_t{original_slots}*header_size},distances),"Prepare complete material component");
        check(state.edits.size()==25+profile::sort_sites.size(),"Incomplete material manifest");
        // Each sorted-list reader now loads the 65,536-entry list; the
        // collector's limit is the material ID limit.
        for(size_t i=0;i<profile::sort_sites.size();++i) {
            const auto& site=profile::sort_sites[i];
            const auto found=std::find_if(state.edits.begin(),state.edits.end(),[&](const auto& e){return e.rva==site.rva;});
            check(found!=state.edits.end() && !memcmp(found->original.data(),site.bytes.data(),site.size),"Sorted-list site moved");
            const auto& edit=*found;
            if(site.kind==profile::Kind::sorted) {
                check(edit.replacement[0]==site.bytes[0] && edit.replacement[1]==0x8b && edit.replacement[2]==site.bytes[2],
                    "Sorted-list reader changed its register");
                int32_t delta{};memcpy(&delta,edit.replacement.data()+3,4);
                const auto cell=state.image+site.rva+site.size+static_cast<intptr_t>(delta);
                check(*reinterpret_cast<const uintptr_t*>(cell)==reinterpret_cast<uintptr_t>(state.sorted.get()),
                    "Sorted-list reader does not load the relocated list");
            } else {
                uint32_t limit{};memcpy(&limit,edit.replacement.data()+2,4);
                check(limit==maximum_slots && limit<=sorted_slots && !memcmp(edit.replacement.data(),site.bytes.data(),2),
                    "Material collector limit does not match the relocated list");
            }
            ++sorted_sites;
        }
        unwinds+=check_unwind(state);
        quiescence+=check_quiescence(state);
        Memory memory;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        const auto& guard_bytes=legacy?profile::guards_bytes_21201493:profile::guards_bytes_24784313;
        for(const auto& guard:guards)memory.rows[guard.rva]={guard_bytes.begin()+guard.offset,guard_bytes.begin()+guard.offset+guard.size};
        const auto& sort_guards=legacy?profile::sort_guards_21201493:profile::sort_guards_24784313;
        const auto& sort_bytes=legacy?profile::sort_guards_bytes_21201493:profile::sort_guards_bytes_24784313;
        for(const auto& guard:sort_guards)memory.rows[guard.rva]={sort_bytes.begin()+guard.offset,sort_bytes.begin()+guard.offset+guard.size};
        // The native sorted list holds the last sort's material pointers.
        std::vector<uintptr_t> native_sorted(profile::sorted_original);
        for(size_t i=0;i<native_sorted.size();++i)native_sorted[i]=0x7ff600000000ull+i*header_size;
        const auto* sorted_bytes=reinterpret_cast<const unsigned char*>(native_sorted.data());
        memory.rows[profile::sorted_rva]={sorted_bytes,sorted_bytes+native_sorted.size()*8};
        const asset_capacity::Pool initial_pool{native.memory,header_size,original_slots,0,original_slots,nullptr};
        const auto* pool_bytes=reinterpret_cast<const unsigned char*>(&initial_pool);
        memory.rows[0x93883f0+6*32]={pool_bytes,pool_bytes+sizeof(initial_pool)};
        distances[7]=0x44444444; // native scratch changed after preparation
        const auto* distance_bytes=reinterpret_cast<const unsigned char*>(distances.data());
        memory.rows[distance_rva]={distance_bytes,distance_bytes+distances.size()*4};
        const auto baseline=memory.rows;
        auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
        auto write=[&](uint32_t rva,const void* in,size_t size){return memory.write(rva,in,size);};
        auto read_absolute=[&](uintptr_t at,void* out,size_t size){return at>=state.image && at-state.image<=UINT32_MAX && read(static_cast<uint32_t>(at-state.image),out,size);};
        check(state.validate_guards(read_absolute),"Original full material consumers refused");
        const auto mutate=[&](const auto& list) {
            for(const auto& guard:list)for(uint32_t offset=0;offset<guard.size;++offset) {
                auto* byte=memory.at(guard.rva+offset,1);*byte^=0x80;
                check(!state.validate_guards(read_absolute) && state.failed_guard==guard.rva,"Changed full material consumer accepted");
                *byte^=0x80;++guards_checked;
            }
        };
        mutate(guards);mutate(sort_guards);
        for(size_t failure=0;failure<state.edits.size();++failure) {
            const auto rva=state.edits[failure].rva;
            *memory.at(rva,1)^=1;size_t writes{};weapon_patch::Transaction refused;
            auto count_write=[&](uint32_t at,const void* in,size_t size){++writes;return write(at,in,size);};
            check(!refused.apply(state.edits,read,count_write) && !writes,"Unknown material code partially activated");
            memory.rows=baseline;++refusals;
            for(bool after:{false,true}) {
                size_t index{};bool injected=false;weapon_patch::Transaction transaction;
                auto fail=[&](uint32_t at,const void* in,size_t size) {
                    if(!injected && index++==failure){injected=true;if(after)write(at,in,size);return false;}
                    return write(at,in,size);
                };
                check(!transaction.apply(state.edits,read,fail) && transaction.rollback_ok && memory.rows==baseline,
                    "Partial material patch did not roll back");++rollbacks;
            }
            weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Apply material manifest");
            *memory.at(rva,1)^=0x80;const auto changed=*memory.at(rva,1);
            check(!transaction.restore(state.edits,read,write) && *memory.at(rva,1)==changed && transaction.owned[failure],
                "Material rollback overwrote a foreign owner");memory.rows=baseline;++foreign;
        }
        check(state.apply(read_absolute,read,write) && state.active.load() && state.storage.distances()[7]==0x44444444,
            "Material activation failed to recapture current native scratch");
        check(!memcmp(state.sorted.get(),native_sorted.data(),native_sorted.size()*8) &&
            std::all_of(state.sorted.get()+native_sorted.size(),state.sorted.get()+sorted_slots,[](uintptr_t p){return !p;}),
            "Sorted material list was not migrated");
        check(state.restore(read,write) && !state.active.load() && memory.rows==baseline,"Material startup rollback failed");
        // A sort made while relocated is handed back to the native list.
        check(state.apply(read_absolute,read,write),"Material reactivation failed");
        state.sorted[5]=0x7ff6deadbeefull;
        check(state.restore(read,write) && reinterpret_cast<const uintptr_t*>(memory.at(profile::sorted_rva,8*6))[5]==0x7ff6deadbeefull,
            "Relocated sort was not returned to the native list");
        memory.rows=baseline;state.sorted[5]=native_sorted[5];
        constexpr uint64_t mib=1024ull*1024;
        asset_capacity::Pool pool{native.memory,header_size,original_slots,0,original_slots,nullptr};
        check(!state.storage.grow(pool,8*gib,gib,16*gib) &&
            !state.storage.grow(pool,445206528ull,gib,16*gib) &&
            !state.storage.grow(pool,2*gib,512*mib,4*gib),"Low commit headroom ignored");
        check(!state.storage.grow(pool,8*gib,gib+granularity*8-1,16*gib) &&
            !state.storage.grow(pool,200*mib,512*mib+granularity*8-1,4*gib) && !state.storage.committed(),
            "Page-rounded material commit exceeded budget");
        check(!state.storage.grow(pool,200*mib,512*mib+granularity*8,4*gib,[](void*,size_t){return false;}) &&
            !state.storage.grow(pool,445206528ull,6687375360ull,16*gib,[](void*,size_t){return false;}) &&
            state.storage.capacity()==original_slots && !pool.free_head && !state.storage.committed(),"Commit refusal mutated material pool");
        std::vector<void*> live;
        while(state.storage.capacity()<maximum_slots) {
            const auto previous=state.storage.capacity();
            const uint64_t commit_budget=previous==original_slots?gib+granularity*8:6687375360ull;
            check(state.storage.grow(pool,445206528ull,commit_budget,16*gib),"Material demand failed before final encoded ID");
            if(previous==original_slots)check(state.storage.capacity()==original_slots+static_cast<uint32_t>(granularity/header_size) &&
                state.storage.committed()==granularity,"Partial commit budget did not cap material growth");
            for(uint32_t i=previous;i<state.storage.capacity();++i) {
                auto item=pool.free_head;check(item==state.storage.at(i) && state.storage.index_of(item)==i,"Material IDs moved or skipped");
                pool.free_head=*static_cast<void**>(item);++pool.allocated;
                memset(item,0xa6,header_size);live.push_back(item);++headers;
            }
            for(auto item:live)for(size_t n=0;n<header_size;++n)check(static_cast<unsigned char*>(item)[n]==0xa6,"Material growth damaged live header state");
        }
        check(pool.capacity==maximum_slots && pool.allocated==maximum_slots && !pool.free_head &&
            !state.storage.grow(pool,445206528ull,6687375360ull,16*gib) && !state.storage.at(maximum_slots),"Material ID representation overflowed");
        for(uint32_t i=0;i<maximum_slots;++i)check(state.storage.distances()[i]==
            (i<original_slots?distances[i]:0x7f7f7f7f),"Material distance migration or initialization changed");
        for(auto item:live){*static_cast<void**>(item)=pool.free_head;pool.free_head=item;--pool.allocated;}
        for(auto it=live.rbegin();it!=live.rend();++it) {
            check(pool.free_head==*it,"Native material unload/reuse lost ownership");
            pool.free_head=*static_cast<void**>(*it);++pool.allocated;
        }
        check(!memcmp(native.memory,before.data(),before.size()),"Material expansion moved original assets");
        if(argc==2)export_state(argv[1],state);
    }
    std::cout<<headers<<" material header allocations/reuses, "<<guards_checked<<" full-consumer guards, "<<refusals<<" profile refusals, "<<rollbacks
        <<" before/after-write rollbacks, "<<foreign<<" foreign-owner cases, "<<unwinds<<" Windows unwind cases and "
        <<quiescence<<" migration quiescence cases and "<<sorted_sites<<" sorted-list edits passed.\n";
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
