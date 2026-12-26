#pragma once
#include "native_bridge.hpp"
#include "sound_bank_profile.hpp"
#include "sound_bank_storage.hpp"
#include "weapon_patch_transaction.hpp"

namespace sound_bank_bridges {
using Code=native_bridge::Code;
using Bytes=native_bridge::Bytes;
struct Function {uintptr_t address;size_t size;uint8_t push_size;std::vector<size_t> epilogues;};
inline void absolute(Bytes& out,unsigned reg,uintptr_t value) {
    out.add({static_cast<unsigned char>(reg>=8?0x49:0x48),static_cast<unsigned char>(0xb8+(reg&7))});
    out.number(value);
}
inline Function forward(Code& code,const sound_bank_profile::ForwardSite& site,
    const sound_bank_storage::Storage& storage) {
    const unsigned scratch=site.index==11?0:11;
    if(site.pointer==scratch || site.index==scratch || site.pointer==4 || site.index==4 ||
        site.add_size>=site.size || site.field>=sound_bank_storage::record_size)
        throw std::runtime_error("Unreviewed sound iterator register or field");
    Bytes out;
    if(scratch>=8)out.push_back(0x41);
    out.push_back(static_cast<unsigned char>(0x50+(scratch&7)));
    const auto push_size=static_cast<uint8_t>(out.size());
    out.insert(out.end(),site.bytes.begin(),site.bytes.begin()+site.add_size);
    absolute(out,scratch,reinterpret_cast<uintptr_t>(storage.original())+
        sound_bank_storage::original_records*sound_bank_storage::record_size+site.field);
    out.add({static_cast<unsigned char>(0x48|(scratch>=8?4:0)|(site.pointer>=8?1:0)),
        0x39,static_cast<unsigned char>(0xc0|((scratch&7)<<3)|(site.pointer&7))});
    out.add({0x75,0});const auto not_boundary=out.size()-1;
    absolute(out,scratch,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    if(scratch>=8)out.push_back(0x41);
    out.add({0x83,static_cast<unsigned char>(0x38|(scratch&7)),32,0x76,0});
    const auto unexpanded=out.size()-1;
    absolute(out,site.pointer,reinterpret_cast<uintptr_t>(storage.extra())+site.field);
    const auto compare=out.size();
    if(compare-not_boundary-1>127 || compare-unexpanded-1>127)
        throw std::runtime_error("Sound iterator branch out of reach");
    out[not_boundary]=static_cast<unsigned char>(compare-not_boundary-1);
    out[unexpanded]=static_cast<unsigned char>(compare-unexpanded-1);
    absolute(out,scratch,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    if(site.index>=8 || scratch>=8)out.push_back(static_cast<unsigned char>(0x40|(site.index>=8?4:0)|(scratch>=8?1:0)));
    out.add({0x3b,static_cast<unsigned char>(((site.index&7)<<3)|(scratch&7))});
    if(scratch>=8)out.push_back(0x41);
    out.add({static_cast<unsigned char>(0x58+(scratch&7)),0xc3});
    return {code.function(out,{{push_size,2}}),out.size(),push_size,{out.size()-push_size-1}};
}
inline Function indexed(Code& code,const sound_bank_profile::IndexSite& site,
    const sound_bank_storage::Storage& storage) {
    if(site.reg==4 || site.reg==11)throw std::runtime_error("Unreviewed sound index register");
    Bytes out;out.add({0x41,0x53});
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x83,0x3b,32,0x76,0});const auto unexpanded=out.size()-1;
    out.add({static_cast<unsigned char>(site.reg>=8?0x49:0x48),0x83,
        static_cast<unsigned char>(0xf8|(site.reg&7)),32,0x72,0});const auto native_index=out.size()-1;
    // Decide which segment before IMUL. MOV/LEA/POP/RET after that instruction
    // retain its original defined overflow/carry flags, even on invalid inputs.
    out.insert(out.end(),site.bytes.begin(),site.bytes.end());
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.extra())-
        reinterpret_cast<uintptr_t>(storage.original())-
        sound_bank_storage::original_records*sound_bank_storage::record_size);
    out.add({static_cast<unsigned char>(0x4a|(site.reg>=8?5:0)),0x8d,
        static_cast<unsigned char>(0x04|((site.reg&7)<<3)),static_cast<unsigned char>(0x18|(site.reg&7))});
    const auto first_epilogue=out.size();out.add({0x41,0x5b,0xc3});
    const auto native=out.size();
    out[unexpanded]=static_cast<unsigned char>(native-unexpanded-1);
    out[native_index]=static_cast<unsigned char>(native-native_index-1);
    out.insert(out.end(),site.bytes.begin(),site.bytes.end());
    const auto second_epilogue=out.size();out.add({0x41,0x5b,0xc3});
    return {code.function(out,{{2,2}}),out.size(),2,{first_epilogue,second_epilogue}};
}

