#include "stream_file_expansion.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
stream_file_expansion::State* running{};
int allocator(){return running->allocate();}
size_t quiescence(stream_file_expansion::State& state) {
    struct Probe {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    auto* worker=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    check(worker!=nullptr,"allocate paused worker probe");std::memcpy(worker,bytes,sizeof(bytes));
    DWORD old{};check(VirtualProtect(worker,4096,PAGE_EXECUTE_READ,&old)!=FALSE,"protect worker probe");
    FlushInstructionCache(GetCurrentProcess(),worker,sizeof(bytes));
    std::vector<std::pair<uintptr_t,bool>> pointers;
    for(const auto& range:state.ranges) {
        pointers.emplace_back(range.begin,false);pointers.emplace_back(range.end-1,false);
    }
    // Old background reads retain original record/base pointers by design.
    pointers.emplace_back(state.storage.original(),true);
    pointers.emplace_back(state.storage.original()+128*344,true);
    for(const auto [pointer,allowed]:pointers) {
        Probe probe{pointer};const auto thread=CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(worker),&probe,0,nullptr);
        check(thread!=nullptr,"create paused worker probe");const auto deadline=GetTickCount64()+5000;
        while(!probe.ready.load() && GetTickCount64()<deadline)SwitchToThread();
        bool matches=false;
        if(probe.ready.load()) {
            native_compat::PausedThreads threads;
            if(threads.pause(true))matches=state.quiescent(threads)==allowed && (allowed || threads.rejected_address==pointer);
        }
        probe.stop.store(1);const auto ended=WaitForSingleObject(thread,5000);CloseHandle(thread);
        check(ended==WAIT_OBJECT_0 && matches,"unsafe streaming pause boundary");
    }
    VirtualFree(worker,0,MEM_RELEASE);return pointers.size();
}
struct Image {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1d800000,MEM_RESERVE,PAGE_NOACCESS));
    Image(){check(memory!=nullptr,"reserve synthetic executable");}
    ~Image(){VirtualFree(memory,0,MEM_RELEASE);}
    uintptr_t base() const{return reinterpret_cast<uintptr_t>(memory);}
    void commit(uint32_t at,size_t size) {
        check(VirtualAlloc(memory+at,size,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=nullptr,"commit test region");
    }
    bool read(uint32_t at,void* out,size_t size) {
        SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),memory+at,out,size,&count) && count==size;
    }
    bool write(uint32_t at,const unsigned char* in,size_t size) {
        SIZE_T count{};const auto ok=WriteProcessMemory(GetCurrentProcess(),memory+at,in,size,&count);
        FlushInstructionCache(GetCurrentProcess(),memory+at,size);return ok && count==size;
    }
};
void run(bool legacy) {
    using namespace stream_file_storage;
    Image image;const auto shift=legacy?0x6c0u:0u;
    image.commit(cursor_rva,records_rva-cursor_rva+native_slots*stride);
    for(const auto& guard:stream_file_profile::guards) {
        const auto at=guard.rva+shift;image.commit(at,guard.size);
        const auto& bytes=legacy?guard.old_bytes:guard.bytes;
        std::memcpy(image.memory+at,bytes.data(),guard.size);
    }
    stream_file_expansion::State state;running=&state;
    check(state.prepare(image.base(),legacy,reinterpret_cast<uintptr_t>(&allocator)),"prepare stream profile");
    const auto worker_checks=quiescence(state);
    auto read=[&](uint32_t at,void* out,size_t size){return image.read(at,out,size);};
    auto write=[&](uint32_t at,const unsigned char* in,size_t size){return image.write(at,in,size);};
    const auto baseline=[&] {
        for(const auto& guard:stream_file_profile::guards)check(!std::memcmp(image.memory+guard.rva+shift,
            (legacy?guard.old_bytes:guard.bytes).data(),guard.size),"original code not restored");
    };
    size_t mutations=0;
    for(const auto& guard:stream_file_profile::guards)for(unsigned n=0;n<guard.size;++n) {
        auto& byte=image.memory[guard.rva+shift+n];byte^=1;
        check(!state.validate_guards(read),"foreign full-function byte accepted");byte^=1;++mutations;
    }
    // Every attempted partial instruction write must roll back exactly; the
    // owned transaction includes a failed writer which might have copied bytes.
    for(size_t fail=0;fail<state.edits.size();++fail) {
        size_t call=0;
        auto broken=[&](uint32_t at,const unsigned char* in,size_t size) {
            const auto ok=write(at,in,size);return call++==fail?false:ok;
        };
        check(!state.apply(read,broken) && state.transaction.rollback_ok,"partial write rollback");baseline();
    }
    check(state.apply(read,write),"apply stream instructions");
    check(state.restore(read,write),"startup rollback");baseline();
    check(state.apply(read,write) && state.publish(),"reapply stream instructions");
    const auto allocate_native=reinterpret_cast<int(*)()>(image.base()+0x2121e70+shift);
    const auto get_size=reinterpret_cast<uint64_t(*)(int)>(image.base()+0x2121730+shift);
    const auto get_position=reinterpret_cast<uint64_t(*)(int)>(image.base()+0x2121830+shift);
    const auto set_position=reinterpret_cast<void(*)(int,uint64_t)>(image.base()+0x2121810+shift);
    const auto is_open=reinterpret_cast<unsigned char(*)(int)>(image.base()+0x2121850+shift);
    check(!get_size(-1) && !get_size(128) && !is_open(-1),"native invalid IDs retained");
    std::array<uintptr_t,300> retained{};
    for(unsigned i=0;i<retained.size();++i) {
        check(allocate_native()==static_cast<int>(i),"native allocator ID sequence");
        retained[i]=state.storage.address(i);
        check(retained[i] && is_open(i),"native open lookup above 128");
        const uint64_t size=uint64_t{0x1020304000000000}+i;
        std::memcpy(reinterpret_cast<void*>(retained[i]+0x120),&size,8);
        check(get_size(i)==size,"native size getter extra record");
        set_position(i,size+2);check(get_position(i)==size+2,"native seek and tell extra record");
    }
    check(state.storage.capacity()==512,"demand grows only as needed");
    for(unsigned i=0;i<retained.size();++i)check(state.storage.address(i)==retained[i],"record pointer moved");
    check(retained[127]==image.base()+records_rva+127*stride && retained[128]==state.storage.extra(),"segment boundary");
    // Failed OS commitment must preserve the cursor, every published boundary,
    // the original records and the one remaining free record.
    while(state.storage.capacity()==512 && *reinterpret_cast<uint32_t*>(image.memory+cursor_rva)!=511)
        check(allocate_native()>=0,"fill current committed arena");
    const auto old_cursor=*reinterpret_cast<uint32_t*>(image.memory+cursor_rva);
    const auto old_end=*reinterpret_cast<const uintptr_t*>(state.storage.end_address(0));
    check(state.storage.allocate([](void*,size_t){return false;})==-1,"OS allocation failure propagated");
    check(state.storage.capacity()==512 && *reinterpret_cast<uint32_t*>(image.memory+cursor_rva)==old_cursor &&
        *reinterpret_cast<const uintptr_t*>(state.storage.end_address(0))==old_end && !is_open(511),"failed growth mutated records");
    // Free a previous extra record. The ring returns its current spare first,
    // then reuses that released native ID without another growth.
    *reinterpret_cast<unsigned char*>(retained[150]+0x108)=0;
    check(allocate_native()==511 && allocate_native()==150 && state.storage.capacity()==1024,"native free ID reused");
    while(state.storage.capacity()<maximum_slots)check(state.storage.grow(),"reserve maximum stable range");
    for(const auto id:{127u,128u,65534u,65535u}) {
        const auto address=state.storage.address(id);check(address!=0,"last file record address");
        uint64_t value=0x1234567800000000ull+id;
        std::memcpy(reinterpret_cast<void*>(address+0x120),&value,8);check(get_size(id)==value,"last native file getter");
        set_position(id,value+4);check(get_position(id)==value+4,"last native file setter");
    }
    check(get_size(65536)==0 && !is_open(65536) && !state.storage.grow(),"native maximum/error handling retained");
    for(uint32_t i=0;i<maximum_slots;++i)*reinterpret_cast<unsigned char*>(state.storage.address(i)+0x108)=1;
    const auto spare=*reinterpret_cast<uint32_t*>(image.memory+cursor_rva);
    *reinterpret_cast<unsigned char*>(state.storage.address(spare)+0x108)=0;
    check(state.storage.allocate()==-1 && !is_open(spare) &&
        *reinterpret_cast<uint32_t*>(image.memory+cursor_rva)==spare,"exhaustion must preserve final spare and cursor");
    *reinterpret_cast<unsigned char*>(state.storage.address(65535)+0x108)=0;
    check(state.storage.allocate()==static_cast<int>(spare) &&
        *reinterpret_cast<uint32_t*>(image.memory+cursor_rva)==65535,"reuse released last file ID after maximum exhaustion");
    check(!state.restore(read,write),"published streaming storage must remain owned");
    std::cout<<(legacy?21201493:24784313)<<": "<<mutations<<" guard mutations; "<<state.edits.size()
        <<" partial write rollbacks; "<<worker_checks<<" paused worker checks; native allocation/getters/setters/growth/reuse/max passed\n";
}
}
int main() {
    try{run(false);run(true);return 0;}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
