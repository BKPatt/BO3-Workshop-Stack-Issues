#pragma once
#include "native_bridge.hpp"
#include "model_mesh_storage.hpp"

namespace model_mesh_bridges {
using Bytes=native_bridge::Bytes;
using Code=native_bridge::Code;
struct Function {uintptr_t address;size_t size;uint8_t push_size;};
inline void absolute(Bytes& out,unsigned reg,uintptr_t value) {
    out.add({static_cast<unsigned char>(reg>=8?0x49:0x48),static_cast<unsigned char>(0xb8+(reg&7))});
    out.number(value);
}
inline void cmp(Bytes& out,unsigned left,unsigned right) {
    out.add({static_cast<unsigned char>(0x48|(left>=8?1:0)|(right>=8?4:0)),0x39,
        static_cast<unsigned char>(0xc0|((right&7)<<3)|(left&7))});
}
inline void lea_sum(Bytes& out,unsigned destination,unsigned right) {
    // Indexed forms use R10/R11 as the index; no RSP/R12 index ambiguity.
    out.add({static_cast<unsigned char>(0x48|(destination>=8?5:0)|(right>=8?2:0)),0x8d,
        static_cast<unsigned char>(0x84|((destination&7)<<3)),
        static_cast<unsigned char>(((right&7)<<3)|(destination&7))});
    out.number<int32_t>(0);
}
inline void target(Bytes& out,size_t at,size_t end) {
    if(end-at-1>127)throw std::runtime_error("Model bridge branch is out of reach");
    out[at]=static_cast<unsigned char>(end-at-1);
}
inline Function convert(Code& code,unsigned reg,bool from_pointer,std::span<const unsigned char> original,
    const model_mesh_storage::Models& storage) {
    if(reg==4 || reg>=16 || original.empty())throw std::runtime_error("Unreviewed model conversion register");
    const unsigned scratch=reg==11?10:11;
    Bytes out;out.add({0x41,static_cast<unsigned char>(0x50+(scratch&7))});
    const auto begin=from_pointer?storage.extra():model_mesh_storage::original_models;
    const auto end=from_pointer?storage.extra()+
        (model_mesh_storage::model_slots-model_mesh_storage::original_models)*model_mesh_storage::model_stride:
        model_mesh_storage::model_slots;
    absolute(out,scratch,begin);cmp(out,reg,scratch);out.add({0x72,0});const auto lower=out.size()-1;
    absolute(out,scratch,end);cmp(out,reg,scratch);out.add({0x73,0});const auto upper=out.size()-1;
    const auto bias=storage.extra()-storage.original()-
        model_mesh_storage::original_models*model_mesh_storage::model_stride;
    if(from_pointer) {absolute(out,scratch,uintptr_t{0}-bias);lea_sum(out,reg,scratch);}
    // Classify before executing the native arithmetic. MOV/LEA/POP after IMUL
    // preserve its defined carry/overflow flags; SUB sees the virtual address.
    out.insert(out.end(),original.begin(),original.end());
    if(!from_pointer) {absolute(out,scratch,bias);lea_sum(out,reg,scratch);}
    out.add({0x41,static_cast<unsigned char>(0x58+(scratch&7)),0xc3});
    target(out,lower,out.size());target(out,upper,out.size());
    out.insert(out.end(),original.begin(),original.end());
    out.add({0x41,static_cast<unsigned char>(0x58+(scratch&7)),0xc3});
    return {code.function(out,{{2,2}}),out.size(),2};
}
inline Function metric(Code& code,unsigned column,unsigned xmm,bool write,
    const model_mesh_storage::Models& storage) {
    if(column>=2 || xmm>=8)throw std::runtime_error("Unreviewed model metric access");
    Bytes out;out.add({0x41,0x53});absolute(out,11,storage.metric(column));
    // Original sites all use RAX as the index and RCX as the image base.
    out.add({0xf3,0x41,0x0f,static_cast<unsigned char>(write?0x11:0x10),
        static_cast<unsigned char>(0x04|(xmm<<3)),0x83});
    out.add({0x41,0x5b,0xc3});
    return {code.function(out,{{2,2}}),out.size(),2};
}
inline Function load_address(Code& code,unsigned reg,uintptr_t value,
    std::span<const unsigned char> suffix={}) {
    Bytes out;absolute(out,reg,value);out.insert(out.end(),suffix.begin(),suffix.end());out.push_back(0xc3);
    return {code.function(out),out.size(),0};
}
inline Function bound(Code& code,const model_mesh_storage::Models& storage) {
    Bytes out;out.add({0x41,0x53});absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x3b,0x1b,0x41,0x5b,0xc3}); // CMP EBX,[R11].
    return {code.function(out,{{2,2}}),out.size(),2};
}
}