inline Function finish_r11(Code& code,Bytes& out) {
    const auto epilogue=out.size();out.add({0x41,0x5b,0xc3});
    return {code.function(out,{{2,2}}),out.size(),2,{epilogue}};
}
inline void short_target(Bytes& out,size_t displacement,size_t target) {
    if(target<displacement+1 || target-displacement-1>127)
        throw std::runtime_error("Sound iterator branch out of reach");
    out[displacement]=static_cast<unsigned char>(target-displacement-1);
}
inline Function countdown(Code& code,const sound_bank_profile::CountdownSite& site,
    const sound_bank_storage::Storage& storage) {
    if(site.pointer==4 || site.pointer==11 || site.counter==4 || site.counter==11 ||
        site.pointer==site.counter || site.field>=sound_bank_storage::record_size)
        throw std::runtime_error("Unreviewed sound countdown registers or field");
    Bytes out;out.add({0x41,0x53});
    // Translate before the original ADD/DEC so DEC retains ADD's carry flag.
    // Both the native boundary and VirtualAlloc reservation are valid user
    // addresses; this translation cannot introduce unsigned ADD overflow.
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.original())+
        (sound_bank_storage::original_records-1)*sound_bank_storage::record_size+site.field);
    out.add({static_cast<unsigned char>(0x4c|(site.pointer>=8?1:0)),0x39,
        static_cast<unsigned char>(0xd8|(site.pointer&7)),0x75,0});
    const auto not_boundary=out.size()-1;
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x83,0x3b,32,0x76,0});const auto unexpanded=out.size()-1;
    absolute(out,site.pointer,reinterpret_cast<uintptr_t>(storage.extra())+site.field-sound_bank_storage::record_size);
    short_target(out,not_boundary,out.size());short_target(out,unexpanded,out.size());
    out.insert(out.end(),site.bytes.begin(),site.bytes.begin()+site.size);
    return finish_r11(code,out);
}
inline Function counter_start(Code& code,bool progress,const sound_bank_storage::Storage& storage) {
    Bytes out;out.add({0x41,0x53});
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x8b,static_cast<unsigned char>(progress?0x13:0x3b)}); // EDX or EDI.
    if(progress)out.add({0x45,0x33,0xd2}); // Original XOR R10D,R10D.
    return finish_r11(code,out);
}
inline Function reverse_start(Code& code,const sound_bank_storage::Storage& storage) {
    Bytes out;out.add({0x41,0x53});
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x8b,0x2b,0x8d,0x6d,0xff}); // EBP=capacity-1, preserving flags.
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.last_address()));
    out.add({0x49,0x8b,0x1b}); // RBX=last committed logical record.
    return finish_r11(code,out);
}
inline Function reverse_step(Code& code,const sound_bank_storage::Storage& storage) {
    Bytes out;out.add({0x41,0x53,0xff,0xcd}); // Original DEC EBP.
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x83,0x3b,32,0x76,0});const auto unexpanded=out.size()-1;
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.extra()));
    out.add({0x4c,0x39,0xdb,0x75,0});const auto not_boundary=out.size()-1;
    absolute(out,3,reinterpret_cast<uintptr_t>(storage.original())+
        sound_bank_storage::original_records*sound_bank_storage::record_size);
    short_target(out,unexpanded,out.size());short_target(out,not_boundary,out.size());
    out.add({0x48,0x81,0xeb,0x78,0x12,0,0}); // Original SUB RBX,stride.
    // R14 is the native table base and EBP the native logical index. Compare
    // their virtual contiguous address, so JL keeps its native meaning even
    // if the extension reservation happens to be below the original table.
    out.add({0x4c,0x63,0xdd,0x4d,0x69,0xdb,0x78,0x12,0,0,
        0x4f,0x8d,0x1c,0x1e,0x4d,0x3b,0xde});
    return finish_r11(code,out);
}
inline Function refresh_bound(Code& code,const sound_bank_storage::Storage& storage) {
    Bytes out;out.add({0x41,0x53,0x48,0x63,0xfb}); // Original MOVSXD RDI,EBX.
    absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x3b,0x1b}); // CMP EBX,[capacity].
    return finish_r11(code,out);
}

// Only the forward-iteration component. Never apply these edits alone: the
// other sound readers, searches, sorting and local refresh arrays still need
// the same coordinated transaction before capacity can be published in BO3.
struct ForwardReaders {
    Code code;
    std::vector<weapon_patch::Edit> edits;
    std::vector<Function> functions;
    bool prepare(uintptr_t image,bool legacy,const sound_bank_storage::Storage& storage) {
        if(!storage.original() || !storage.extra() || !code.prepare(image))return false;
        for(const auto& site:sound_bank_profile::forward_sites) {
            const auto function=forward(code,site,storage);
            weapon_patch::Edit edit{legacy?site.legacy:site.current,site.size,site.bytes,{}};
            std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));
            const auto delta=static_cast<intptr_t>(function.address)-static_cast<intptr_t>(image+edit.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)return false;
            const auto relative=static_cast<int32_t>(delta);
            edit.replacement[0]=0xe8;std::memcpy(edit.replacement.data()+1,&relative,4);
            edits.push_back(edit);functions.push_back(function);
        }
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
