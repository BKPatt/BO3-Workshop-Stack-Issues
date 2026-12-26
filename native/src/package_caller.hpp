#pragma once
#include <windows.h>
#include <cstdint>

namespace package_caller {
inline constexpr int maximum_wrappers=4;
// A frame can be stepped over without its register values only when its
// unwind data restores RSP by fixed offsets: no frame register and no chained
// record.
inline bool fixed_frame(uintptr_t module,const RUNTIME_FUNCTION& function) {
    const auto* info=reinterpret_cast<const unsigned char*>(module+function.UnwindData);
    const auto version=info[0]&7,flags=info[0]>>3;
    return (version==1 || version==2) && !(flags&UNW_FLAG_CHAININFO) && !(info[3]&0xf);
}
// The return address into the game image for a call whose immediate return
// address is stored at return_slot. Frames of other modules that wrapped the
// call (a mod's hook that forwards to the original) are stepped over with
// their own unwind data. Returns 0 when a frame cannot be stepped reliably.
inline uintptr_t resolve(const uintptr_t* return_slot,uintptr_t image,uintptr_t image_end) {
    auto address=*return_slot;
    auto stack=reinterpret_cast<uintptr_t>(return_slot+1);
    for(int depth=0;;++depth) {
        if(address>=image && address<image_end)return address;
        if(depth==maximum_wrappers)return 0;
        DWORD64 module{};
        const auto* function=RtlLookupFunctionEntry(address,&module,nullptr);
        if(!function || !module || !fixed_frame(module,*function))return 0;
        CONTEXT context{};context.Rip=address;context.Rsp=stack;
        void* handler_data{};DWORD64 establisher{};
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,module,address,const_cast<PRUNTIME_FUNCTION>(function),&context,&handler_data,&establisher,nullptr);
        if(context.Rsp<=stack || context.Rsp-stack>0x100000 || (context.Rsp&7))return 0;
        address=context.Rip;stack=context.Rsp;
    }
}
inline uintptr_t image_end(uintptr_t image) {
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    return image+pe->OptionalHeader.SizeOfImage;
}
}
