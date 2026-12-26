#include "sound_bank_refresh.hpp"
#include <iostream>
#include <thread>
#include <setjmp.h>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Probe {
    std::array<uint64_t,16> input{},output{};
    uint64_t flags{},stack_before{},stack_after{};
    std::array<unsigned char,0x2d0> frame{};
};
void memory(native_bridge::Bytes& out,bool load,unsigned reg,uint32_t offset) {
    out.add({static_cast<unsigned char>(0x49|(reg>=8?4:0)),static_cast<unsigned char>(load?0x8b:0x89),
        static_cast<unsigned char>(0x87|((reg&7)<<3))});out.number(offset);
}
uintptr_t wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes out;
    for(unsigned reg:{3u,5u,6u,7u,12u,13u,14u,15u}) {
        if(reg>=8)out.push_back(0x41);
        out.push_back(static_cast<unsigned char>(0x50+(reg&7)));
    }
    out.add({0x48,0x81,0xec,0xe8,2,0,0,0x49,0x89,0xcf});
    out.add({0x49,0x8d,0xb7});out.number<uint32_t>(offsetof(Probe,frame));
    out.add({0x48,0x8b,0xfc,0xb9,0xd0,2,0,0,0xf3,0xa4,0x4c,0x89,0xbc,0x24,0xd0,2,0,0});
    memory(out,false,4,offsetof(Probe,stack_before));
    for(unsigned reg=0;reg<15;++reg)if(reg!=4)memory(out,true,reg,reg*8);
    memory(out,true,15,15*8);out.add({0x68,2,2,0,0,0x9d});
    out.add({0xff,0x15,2,0,0,0,0xeb,8});out.number(target);
    out.add({0x9c,0x41,0x57,0x4c,0x8b,0xbc,0x24,0xe0,2,0,0});
    for(unsigned reg=0;reg<15;++reg)if(reg!=4)memory(out,false,reg,offsetof(Probe,output)+reg*8);
    out.add({0x48,0x8b,0x04,0x24});memory(out,false,0,offsetof(Probe,output)+15*8);
    out.add({0x48,0x8b,0x44,0x24,8});memory(out,false,0,offsetof(Probe,flags));
    out.add({0x48,0x8d,0x44,0x24,16});memory(out,false,0,offsetof(Probe,stack_after));
    memory(out,false,0,offsetof(Probe,output)+4*8);
    out.add({0x48,0x8d,0x74,0x24,16,0x49,0x8d,0xbf});out.number<uint32_t>(offsetof(Probe,frame));
    out.add({0xb9,0xd0,2,0,0,0xf3,0xa4,0x48,0x83,0xc4,16,0x48,0x81,0xc4,0xe8,2,0,0});
    for(unsigned reg:{15u,14u,13u,12u,7u,6u,5u,3u}) {
        if(reg>=8)out.push_back(0x41);
        out.push_back(static_cast<unsigned char>(0x58+(reg&7)));
    }
    out.push_back(0xc3);return code.function(out);
}
void unwind(const sound_bank_bridges::Function& fn) {
    for(size_t offset:{size_t{0},size_t{2},fn.epilogues[0],fn.epilogues[0]+2}) {
        DWORD64 base{};const auto entry=RtlLookupFunctionEntry(fn.address+offset,&base,nullptr);
        check(entry!=nullptr,"Refresh access lacks unwind metadata");
        std::array<uint64_t,64> stack{};stack[49]=0x123456789abcdef0;
        const size_t used=offset==0 || offset==fn.epilogues[0]+2?0:8;
        CONTEXT context{};context.ContextFlags=CONTEXT_FULL;
        context.Rip=fn.address+offset;context.Rsp=reinterpret_cast<uintptr_t>(&stack[49])-used;
        context.Rbx=0x1357;context.Rbp=0x2468;
        void* handler{};DWORD64 frame{};
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,entry,&context,&handler,&frame,nullptr);
        check(context.Rip==stack[49] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[50]) &&
            context.Rbx==0x1357 && context.Rbp==0x2468,"Refresh access unwind changed parent state");
    }
}
bool unlocked(CRITICAL_SECTION* critical) {
    bool acquired=false;
    std::thread worker([&] {if(TryEnterCriticalSection(critical)) {acquired=true;LeaveCriticalSection(critical);}});
    worker.join();return acquired;
}
struct Context {
    sound_bank_storage::Storage* storage;
    CRITICAL_SECTION* critical;
    unsigned depth{},calls{};
    sound_bank_refresh::Frame* outer{};
};
thread_local Context* context{};
bool structured_unwind(sound_bank_storage::Storage& storage,CRITICAL_SECTION* critical);
void nested(const char* zone) {
    using namespace sound_bank_refresh;
    auto* const own=active_frame;
    check(own && own->capacity==sound_bank_storage::maximum_records,"Refresh scratch does not cover concurrent growth");
    if(context->depth)check(own!=context->outer && own->arrays.banks!=context->outer->arrays.banks,
        "Nested refresh reused live outer scratch storage");
    check(std::strcmp(zone,"test_zone")==0 && unlocked(context->critical),"Refresh lost native input or took an untracked sound lock");
    std::array<unsigned char,0x2d0> frame;frame.fill(0x5a);
    const auto before=frame;
    check(!bind(frame.data()+0x48,1,0xf8) && !bind(frame.data()+0x48,0,0x100) && frame==before,
        "Mismatched native initialization was accepted or changed memory");
    check(bind(frame.data()+0x48,0,0xf8)==frame.data()+0x48,"Refresh frame binding failed");
    Arrays* descriptor{};std::memcpy(&descriptor,frame.data()+0x40,8);
    check(descriptor==&own->arrays,"Refresh frame bound another invocation's storage");
    for(size_t i=0;i<frame.size();++i)
        if(i<0x40 || i>=0x140)check(frame[i]==before[i],"Binding changed native locals or stack cookie");
        else if(i>=0x48)check(frame[i]==0,"Binding did not preserve native bank-array initialization");
    own->arrays.banks[own->capacity-1]=0xabcdef+context->depth;
    if(!context->depth) {
        context->outer=own;
        ++context->depth;
        check(invoke(*context->storage,nested,zone),"Nested refresh failed");
        --context->depth;
        check(active_frame==own && own->arrays.banks[own->capacity-1]==0xabcdef,
            "Nested refresh replaced or damaged the outer frame");
        check(structured_unwind(*context->storage,context->critical) && active_frame==own &&
            unlocked(context->critical),"Nested SEH unwound the outer frame or retained an untracked sound lock");
    }
    ++context->calls;
}
void raise_native(const char*) {RaiseException(0xe0424242,0,0,nullptr);}
void throw_cpp(const char*) {throw std::runtime_error("Expected refresh unwind");}
bool structured_unwind(sound_bank_storage::Storage& storage,CRITICAL_SECTION* critical) {
    (void)critical;
    __try {sound_bank_refresh::invoke(storage,raise_native,"test_zone");}
    __except(GetExceptionCode()==0xe0424242?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {return true;}
    return false;
}
using Jump=void(*)(void*,int);
Jump raw_jump{};
jmp_buf jump_buffer;
void jump_native(const char*) {
    uintptr_t destination{};std::memcpy(&destination,reinterpret_cast<unsigned char*>(&jump_buffer)+0x10,8);
    check(sound_bank_refresh::discard_to(destination)==1,"Native jump retired the wrong refresh depth");
    raw_jump(&jump_buffer,-1);
}
__declspec(noinline) bool jump_case(sound_bank_storage::Storage& storage) {
    const int result=setjmp(jump_buffer);
    if(!result) {
        // BO3's null Frame field selects the captured CRT's raw jump branch.
        // Keep the remaining MSVC x64 register/stack context intact.
        std::memset(&jump_buffer,0,sizeof(uintptr_t));
        sound_bank_refresh::invoke(storage,jump_native,"test_zone");
        return false;
    }
    return result==-1;
}
void nested_jump(const char*) {
    auto* outer=sound_bank_refresh::active_frame;
    check(jump_case(*context->storage) && sound_bank_refresh::active_frame==outer,
        "Raw native jump discarded the enclosing refresh invocation");
}
void discard_then_raise(const char*) {
    check(sound_bank_refresh::discard_to(UINTPTR_MAX)==1,"Pre-unwind cleanup missed the active frame");
    raise_native(nullptr);
}
bool cleaned_structured_unwind(sound_bank_storage::Storage& storage) {
    __try {sound_bank_refresh::invoke(storage,discard_then_raise,"test_zone");}
    __except(GetExceptionCode()==0xe0424242?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {return true;}
    return false;
}
}

int main() try {
    using namespace sound_bank_refresh;
    size_t access_cases{},control_cases{};
    const auto image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for(bool legacy:{false,true}) {
        native_bridge::Code code;check(code.prepare(image),"Prepare refresh access arena");
        using Run=void(*)(Probe*);
        std::vector<Run> actual,control;
        std::vector<sound_bank_bridges::Function> functions;
        for(const auto& site:sound_bank_profile::refresh_accesses) {
            check((legacy?site.legacy:site.current)-(legacy?0x6c0u:0u)==site.current,"Refresh profile mismatch");
            const auto& body=legacy?sound_bank_profile::legacy_refresh_body:sound_bank_profile::current_refresh_body;
            check(std::memcmp(body.data()+site.current-sound_bank_profile::current_refresh,site.bytes.data(),site.size)==0,
                "Refresh fragment disagrees with its full captured routine guard");
            const auto fn=access(code,static_cast<Access>(site.operation));functions.push_back(fn);
            actual.push_back(reinterpret_cast<Run>(wrapper(code,fn.address)));
            std::vector<unsigned char> native(site.bytes.begin(),site.bytes.begin()+site.size);
            // The captured instruction originally executes inline. Account
            // only for the test CALL's extra return address when relocating
            // its native RSP operand into this standalone control function.
            uint32_t displacement{};
            std::memcpy(&displacement,native.data()+site.disp_offset,site.disp_size);
            displacement+=8;
            std::memcpy(native.data()+site.disp_offset,&displacement,site.disp_size);
            native.push_back(0xc3);
            control.push_back(reinterpret_cast<Run>(wrapper(code,code.function(native))));
        }
        check(code.seal(),"Seal refresh access arena");
        for(const auto& fn:functions)unwind(fn);
        for(uint32_t capacity:{32u,160u,4096u}) {
            std::unique_ptr<Frame> frame(Frame::create(capacity,allocate_bytes));check(frame!=nullptr,"Allocate refresh arrays");
            for(uint32_t index=0;index<capacity;++index) {
                const uint32_t priority=0xf0000000u-index,patch=index%2,unknown=0xabc00000u+index;
                const uintptr_t bank=0xfedcba9800000000ull+index;
                frame->arrays.banks[index]=bank;
                for(unsigned operation=0;operation<actual.size();++operation) {
                    if(operation==0 && index)continue;
                    Probe probe;probe.frame.fill(0x5c);
                    auto* descriptor=&frame->arrays;std::memcpy(probe.frame.data()+0x40,&descriptor,8);
                    for(unsigned reg=0;reg<16;++reg)probe.input[reg]=0x1234567800000000ull+reg;
                    probe.input[3]=index;probe.input[5]=size_t{index}*4;
                    probe.input[0]=0xfedcba9800000000ull|(operation==1?priority:operation==2?patch:unknown);
                    Probe golden=probe;
                    if(index<32) {
                        std::memcpy(golden.frame.data()+0x40+index*8,&bank,8);
                        std::memcpy(golden.frame.data()+0x140+index*4,&unknown,4);
                        std::memcpy(golden.frame.data()+0x1c0+index*4,&priority,4);
                        std::memcpy(golden.frame.data()+0x240+index*4,&patch,4);
                        control[operation](&golden);++control_cases;
                    }
                    const auto before=probe.frame;
                    actual[operation](&probe);
                    auto expected=probe.input;
                    switch(static_cast<Access>(operation)) {
                    case Access::bank_base:expected[14]=reinterpret_cast<uintptr_t>(frame->arrays.banks);break;
                    case Access::store_priority:check(frame->arrays.priority[index]==priority,"Wrong priority write");break;
                    case Access::store_patch:check(frame->arrays.patch_zone[index]==patch,"Wrong patch-zone write");break;
                    case Access::store_unknown:check(frame->arrays.unknown[index]==unknown,"Wrong preserved-field write");break;
                    case Access::read_unknown:expected[9]=unknown;break;
                    case Access::read_patch:expected[8]=patch;break;
                    case Access::read_priority:expected[2]=priority;break;
                    case Access::read_bank:expected[1]=bank;break;
                    }
                    for(unsigned reg=0;reg<16;++reg)if(reg!=4) {
                        check(probe.output[reg]==expected[reg],"Refresh access changed native register width or unrelated state");
                        if(index<32 && (operation!=0 || reg!=14))
                            check(probe.output[reg]==golden.output[reg],"Refresh access disagrees with captured native fragment");
                    }
                    check(probe.stack_before==probe.stack_after && (probe.flags&0x8d5)==0,
                        "Refresh access changed native flags or stack ownership");
                    check(probe.frame==before,"Expanded refresh wrote over original native arrays/locals/cookie");
                    ++access_cases;
                }
            }
            for(uint32_t i=0;i<capacity;++i)
                check(frame->arrays.banks[i]==0xfedcba9800000000ull+i && frame->arrays.priority[i]==0xf0000000u-i &&
                    frame->arrays.patch_zone[i]==i%2 && frame->arrays.unknown[i]==0xabc00000u+i,
                    "Refresh arrays overlapped or lost an earlier bank's metadata");
        }
    }
    check(!Frame::create(31,allocate_bytes) && !Frame::create(65536,allocate_bytes) && !Frame::create(32,nullptr),
        "Refresh scratch accepted a capacity outside the loading table's domain");
    std::vector<sound_bank_storage::Record> records(32);for(auto& record:records)record.bank=1;
    sound_bank_storage::Storage storage;check(storage.prepare(records) && storage.ensure_spare(),"Prepare refresh lifecycle storage");
    CRITICAL_SECTION critical;InitializeCriticalSection(&critical);
    Context run{&storage,&critical};context=&run;
    check(invoke(storage,nested,"test_zone") && run.calls==2 && !active_frame && unlocked(&critical),
        "Refresh did not restore TLS/lock after normal nested return");
    check(!invoke(storage,nested,"test_zone",+[](size_t) noexcept -> unsigned char* {return nullptr;}) &&
        run.calls==2 && !active_frame && unlocked(&critical),"Allocation failure called native code or retained TLS/lock");
    check(structured_unwind(storage,&critical) && !active_frame && unlocked(&critical),
        "Native SEH unwind retained refresh memory/TLS/lock");
    bool caught=false;
    try {invoke(storage,throw_cpp,"test_zone");}catch(const std::runtime_error&) {caught=true;}
    check(caught && !active_frame && unlocked(&critical),"C++ unwind retained refresh TLS/lock");
    for(bool legacy:{false,true}) {
        native_bridge::Code jumps;check(jumps.prepare(image),"Prepare captured native raw-jump test");
        const auto& body=legacy?sound_bank_profile::legacy_long_jump_body:sound_bank_profile::current_long_jump_body;
        raw_jump=reinterpret_cast<Jump>(jumps.function({body.begin(),body.end()}));check(jumps.seal(),"Seal native raw-jump code");
        check(jump_case(storage) && !active_frame,"Raw native jump retained refresh scratch/TLS");
        check(invoke(storage,nested_jump,"test_zone") && !active_frame,"Nested raw-jump lifecycle failed");
    }
    check(cleaned_structured_unwind(storage) && !active_frame,"Windows unwind repeated native error cleanup");
    EnterCriticalSection(&critical);
    check(structured_unwind(storage,&critical) && !active_frame && !unlocked(&critical),
        "Refresh cleanup released a caller-owned sound lock");
    LeaveCriticalSection(&critical);
    std::array<unsigned char,256> untouched;untouched.fill(0x55);const auto before=untouched;
    check(!bind(untouched.data()+8,0,0xf8) && untouched==before,"Uncoordinated refresh binding wrote native memory");
    DeleteCriticalSection(&critical);
    std::cout<<access_cases<<" machine refresh-array cases, "<<control_cases
        <<" captured-fragment controls and 64 Windows unwind cases passed; nested calls, allocation refusal, native SEH, C++, and both captured raw-jump cleanup paths passed.\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';return 1;
}
