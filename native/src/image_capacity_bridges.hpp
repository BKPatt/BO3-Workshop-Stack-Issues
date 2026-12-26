#pragma once
#include "image_capacity_storage.hpp"
#include "image_capacity_profile.hpp"
#include "native_bridge.hpp"
#include "weapon_patch_transaction.hpp"

namespace image_capacity {
inline void absolute(native_bridge::Bytes& out,unsigned reg,uintptr_t value) {
    out.add({static_cast<unsigned char>(0x48|(reg>>3)),static_cast<unsigned char>(0xb8+(reg&7))});out.number(value);
}
inline void regop(native_bridge::Bytes& out,unsigned opcode,unsigned destination,unsigned source) {
    out.add({static_cast<unsigned char>(0x48|((source>>3)<<2)|(destination>>3)),static_cast<unsigned char>(opcode),
        static_cast<unsigned char>(0xc0|((source&7)<<3)|(destination&7))});
}
inline void push(native_bridge::Bytes& out,unsigned reg) {if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x50+(reg&7)));}
inline void pop(native_bridge::Bytes& out,unsigned reg) {if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x58+(reg&7)));}
inline uintptr_t conversion(native_bridge::Code& code,const Storage& storage,const profile::Conversion& site) {
    native_bridge::Bytes out;push(out,site.scratch);const auto saved=static_cast<uint8_t>(out.size());
    std::vector<native_bridge::Code::Unwind> unwind{{saved,2}};
    if(site.kind==profile::Kind::to_pointer) {
        out.insert(out.end(),site.bytes.begin(),site.bytes.begin()+site.size);
        out.add({0x9c});unwind.push_back({static_cast<uint8_t>(out.size()),2});
        absolute(out,site.scratch,size_t{original_images}*header_size);
        regop(out,0x39,site.reg,site.scratch);out.add({0x72,0});const auto first=out.size()-1;
        absolute(out,site.scratch,size_t{maximum_images}*header_size);
        regop(out,0x39,site.reg,site.scratch);out.add({0x73,0});const auto second=out.size()-1;
        absolute(out,site.scratch,storage.extra()-storage.original()-size_t{original_images}*header_size);
        regop(out,0x01,site.reg,site.scratch);
        out[first]=static_cast<unsigned char>(out.size()-first-1);out[second]=static_cast<unsigned char>(out.size()-second-1);
        out.add({0x9d});pop(out,site.scratch);out.add({0xc3});
    } else {
        // Native IMUL reads its explicit source without modifying it. Normalize
        // a saved temporary so other uses of the actual pointer offset survive.
        push(out,0);unwind.push_back({static_cast<uint8_t>(out.size()),2});
        regop(out,0x89,site.scratch,site.reg);
        absolute(out,0,storage.extra()-storage.original());
        regop(out,0x39,site.scratch,0);out.add({0x72,0});const auto first=out.size()-1;
        absolute(out,0,storage.extra()-storage.original()+size_t{maximum_images-original_images}*header_size);
        regop(out,0x39,site.scratch,0);out.add({0x73,0});const auto second=out.size()-1;
        absolute(out,0,storage.extra()-storage.original()-size_t{original_images}*header_size);
        regop(out,0x29,site.scratch,0);
        out[first]=static_cast<unsigned char>(out.size()-first-1);out[second]=static_cast<unsigned char>(out.size()-second-1);
        out.add({0x48,0x8b,0x04,0x24}); // Original multiplication constant in RAX.
        out.add({static_cast<unsigned char>(0x48|(site.scratch>>3)),0xf7,
            static_cast<unsigned char>(0xe8|(site.scratch&7))});
        out.insert(out.end(),site.bytes.begin()+3,site.bytes.begin()+site.size);
        out.add({0x48,0x89,0x04,0x24}); // Epilogue pops retain the IMUL result/flags.
        pop(out,0);pop(out,site.scratch);out.add({0xc3});
    }
    return code.function(out,std::move(unwind));
}
inline uintptr_t advance(native_bridge::Code& code,const Storage& storage,unsigned reg,size_t field) {
    if(reg==11)throw std::runtime_error("Image iterator scratch aliases its input");
    native_bridge::Bytes out;push(out,11);
    out.add({static_cast<unsigned char>(0x48|(reg>>3)),0x81,static_cast<unsigned char>(0xc0+(reg&7))});out.number<uint32_t>(header_size);
    out.add({0x9c});
    absolute(out,11,storage.original()+size_t{original_images}*header_size+field);
    regop(out,0x39,reg,11);out.add({0x75,10});absolute(out,reg,storage.extra()+field);
    out.add({0x9d});pop(out,11);out.add({0xc3});return code.function(out,{{2,2},{10,2}});
}
inline uintptr_t mip_count(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;absolute(out,0,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x8b,0x00,0x8d,0x04,0x85,0,0,0,0,0xc3});return code.function(out);
}
inline uintptr_t membership(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;push(out,2);
    absolute(out,0,storage.original());out.add({0x48,0x39,0xc1,0x72,0});const auto first=out.size()-1;
    absolute(out,0,storage.original()+size_t{original_images}*header_size);out.add({0x48,0x39,0xc1,0x72,0});const auto second=out.size()-1;
    out[first]=static_cast<unsigned char>(out.size()-first-1);
    absolute(out,0,storage.extra());out.add({0x48,0x39,0xc1,0x72,0});const auto third=out.size()-1;
    absolute(out,2,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x8b,0x12,0x81,0xea});out.number<uint32_t>(original_images);
    out.add({0x48,0x69,0xd2});out.number<uint32_t>(header_size);
    out.add({0x48,0x01,0xd0,0x48,0x39,0xc1,0x73,0});const auto fourth=out.size()-1;
    out[second]=static_cast<unsigned char>(out.size()-second-1);
    out.add({0xb0,1});pop(out,2);out.add({0xc3});
    out[third]=static_cast<unsigned char>(out.size()-third-1);out[fourth]=static_cast<unsigned char>(out.size()-fourth-1);
    out.add({0x32,0xc0});pop(out,2);out.add({0xc3});return code.function(out,{{1,2}});
}
inline void relative(weapon_patch::Edit& edit,size_t offset,uintptr_t target,uintptr_t end) {
    const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(end);
    if(offset+4>edit.size || delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Image reader bridge outside relative reach");
    const auto value=static_cast<int32_t>(delta);memcpy(edit.replacement.data()+offset,&value,4);
}
// This header-only manifest is a tested part of the coordinated image patch;
// it must never be activated without the image table/shape edits.
struct HeaderReaders {
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    bool prepare(uintptr_t image,bool legacy,const Storage& storage) {
        if(!storage.original() || !edits.empty() || !code.prepare(image))return false;
        const auto add=[&](uint32_t rva,std::span<const unsigned char> original,uintptr_t target,bool jump=false) {
            weapon_patch::Edit edit{};edit.rva=rva;edit.size=static_cast<uint8_t>(original.size());
            std::copy(original.begin(),original.end(),edit.original.begin());edit.replacement.fill(0x90);
            edit.replacement[0]=jump?0xe9:0xe8;relative(edit,1,target,image+rva+5);edits.push_back(edit);
        };
        for(const auto& site:profile::conversions)add(legacy?site.legacy:site.current,
            {site.bytes.data(),site.size},conversion(code,storage,site));
        const std::array<unsigned char,7> step{0x49,0x81,0xc0,0x08,0x01,0x00,0x00};
        add(legacy?0x25d52bf:0x25d4bff,step,advance(code,storage,8,0xa0));
        const std::array<unsigned char,5> count{0xb8,0x00,0x00,0x03,0x00};
        add(0x13ec490,count,mip_count(code,storage));
        // The empty-image request/demand sites (0x1d009cc, 0x1cfa250,
        // 0x1cfd776) belong to empty_image_requests.hpp in this line; the
        // image guards still cover those complete routines.
        const std::array<unsigned char,7> member{0x48,0x8d,0x05,0xf9,0xcb,0x0b,0x06};
        add(0x13ec500,member,membership(code,storage),true);
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
