#include "model_mesh_mesh_expansion.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Memory {
    std::map<uint32_t,unsigned char> bytes;
    void add(uint32_t at,const unsigned char* data,size_t size) {
        for(size_t n=0;n<size;++n) {
            const auto [it,inserted]=bytes.emplace(at+static_cast<uint32_t>(n),data[n]);
            check(inserted || it->second==data[n],"Conflicting mesh guard bytes");
        }
    }
    bool read(uint32_t at,void* out,size_t size) {
        for(size_t n=0;n<size;++n) {
            const auto it=bytes.find(at+static_cast<uint32_t>(n));if(it==bytes.end())return false;
            static_cast<unsigned char*>(out)[n]=it->second;
        }
        return true;
    }
    bool write(uint32_t at,const void* in,size_t size) {
        for(size_t n=0;n<size;++n)bytes[at+static_cast<uint32_t>(n)]=static_cast<const unsigned char*>(in)[n];
        return true;
    }
};
std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[]="0123456789abcdef";std::string value;
    for(auto c:bytes){value+=digits[c>>4];value+=digits[c&15];}return value;
}

size_t quiescence_tests(const model_mesh_mesh_expansion::State& state) {
    size_t cases=0;
    struct Probe {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    auto* worker=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    check(worker!=nullptr,"Allocate mesh quiescence fixture");std::memcpy(worker,bytes,sizeof(bytes));
    DWORD old{};check(VirtualProtect(worker,4096,PAGE_EXECUTE_READ,&old)!=FALSE,"Protect mesh quiescence fixture");
    FlushInstructionCache(GetCurrentProcess(),worker,sizeof(bytes));
    for(unsigned bank=0;bank<model_mesh_mesh_storage::table_count;++bank)for(auto at:{
        state.image+model_mesh_mesh_storage::Storage::original_rva(bank),
        state.image+model_mesh_mesh_storage::Storage::original_rva(bank)+model_mesh_mesh_storage::Storage::original_bytes(bank),
        state.storage.table(bank),state.storage.table(bank)+model_mesh_mesh_storage::Storage::bytes(bank)}) {
        Probe probe{at};
        const auto thread=CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(worker),&probe,0,nullptr);
        check(thread!=nullptr,"Create mesh quiescence worker");
        const auto deadline=GetTickCount64()+5000;
        while(!probe.ready.load() && GetTickCount64()<deadline)SwitchToThread();
        bool rejected=false;
        if(probe.ready.load()) {
            native_compat::PausedThreads paused;
            if(paused.pause(true))rejected=!state.quiescent(paused) && paused.rejected_address==at;
        }
        probe.stop.store(1);const auto ended=WaitForSingleObject(thread,5000);CloseHandle(thread);
        check(ended==WAIT_OBJECT_0 && rejected,"Accepted a worker retaining an original or owned mesh table pointer or one-past-end");
        ++cases;
    }
    VirtualFree(worker,0,MEM_RELEASE);
    return cases;
}
size_t unwind_tests(const model_mesh_mesh_expansion::State& state) {
    size_t cases=0;
    for(const auto& edit:state.edits) {
        if(edit.replacement[0]!=0xe8)continue;
        int32_t relative{};std::memcpy(&relative,edit.replacement.data()+1,4);
        const auto target=state.image+edit.rva+5+static_cast<intptr_t>(relative);
        DWORD64 code_base{};const auto* function=RtlLookupFunctionEntry(target,&code_base,nullptr);
        if(!function)continue; // MOV-only leaf bridges leave RSP untouched.
        const auto size=code_base+function->EndAddress-target;
        const auto* bytes=reinterpret_cast<const unsigned char*>(target);
        check(size>=5 && bytes[0]==0x41 && (bytes[1]==0x52 || bytes[1]==0x53),"Unexpected mesh unwind prologue");
        std::vector<size_t> offsets{0,2,size-3,size-1};
        if(size>17 && bytes[15]==0x72) {
            const auto native_branch=size_t{17}+bytes[16];
            check(native_branch>=3 && native_branch<size && bytes[native_branch-1]==0xc3,"Invalid mesh branch epilogue");
            offsets.push_back(native_branch-3);offsets.push_back(native_branch-1);
        }
        for(const auto offset:offsets) {
            std::array<DWORD64,6> stack{};constexpr DWORD64 caller=0x1122334455667788;
            const auto original_rsp=reinterpret_cast<DWORD64>(&stack[2]);stack[1]=0xabcdef12345678;stack[2]=caller;
            CONTEXT context{};context.ContextFlags=CONTEXT_ALL;context.Rip=target+offset;
            context.Rsp=offset==0 || bytes[offset]==0xc3?original_rsp:original_rsp-8;
            void* handler{};DWORD64 establisher{};
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,code_base,context.Rip,const_cast<PRUNTIME_FUNCTION>(function),
                &context,&handler,&establisher,nullptr);
            check(context.Rip==caller && context.Rsp==original_rsp+8,"Model bridge did not unwind to its native caller");++cases;
        }
    }
    return cases;
}
using namespace model_mesh_mesh_storage;
struct Native {
    unsigned char* image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x11000000,MEM_RESERVE,PAGE_READWRITE));
    Native() {
        check(image!=nullptr,"Reserve synthetic mesh image");
        const auto commit=[&](uint32_t at,size_t size) {
            const auto start=at&~uint32_t{4095};
            check(VirtualAlloc(image+start,size+at-start,MEM_COMMIT,PAGE_READWRITE)!=nullptr,"Commit native mesh storage");
        };
        commit(header_rva,original_slots*stride);commit(bitmap_rva,13*original_slots/8+4*original_slots*4);
        commit(queue_rva,original_slots*2);
        commit(scratch_rva,original_slots+32);commit(0x10b1c550,32);
    }
    ~Native(){if(image)VirtualFree(image,0,MEM_RELEASE);}
};
void export_state(const std::filesystem::path& directory,const model_mesh_mesh_expansion::State& state) {
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(state.legacy?"mesh-production-21201493.json":"mesh-production-24784313.json"));
    out<<"{\"build\":\""<<(state.legacy?"21201493":"24784313")<<"\",\"image\":"<<state.image
        <<",\"extra\":"<<state.storage.extra()<<",\"capacity_address\":"<<reinterpret_cast<uintptr_t>(state.storage.capacity_address())<<",\"tables\":[";
    for(unsigned n=0;n<table_count;++n){if(n)out<<',';out<<state.storage.table(n);}
    out<<"],\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(state.code.data())<<",\"bytes\":\""
        <<hex({state.code.data(),state.code.size()})<<"\"},\"edits\":[";
    bool comma=false;for(const auto& edit:state.edits) {
        if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
            <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";check(out.good(),"Write private production mesh export");
}
size_t native_unwind(const model_mesh_mesh_expansion::State& state,Memory& memory) {
    const auto& guard=model_mesh_mesh_profile::guards.back();
    const auto xdata=state.legacy?guard.old_rva:guard.rva;
    const auto commit=[&](uint32_t rva,size_t bytes) {
        const auto page=rva&~uint32_t{4095};
        check(VirtualAlloc(reinterpret_cast<void*>(state.image+page),bytes+rva-page,MEM_COMMIT,PAGE_READWRITE)!=nullptr,"Commit mesh unwind test");
        check(memory.read(rva,reinterpret_cast<void*>(state.image+rva),bytes),"Copy captured mesh unwind test bytes");
    };
    commit(0x1cfb0f0,0x7c4);commit(xdata,48);
    RUNTIME_FUNCTION function{0x1cfb0f0,0x1cfb8b4,xdata};
    std::vector<DWORD64> stack((0xa0b0+128)/8);
    const auto rsp=reinterpret_cast<uintptr_t>(stack.data());
    constexpr DWORD64 caller=0x1122334455667788;
    const std::array<DWORD64,5> values{0x151515,0x141414,0x131313,0x121212,0x555555};
    for(size_t n=0;n<values.size();++n)stack[0xa0b0/8+n]=values[n];
    stack[0xa0b0/8+5]=caller;stack[0xa0b0/8+7]=0xbbbbbb;stack[0xa0b0/8+8]=0x666666;stack[0xa0b0/8+9]=0x777777;
    CONTEXT context{};context.ContextFlags=CONTEXT_ALL;context.Rip=state.image+0x1cfb200;context.Rsp=rsp;
    context.Rbp=(rsp+0x60)&~uintptr_t{63};
    void* handler{};DWORD64 establisher{};
    const auto routine=RtlVirtualUnwind(UNW_FLAG_EHANDLER,state.image,context.Rip,&function,&context,&handler,&establisher,nullptr);
    check(context.Rip==caller && context.Rsp==rsp+0xa0b0+48 && context.R15==values[0] && context.R14==values[1] &&
        context.R13==values[2] && context.R12==values[3] && context.Rbp==values[4] && context.Rbx==0xbbbbbb &&
        context.Rsi==0x666666 && context.Rdi==0x777777,"Expanded native mesh stack did not unwind saved registers");
    check(reinterpret_cast<uintptr_t>(routine)==state.image+0x2bc3344+(state.legacy?0x6c0:0) &&
        reinterpret_cast<uintptr_t>(handler)==state.image+xdata+36,"Changed native mesh GS handler identity/data");
    const auto* gs=static_cast<const uint32_t*>(handler);
    check(gs[1]==0x60 && gs[2]==0x40,"Changed native aligned frame GS base");
    uint32_t cookie{};check(memory.read(xdata+36,&cookie,4) && cookie==0xa044,"Wrong native mesh GS-cookie offset");
    return 1;
}
}

