#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include "win_paths.hpp"

// Recognizes an entry detour that another runtime patcher installed on a game
// function: a jump whose final destination is executable memory outside the
// game image. Only the jump forms MinHook can relocate into a trampoline are
// accepted (E9 rel32, FF 25 [rip+disp32]); anything else stays unrecognized.
namespace foreign_detour {
struct Detour {bool recognized{};uintptr_t target{};};
inline bool executable(uintptr_t address) {
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info)) || info.State!=MEM_COMMIT)return false;
    const auto protect=info.Protect&0xff;
    return protect==PAGE_EXECUTE || protect==PAGE_EXECUTE_READ || protect==PAGE_EXECUTE_READWRITE || protect==PAGE_EXECUTE_WRITECOPY;
}
inline bool readable(uintptr_t address,size_t size) {
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info)) || info.State!=MEM_COMMIT || (info.Protect&(PAGE_NOACCESS|PAGE_GUARD)))return false;
    return address+size<=reinterpret_cast<uintptr_t>(info.BaseAddress)+info.RegionSize;
}
// Follow at most a few relay jumps (MinHook places an absolute relay near the
// target); the chain must end outside [image_begin, image_end).
inline Detour inspect(uintptr_t entry,uintptr_t image_begin,uintptr_t image_end) {
    uintptr_t at=entry;
    for(int hop=0;hop<4;++hop) {
        if(!readable(at,14))return {};
        const auto bytes=reinterpret_cast<const unsigned char*>(at);
        uintptr_t next{};
        if(bytes[0]==0xe9) {
            int32_t rel{};memcpy(&rel,bytes+1,4);
            next=at+5+static_cast<intptr_t>(rel);
        } else if(bytes[0]==0xff && bytes[1]==0x25) {
            int32_t rel{};memcpy(&rel,bytes+2,4);
            const auto cell=at+6+static_cast<intptr_t>(rel);
            if(!readable(cell,8))return {};
            memcpy(&next,reinterpret_cast<const void*>(cell),8);
        } else break;
        at=next;
        if(at<image_begin || at>=image_end)return executable(at)?Detour{true,at}:Detour{};
    }
    return {};
}
inline std::string_view basename(std::string_view path) noexcept {
    const auto slash=path.find_last_of("\\/");
    return slash==std::string_view::npos?path:path.substr(slash+1);
}
inline std::string module_name(uintptr_t address) {
    HMODULE owner{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(address),&owner))return "<allocated>";
    std::wstring buffer(32768,L'\0');
    const auto length=GetModuleFileNameW(owner,buffer.data(),static_cast<DWORD>(buffer.size()));
    if(!length || length>=buffer.size())return "<module>";
    buffer.resize(length);
    const auto utf8=win_paths::utf8(std::filesystem::path(buffer));
    if(utf8.empty())return "<module>";
    return std::string(basename(utf8));
}
}
