#include "paused_threads.hpp"
#include <atomic>
#include <cstdio>
#include <stdexcept>

void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}

// A primary .pdata function: it has a frame and calls out.
__declspec(noinline) uint64_t stored_callback(uint64_t value) {
    volatile unsigned char scratch[64]{};
    scratch[value&63]=1;
    return GetTickCount64()+scratch[0];
}
uintptr_t function_address(const void* pointer) {
    // An incremental-link thunk is a single relative jump.
    auto at=reinterpret_cast<uintptr_t>(pointer);
    if(*reinterpret_cast<const unsigned char*>(at)==0xe9)at+=5+*reinterpret_cast<const int32_t*>(at+1);
    return at;
}
struct Context {uintptr_t pointer;std::atomic<DWORD> stop{},ready{};};

// Keeps one value only on a parked worker's stack (registers cleared), and
// reports whether quiescence accepted it.
bool accepted(uintptr_t pointer,std::span<const native_compat::AddressRange> ranges,
    std::span<const native_compat::AddressRange> code,uintptr_t* rejected) {
    const unsigned char bytes[]{0x48,0x83,0xec,0x28,0x48,0x8b,1,0x48,0x89,0x44,0x24,8,
        0x31,0xc0,0xc7,0x41,12,1,0,0,0,0xf3,0x90,0x83,0x79,8,0,0x74,0xf8,0x48,0x83,0xc4,0x28,0xc3};
    struct Code {void* memory=VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        ~Code(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}} code_page;
    check(code_page.memory!=nullptr,"Worker allocation");memcpy(code_page.memory,bytes,sizeof(bytes));
    DWORD previous{};check(VirtualProtect(code_page.memory,4096,PAGE_EXECUTE_READ,&previous)!=FALSE,"Worker code seal");
    FlushInstructionCache(GetCurrentProcess(),code_page.memory,sizeof(bytes));
    Context context{pointer};
    struct Worker {HANDLE handle;Context& context;~Worker(){context.stop.store(1);if(handle){WaitForSingleObject(handle,5000);CloseHandle(handle);}}}
        worker{CreateThread(nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(code_page.memory),&context,0,nullptr),context};
    check(worker.handle!=nullptr,"Start worker");
    const auto deadline=GetTickCount64()+5000;while(!context.ready.load() && GetTickCount64()<deadline)SwitchToThread();
    check(context.ready.load()!=0,"Worker did not publish ready");
    native_compat::PausedThreads paused;check(paused.pause(true),"Pause worker with stack context");
    const bool result=paused.outside(ranges,true,nullptr,code);
    *rejected=paused.rejected_address;
    return result;
}
int main() {
    const auto entry=function_address(reinterpret_cast<const void*>(&stored_callback));
    check(stored_callback(1)!=0,"Callback runs");
    {
        native_compat::PausedThreads probe;check(probe.pause(true),"Pause for image lookup");
        check(probe.primary_function_entry(entry),"Primary entry not found in .pdata");
        check(!probe.primary_function_entry(entry+1),"Interior address treated as an entry");
        check(!probe.primary_function_entry(reinterpret_cast<uintptr_t>(&probe)),"Stack address treated as an entry");
    }
    const std::array routine{native_compat::AddressRange{entry,entry+32}};
    uintptr_t rejected{};
    // A stored callback at a protected routine's entry marks no active frame.
    check(accepted(entry,routine,routine,&rejected),"Stored entry pointer refused");
    // Without the code classification the conservative rule still refuses.
    check(!accepted(entry,routine,{},&rejected) && rejected==entry,"Unclassified range accepted an entry pointer");
    // An interior address may be a return address into an active frame.
    check(!accepted(entry+5,routine,routine,&rejected) && rejected==entry+5,"Interior code pointer accepted");
    // Data ranges never take the exemption, even at an entry-valued pointer.
    const std::array data{native_compat::AddressRange{entry,entry+32}};
    const std::array other{native_compat::AddressRange{entry+64,entry+96}};
    check(!accepted(entry,data,other,&rejected) && rejected==entry,"Entry pointer accepted outside a code range");
    std::puts("paused thread stack entries: 4 cases");
}
