#include "sound_allocation_expansion.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
size_t errors{},sort_calls{};uint64_t sort_count{},sort_stride{};
void error_service(){++errors;}
void diagnostic_service(){}
void name_service(char* out,uint32_t size,const char* in){strncpy_s(out,size,in,_TRUNCATE);}
void* fill_service(void* out,int value,size_t size){return std::memset(out,value,size);}
void sort_service(void* rows,size_t count,size_t stride,int(*compare)(const void*,const void*)) {
    ++sort_calls;sort_count=count;sort_stride=stride;std::qsort(rows,count,stride,compare);
}
struct Native {
    static constexpr uint32_t size=0x1e000000;
    unsigned char* base=static_cast<unsigned char*>(VirtualAlloc(nullptr,size,MEM_RESERVE,PAGE_READWRITE));
    unsigned char* heap=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x800000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    std::array<bool,size/4096> pages{};uint32_t shift{};
    explicit Native(bool legacy):shift(legacy?0x6c0:0) {
        check(base && heap,"Reserve native fixture");
        const auto& bytes=legacy?sound_allocation_profile::legacy_bytes:sound_allocation_profile::current_bytes;
        for(const auto& g:sound_allocation_profile::guards)put(g.rva+shift,bytes.data()+g.offset,g.size);
        commit(sound_allocation::original_rva-32,sound_allocation::original_rows*sound_allocation::stride+128);
        std::memset(base+sound_allocation::original_rva-32,0x69,16);
        std::memset(base+sound_allocation::original_rva+sound_allocation::original_rows*sound_allocation::stride,0x7c,128);
        heap_words()[0]=reinterpret_cast<uintptr_t>(heap);heap_words()[1]=0x800000;
        hook(0x227c340+shift,reinterpret_cast<uintptr_t>(&name_service));
        // Native memset retains R9, which its caller keeps live between fills.
        native_bridge::Bytes fill;fill.add({0x41,0x51,0x48,0x83,0xec,0x20});
        fill.absolute(0,reinterpret_cast<uintptr_t>(&fill_service));fill.add({0xff,0xd0,0x48,0x83,0xc4,0x20,0x41,0x59,0xc3});
        put(0x2bc4cf0+shift,fill.data(),fill.size());
        hook(0x2bc39c0+shift,reinterpret_cast<uintptr_t>(&sort_service));
        hook(0x20eb9f0+shift,reinterpret_cast<uintptr_t>(&error_service));
        hook(0x131ea60,reinterpret_cast<uintptr_t>(&diagnostic_service));
    }
    ~Native(){if(base)VirtualFree(base,0,MEM_RELEASE);if(heap)VirtualFree(heap,0,MEM_RELEASE);}
    uintptr_t address() const{return reinterpret_cast<uintptr_t>(base);}
    uint64_t* heap_words(){return reinterpret_cast<uint64_t*>(base+0x1809bd80);}
    sound_allocation::Record* rows(){return reinterpret_cast<sound_allocation::Record*>(base+sound_allocation::original_rva);}
    void commit(uint32_t at,size_t length) {
        check(length && at<size && length<=size-at,"Fixture bounds");
        const size_t first=at/4096,last=(at+length-1)/4096;
        check(VirtualAlloc(base+first*4096,(last-first+1)*4096,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=nullptr,"Commit native fixture");
        for(size_t n=first;n<=last;++n)pages[n]=true;
    }
    bool contains(uint32_t at,size_t length) const {
        if(!length || at>=size || length>size-at)return false;
        for(size_t n=at/4096;n<=(at+length-1)/4096;++n)if(!pages[n])return false;
        return true;
    }
    bool read(uint32_t at,void* out,size_t length) const {
        if(!contains(at,length))return false;std::memcpy(out,base+at,length);return true;
    }
    bool write(uint32_t at,const void* in,size_t length) {
        if(!contains(at,length))return false;std::memcpy(base+at,in,length);
        return FlushInstructionCache(GetCurrentProcess(),base+at,length)!=FALSE;
    }
    void put(uint32_t at,const void* in,size_t length){commit(at,length);check(write(at,in,length),"Fixture write");}
    void hook(uint32_t at,uintptr_t target) {
        native_bridge::Bytes bytes;bytes.absolute(0,target);bytes.add({0xff,0xe0});put(at,bytes.data(),bytes.size());
    }
    uintptr_t allocate(uint32_t bytes,uint32_t alignment=32){return reinterpret_cast<uintptr_t(*)(const char*,uint32_t,uint32_t)>(base+0x2208cf0+shift)("native test",bytes,alignment);}
    void free(uintptr_t pointer){reinterpret_cast<void(*)(uintptr_t)>(base+0x2209180+shift)(pointer);}
    void validate(){reinterpret_cast<void(*)()>(base+0x22090c0+shift)();}
    uintptr_t gap(uint32_t bytes){return reinterpret_cast<uintptr_t(*)(uint32_t,const char*)>(base+0x2208e50+shift)(bytes,"gap test");}
    void sentinels() {
        for(unsigned n=0;n<16;++n)check(base[sound_allocation::original_rva-32+n]==0x69,"Pre-ledger globals changed");
        for(unsigned n=0;n<128;++n)check(base[sound_allocation::original_rva+128*104+n]==0x7c,"Adjacent native globals changed");
    }
};
std::string hex(std::span<const unsigned char> data) {
    const char* digits="0123456789abcdef";std::string out;
    for(auto x:data){out+=digits[x>>4];out+=digits[x&15];}return out;
}
void export_state(const std::filesystem::path& dir,const sound_allocation::State& state) {
    if(dir.empty())return;std::filesystem::create_directories(dir);
    std::ofstream out(dir/(state.legacy?"sound-allocation-production-21201493.json":"sound-allocation-production-24784313.json"));
    out<<"{\"build\":\""<<(state.legacy?"21201493":"24784313")<<"\",\"image\":"<<state.image<<",\"rows\":"<<state.storage.address()
       <<",\"capacity_address\":"<<state.storage.capacity_address()<<",\"maximum_rows\":"<<sound_allocation::maximum_rows
       <<",\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(state.code.data())<<",\"bytes\":\""<<hex({state.code.data(),state.code.size()})<<"\"},\"edits\":[";
    bool comma=false;for(const auto& e:state.edits){if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<e.rva<<",\"original\":\""<<hex({e.original.data(),e.size})<<"\",\"replacement\":\""<<hex({e.replacement.data(),e.size})<<"\"}";}
    out<<"],\"guards\":[";comma=false;
    const auto& blob=state.legacy?sound_allocation_profile::legacy_bytes:sound_allocation_profile::current_bytes;
    for(const auto& g:sound_allocation_profile::guards){if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<g.rva+(state.legacy?0x6c0:0)<<",\"original\":\""<<hex({blob.data()+g.offset,g.size})<<"\"}";}
    out<<"]}\n";check(out.good(),"Export sound allocation production metadata");
}
void quiescence(Native& native,const sound_allocation::State& state) {
    struct Probe {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    // The protected ledger includes one-past field pointers beyond its reserved
    // allocation. A fresh VirtualAlloc can land there, causing the worker's RIP
    // to be rejected before its planted pointer. Use our existing fixture's
    // disjoint reservation so allocation placement cannot change this test.
    constexpr uint32_t worker_rva=0x10000;
    auto* worker=native.base+worker_rva;
    const auto worker_begin=reinterpret_cast<uintptr_t>(worker);
    check(std::none_of(state.ranges.begin(),state.ranges.end(),[&](const auto& range){
        return worker_begin<range.end && range.begin<worker_begin+4096;
    }),"Worker fixture overlaps a protected range");
    native.put(worker_rva,bytes,sizeof(bytes));
    std::vector<uintptr_t> probes{worker_begin};
    for(const auto& range:state.ranges){probes.push_back(range.begin);probes.push_back(range.end-1);}
    for(auto at:probes) {
        const bool expect_rejection=at!=worker_begin;
        Probe probe{at};const auto thread=CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(worker),&probe,0,nullptr);
        check(thread!=nullptr,"Create retained-pointer worker");const auto deadline=GetTickCount64()+5000;
        while(!probe.ready.load() && GetTickCount64()<deadline)SwitchToThread();bool rejected=false;
        bool pause_ok=false,outside=true;uintptr_t rejected_address{};DWORD rejected_thread{};
        if(probe.ready.load()) {
            native_compat::PausedThreads paused;pause_ok=paused.pause(true);
            if(pause_ok) {
                outside=state.quiescent(paused);rejected_address=paused.rejected_address;rejected_thread=paused.rejected_thread;
                rejected=expect_rejection?(!outside && rejected_address==at):outside;
            }
        }
        probe.stop.store(1);const auto ended=WaitForSingleObject(thread,5000);CloseHandle(thread);
        if(ended!=WAIT_OBJECT_0 || !rejected)
            std::cerr<<"Retained-pointer probe expected="<<std::hex<<at<<" actual="<<rejected_address<<std::dec
                <<" ready="<<probe.ready.load()<<" paused="<<pause_ok<<" outside="<<outside
                <<" rejected_thread="<<rejected_thread<<" wait="<<ended<<'\n';
        check(ended==WAIT_OBJECT_0 && rejected,"Retained ledger/consumer pointer check failed");
    }
}
void canaries(const sound_allocation::Record* rows,uint32_t count) {
    uintptr_t previous{};bool ended=false;
    for(uint32_t n=0;n<count;++n) {
        const auto& row=rows[n];if(!row.active){ended=true;continue;}
        check(!ended && row.active==1 && row.raw>=previous,"Native sort/active-prefix invariant");
        check(row.alignment>=128 && row.aligned%row.alignment==0 && row.total==row.requested+2*row.alignment,"Native alignment/total invariant");
        check(row.prefix==row.alignment-row.raw%row.alignment && row.aligned==row.raw+row.prefix && row.prefix+row.requested+row.suffix==row.total,"Native prefix/suffix invariant");
        for(uint32_t j=0;j<row.prefix;++j)check(reinterpret_cast<unsigned char*>(row.raw)[j]==0x55,"Native prefix canary");
        for(uint32_t j=0;j<row.requested;++j)check(reinterpret_cast<unsigned char*>(row.aligned)[j]==0x33,"Native payload initialization");
        for(uint32_t j=0;j<row.suffix;++j)check(reinterpret_cast<unsigned char*>(row.aligned+row.requested)[j]==0x66,"Native suffix canary");
        previous=row.raw+row.total;
    }
}
size_t unwind(const sound_allocation::State& state) {
    size_t cases=0;
    for(const auto& e:state.edits) {
        int32_t delta{};std::memcpy(&delta,e.replacement.data()+1,4);const auto bridge=state.image+e.rva+5+delta;
        DWORD64 image{};const auto fn=RtlLookupFunctionEntry(bridge,&image,nullptr);if(!fn)continue;
        const auto* info=reinterpret_cast<const unsigned char*>(image+fn->UnwindData);
        std::vector<std::pair<unsigned,unsigned>> allocations;
        for(unsigned n=0;n<info[2];++n){const auto* entry=info+4+n*2;check((entry[1]&15)==2,"Unexpected bridge unwind operation");allocations.push_back({entry[0],(entry[1]>>4)*8+8});}
        std::vector<unsigned> offsets{0,info[1],unsigned{info[1]}+1};for(auto [at,bytes]:allocations){offsets.push_back(at);if(at)offsets.push_back(at-1);(void)bytes;}
        for(auto offset:offsets) {
            alignas(16) std::array<uint64_t,128> stack{};auto* entry=&stack[96];*entry=0x1234567812345678;
            unsigned used=0;for(auto [at,bytes]:allocations)if(at<=offset)used+=bytes;
            CONTEXT context{};context.Rip=bridge+offset;context.Rsp=reinterpret_cast<DWORD64>(entry)-used;
            PVOID data{};DWORD64 establisher{};RtlVirtualUnwind(0,image,context.Rip,const_cast<PRUNTIME_FUNCTION>(fn),&context,&data,&establisher,nullptr);
            check(context.Rip==*entry && context.Rsp==reinterpret_cast<DWORD64>(entry+1),"Bridge partial-prologue unwind mismatch");++cases;
        }
    }
    check(cases>20,"Missing helper/flag bridge unwind cases");return cases;
}
void bridge_registers(sound_allocation::State& state) {
    alignas(16) std::array<unsigned char,160> observed{};
    for(unsigned n=64;n<observed.size();++n)observed[n]=static_cast<unsigned char>(n*17);
    const auto expected=observed;native_bridge::Code code;check(code.prepare(state.image),"Prepare register harness");
    native_bridge::Bytes b;b.add({0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9});
    for(unsigned n=0;n<6;++n)b.add({0xf3,0x0f,0x6f,static_cast<unsigned char>(0x43|(n<<3)),static_cast<unsigned char>(64+n*16)});
    // Last two XMM displacements need disp32 instead of signed disp8.
    b.resize(8);for(unsigned n=0;n<6;++n){b.add({0xf3,0x0f,0x6f,static_cast<unsigned char>(0x83|(n<<3))});b.number(uint32_t{64+n*16});}
    for(unsigned reg:{0u,1u,2u,8u,9u,10u,11u})sound_allocation::absolute(b,reg,0x1122334400000000ull+reg);
    b.add({0x68,0x47,0x02,0,0,0x9d});
    const auto& preparation=*std::find_if(state.edits.begin(),state.edits.end(),[&](const auto& e){return e.rva==0x2208d17+(state.legacy?0x6c0:0);});
    int32_t delta{};std::memcpy(&delta,preparation.replacement.data()+1,4);
    const auto bridge=state.image+preparation.rva+5+delta;
    // Code starts at offset0 in this fresh allocation.
    const auto relative=static_cast<int32_t>(bridge-(reinterpret_cast<uintptr_t>(code.data())+b.size()+5));b.add({0xe8});b.number(relative);
    for(auto [reg,offset]:std::array<std::pair<unsigned,unsigned>,7>{{{0,0},{1,8},{2,16},{8,24},{9,32},{10,40},{11,48}}})
        b.add({static_cast<unsigned char>(reg<8?0x48:0x4c),0x89,static_cast<unsigned char>(0x43|((reg&7)<<3)),static_cast<unsigned char>(offset)});
    b.add({0x9c,0x58,0x48,0x89,0x43,56});
    for(unsigned n=0;n<6;++n){b.add({0xf3,0x0f,0x7f,static_cast<unsigned char>(0x83|(n<<3))});b.number(uint32_t{64+n*16});}
    b.add({0x48,0x83,0xc4,0x20,0x5b,0xc3});const auto fn=code.function(b);check(code.seal(),"Seal register harness");
    reinterpret_cast<void(*)(void*)>(fn)(observed.data());const auto* words=reinterpret_cast<const uint64_t*>(observed.data());
    check(words[0]==state.storage.address()+0x50 && words[1]==state.storage.address()+state.storage.capacity()*104+0x50,"Allocation bridge output registers");
    const std::array<unsigned,5> regs{2,8,9,10,11};for(size_t n=0;n<regs.size();++n)check(words[n+2]==0x1122334400000000ull+regs[n],"Extra volatile GPR clobbered");
    check((words[7]&0x8d5)==(0x247&0x8d5) && !std::memcmp(observed.data()+64,expected.data()+64,96),"Allocation bridge flags/XMM clobbered");
}
void heap_overflow_tests(bool legacy) {
    Native native(legacy);sound_allocation::State state;
    check(state.prepare(native.address(),legacy),"Prepare audio overflow fixture");
    auto read=[&](uint32_t at,void* out,size_t n){return native.read(at,out,n);};
    auto write=[&](uint32_t at,const void* in,size_t n){return native.write(at,in,n);};
    check(state.apply(read,write),"Apply audio overflow fixture");
    errors=0;
    const auto old_heap=native.heap_words()[0],old_size=native.heap_words()[1];
    const auto first=native.allocate(0x700000,4096);
    check(first && state.heap.overflow.count()==0,"Ordinary sound left native heap");
    const auto spill=native.allocate(0x200000,4096);
    check(spill && spill%4096==0 && state.heap.overflow.count()==1 && errors==0,"Audio overflow did not allocate");
    check(spill<old_heap || spill>=old_heap+old_size,"Overflow overlaps the original heap");
    check(native.heap_words()[0]==old_heap && native.heap_words()[1]==old_size,"Audio heap pointers moved");
    const auto saved_rows=std::vector<sound_allocation::Record>(state.storage.rows(),state.storage.rows()+state.storage.capacity());
    auto* bytes=reinterpret_cast<unsigned char*>(spill);
    check(bytes[0]==0x33 && bytes[0x1fffff]==0x33,"Audio overflow initialization");
    bytes[-1]^=1;native.validate();check(errors==1,"Audio overflow prefix corruption ignored");
    native.free(spill);check(errors==2 && state.heap.overflow.count()==1,"Corrupt block freed or ownership lost");bytes[-1]^=1;
    bytes[0x200000]^=1;native.validate();check(errors==3,"Audio overflow suffix corruption ignored");bytes[0x200000]^=1;
    native.free(first);const auto reused=native.allocate(1024,4096);
    check(reused==first,"Native free space not reused while audio overflow is live");
    check(state.heap.overflow.count()==1,"Native free released foreign audio overflow");
    native.free(spill);check(state.heap.overflow.bytes()==0 && state.heap.overflow.count()==0,"Audio unload leaked overflow");
    MEMORY_BASIC_INFORMATION region{};VirtualQuery(reinterpret_cast<void*>(spill),&region,sizeof(region));
    check(region.State==MEM_FREE,"Audio overflow reservation was not released");
    native.free(reused);
    for(unsigned n=0;n<3;++n) {
        const auto pointer=native.allocate(0x900000,256);check(pointer && state.heap.overflow.count()==1,"Audio reload failed");
        native.free(pointer);check(!state.heap.overflow.count(),"Audio reload leaked");
    }
    check(native.allocate(UINT32_MAX,4096)==0 && errors==4,"Oversized sound allocation wrapped");
    sound_heap::Storage storage;
    size_t freed{};auto none=[](size_t)->void*{return nullptr;};auto release=[&](void* p){++freed;return VirtualFree(p,0,MEM_RELEASE)!=FALSE;};
    check(!storage.allocate("failure",4096,128,none,release) && storage.count()==0 && !freed,"Sound allocation failure retained ownership");
    const auto pointer=storage.allocate("owned",512,192,sound_heap::Storage::commit,release);
    check(pointer && pointer%192==0,"Non-power-of-two native alignment changed");
    check(storage.release(pointer,[](void*){return false;})==sound_heap::Storage::Released::failed && storage.count()==1,"Failed release lost its owner");
    check(storage.release(pointer,release)==sound_heap::Storage::Released::released && freed==1,"Owned retry release failed");
    check(storage.release(pointer,release)==sound_heap::Storage::Released::foreign && freed==1,"Double release accepted");
    sound_allocation::Record row{};row.active=1;row.raw=0x100000;row.total=789683788;
    check(!sound_heap::fits(&row,1,0x100000,976549856,262109908),"User sound-bank exhaustion was not recognized");
    for(const auto address:{state.heap.allocate_gateway,state.heap.free_gateway,state.heap.validate_gateway}) {
        for(unsigned offset=0;offset<14;++offset) {
            DWORD64 owner{};const auto fn=RtlLookupFunctionEntry(address,&owner,nullptr);check(fn!=nullptr,"Missing gateway unwind");
            alignas(16) std::array<uint64_t,128> stack{};auto* entry=&stack[96];*entry=0x1234567812345678;
            CONTEXT context{};context.Rip=address+offset;context.Rbp=0x111;context.Rbx=0x222;
            context.Rsi=0x333;context.Rdi=0x444;context.R14=0x555;
            unsigned used{};
            if(address==state.heap.allocate_gateway) {
                entry[3]=context.Rbp;entry[-1]=context.Rsi;entry[-2]=context.Rdi;entry[-3]=context.R14;
                used=(offset>=6?8:0)+(offset>=7?8:0)+(offset>=9?8:0)+(offset>=13?32:0);
            } else if(address==state.heap.free_gateway) {
                entry[1]=context.Rbx;entry[-1]=context.Rdi;used=(offset>=6?8:0)+(offset>=10?48:0);
                if(offset>=13)context.Rbx=0x999;
            } else {entry[-1]=context.Rbx;used=(offset>=2?8:0)+(offset>=6?32:0);}
            context.Rsp=reinterpret_cast<DWORD64>(entry)-used;PVOID data{};DWORD64 establisher{};
            RtlVirtualUnwind(0,owner,context.Rip,const_cast<PRUNTIME_FUNCTION>(fn),&context,&data,&establisher,nullptr);
            check(context.Rip==*entry && context.Rsp==reinterpret_cast<DWORD64>(entry+1) &&
                context.Rbp==0x111 && context.Rbx==0x222 && context.Rsi==0x333 && context.Rdi==0x444 && context.R14==0x555,"Audio gateway unwind/register preservation");
        }
    }
    std::cout<<(legacy?"21201493":"24784313")<<": audio overflow, canaries, exact frees, native reuse, reload, failures and 42 gateway unwind states passed\n";
}
void run(bool legacy,const std::filesystem::path& directory) {
    Native native(legacy);sound_allocation::State state;check(state.prepare(native.address(),legacy),"Prepare ledger expansion");
    auto read=[&](uint32_t at,void* out,size_t n){return native.read(at,out,n);};
    auto write=[&](uint32_t at,const void* in,size_t n){return native.write(at,in,n);};
    // Native baseline reaches the real 128-row fatal, then its own frees leave
    // a sorted partly occupied ledger for activation capture.
    errors=0;std::vector<uintptr_t> initial;
    for(unsigned n=0;n<128;++n)initial.push_back(native.allocate(1+n%29,n%2?256:32));
    check(std::all_of(initial.begin(),initial.end(),[](auto p){return p!=0;}) && errors==0,"Native baseline allocations");
    check(native.allocate(10)==0 && errors==1 && sort_count==128 && sort_stride==104,"Native 128-row failure or coupled stride changed");
    for(size_t n=initial.size();n-->18;)native.free(initial[n]);initial.resize(18);
    canaries(native.rows(),128);const std::vector<unsigned char> original(native.base+sound_allocation::original_rva-32,native.base+sound_allocation::original_rva+128*104+128);
    for(const auto& g:sound_allocation_profile::guards) {
        native.base[g.rva+native.shift+g.size-1]^=1;size_t writes=0;
        auto no_write=[&](uint32_t,const void*,size_t){++writes;return false;};
        check(!state.apply(read,no_write) && writes==0,"Foreign complete guard accepted");native.base[g.rva+native.shift+g.size-1]^=1;
    }
    for(size_t failure=0;failure<state.edits.size();++failure)for(bool after:{false,true}) {
        size_t writes=0;auto fail=[&](uint32_t at,const void* in,size_t n){if(writes++==failure){if(after)write(at,in,n);return false;}return write(at,in,n);};
        check(!state.apply(read,fail) && state.transaction.rollback_ok && state.validate_guards(read) && !state.storage.captured(),"Injected write failure lost rollback/capture state");
    }
    check(state.apply(read,write),"Capture partly occupied native ledger/apply");
    check(!std::memcmp(state.storage.rows(),native.rows(),128*104),"Existing native ledger changed during migration");
    native.base[state.edits[5].rva]^=1;check(!state.restore(read,write),"Foreign ownership overwritten");
    check(native.base[state.edits[5].rva]==(state.edits[5].replacement[0]^1),"Foreign byte lost");
    native.base[state.edits[5].rva]^=1;check(state.restore(read,write) && state.validate_guards(read) && !state.active.load(),"Owned startup rollback");
    check(state.apply(read,write),"Reapply ledger");const auto unwind_cases=unwind(state);quiescence(native,state);export_state(directory,state);bridge_registers(state);
    errors=0;std::vector<uintptr_t> pointers=initial;
    for(unsigned n=18;n<700;++n)pointers.push_back(native.allocate(1+n%61,n%4==0?4096:n%4==1?2048:n%4==2?256:32));
    check(errors==0 && state.storage.capacity()==1024 && sort_count==1024 && sort_stride==104,"Native expanded allocation/growth/sort count");
    canaries(state.storage.rows(),1024);native.validate();check(errors==0,"Native guard validation rejected expanded ledger");
    const auto damaged=state.storage.rows()[699];*reinterpret_cast<unsigned char*>(damaged.raw)^=1;native.validate();
    check(errors==1,"Expanded last-record prefix overwrite was not diagnosed");*reinterpret_cast<unsigned char*>(damaged.raw)^=1;
    *reinterpret_cast<unsigned char*>(damaged.aligned+damaged.requested)^=1;native.validate();
    check(errors==2,"Expanded last-record suffix overwrite was not diagnosed");*reinterpret_cast<unsigned char*>(damaged.aligned+damaged.requested)^=1;
    // Native first-fit consumes a real freed interior gap, retaining heap pointers.
    const auto gap_row=state.storage.rows()[400];native.free(gap_row.aligned);
    for(uint32_t n=0;n<gap_row.total;++n)check(reinterpret_cast<unsigned char*>(gap_row.raw)[n]==0x44,"Native free fill changed");
    const auto reused=native.allocate(gap_row.requested,gap_row.alignment);check(reused==gap_row.aligned,"Native interior gap was not reused");
    for(auto pointer:pointers)native.free(pointer);
    check(std::all_of(state.storage.rows(),state.storage.rows()+1024,[](const auto& r){return !r.active;}),"Native expanded unload leaked allocation rows");
    for(unsigned n=0;n<300;++n)pointers[n]=native.allocate(19,128);
    for(unsigned n=0;n<300;++n)native.free(pointers[n]);
    check(state.storage.capacity()==1024 && errors==2 && sort_stride==104,"Native unload/reload capacity or diagnostics changed");
    native.free(0x12345678);check(errors==4,"Native unknown-free diagnostics changed");
    // Direct native gap calls safely exercise fatal OOM paths without allowing
    // a returning fake fatal callback to continue into unsafe allocation writes.
    native.heap_words()[1]=1;native.gap(512);check(errors==5,"Native empty-heap exhaustion handling changed");
    native.heap_words()[1]=0x800000;native.allocate(10);native.heap_words()[1]=1;native.gap(512);
    check(errors==6,"Native occupied-heap exhaustion handling changed");native.heap_words()[1]=0x800000;
    check(!state.restore(read,write),"Rollback accepted touched ledger");
    check(!std::memcmp(original.data(),native.base+sound_allocation::original_rva-32,original.size()),"Activation/native use changed original ledger or neighboring globals");native.sentinels();
    // Run the unchanged fatal scan at the configured ceiling, without asking
    // qsort or the audio heap to materialize262144 audio allocations.
    check(VirtualAlloc(reinterpret_cast<void*>(state.storage.address()),sound_allocation::maximum_rows*104,MEM_COMMIT,PAGE_READWRITE)!=nullptr,"Commit maximum ledger test");
    state.storage.publish(sound_allocation::maximum_rows);for(uint32_t n=0;n<sound_allocation::maximum_rows;++n)state.storage.rows()[n].active=1;
    check(native.allocate(1)==0 && errors==7,"Expanded native ceiling fatal changed or wrapped");native.sentinels();
    std::cout<<(legacy?"21201493":"24784313")<<": original128 fatal; native700 allocations, unload/reload300; 28 write failures; 5 guards; "<<unwind_cases<<" unwind; "<<state.ranges.size()*2<<" retained-pointer checks passed\n";
}
void storage_tests(const std::filesystem::path& capture) {
    constexpr uint64_t gib=1024ull*1024*1024;
    constexpr size_t first_growth=size_t{sound_allocation::original_rows}*sound_allocation::stride;
    static_assert(!sound_allocation::Storage::within_budget(first_growth,8*gib,gib,16*gib));
    static_assert(!sound_allocation::Storage::within_budget(first_growth,8*gib,gib+first_growth*8-1,16*gib));
    static_assert(sound_allocation::Storage::within_budget(first_growth,445206528ull,6687375360ull,16*gib));
    static_assert(sound_allocation::Storage::within_budget(first_growth,0,gib+first_growth*8,16*gib));
    static_assert(!sound_allocation::Storage::within_budget(first_growth,4*gib,gib/2,4*gib));
    static_assert(sound_allocation::Storage::within_budget(first_growth,0,gib/2+first_growth*8,4*gib));
    check(sound_allocation::Storage::within_budget(first_growth,445206528ull,6687375360ull,16*gib) &&
        !sound_allocation::Storage::within_budget(first_growth,8*gib,gib,16*gib),
        "Sound ledger Standby-cache or commit headroom policy failed");
    Native native(false);auto read=[&](uint32_t at,void* out,size_t n){return native.read(at,out,n);};
    sound_allocation::Storage storage;check(storage.prepare() && storage.capture(native.address(),read),"Storage capture");
    auto failing=[](void*,size_t){return false;};
    for(uint32_t n=0;n<128;++n)storage.rows()[n].active=1;
    check(!storage.ensure_free(failing) && storage.capacity()==128,"Failed commit published capacity");
    auto commit=[](void* at,size_t n){return VirtualAlloc(at,n,MEM_COMMIT,PAGE_READWRITE)!=nullptr;};
    while(storage.capacity()<sound_allocation::maximum_rows){const auto before=storage.capacity();check(storage.ensure_free(commit),"Grow bookkeeping to ceiling");
        check(storage.capacity()==before*2,"Growth increment");for(uint32_t n=0;n<storage.capacity();++n)storage.rows()[n].active=1;}
    check(!storage.ensure_free(commit) && storage.capacity()==262144,"Ceiling overflow accepted");
    storage.rows()[262143].active=0;check(storage.ensure_free(failing) && storage.capacity()==262144,"Last row unavailable at ceiling");
    const auto heap0=native.heap_words()[0],heap1=native.heap_words()[1];
    for(unsigned n=0;n<4;++n){sound_allocation::Storage invalid;check(invalid.prepare(),"Prepare invalid capture");
        native.heap_words()[0]=n==0?0:n==2?UINT64_MAX:heap0;native.heap_words()[1]=n==1?0:n==2?2:heap1;
        if(n==3)native.rows()[0].active=2;check(!invalid.capture(native.address(),read),"Invalid heap/ledger capture accepted");native.rows()[0].active=0;}
    native.heap_words()[0]=heap0;native.heap_words()[1]=heap1;
    if(!capture.empty()) {
        std::ifstream in(capture,std::ios::binary);std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)),{});
        check(bytes.size()==0x34c0,"Captured ledger extent");
        auto captured=[&](uint32_t at,void* out,size_t n){if(at<0x1809bd70 || at-0x1809bd70+n>bytes.size())return false;std::memcpy(out,bytes.data()+at-0x1809bd70,n);return true;};
        sound_allocation::Storage replay;check(replay.prepare() && replay.capture(0,captured),"Real native fatal ledger replay");
        check(std::count_if(replay.rows(),replay.rows()+128,[](const auto& r){return r.active!=0;})==128,"Fatal native active count");
        check(!std::memcmp(replay.rows(),bytes.data()+32,128*104),"Fatal ledger migration changed raw/aligned pointers");
    }
    std::cout<<"Storage: commit failure, all growth increments through262144, last row, heap/extent validation, captured fatal ledger passed\n";
}
}
int main(int argc,char** argv) {
    try {const std::filesystem::path out=argc>1?argv[1]:"";run(false,out);run(true,out);storage_tests(argc>2?argv[2]:"");heap_overflow_tests(false);heap_overflow_tests(true);return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
