#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
namespace lua_bindings {
struct Object {uint32_t type,pad;uintptr_t value;};
inline bool boolean_true(Object object) {
    // HKS uses a 32-bit boolean within an otherwise pointer-sized union.
    return (object.type&15)==1 && static_cast<uint32_t>(object.value)!=0;
}
struct Node {Object key,value;};
template<class T> bool read(uintptr_t address,T& output) {
    SIZE_T size{};return address && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&output,sizeof(T),&size) && size==sizeof(T);
}
// Copies memory directly, without a system call. A lookup visits every
// slot of a table, and the globals and package.loaded tables have thousands;
// ReadProcessMemory (or VirtualQuery) for each slot made every frontend
// require cost milliseconds and a mod switch tens of seconds. A valid table
// never faults; a damaged pointer's access violation fails the read instead.
// Vectored handlers see that fault first; the fault logger skips it while
// this is set, so it is neither reported as a crash nor counted.
inline thread_local bool guarded_read{};
__declspec(noinline) inline bool copy_guarded(void* output,uintptr_t address,size_t size) noexcept {
    if(!address || address+size<address)return false;
    bool copied=false;
    guarded_read=true;
    __try {
        memcpy(output,reinterpret_cast<const void*>(address),size);
        copied=true;
    } __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {
        copied=false;
    }
    guarded_read=false;
    return copied;
}
template<class T> bool read_guarded(uintptr_t address,T& output) {return copy_guarded(&output,address,sizeof(T));}
inline Object lookup(uintptr_t table,const char* name) {
    // Key text is read only for keys of the same length (at +8, two flag
    // bits), so a scan never reads past a short string into other memory.
    const auto length=strnlen_s(name,96);
    uint32_t mask{};uintptr_t nodes{};
    if(length>=96 || !read_guarded(table+0x18,mask)||!read_guarded(table+0x20,nodes)||mask>65535)return {};
    for(unsigned i=0;i<=mask;i++) {
        Node node{};if(!read_guarded(nodes+i*sizeof(Node),node))return {};
        if((node.key.type&15)!=4)continue;
        uint64_t size{};if(!read_guarded(node.key.value+8,size) || (size&0x3fffffffffffffffull)!=length)continue;
        char key[96]{};if(!copy_guarded(key,node.key.value+20,length))continue;
        if(memcmp(key,name,length)==0)return node.value;
    }
    return {};
}
// A Lua string's bytes (length at +8 with two flag bits, data at +0x14, as
// read by the native lua_to_string string branch). Empty for non-strings.
inline std::string string_value(Object object,size_t limit) {
    if((object.type&15)!=4 || !object.value)return {};
    uint64_t size{};if(!read(object.value+8,size))return {};
    size&=0x3fffffffffffffffull;
    if(size>limit)return {};
    std::string result(static_cast<size_t>(size),'\0');
    SIZE_T copied{};
    if(size && (!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(object.value+0x14),result.data(),result.size(),&copied) ||
       copied!=result.size()))return {};
    return result;
}
}
