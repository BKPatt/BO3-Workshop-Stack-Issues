#include "model_mesh_expansion.hpp"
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
            check(inserted || it->second==data[n],"Conflicting model guard bytes");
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
struct Native {
    unsigned char* image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x11000000,MEM_RESERVE,PAGE_READWRITE));
    Native() {
        using namespace model_mesh_storage;
        check(image!=nullptr,"Reserve synthetic native model image");
        check(VirtualAlloc(image+model_base_rva-0x900,original_models*model_stride+0x900,MEM_COMMIT,PAGE_READWRITE)!=nullptr,
            "Commit synthetic original model headers");
        check(VirtualAlloc(image+metric_a_rva-0x100,original_models*8+0x100,MEM_COMMIT,PAGE_READWRITE)!=nullptr,
            "Commit synthetic original model metrics");
    }
    ~Native(){if(image)VirtualFree(image,0,MEM_RELEASE);}
};
std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[]="0123456789abcdef";std::string value;
    for(auto c:bytes){value+=digits[c>>4];value+=digits[c&15];}return value;
}
void export_state(const std::filesystem::path& directory,const model_mesh_expansion::State& state) {
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(state.legacy?"model-production-21201493.json":"model-production-24784313.json"));
    out<<"{\"build\":\""<<(state.legacy?"21201493":"24784313")<<"\",\"image\":"<<state.image
        <<",\"extra\":"<<state.models.extra()<<",\"metric_a\":"<<state.models.metric(0)
        <<",\"metric_b\":"<<state.models.metric(1)<<",\"capacity_address\":"
        <<reinterpret_cast<uintptr_t>(state.models.capacity_address())<<",\"capacity\":"<<state.models.capacity()
        <<",\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(state.code.data())<<",\"bytes\":\""
        <<hex({state.code.data(),state.code.size()})<<"\"},\"edits\":[";
    bool comma=false;for(const auto& edit:state.edits) {
        if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
            <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";check(out.good(),"Write private model code export");
}
struct Header {std::array<unsigned char,392> bytes;};
std::vector<Header> source;
int lod_setting{},enumerated{};
uint64_t release_hash{},releases{};
int setting(void*){return lod_setting;}
int enumerate(int type,void** output,int capacity) {
    check(type==4 && capacity>=static_cast<int>(source.size()),"LOD enumeration did not grow its scratch capacity");
    ++enumerated;for(size_t n=0;n<source.size();++n)output[n]=source[n].bytes.data();return static_cast<int>(source.size());
}
int8_t last_lod(void* header){return static_cast<int8_t*>(header)[8];}
bool streamed(void* mesh){return (reinterpret_cast<uintptr_t>(mesh)&1)!=0;}
void release(void* mesh,int flag) {
    check(flag==1,"Changed native LOD release flag");
    release_hash=(release_hash^reinterpret_cast<uintptr_t>(mesh))*1099511628211ull;++releases;
}
void lod_tests(const std::filesystem::path& directory) {
    std::ofstream out;if(!directory.empty())out.open(directory/"model-lod-cpp.json");
    if(out)out<<"{\"cases\":[";
    uint32_t capacity=model_mesh_storage::model_slots;void* cell{};
    const model_mesh_loading::Callbacks callbacks{setting,&cell,enumerate,last_lod,streamed,release,&capacity};
    bool comma=false;
    for(int count:{0,1,31,11264,16384})for(int option:{0,1,2,6,-1,INT_MIN,INT_MAX}) {
        source.clear();source.resize(count);
        for(int n=0;n<count;++n) {
            source[n].bytes[8]=static_cast<unsigned char>(n%6);
            for(size_t level=0;level<6;++level) {
                const uintptr_t mesh=(static_cast<uintptr_t>(n+1)<<8)|level;
                std::memcpy(source[n].bytes.data()+0x88+level*8,&mesh,8);
            }
        }
        lod_setting=option;enumerated=0;releases=0;release_hash=14695981039346656037ull;
        model_mesh_loading::refresh_lods(&callbacks);
        check(enumerated==(option?1:0),"Changed native disabled LOD path");
        if(out) {
            if(comma)out<<',';comma=true;
            out<<"{\"count\":"<<count<<",\"setting\":"<<option<<",\"releases\":"<<releases
                <<",\"hash\":"<<release_hash<<"}";
        }
    }
    if(out)out<<"]}\n";
}
void quiescence_tests(const model_mesh_expansion::State& state) {
    struct Probe {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    auto* worker=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    check(worker!=nullptr,"Allocate model quiescence fixture");std::memcpy(worker,bytes,sizeof(bytes));
    DWORD old{};check(VirtualProtect(worker,4096,PAGE_EXECUTE_READ,&old)!=FALSE,"Protect model quiescence fixture");
    FlushInstructionCache(GetCurrentProcess(),worker,sizeof(bytes));
    for(auto at:{state.image+model_mesh_storage::metric_a_rva,
        state.image+model_mesh_storage::metric_a_rva+model_mesh_storage::original_models*4,
        state.image+model_mesh_storage::metric_b_rva,
        state.image+model_mesh_storage::metric_b_rva+model_mesh_storage::original_models*4}) {
        Probe probe{at};
        const auto thread=CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(worker),&probe,0,nullptr);
        check(thread!=nullptr,"Create model quiescence worker");
        const auto deadline=GetTickCount64()+5000;
        while(!probe.ready.load() && GetTickCount64()<deadline)SwitchToThread();
        bool rejected=false;
        if(probe.ready.load()) {
            native_compat::PausedThreads paused;
            if(paused.pause(true))rejected=!state.quiescent(paused) && paused.rejected_address==at;
        }
        probe.stop.store(1);const auto ended=WaitForSingleObject(thread,5000);CloseHandle(thread);
        check(ended==WAIT_OBJECT_0 && rejected,"Accepted a worker retaining an original model metric pointer or one-past-end");
    }
    VirtualFree(worker,0,MEM_RELEASE);
}
size_t unwind_tests(const model_mesh_expansion::State& state) {
    size_t cases=0;
    for(const auto& edit:state.edits) {
        if(edit.replacement[0]!=0xe8)continue;
        int32_t relative{};std::memcpy(&relative,edit.replacement.data()+1,4);
        const auto target=state.image+edit.rva+5+static_cast<intptr_t>(relative);
        DWORD64 code_base{};const auto* function=RtlLookupFunctionEntry(target,&code_base,nullptr);
        if(!function)continue; // MOV-only leaf bridges leave RSP untouched.
        const auto size=code_base+function->EndAddress-target;
        const auto* bytes=reinterpret_cast<const unsigned char*>(target);
        check(size>=5 && bytes[0]==0x41 && (bytes[1]==0x52 || bytes[1]==0x53),"Unexpected model unwind prologue");
        std::vector<size_t> offsets{0,2,size-3,size-1};
        if(size>17 && bytes[15]==0x72) {
            const auto native_branch=size_t{17}+bytes[16];
            check(native_branch>=3 && native_branch<size && bytes[native_branch-1]==0xc3,"Invalid model branch epilogue");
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
}
int main(int argc,char** argv) try {
    using namespace model_mesh_storage;
    using namespace model_mesh_profile;
    const auto directory=argc==2?std::filesystem::path(argv[1]):std::filesystem::path{};
    size_t guarded{},refused{},rollback{},foreign{},unwinds{};
    for(bool legacy:{false,true}) {
        Native native;const auto image=reinterpret_cast<uintptr_t>(native.image);
        model_mesh_expansion::State state;check(state.prepare(image,legacy),"Prepare coordinated model manifest");
        unwinds+=unwind_tests(state);
        Memory memory;
        for(const auto& guard:guards)memory.add(guard.rva,(legacy?guard.legacy_bytes:guard.current_bytes).data(),guard.size);
        const auto& lod_body=legacy?legacy_lod_body:current_lod_body;
        memory.add(0x1d03b40,lod_body.data(),lod_body.size());
        for(const auto& edit:state.edits)memory.add(edit.rva,edit.original.data(),edit.size);
        auto read=[&](uint32_t rva,void* data,size_t size){return memory.read(rva,data,size);};
        auto write=[&](uint32_t rva,const unsigned char* data,size_t size){return memory.write(rva,data,size);};
        check(state.validate_guards(read),"Validate captured model consumer guards");
        for(auto& [rva,byte]:memory.bytes) {
            const bool guarded_byte=std::any_of(guards.begin(),guards.end(),[&](const auto& guard){return rva>=guard.rva && rva-guard.rva<guard.size;}) ||
                (rva>=0x1d03b40 && rva<0x1d03b40+lod_body.size());
            if(!guarded_byte)continue;
            byte^=0x80;check(!state.validate_guards(read),"Accepted changed native model consumer");byte^=0x80;++guarded;
        }
        for(size_t fail=0;fail<state.edits.size();++fail) {
            const auto at=state.edits[fail].rva;memory.bytes[at]^=0x80;
            check(!state.transaction.apply(state.edits,read,write),"Accepted foreign model instruction");
            memory.bytes[at]^=0x80;++refused;
            for(bool after:{false,true}) {
                size_t writes=0;
                auto failure=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
                    if(writes++==fail) {if(after)write(rva,bytes,size);return false;}return write(rva,bytes,size);
                };
                check(!state.transaction.apply(state.edits,read,failure) && state.transaction.rollback_ok,"Model patch rollback failed");++rollback;
            }
            check(state.transaction.apply(state.edits,read,write),"Apply model ownership fixture");
            memory.bytes[at]^=0x80;
            check(!state.transaction.restore(state.edits,read,write) && state.transaction.owned[fail],"Overwrote foreign model patch");
            write(at,state.edits[fail].replacement.data(),state.edits[fail].size);
            check(state.transaction.restore(state.edits,read,write),"Restore model ownership fixture");++foreign;
        }
        auto* original=native.image+model_base_rva;std::memset(original,0x5a,original_models*model_stride);
        std::vector<uint32_t> metric_a(original_models),metric_b(original_models);
        for(uint32_t n=0;n<original_models;++n){metric_a[n]=n;metric_b[n]=0xff000000u|n;}
        std::memcpy(native.image+metric_a_rva,metric_a.data(),metric_a.size()*4);
        std::memcpy(native.image+metric_b_rva,metric_b.data(),metric_b.size()*4);
        asset_capacity::Pool pool{original,model_stride,original_models,0,original_models,nullptr};
        check(!state.grow(pool),"Published model growth before consumer activation");
        check(state.apply(pool,read,write),"Activate coordinated model storage and consumers");
        check(!std::memcmp(reinterpret_cast<void*>(state.models.metric(0)),metric_a.data(),metric_a.size()*4) &&
            !std::memcmp(reinterpret_cast<void*>(state.models.metric(1)),metric_b.data(),metric_b.size()*4),"Lost existing model metrics");
        quiescence_tests(state);
        reinterpret_cast<uint32_t*>(state.models.metric(0))[0]=123456;
        check(state.restore(read,write) && !state.active.load(),"Restore model startup transaction");
        check(*reinterpret_cast<uint32_t*>(native.image+metric_a_rva)==123456,"Lost model metric updates on startup rollback");
        check(state.apply(pool,read,write),"Reapply model startup transaction after safe rollback");
        check(state.grow(pool) && pool.capacity==model_slots && !state.grow(pool),"Publish exact packed model range once");
        check(!state.restore(read,write) && state.active.load(),"Restored old model consumers after publishing extended headers");
        for(uint32_t n=original_models;n<model_slots;++n) {
            const auto pointer=reinterpret_cast<uintptr_t>(pool.free_head);
            check(pointer==state.models.address(n) && state.models.index(pointer)==n,"Dense model index conversion mismatch");
            std::memcpy(&pool.free_head,reinterpret_cast<void*>(pointer),8);++pool.allocated;
            std::memset(reinterpret_cast<void*>(pointer),static_cast<int>(n&255),model_stride);
        }
        check(!pool.free_head && pool.allocated==model_slots,"Expanded native model free list accounting");
        for(uint32_t n=0;n<original_models*model_stride;++n)check(original[n]==0x5a,"Moved or changed an original model header");
        for(uint32_t n=original_models;n<model_slots;++n) {
            const auto pointer=state.models.address(n);
            std::memcpy(reinterpret_cast<void*>(pointer),&pool.free_head,8);pool.free_head=reinterpret_cast<void*>(pointer);--pool.allocated;
        }
        for(uint32_t n=model_slots;n-->original_models;) {
            check(pool.free_head==reinterpret_cast<void*>(state.models.address(n)),"Lost freed model header reuse order");
            std::memcpy(&pool.free_head,pool.free_head,8);++pool.allocated;
        }
        check(state.models.address(model_slots)==0 && state.models.index(state.models.extra()+1)==UINT32_MAX,
            "Accepted an unrepresentable or misaligned model");
        if(!directory.empty())export_state(directory,state);
    }
    lod_tests(directory);
    std::cout<<"Model guards="<<guarded<<" refusals="<<refused<<" rollback="<<rollback<<" foreign="<<foreign
        <<" unwind="<<unwinds<<"; 5120 new headers per build; 35 LOD cases; 8 quiescence rejections passed\n";return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
