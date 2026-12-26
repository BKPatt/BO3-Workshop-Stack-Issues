#pragma once
#include "sound_bank_bridges.hpp"
#include <intrin.h>
#include <memory>
#include <new>

namespace sound_bank_refresh {
// Views replace the four native 32-entry arrays, in the same field order.
// The native frame's first bank slot holds this descriptor while the patched
// routine runs. No native stack allocation or unwind metadata is enlarged.
struct Arrays {
    uintptr_t* banks{};
    uint32_t* unknown{};
    uint32_t* priority{};
    uint32_t* patch_zone{};
};
static_assert(sizeof(Arrays)==32 && offsetof(Arrays,priority)==16 && offsetof(Arrays,patch_zone)==24);
using Allocate=unsigned char*(*)(size_t) noexcept;
inline unsigned char* allocate_bytes(size_t bytes) noexcept {return new(std::nothrow) unsigned char[bytes];}
struct Frame {
    Arrays arrays;
    std::unique_ptr<unsigned char[]> bytes;
    uint32_t capacity{};
    Frame* previous{};
    uintptr_t stack_boundary{};
    static Frame* create(uint32_t capacity,Allocate allocate) noexcept {
        if(capacity<sound_bank_storage::original_records || capacity>sound_bank_storage::maximum_records || !allocate)
            return nullptr;
        std::unique_ptr<Frame> frame(new(std::nothrow) Frame);
        if(!frame)return nullptr;
        const size_t bank_bytes=size_t{capacity}*sizeof(uintptr_t),field_bytes=size_t{capacity}*sizeof(uint32_t);
        frame->bytes.reset(allocate(bank_bytes+3*field_bytes));
        if(!frame->bytes)return nullptr;
        std::memset(frame->bytes.get(),0,bank_bytes+3*field_bytes);
        frame->arrays={reinterpret_cast<uintptr_t*>(frame->bytes.get()),
            reinterpret_cast<uint32_t*>(frame->bytes.get()+bank_bytes),
            reinterpret_cast<uint32_t*>(frame->bytes.get()+bank_bytes+field_bytes),
            reinterpret_cast<uint32_t*>(frame->bytes.get()+bank_bytes+2*field_bytes)};
        frame->capacity=capacity;
        return frame.release();
    }
};
inline thread_local Frame* active_frame{};
using NativeRefresh=void(*)(const char*);

// The native ERR_DROP path can jump without Windows unwinding. Its guarded
// final jump calls this only after native error cleanup has finished. Discard
// only invocations actually crossed by the saved destination stack pointer;
// a recovery point inside an outer refresh must preserve that outer frame.
inline size_t discard_to(uintptr_t destination_stack) noexcept {
    size_t removed{};
    while(active_frame && active_frame->stack_boundary<destination_stack) {
        auto* frame=active_frame;
        active_frame=frame->previous;
        delete frame;
        ++removed;
    }
    return removed;
}

// Only the complete guarded runtime patch, including ERR_DROP cleanup, may
// call this around the native entry. Reserve scratch for the entire supported
// record domain (about 1.25 MiB) before entering native code. This avoids a
// capacity race without holding an extra OS sound lock across native error
// recovery. BO3 remains the sole owner of its sound lock and TLS lock chain.
// Explicit SEH cleanup is still needed for ordinary unwinding with /EHsc.
__declspec(noinline) inline bool invoke(sound_bank_storage::Storage& storage,
    NativeRefresh native,const char* zone,Allocate allocate=allocate_bytes) {
    if(!storage.original() || !native || !allocate)return false;
    Frame* frame=nullptr;
    Frame* const previous=active_frame;
    bool success=false;
    __try {
        frame=Frame::create(sound_bank_storage::maximum_records,allocate);
        if(frame) {
            frame->previous=previous;
            frame->stack_boundary=reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
            active_frame=frame;
            native(zone);
            success=true;
        }
    } __finally {
        // The native jump cleanup may already have retired this invocation,
        // including when the CRT chooses Windows unwinding after our hook.
        if(frame && active_frame==frame) {
            active_frame=previous;
            delete frame;
        }
    }
    // The runtime detour must report failure through native error handling
    // before continuing; it must not treat failure as a completed refresh.
    return success;
}

// Called in place of the original memset(RSP+0x48,0,0xf8). Preserve that write
// and its return value, then bind this invocation's arrays at native RSP+0x40.
// A null result is a coordination error, to be reported by the runtime thunk.
inline void* bind(void* tail,int value,size_t size) noexcept {
    if(!active_frame || !tail || value || size!=0xf8)return nullptr;
    std::memset(tail,0,size);
    auto* arrays=&active_frame->arrays;
    std::memcpy(static_cast<unsigned char*>(tail)-sizeof(uintptr_t),&arrays,sizeof(arrays));
    return tail;
}

enum class Access {bank_base,store_priority,store_patch,store_unknown,read_unknown,read_patch,read_priority,read_bank};
inline sound_bank_bridges::Function access(native_bridge::Code& code,Access operation) {
    native_bridge::Bytes out;out.add({0x41,0x53});
    // CALL return + saved R11 account for the extra 16 bytes below native RSP.
    out.add({0x4c,0x8b,0x5c,0x24,0x50}); // R11=descriptor at native RSP+0x40.
    switch(operation) {
    case Access::bank_base:out.add({0x4d,0x8b,0x33});break; // R14=banks.
    case Access::store_priority:out.add({0x4d,0x8b,0x5b,16,0x41,0x89,0x04,0x2b});break;
    case Access::store_patch:out.add({0x4d,0x8b,0x5b,24,0x41,0x89,0x04,0x2b});break;
    case Access::store_unknown:out.add({0x4d,0x8b,0x5b,8,0x41,0x89,0x04,0x2b});break;
    case Access::read_unknown:out.add({0x4d,0x8b,0x5b,8,0x45,0x8b,0x0c,0x9b});break;
    case Access::read_patch:out.add({0x4d,0x8b,0x5b,24,0x45,0x8b,0x04,0x9b});break;
    case Access::read_priority:out.add({0x4d,0x8b,0x5b,16,0x41,0x8b,0x14,0x9b});break;
    case Access::read_bank:out.add({0x4d,0x8b,0x1b,0x49,0x8b,0x0c,0xdb});break;
    default:throw std::runtime_error("Unreviewed sound refresh array access");
    }
    return sound_bank_bridges::finish_r11(code,out);
}
}
