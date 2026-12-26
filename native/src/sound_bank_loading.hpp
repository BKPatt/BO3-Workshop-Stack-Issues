#pragma once
#include "sound_bank_refresh.hpp"

namespace sound_bank_loading {
using Code=native_bridge::Code;
using Bytes=native_bridge::Bytes;
struct Function {uintptr_t address;size_t size;};
inline Function allocator(Code& code,uintptr_t ensure,const sound_bank_storage::Storage& storage) {
    if(!ensure || !storage.original())throw std::runtime_error("Sound allocator bridge requires prepared storage/callback");
    Bytes out;std::vector<Code::Unwind> unwind;
    for(unsigned reg:{0u,1u,2u,8u,9u,10u,11u}) {
        if(reg>=8)out.push_back(0x41);
        out.push_back(static_cast<unsigned char>(0x50+(reg&7)));
        unwind.push_back({static_cast<uint8_t>(out.size()),2});
    }
    out.add({0x48,0x81,0xec,0x80,0,0,0});unwind.push_back({static_cast<uint8_t>(out.size()),0xf2});
    for(unsigned reg=0;reg<6;++reg) {
        out.add({0xf3,0x0f,0x7f,static_cast<unsigned char>(0x84+(reg<<3)),0x24});
        out.number<uint32_t>(0x20+reg*16);
    }
    sound_bank_bridges::absolute(out,1,reinterpret_cast<uintptr_t>(&storage));
    out.add({0x44,0x89,0xfa}); // Native R15D says whether a patch record is also required.
    sound_bank_bridges::absolute(out,0,ensure);out.add({0xff,0xd0});
    for(unsigned reg=0;reg<6;++reg) {
        out.add({0xf3,0x0f,0x6f,static_cast<unsigned char>(0x84+(reg<<3)),0x24});
        out.number<uint32_t>(0x20+reg*16);
    }
    out.add({0x48,0x81,0xc4,0x80,0,0,0});
    for(unsigned reg:{11u,10u,9u,8u,2u,1u,0u}) {
        if(reg>=8)out.push_back(0x41);
        out.push_back(static_cast<unsigned char>(0x58+(reg&7)));
    }
    // This replaces the NOP before LEA R8,image / CMP [RAX],R9. All GPR/XMM
    // values survive the callback. The following native CMP owns flags, so
    // the canonical ADD/POP/RET epilogue may change outgoing arithmetic flags.
    // A refused growth leaves the original native full-table path in charge.
    out.push_back(0xc3);
    return {code.function(out,std::move(unwind)),out.size()};
}
inline uintptr_t tail(Code& code,uintptr_t target) {
    if(!target)throw std::runtime_error("Sound native call bridge lacks a callback");
    Bytes out;out.add({0xff,0x25,0,0,0,0});out.number(target);
    return code.function(out);
}
}
