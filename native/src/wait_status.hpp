#pragma once
#include "wait_status_profile.hpp"
#include <windows.h>
#include <cstring>

namespace wait_status {
// In this exact Windows wait implementation, [RSP+20h] is a DWORD status
// written only AFTER NtWaitForSingleObject returns. The next QWORD is a numeric
// relative timeout; the prologue also homes the DWORD alertable argument. None
// can contain a live game pointer. No other locals/saved registers are exempt.
struct Proof {
    uintptr_t function{},syscall{};
    void locate() {
        function=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"),"WaitForSingleObjectEx"));
        syscall=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtWaitForSingleObject"));
    }
    template<class Read> uintptr_t slot(const CONTEXT& context,Read&& read) const {
        if(!function || !syscall || context.Rip!=syscall+0x14)return 0;
        uintptr_t continuation{};
        if(!read(context.Rsp,&continuation,8) || continuation!=function+0xaf)return 0;
        std::array<unsigned char,wait_bytes.size()> bytes{};
        if(!read(function,bytes.data(),bytes.size()) || bytes!=wait_bytes ||
            !read(syscall,bytes.data(),syscall_bytes.size()) ||
            memcmp(bytes.data(),syscall_bytes.data(),syscall_bytes.size()))return 0;
        int32_t relative{};memcpy(&relative,wait_bytes.data()+0xab,4);
        uintptr_t target{};
        if(!read(function+0xaf+relative,&target,8) || target!=syscall)return 0;
        return context.Rsp+8+0x20;
    }
};
inline bool overlaps_status(uintptr_t address,uintptr_t slot) {
    return slot && ((address<slot+4 && address+8>slot) ||
        (address<slot+16 && address+8>slot+8) ||
        (address<slot+0x94 && address+8>slot+0x90));
}
}
