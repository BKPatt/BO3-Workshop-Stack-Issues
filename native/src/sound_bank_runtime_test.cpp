#include "sound_bank_runtime.hpp"
#include <cstdlib>
#include <iostream>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
size_t sort_count{},native_refresh_count{},error_count{},jump_count{};
bool expect_frame{};
void error(const char* message) {++error_count;throw std::runtime_error(message);}
int compare(const void* a,const void* b) {
    auto left=static_cast<const sound_bank_storage::Record*>(a)->bank;
    auto right=static_cast<const sound_bank_storage::Record*>(b)->bank;
    return left==right?0:left<right?-1:1;
}
void sort(void* records,size_t count,size_t size,sound_bank_storage::Storage::Compare cmp) {
    ++sort_count;
    check(count==sound_bank_runtime::runtime->state.storage.capacity() &&
        size==sound_bank_storage::record_size && cmp==sound_bank_runtime::ranked_compare &&
        sound_bank_runtime::native_compare==compare,"Runtime changed native sort arguments");
    std::qsort(records,count,size,cmp);
}
void refresh(const char* zone) {
    ++native_refresh_count;
    auto* frame=sound_bank_refresh::active_frame;
    check(std::strcmp(zone,"zone")==0 && bool(frame)==expect_frame,"Runtime refresh dispatch lost its state/input");
    if(frame) {
        std::array<unsigned char,0x140> native{};
        check(sound_bank_runtime::Runtime::bind(native.data()+0x48,0,0xf8)==native.data()+0x48,
            "Runtime binding callback failed");
    }
}
void jump(void* buffer,int result) {
    ++jump_count;
    check(buffer && result==-1 && !sound_bank_refresh::active_frame,
        "Runtime error jump retained scratch or changed the native result");
}
void jump_refresh(const char*) {
    std::array<uintptr_t,3> buffer{0,0,UINTPTR_MAX};
    sound_bank_runtime::Runtime::error_jump(buffer.data(),-1);
}
size_t quiescence() {
    struct Context {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    // Retain the supplied address on an active stack, clearing its temporary
    // register before ready. No OS or heap operation runs on the paused worker.
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    struct Code {void* memory=VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        ~Code(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}} code;
    check(code.memory!=nullptr,"Allocate sound quiescence worker");memcpy(code.memory,bytes,sizeof(bytes));
    DWORD previous{};check(VirtualProtect(code.memory,4096,PAGE_EXECUTE_READ,&previous)!=FALSE,"Seal sound worker");
    FlushInstructionCache(GetCurrentProcess(),code.memory,sizeof(bytes));
    size_t cases{};
    for(const bool legacy:{false,true}) {
        sound_bank_runtime::Runtime owner;
        owner.state.image=0x140000000;owner.state.legacy=legacy;
        // This test isolates the runtime's routine ranges. The collector's
        // own tests exercise its prepared cache/code ranges and migration.
        owner.collector.image=owner.state.image;
        std::vector<uintptr_t> pointers;
        for(const auto& range:sound_bank_quiescence::ranges(owner.state.image,legacy)) {
            pointers.push_back(range.begin);pointers.push_back(range.end-1);
        }
        const auto callback=owner.state.image+0x2516f60+(legacy?0x6c0:0);
        pointers.push_back(callback);
        for(const auto pointer:pointers) {
            Context context{pointer};
            struct Worker {HANDLE handle;Context& context;
                ~Worker(){context.stop.store(1);if(handle){WaitForSingleObject(handle,5000);CloseHandle(handle);}}}
                worker{CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(code.memory),&context,0,nullptr),context};
            check(worker.handle!=nullptr,"Start sound quiescence worker");
            const auto deadline=GetTickCount64()+5000;
            while(!context.ready.load() && GetTickCount64()<deadline)SwitchToThread();
            check(context.ready.load()!=0,"Sound quiescence worker did not become ready");
            {
                native_compat::PausedThreads paused;check(paused.pause(true),"Pause sound worker with stack context");
                check(owner.quiescent(paused)==(pointer==callback),"Sound quiescence accepted an affected frame or rejected the unrelated callback");
                if(pointer!=callback)check(paused.rejected_address==pointer,"Sound quiescence rejected a different address");
            }
            ++cases;
        }
        native_compat::PausedThreads none;check(!owner.quiescent(none),"Sound quiescence accepted missing contexts");++cases;
    }
    return cases;
}
}
int equal(const void*,const void*) {return 0;}
size_t rank_of(uintptr_t header) {return header==0x2000?0:header==0x1000?1:sound_bank_runtime::unranked;}
void tie_break() {
    // Equal native keys order ranked banks by Stack priority only; empty
    // records, unranked banks and unequal native keys keep native results.
    auto records=std::make_unique<sound_bank_storage::Record[]>(2);
    records[0].bank=uintptr_t{0x1000};records[1].bank=uintptr_t{0x2000};
    const auto previous=sound_bank_runtime::native_compare;
    sound_bank_runtime::native_compare=equal;
    sound_bank_runtime::tie_rank.store(nullptr);
    check(!sound_bank_runtime::ranked_compare(&records[0],&records[1]),"Tie-break applied without a rank source");
    sound_bank_runtime::tie_rank.store(rank_of);
    check(sound_bank_runtime::ranked_compare(&records[0],&records[1])==1 && sound_bank_runtime::ranked_compare(&records[1],&records[0])==-1,
        "Higher-priority provider bank was not ordered first");
    records[0].bank=uintptr_t{0x3000};
    check(!sound_bank_runtime::ranked_compare(&records[0],&records[1]),"Unranked bank changed a native tie");
    records[0].bank=0;
    check(!sound_bank_runtime::ranked_compare(&records[0],&records[1]),"Empty record changed a native tie");
    sound_bank_runtime::native_compare=compare;records[0].bank=uintptr_t{0x1000};
    check(sound_bank_runtime::ranked_compare(&records[0],&records[1])==-1,"Tie-break overrode a native ordering");
    sound_bank_runtime::native_compare=previous;sound_bank_runtime::tie_rank.store(nullptr);
}
int main() try {
    tie_break();
    using namespace sound_bank_runtime;
    for(bool legacy:{false,true}) {
        std::array<sound_bank_storage::Record,32> records{};
        Runtime owner;
        check(owner.state.storage.prepare(records),"Prepare runtime storage");
        owner.state.legacy=legacy;
        owner.state.image=reinterpret_cast<uintptr_t>(&compare)-(legacy?
            sound_bank_profile::legacy_comparator:sound_bank_profile::current_comparator);
        owner.original_sort=sort;owner.original_refresh=refresh;owner.original_jump=jump;owner.error=error;
        runtime=&owner;
        expect_frame=false;Runtime::refresh("zone");
        expect_frame=true;owner.active.store(true);Runtime::refresh("zone");
        check(!sound_bank_refresh::active_frame,"Runtime refresh retained scratch");
        for(uint32_t i=0;i<32;++i)records[i].bank=32-i;
        Runtime::sort(records.data(),32,sound_bank_storage::record_size,compare);
        check(records.front().bank==1 && records.back().bank==32,"Runtime did not use supplied native sorter");
        Runtime::ensure(&owner.state.storage,1);
        check(owner.state.storage.capacity()>32,"Paired allocation callback did not grow");
        const auto capacity=owner.state.storage.capacity();
        for(uint32_t i=0;i<capacity;++i)owner.state.storage.at(i)->bank=capacity-i;
        Runtime::sort(records.data(),32,sound_bank_storage::record_size,compare);
        for(uint32_t i=0;i<capacity;++i)check(owner.state.storage.at(i)->bank==i+1,"Runtime split native records while sorting");
        bool caught=false;
        try {Runtime::sort(records.data(),31,sound_bank_storage::record_size,compare);}
        catch(const std::runtime_error&) {caught=true;}
        check(caught,"Runtime accepted changed native sort count");
        caught=false;
        try {std::array<unsigned char,256> native{};Runtime::bind(native.data()+8,0,0xf8);}
        catch(const std::runtime_error&) {caught=true;}
        check(caught,"Runtime accepted refresh access without an invocation");
        owner.original_refresh=jump_refresh;
        Runtime::refresh("zone");
        check(!sound_bank_refresh::active_frame,"Runtime jump cleanup was not idempotent with normal return");
        runtime=nullptr;
    }
    check(sort_count==4 && native_refresh_count==4 && error_count==4 && jump_count==2,
        "Runtime callback coverage changed");
    const auto quiescence_cases=quiescence();
    std::cout<<"Both runtime profiles passed: native dispatch, paired growth, staged sort, mismatch refusal, refresh binding and error-jump cleanup; "
        <<quiescence_cases<<" native stack quiescence checks.\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';return 1;
}
