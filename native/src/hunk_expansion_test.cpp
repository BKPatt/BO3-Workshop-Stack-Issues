#include "package_caller.hpp"
#include "hunk_expansion.hpp"
#include "package_memory.hpp"
#include <intrin.h>
#include <iostream>
#include <stdexcept>
#include <vector>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Image {
    unsigned char* bytes=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x20000000,MEM_RESERVE,PAGE_READWRITE));
    Image(){check(bytes!=nullptr,"Reserve native fixture");}
    ~Image(){VirtualFree(bytes,0,MEM_RELEASE);}
    uintptr_t base() const{return reinterpret_cast<uintptr_t>(bytes);}
    void write(uintptr_t rva,const void* data,size_t size) {
        check(VirtualAlloc(bytes+rva,size,MEM_COMMIT,PAGE_EXECUTE_READWRITE)!=nullptr,"Commit fixture");
        memcpy(bytes+rva,data,size);FlushInstructionCache(GetCurrentProcess(),bytes+rva,size);
    }
};
hunk_storage::Storage* active_storage{};
bool refused{};
unsigned retired_calls{};
void retired(uintptr_t header) {
    check(header && *reinterpret_cast<uint32_t*>(header+0x38)>=75,"Retire called before native hunk pop");
    ++retired_calls;
}
uintptr_t begin(void* header,uintptr_t name) {
    if(!active_storage->begin(header,name)){refused=true;return 0;}
    uintptr_t result{};memcpy(&result,static_cast<unsigned char*>(header)+0x30,8);return result;
}
struct Probe {uintptr_t header,index,result,rax,rdx,r11,flags;};
constexpr uintptr_t sentinel=0x123456789abcdef0;
struct OverflowProbe {size_t bytes,alignment;uintptr_t header,allocator,used;};
OverflowProbe expected_overflow{};
bool deny_overflow{};
void* overflow_result=reinterpret_cast<void*>(uintptr_t{0x12348000});
void* overflow_allocate(size_t bytes,size_t alignment,uintptr_t header,uintptr_t allocator,const uintptr_t* return_slot) {
    const auto caller=*return_slot;
    check(bytes==expected_overflow.bytes && alignment==expected_overflow.alignment &&
        header==expected_overflow.header && allocator==expected_overflow.allocator,"Overflow bridge lost allocator arguments");
    CONTEXT current{};RtlCaptureContext(&current);
    DWORD64 image{};void* data{};DWORD64 frame{};
    auto* function=RtlLookupFunctionEntry(current.Rip,&image,nullptr);
    check(function!=nullptr,"Missing native helper unwind");
    RtlVirtualUnwind(0,image,current.Rip,function,&current,&data,&frame,nullptr);
    check(current.Rip==reinterpret_cast<uintptr_t>(_ReturnAddress()),"Helper did not unwind to overflow bridge");
    auto after=current;after.Rip+=4;after.Rsp+=0x30; // After the bridge restores shadow space.
    for(auto* context:{&current,&after}) {
        function=RtlLookupFunctionEntry(context->Rip,&image,nullptr);
        check(function!=nullptr,"Missing overflow bridge unwind");
        RtlVirtualUnwind(0,image,context->Rip,function,context,&data,&frame,nullptr);
        check(context->Rip==caller,"Overflow bridge did not unwind the native allocator frame");
    }
    return deny_overflow?nullptr:overflow_result;
}
// A wrapper in another module forwards PMem_Alloc; the resolver steps over
// its frame to the return address inside the game image.
uintptr_t wrapped_expected{};
volatile unsigned char wrapper_sink{};
__declspec(noinline) uintptr_t wrapped_inner(uintptr_t image,uintptr_t end) {
    return package_caller::resolve(static_cast<const uintptr_t*>(_AddressOfReturnAddress()),image,end);
}
__declspec(noinline) uintptr_t wrapper(bool inside) {
    volatile unsigned char frame[0x3e8];frame[0]=1;frame[0x3e7]=2;
    wrapped_expected=reinterpret_cast<uintptr_t>(_ReturnAddress());
    const auto image=inside?wrapped_expected:uintptr_t{0x10000};
    const auto result=wrapped_inner(image,image+1);
    wrapper_sink=frame[0]+frame[0x3e7];
    return result;
}
void test_wrapped_caller() {
    const auto found=wrapper(true);
    check(found && found==wrapped_expected,"Wrapped package caller was not resolved through the wrapper frame");
    check(wrapper(false)==0,"Unbounded wrapper chain accepted");
    uintptr_t direct=0x7000;check(package_caller::resolve(&direct,0x1000,0x8000)==0x7000,"Direct game caller changed");
}
void test_storage() {
    package_memory::Storage storage;std::vector<void*> freed;
    const auto allocate=[](size_t n){return VirtualAlloc(nullptr,n,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);};
    const auto release=[&](void* p){freed.push_back(p);VirtualFree(p,0,MEM_RELEASE);};
    check(!storage.allocate(0,1,0x8000,allocate,release) &&
        !storage.allocate(1,SIZE_MAX,0x8000,allocate,release) &&
        !storage.allocate(1,1,3,allocate,release),"Invalid package allocation accepted");
    auto* first=storage.allocate(2,0x120003,0x8000,allocate,release);
    auto* second=storage.allocate(4,0x230001,0x8000,allocate,release);
    check(first && second && first!=second && storage.bytes()==0x350004,"Overflow allocation ownership");
    memset(first,0x75,0x120003);memset(second,0x91,0x230001);
    check(!storage.allocate(5,17,0x8000,[](size_t)->void*{return nullptr;},release) &&
        storage.bytes()==0x350004,"Failed allocation changed live storage");
    check(storage.retire(4,release)==0 && freed.empty(),"Live hunk freed early");
    check(storage.retire(3,release)==0x230001 && freed.size()==1 && freed[0]==second &&
        static_cast<unsigned char*>(first)[0x120002]==0x75,"Reverse unload changed older live block");
    check(storage.retire(0,release)==0x120003 && storage.bytes()==0 &&
        storage.retire(0,release)==0,"Clear/unload failed or double freed");
    auto* reused=storage.allocate(2,1,0x8000,allocate,release);
    check(reused && storage.retire(1,release)==1,"Reused hunk index lost ownership");
    auto* wide=storage.allocate(3,0x10001,0x10000,allocate,release);
    check(wide && !(reinterpret_cast<uintptr_t>(wide)&0xffff) && !storage.allocate(3,1,0x20000,allocate,release) &&
        storage.retire(2,release)==0x10001 && storage.bytes()==0,"Type-2 package block alignment or ownership");
}
void test_overflow_bridge(bool legacy) {
    Image image;hunk_expansion::State state;const auto& profile=package_memory::profiles[legacy?1:0];
    // Reserve executable fixtures before the storage's large virtual reservations
    // can occupy the image-relative bridge window.
    native_bridge::Code harness;check(harness.prepare(image.base()),"Prepare overflow CPU fixture");
    image.write(profile.allocator,profile.bytes.data(),profile.bytes.size());
    uint64_t zero{};image.write(0x1670dcf0,&zero,sizeof(zero));
    check(state.prepare(image.base(),legacy,reinterpret_cast<uintptr_t>(&begin),reinterpret_cast<uintptr_t>(&overflow_allocate)),"Prepare overflow bridge");
    image.write(state.edits[3].rva,state.edits[3].replacement.data(),state.edits[3].size);
    // Keep the original allocator epilogue, replacing OS/TLS work with fixture
    // continuations. The bridge must return through its unmodified saved frame.
    const auto epilogue=std::span(profile.bytes).subspan(0x216);
    image.write(profile.allocator+0x1da,epilogue.data(),epilogue.size());
    native_bridge::Bytes failure;failure.add({0x31,0xdb});failure.insert(failure.end(),epilogue.begin(),epilogue.end());
    image.write(profile.allocator+0x13f,failure.data(),failure.size());
    native_bridge::Bytes b;b.insert(b.end(),profile.bytes.begin(),profile.bytes.begin()+0x28);
    b.add({0x48,0x8b,0x29,0x48,0x8b,0x79,8,0x48,0xf7,0xdf,0x4c,0x8b,0x61,16,
        0x48,0x8b,0x59,24,0x4c,0x8b,0x69,32,0x4d,0x89,0xee,0x4c,0x01,0xf5,0x31,0xf6,
        0xc7,0x44,0x24,0x38,24,0,0,0});
    b.absolute(0,image.base()+state.edits[3].rva);b.add({0xff,0xe0});
    const auto invoke=reinterpret_cast<void*(*)(OverflowProbe*)>(harness.function(b));check(harness.seal(),"Seal overflow CPU fixture");
    std::array<uint64_t,4> allocator{2,0,0,0x80000000};
    expected_overflow={0x11535900,0x8000,image.base()+hunk_storage::headers_rva,reinterpret_cast<uintptr_t>(allocator.data()),0x77cf8000};
    deny_overflow=false;check(invoke(&expected_overflow)==overflow_result,"Overflow did not return owned block");
    deny_overflow=true;check(invoke(&expected_overflow)==nullptr,"Failed overflow did not retain resource failure path");
    check(*reinterpret_cast<uint64_t*>(image.bytes+0x1670dcf0)==0x922d900,"Native out-of-memory deficit changed");
    check(allocator[3]==0x80000000,"Native arena capacity was overwritten");
}
uintptr_t lookup_wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes b;b.add({0x53,0x57,0x41,0x56,0x41,0x57,0x55,0x49,0x89,0xcf,
        0x49,0x8b,0x3f,0x49,0x8b,0x5f,8});
    b.absolute(0,sentinel);b.absolute(2,sentinel);b.add({0x49,0xbb});b.number(sentinel);
    b.add({0xff,0x15,2,0,0,0,0xeb,8});b.number(target);
    b.add({0x9c,0x41,0x59,0x4d,0x89,0x77,16,0x49,0x89,0x47,24,0x49,0x89,0x57,32,
        0x4d,0x89,0x5f,40,0x4d,0x89,0x4f,48,0x5d,0x41,0x5f,0x41,0x5e,0x5f,0x5b,0xc3});
    return code.function(b);
}
uintptr_t release_wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes b;b.add({0x53,0x56,0x57,0x41,0x54,0x41,0x57,0x41,0x56,0x55,
        0x48,0x89,0xcf,0x49,0x89,0xd6});
    b.absolute(0,target);b.add({0xff,0xd0,0x5d,0x41,0x5e,0x41,0x5f,0x41,0x5c,0x5f,0x5e,0x5b,0xc3});
    return code.function(b);
}
void run(bool legacy) {
    Image image;const auto& profile=hunk_profile::profiles[legacy?1:0];
    image.write(profile.push_entry,profile.push.data(),profile.push.size());
    image.write(profile.release_entry,profile.release.data(),profile.release.size());
    const auto& memory=package_memory::profiles[legacy?1:0];
    image.write(memory.allocator,memory.bytes.data(),memory.bytes.size());
    image.write(package_memory::caller_start,memory.caller.data(),memory.caller.size());
    image.write(package_memory::aligned_caller_start,package_memory::aligned_caller.data(),package_memory::aligned_caller.size());
    std::vector<unsigned char> headers(hunk_storage::header_count*hunk_storage::header_size,0x5d);
    for(size_t i=0;i<hunk_storage::header_count;++i) {
        const uint32_t count=75;memcpy(headers.data()+i*hunk_storage::header_size+0x38,&count,4);
    }
    image.write(hunk_storage::headers_rva,headers.data(),headers.size());
    native_bridge::Code harness;check(harness.prepare(image.base()),"Prepare CPU harness");
    hunk_expansion::State state;check(state.prepare(image.base(),legacy,reinterpret_cast<uintptr_t>(&begin),0,reinterpret_cast<uintptr_t>(&retired)),"Prepare hunk expansion");
    active_storage=&state.storage;
    const auto read=[&](unsigned rva,void* out,size_t size){memcpy(out,image.bytes+rva,size);return true;};
    const auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){memcpy(image.bytes+rva,bytes,size);FlushInstructionCache(GetCurrentProcess(),image.bytes+rva,size);return true;};
    check(state.capture(read),"Capture original tracking records");
    for(size_t i=0;i<memory.bytes.size();++i) {
        image.bytes[memory.allocator+i]^=1;check(!state.capture(read),"Changed package allocator accepted");image.bytes[memory.allocator+i]^=1;
    }
    for(size_t i=0;i<memory.caller.size();++i) {
        image.bytes[package_memory::caller_start+i]^=1;check(!state.capture(read),"Changed package caller accepted");image.bytes[package_memory::caller_start+i]^=1;
    }
    for(size_t i=0;i<package_memory::aligned_caller.size();++i) {
        image.bytes[package_memory::aligned_caller_start+i]^=1;check(!state.capture(read),"Changed type-2 package caller accepted");image.bytes[package_memory::aligned_caller_start+i]^=1;
    }

    check(state.capture(read),"Recapture allocator profile");
    {
        auto* count=reinterpret_cast<uint32_t*>(image.bytes+hunk_storage::headers_rva+0x38);
        *count=81;check(!state.capture(read),"Already-overflowed tracking table accepted");
        *count=75;check(state.capture(read),"Recapture after refused state failed");
    }
    const auto initial_committed=state.storage.committed();
    for(size_t i=0;i<hunk_storage::header_count;++i)
        check(!memcmp(state.storage.pool(i).data(),headers.data()+i*hunk_storage::header_size+0x40,80*48),"Capture lost native records");
    check(state.transaction.apply(state.edits,read,write),"Apply native hunk code");
    native_bridge::Bytes start;start.add({0x49,0x89,0xd1,0x89,0xca});start.absolute(0,image.base()+profile.push_entry+0x24);start.add({0xff,0xe0});
    const auto native_begin=reinterpret_cast<uintptr_t(*)(uint32_t,uintptr_t)>(harness.function(start));
    // Native reader instruction continues at its original next instruction.
    // A fixture RET lets us inspect its register result directly.
    const unsigned char ret=0xc3;image.write(profile.reader+15,&ret,1);
    const auto lookup=reinterpret_cast<void(*)(Probe*)>(lookup_wrapper(harness,image.base()+profile.reader));
    const auto original_lookup=reinterpret_cast<void(*)(Probe*)>(lookup_wrapper(harness,
        harness.function([&]{native_bridge::Bytes b;b.insert(b.end(),hunk_profile::reader_original.begin(),hunk_profile::reader_original.end());b.push_back(0xc3);return b;}())));
    const auto shift=legacy?0x6c0:0;
    image.write(0x20c4aec+shift,&ret,1);
    const auto native_release=reinterpret_cast<void(*)(void*,void*)>(release_wrapper(harness,image.base()+0x20c4a6a+shift));
    check(harness.seal(),"Seal native hunk harness");
    size_t cases{};
    for(uint32_t i=0;i<hunk_storage::header_count;++i) {
        auto* header=image.bytes+hunk_storage::headers_rva+i*hunk_storage::header_size;
        const auto limit=i==0?65537u:8193u;
        const auto original_inline=std::vector<unsigned char>(header+0x40,header+0xf40);
        const auto allocator_tail=std::vector<unsigned char>(header+0xf40,header+hunk_storage::header_size);
        const auto address=state.storage.pool(i).data();
        for(uint32_t index=75;index<limit;++index) {
            std::array<uint64_t,5> values{index+1ull,index+2ull,index+3ull,index+4ull,index+5ull};
            memcpy(header+0x10,values.data(),40);
            const auto name=static_cast<uintptr_t>(0x1000000+index);
            check(native_begin(i,name)==values.back() && !refused,"Native begin refused valid demand growth");
            check(state.storage.pool(i).data()==address && address[index].name==name && address[index].allocations==values,"Native append changed addresses or saved allocation state");
            if(index<100 || index%1024==0 || index+1==limit) {
                Probe actual{reinterpret_cast<uintptr_t>(header),index},original=actual;lookup(&actual);original_lookup(&original);
                check(actual.result==reinterpret_cast<uintptr_t>(address+index),"Native reader selected wrong expanded record");
                check(actual.rax==sentinel && actual.rdx==sentinel && actual.r11==sentinel,"Native reader clobbered scratch registers");
                check((actual.flags&0x8d5)==(original.flags&0x8d5),"Native reader changed arithmetic flags");++cases;
            }
        }
        check(!memcmp(header+0x40,original_inline.data(),original_inline.size()),"Appends overwrote original inline records");
        check(!memcmp(header+0xf40,allocator_tail.data(),allocator_tail.size()),"Appends overwrote allocator pointers");
        // Execute the original unload body with its selected record in the new
        // storage. Kind 1 preserves native allocation restoration without an
        // OS decommit callback; all five allocator fields are exercised.
        std::array<unsigned char,32> descriptor{};descriptor[0]=1;
        for(unsigned field=0;field<5;++field) {
            const auto pointer=reinterpret_cast<uintptr_t>(descriptor.data());memcpy(header+0xf40+field*8,&pointer,8);
        }
        for(auto index=limit;index-->75;) {
            const auto saved=address[index].allocations;
            native_release(header,address+index);
            uint32_t count{};memcpy(&count,header+0x38,4);
            check(count==index && address[index].name==0 && !memcmp(header+0x10,saved.data(),40),"Native unload failed to restore all five allocator positions");
        }
    }
    check(state.storage.committed()>initial_committed,"Demand growth did not commit additional records");
    check(retired_calls>65536,"Native release did not notify owned overflow storage");
    // Rejected counts and failed commitment must leave every native byte and
    // previously committed record intact.
    auto* header=image.bytes+hunk_storage::headers_rva;
    const auto rejects=[&](uint32_t value) {
        memcpy(header+0x38,&value,4);const auto before=std::vector<unsigned char>(header,header+hunk_storage::header_size);
        const auto bytes=state.storage.pool(0).committed();
        check(!state.storage.begin(header,1,[](void*,size_t){return false;}),"Invalid count or failed commitment accepted");
        check(!memcmp(header,before.data(),before.size()) && state.storage.pool(0).committed()==bytes,"Failed growth changed native state");
    };
    rejects(static_cast<uint32_t>(state.storage.pool(0).committed()/48));rejects(0x7fffffff);rejects(0xffffffff);
    check(!state.storage.begin(header+1,1),"Misaligned native header accepted");
    // Restore modified fixture continuation bytes, then verify exact ownership
    // rollback and profile refusal independently of data growth.
    image.write(profile.release_entry,profile.release.data(),profile.release.size());
    write(state.edits[1].rva,state.edits[1].replacement.data(),state.edits[1].size);
    write(state.edits[2].rva,state.edits[2].replacement.data(),state.edits[2].size);
    check(state.transaction.restore(state.edits,read,write),"Owned hunk code did not roll back");
    check(!memcmp(image.bytes+profile.push_entry,profile.push.data(),profile.push.size()),"Push rollback differs from original");
    image.bytes[profile.release_entry+16]^=1;
    check(!state.capture(read),"Unknown release profile accepted");
    std::cout<<(legacy?"21201493":"24784313")<<": native append and reverse unload through 65536, "<<cases<<" reader cases across 11 hunks, ownership/failure checks passed\n";
}
int main(){try{test_storage();test_wrapped_caller();test_overflow_bridge(false);test_overflow_bridge(true);run(false);run(true);return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
