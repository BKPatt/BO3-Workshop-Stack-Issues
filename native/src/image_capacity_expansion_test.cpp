#include "image_capacity_expansion.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

namespace {
void check(bool condition,const char* reason) {if(!condition)throw std::runtime_error(reason);}
void allocation_branches(const image_capacity::State& state) {
    // Execute the production instructions reached after the native early-return
    // branches. A table migration must update both allocation readers/writers
    // and the request's saved priority, including for existing image IDs.
    native_bridge::Code code;
    check(code.prepare(state.image),"Allocate image branch regression code");
    std::array<uintptr_t,3> functions{};
    const std::array<uint32_t,3> sites{0x1cf7a69,0x1cf7ab9,0x1d00ec5};
    for(size_t n=0;n<sites.size();++n) {
        const auto found=std::find_if(state.edits.begin(),state.edits.end(),[&](const auto& e){return e.rva==sites[n];});
        check(found!=state.edits.end(),"Image allocation branch retained an original table access");
        const auto table=state.storage.table(n==2?image_capacity::Table::previous_distance:image_capacity::Table::mip_bits_1);
        int32_t displacement{};memcpy(&displacement,found->replacement.data()+4,4);
        check(state.image+image_capacity::globals_rva+static_cast<intptr_t>(displacement)==table,
            "Image allocation branch addresses the wrong relocated bank");
        native_bridge::Bytes bytes;
        bytes.add({0x53,0x57,0x41,0x57,0x49,0x89,0xcf,0x48,0x89,0xd3,0x44,0x89,0xc7});
        bytes.insert(bytes.end(),found->replacement.begin(),found->replacement.begin()+found->size);
        if(n!=2)bytes.add({0x0f,0x95,0xc0,0x0f,0xb6,0xc0});
        bytes.add({0x41,0x5f,0x5f,0x5b,0xc3});
        functions[n]=code.function(bytes,{{1,0x30},{2,0x70},{4,0xf0}});
    }
    check(code.seal(),"Seal image branch regression code");
    using Branch=uint32_t(*)(uintptr_t,uintptr_t,uint32_t);
    auto* bits=reinterpret_cast<uint32_t*>(state.storage.table(image_capacity::Table::mip_bits_1));
    auto* distance=reinterpret_cast<uint32_t*>(state.storage.table(image_capacity::Table::previous_distance));
    for(uint32_t image:{127u,image_capacity::original_images-1,image_capacity::maximum_images-1}) {
        const auto mip=image*4+1,word=mip/32,mask=1u<<(mip%32);
        const auto saved_bits=bits[word],saved_distance=distance[mip];
        bits[word]=0;
        check(!reinterpret_cast<Branch>(functions[0])(state.image+image_capacity::globals_rva,word,mask),"Unallocated mip reported allocated");
        reinterpret_cast<Branch>(functions[1])(state.image+image_capacity::globals_rva,word,mask);
        check(bits[word]==mask && reinterpret_cast<Branch>(functions[0])(state.image+image_capacity::globals_rva,word,mask),
            "Native allocation publication did not reach its reader");
        distance[mip]=0x12345678;
        check(reinterpret_cast<Branch>(functions[2])(state.image+image_capacity::globals_rva,mip,0)==distance[mip],
            "Native image request used stale distance");
        bits[word]=saved_bits;distance[mip]=saved_distance;
    }
}
struct Memory {
    std::map<uint32_t,std::vector<unsigned char>> rows;
    bool read(uint32_t at,void* out,size_t size) {
        auto it=rows.upper_bound(at);if(it==rows.begin())return false;--it;
        if(uint64_t{at}-it->first+size>it->second.size())return false;
        memcpy(out,it->second.data()+at-it->first,size);return true;
    }
    bool write(uint32_t at,const void* in,size_t size) {
        auto it=rows.upper_bound(at);if(it==rows.begin())return false;--it;
        if(uint64_t{at}-it->first+size>it->second.size())return false;
        memcpy(it->second.data()+at-it->first,in,size);return true;
    }
};
std::string hex(std::span<const unsigned char> bytes) {
    std::string result;const char* chars="0123456789abcdef";
    for(auto c:bytes){result+=chars[c>>4];result+=chars[c&15];}return result;
}
size_t unwind(const image_capacity::State& state) {
    size_t cases{};
    for(const auto& edit:state.headers.edits) {
        int32_t displacement{};memcpy(&displacement,edit.replacement.data()+1,4);
        const auto target=state.image+edit.rva+5+static_cast<intptr_t>(displacement);
        DWORD64 base{};const auto fn=RtlLookupFunctionEntry(target,&base,nullptr);
        if(!fn) {
            // This leaf reader only loads volatile state; it changes neither
            // RSP nor a nonvolatile register, so Windows uses its leaf unwind.
            check(edit.rva==0x13ec490,"Missing image bridge unwind metadata");continue;
        }
        const auto size=fn->EndAddress-fn->BeginAddress;
        const unsigned char* metadata=reinterpret_cast<const unsigned char*>(base+fn->UnwindData);
        size_t stack_bytes{};for(unsigned i=0;i<metadata[2];++i)stack_bytes+=8;
        for(auto [offset,used]:std::array<std::pair<size_t,size_t>,3>{{{0,0},{metadata[1],stack_bytes},{size-1,0}}}) {
            alignas(16) std::array<uint64_t,64> stack{};stack[40]=0x123456789;
            CONTEXT context{};context.ContextFlags=CONTEXT_FULL;context.Rip=target+offset;
            context.Rsp=reinterpret_cast<uintptr_t>(&stack[40])-used;
            context.Rbx=1234;context.R15=5678;void* handler{};DWORD64 frame{};
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,fn,&context,&handler,&frame,nullptr);
            check(context.Rip==stack[40] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[41]) &&
                context.Rbx==1234 && context.R15==5678,"Image bridge unwind lost its native caller");++cases;
        }
    }
    return cases;
}
size_t quiescence(const image_capacity::State& state) {
    struct Context {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};
    // Keep the old pointer only on the native worker's active stack. Registers
    // are cleared before publishing ready so register-only checks cannot pass.
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    struct Code {void* memory=VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        ~Code(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}} code;
    check(code.memory!=nullptr,"Image retained-pointer worker allocation");memcpy(code.memory,bytes,sizeof(bytes));
    DWORD previous{};check(VirtualProtect(code.memory,4096,PAGE_EXECUTE_READ,&previous)!=FALSE,"Image worker code seal");
    FlushInstructionCache(GetCurrentProcess(),code.memory,sizeof(bytes));
    std::vector<uintptr_t> pointers;
    for(const auto& range:state.ranges){pointers.push_back(range.begin);pointers.push_back(range.end-1);}
    const auto allowed=state.storage.table(image_capacity::Table::distance);pointers.push_back(allowed);
    size_t cases{};
    for(const auto pointer:pointers) {
        Context context{pointer};
        struct Worker {HANDLE handle;Context& context;~Worker(){context.stop.store(1);if(handle){WaitForSingleObject(handle,5000);CloseHandle(handle);}}}
            worker{CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(code.memory),&context,0,nullptr),context};
        check(worker.handle!=nullptr,"Start image retained-pointer worker");
        const auto deadline=GetTickCount64()+5000;while(!context.ready.load() && GetTickCount64()<deadline)SwitchToThread();
        check(context.ready.load()!=0,"Image worker did not publish ready");
        {native_compat::PausedThreads paused;check(paused.pause(true),"Pause image worker with stack context");
            check(state.quiescent(paused)==(pointer==allowed),"Image migration accepted an old stack pointer");
            if(pointer!=allowed)check(paused.rejected_address==pointer,"Image migration refused the wrong pointer");}
        ++cases;
    }
    native_compat::PausedThreads none;check(!state.quiescent(none),"Image migration accepted missing thread contexts");
    return cases+1;
}
void export_profile(const image_capacity::State& state,const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(state.legacy?"image-production-index-anchor-21201493.json":"image-production-index-anchor-24784313.json"));
    out<<"{\"image\":"<<state.image<<",\"original\":"<<state.storage.original()<<",\"extra\":"<<state.storage.extra()
       <<",\"capacity_address\":"<<reinterpret_cast<uintptr_t>(state.storage.capacity_address())<<",\"maximum\":"<<image_capacity::maximum_images;
    out<<",\"tables\":[";bool first=true;
    for(size_t i=0;i<image_capacity::layouts.size();++i) {
        if(!first)out<<",";first=false;const auto& row=image_capacity::layouts[i];
        out<<"{\"rva\":"<<row.rva<<",\"original_bytes\":"<<row.original_bytes<<",\"bytes\":"<<row.bytes
           <<",\"address\":"<<state.storage.table(static_cast<image_capacity::Table>(i))<<"}";
    }
    out<<"],\"code\":[";first=true;
    for(const auto* code:{&state.headers.code,&state.table_code}) {
        if(!first)out<<",";first=false;
        out<<"{\"address\":"<<reinterpret_cast<uintptr_t>(code->data())<<",\"bytes\":\""<<hex({code->data(),code->size()})<<"\"}";
    }
    out<<"],\"edits\":[";first=true;
    for(const auto& edit:state.edits) {
        if(!first)out<<",";first=false;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
           <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";
}
}
int main(int argc,char** argv) {
    try {
        size_t guards{},faults{},foreign{},headers{},unwinds{},paused{};
        for(bool legacy:{false,true}) {
            image_capacity::State state;
            check(state.prepare(0x140000000,legacy),"Prepare coordinated image readers");
            check(state.edits.size()==382,"Unexpected image instruction manifest");
            allocation_branches(state);
            Memory memory;
            const auto& profile=legacy?image_capacity::table_profile::guards_21201493:image_capacity::table_profile::guards_24784313;
            const auto& bytes=legacy?image_capacity::table_profile::guard_bytes_21201493:image_capacity::table_profile::guard_bytes_24784313;
            for(const auto& row:profile)memory.rows[row.rva]={bytes.begin()+row.offset,bytes.begin()+row.offset+row.size};
            image_capacity::Storage& storage=state.storage;
            asset_capacity::Pool pool{};pool.original=reinterpret_cast<unsigned char*>(storage.original());
            pool.item_size=image_capacity::header_size;pool.capacity=image_capacity::original_images;
            pool.allocated=pool.capacity;
            memory.rows[0x93883f0+9*32].resize(sizeof(pool));
            memory.write(0x93883f0+9*32,&pool,sizeof(pool));
            for(size_t i=0;i<image_capacity::layouts.size();++i) {
                const auto& row=image_capacity::layouts[i];memory.rows[row.rva].resize(row.original_bytes);
                auto* words=reinterpret_cast<uint32_t*>(memory.rows[row.rva].data());
                for(size_t n=0;n<row.original_bytes/4;++n)words[n]=static_cast<uint32_t>((i+1)*0x100000+n);
            }
            std::array<uint32_t,4> counts{79,37,83,51};memory.rows[0x10ab2720].resize(sizeof(counts));
            memory.write(0x10ab2720,counts.data(),sizeof(counts));
            const auto original_memory=memory.rows;
            auto read=[&](uint32_t at,void* out,size_t size){return memory.read(at,out,size);};
            auto absolute=[&](uintptr_t at,void* out,size_t size){return at>=state.image && at-state.image<=UINT32_MAX && read(static_cast<uint32_t>(at-state.image),out,size);};
            auto write=[&](uint32_t at,const void* in,size_t size){return memory.write(at,in,size);};
            check(state.validate_guards(absolute),"Original image guards rejected");
            for(const auto& row:profile)for(uint32_t n=0;n<row.size;++n) {
                memory.rows[row.rva][n]^=1;check(!state.validate_guards(absolute),"Changed image consumer accepted");
                memory.rows[row.rva][n]^=1;++guards;
            }
            for(size_t index=0;index<state.edits.size();++index) {
                auto edit=state.edits[index];std::array<unsigned char,15> bad=edit.original;bad[0]^=1;
                write(edit.rva,bad.data(),edit.size);check(!state.apply(absolute,read,write,true),"Foreign image instruction accepted");
                write(edit.rva,edit.original.data(),edit.size);++foreign;
                for(bool after:{false,true}) {
                    size_t calls{};
                    auto failing=[&](uint32_t at,const void* in,size_t size) {
                        const bool reject=calls++==index;
                        if(!reject || after)check(write(at,in,size),"Fault fixture write");return !reject;
                    };
                    check(!state.apply(absolute,read,failing,true),"Image write fault accepted");
                    check(memory.rows==original_memory && state.transaction.rollback_ok,"Image write fault damaged foreign/native storage");++faults;
                }
            }
            check(!state.apply(absolute,read,write,false),"Image activation accepted an unprepared shared frame");
            check(state.apply(absolute,read,write,true),"Apply image readers");
            const auto& queue=image_capacity::layouts[3];
            const auto* migrated=reinterpret_cast<const unsigned char*>(storage.table(image_capacity::Table::sort_b));
            check(!memcmp(migrated,memory.rows[queue.rva].data(),51*4),"Image front queue changed during migration");
            check(!memcmp(migrated+queue.bytes-128*4,memory.rows[queue.rva].data()+queue.original_bytes-128*4,128*4),
                "Image tail/padding did not move to its new end");
            for(size_t i=0;i<image_capacity::layouts.size();++i) {
                if(i==3)continue;const auto& row=image_capacity::layouts[i];
                const auto* destination=reinterpret_cast<const unsigned char*>(storage.table(static_cast<image_capacity::Table>(i)));
                check(!memcmp(destination,memory.rows[row.rva].data(),row.original_bytes),"Image table prefix changed");
                for(size_t n=row.original_bytes;n<row.bytes;++n)check(destination[n]==row.initial,"Image new table values uninitialized");
            }
            check(state.restore(read,write) && memory.rows==original_memory,"Image startup rollback changed native state");
            check(state.apply(absolute,read,write,true),"Reapply image readers");
            constexpr uint64_t mib=1024ull*1024;
            constexpr uint64_t gib=1024ull*mib;
            bool attempted=false;
            check(!storage.grow(pool,1,1,1) &&
                !storage.grow(pool,8*gib,gib,16*gib,[&](void*,size_t){attempted=true;return true;}) &&
                !storage.grow(pool,8*gib,gib+image_capacity::extra_bytes*8-1,16*gib,[&](void*,size_t){attempted=true;return true;}) &&
                !storage.grow(pool,2*gib,512*mib,4*gib,[&](void*,size_t){attempted=true;return true;}) &&
                !storage.grow(pool,200*mib,512*mib+image_capacity::extra_bytes*8-1,4*gib,[&](void*,size_t){attempted=true;return true;}) &&
                !attempted,"Image growth accepted low commit memory");
            const auto before=pool;
            check(!storage.grow(pool,200*mib,512*mib+image_capacity::extra_bytes*8,4*gib,[&](void*,size_t){attempted=true;return false;}) &&
                attempted && !memcmp(&before,&pool,sizeof(pool)),"Image failed commit changed native pool");
            check(storage.grow(pool,445206528ull,6687375360ull,16*gib),"Image header growth refused Standby-cached RAM");
            check(pool.capacity==image_capacity::maximum_images,"Image maximum changed");
            for(uint32_t n=image_capacity::original_images;n<image_capacity::maximum_images;++n) {
                check(reinterpret_cast<uintptr_t>(pool.free_head)==storage.address(n),"Image native free list lost header order");
                auto* current=pool.free_head;pool.free_head=*reinterpret_cast<void**>(current);++pool.allocated;
                check(storage.index(reinterpret_cast<uintptr_t>(current))==n,"Image reverse index crossed storage ranges");
                memset(current,static_cast<int>(n&255),image_capacity::header_size);++headers;
            }
            check(!pool.free_head && pool.allocated==pool.capacity && !storage.address(image_capacity::maximum_images),"Image boundary overflow");
            check(!state.restore(read,write),"Image reader restore allowed after extra headers existed");
            unwinds+=unwind(state);
            paused+=quiescence(state);
            if(argc>1)export_profile(state,argv[1]);
        }
        std::cout<<"Image component passed: "<<guards<<" consumer byte refusals, "<<faults<<" write rollback cases, "
                 <<foreign<<" foreign edits, "<<headers<<" extra native headers, "<<unwinds<<" Windows unwind cases, "
                 <<paused<<" retained-stack-pointer cases.\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}