int main(int argc,char** argv) try {
    using namespace model_mesh_mesh_storage;
    const auto directory=argc==2?std::filesystem::path(argv[1]):std::filesystem::path{};
    size_t refusals{},rollbacks{},foreign{},guarded{},unwinds{},quiescent{};
    for(bool legacy:{false,true}) {
        Native native;model_mesh_mesh_expansion::State state;
        check(state.prepare(reinterpret_cast<uintptr_t>(native.image),legacy),"Prepare coordinated mesh manifest");
        unwinds+=unwind_tests(state);
        Memory memory;
        for(const auto& guard:model_mesh_mesh_profile::guards)
            memory.add(legacy?guard.old_rva:guard.rva,(legacy?guard.old_bytes:guard.bytes).data(),guard.size);
        for(const auto& edit:state.edits)memory.add(edit.rva,edit.original.data(),edit.size);
        auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
        auto write=[&](uint32_t rva,const unsigned char* in,size_t size){return memory.write(rva,in,size);};
        check(state.validate_guards(read),"Captured mesh consumer guards");
        for(const auto& guard:model_mesh_mesh_profile::guards) {
            const auto at=(legacy?guard.old_rva:guard.rva)+guard.size/2;
            memory.bytes[at]^=0x80;check(!state.validate_guards(read),"Accepted modified mesh consumer");memory.bytes[at]^=0x80;++guarded;
        }
        for(size_t fail=0;fail<state.edits.size();++fail) {
            const auto& edit=state.edits[fail];memory.bytes[edit.rva]^=0x80;
            check(!state.transaction.apply(state.edits,read,write),"Accepted changed mesh instruction or xdata");
            memory.bytes[edit.rva]^=0x80;++refusals;
            for(bool after:{false,true}) {
                size_t writes=0;
                auto failure=[&](uint32_t rva,const unsigned char* in,size_t size) {
                    if(writes++==fail){if(after)write(rva,in,size);return false;}return write(rva,in,size);
                };
                check(!state.transaction.apply(state.edits,read,failure) && state.transaction.rollback_ok,"Mesh rollback failed");++rollbacks;
            }
            check(state.transaction.apply(state.edits,read,write),"Mesh ownership fixture apply");
            memory.bytes[edit.rva]^=0x80;
            check(!state.transaction.restore(state.edits,read,write) && state.transaction.owned[fail],"Overwrote foreign mesh edit");
            write(edit.rva,edit.replacement.data(),edit.size);
            check(state.transaction.restore(state.edits,read,write),"Mesh ownership fixture restore");++foreign;
        }
        auto* original=native.image+header_rva;std::memset(original,0x5a,original_slots*stride);
        for(unsigned bank=0;bank<table_count;++bank)std::memset(native.image+Storage::original_rva(bank),bank+1,Storage::original_bytes(bank));
        std::memset(native.image+scratch_rva+original_slots,0xb3,32);
        std::memset(native.image+0x10b1c550,0xca,32);
        asset_capacity::Pool pool{original,stride,original_slots,0,original_slots,nullptr};
        check(!state.grow(pool),"Mesh growth before activation");
        check(!state.apply(pool,read,write,false),"Mesh activation without coordinated image frame");
        check(state.apply(pool,read,write,true),"Activate coordinated mesh component");
        unwinds+=native_unwind(state,memory);
        quiescent+=quiescence_tests(state);
        for(unsigned bank=0;bank<table_count;++bank) {
            const auto* data=reinterpret_cast<const unsigned char*>(state.storage.table(bank));
            check(!std::memcmp(data,native.image+Storage::original_rva(bank),Storage::original_bytes(bank)),"Lost mesh table snapshot");
            for(size_t n=Storage::original_bytes(bank);n<Storage::bytes(bank);++n)check(data[n]==0,"Uninitialized expanded mesh table");
            reinterpret_cast<unsigned char*>(state.storage.table(bank))[0]=static_cast<unsigned char>(bank+100);
        }
        check(state.restore(read,write) && !state.active.load(),"Restore mesh startup transaction");
        for(unsigned bank=0;bank<table_count;++bank)check(native.image[Storage::original_rva(bank)]==bank+100,"Lost live mesh table state on rollback");
        for(size_t n=0;n<32;++n)check(native.image[scratch_rva+original_slots+n]==0xb3 &&
            native.image[0x10b1c550+n]==0xca,"Mesh activation/rollback changed globals following original merge scratch");
        check(state.apply(pool,read,write,true),"Reapply mesh startup transaction");
        check(state.grow(pool) && pool.capacity==slots && !state.grow(pool),"Publish exact mesh representable range once");
        check(!state.restore(read,write) && state.active.load(),"Restored mesh conversion after header growth");
        for(uint32_t index=original_slots;index<slots;++index) {
            const auto pointer=reinterpret_cast<uintptr_t>(pool.free_head);
            check(pointer==state.storage.address(index) && state.storage.index(pointer)==index,"Mesh dense index conversion");
            std::memcpy(&pool.free_head,pool.free_head,8);++pool.allocated;
            std::memset(reinterpret_cast<void*>(pointer),static_cast<int>(index&255),stride);
        }
        check(!pool.free_head && pool.allocated==slots,"Mesh exhaustion accounting");
        for(size_t n=0;n<original_slots*stride;++n)check(original[n]==0x5a,"Changed original mesh header");
        for(uint32_t index=original_slots;index<slots;++index) {
            auto* pointer=reinterpret_cast<void*>(state.storage.address(index));
            std::memcpy(pointer,&pool.free_head,8);pool.free_head=pointer;--pool.allocated;
        }
        for(uint32_t index=slots;index-->original_slots;) {
            check(pool.free_head==reinterpret_cast<void*>(state.storage.address(index)),"Mesh reuse order");
            std::memcpy(&pool.free_head,pool.free_head,8);++pool.allocated;
        }
        check(state.storage.address(0xffff)==0 && state.storage.index(state.storage.extra()+1)==UINT32_MAX,"Accepted sentinel/misaligned mesh header");
        if(!directory.empty())export_state(directory,state);
    }
    std::cout<<"Mesh guards="<<guarded<<" refusals="<<refusals<<" rollbacks="<<rollbacks<<" foreign="<<foreign
        <<" unwind="<<unwinds<<"; 29695 added headers per build; "<<table_count<<" table banks preserved; "
        <<quiescent<<" quiescence rejections; sentinel reserved\n";
    return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
