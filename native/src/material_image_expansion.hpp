#pragma once
#include "material_image_storage.hpp"
#include "material_image_profile.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <atomic>

namespace material_capacity {
inline void movabs(native_bridge::Bytes& out,unsigned reg,uintptr_t value) {
    out.add({static_cast<unsigned char>(0x48|(reg>>3)),static_cast<unsigned char>(0xb8+(reg&7))});out.number(value);
}
inline void relative(weapon_patch::Edit& edit,size_t offset,uintptr_t target,uintptr_t end) {
    const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(end);
    if(offset+4>edit.size || delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Material bridge outside relative reach");
    const auto value=static_cast<int32_t>(delta);memcpy(edit.replacement.data()+offset,&value,4);
}
inline uintptr_t offset_bridge(native_bridge::Code& code,const Storage& storage,unsigned reg,std::span<const unsigned char> native) {
    if(reg!=1 && reg!=10)throw std::runtime_error("Unknown native material pointer register");
    native_bridge::Bytes out;
    out.add({0x41,0x53}); // preserve volatile R11, which is a native base at one site
    movabs(out,11,reinterpret_cast<uintptr_t>(storage.extra()));
    out.add({static_cast<unsigned char>(reg==1?0x4c:0x4d),0x39,static_cast<unsigned char>(reg==1?0xd9:0xda),0x72,0});
    const auto first_jump=out.size()-1;
    movabs(out,11,reinterpret_cast<uintptr_t>(storage.extra())+size_t{maximum_slots-original_slots}*header_size);
    out.add({static_cast<unsigned char>(reg==1?0x4c:0x4d),0x39,static_cast<unsigned char>(reg==1?0xd9:0xda),0x73,0});
    const auto second_jump=out.size()-1;
    movabs(out,11,reinterpret_cast<uintptr_t>(storage.extra())-reinterpret_cast<uintptr_t>(storage.original())-
        size_t{original_slots}*header_size);
    out.add({static_cast<unsigned char>(reg==1?0x4c:0x4d),0x29,static_cast<unsigned char>(reg==1?0xd9:0xda)});
    out[first_jump]=static_cast<unsigned char>(out.size()-first_jump-1);
    out[second_jump]=static_cast<unsigned char>(out.size()-second_jump-1);
    out.add({0x4c,0x8b,0x1c,0x24});
    out.insert(out.end(),native.begin(),native.end());
    out.add({0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
inline uintptr_t reverse_bridge(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;out.add({0x9c}); // original LEA preserves flags
    movabs(out,0,reinterpret_cast<uintptr_t>(storage.original()));
    out.add({0x49,0x81,0xf9});out.number<uint32_t>(original_slots*header_size);
    out.add({0x72,10});
    movabs(out,0,reinterpret_cast<uintptr_t>(storage.extra())-size_t{original_slots}*header_size);
    out.add({0x9d,0xc3});return code.function(out,{{1,2}});
}
inline uintptr_t step_bridge(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;out.add({0x41,0x53});
    out.add({0x48,0x81,0xc7});out.number<uint32_t>(header_size); // original ADD RDI
    out.add({0x9c});
    movabs(out,11,reinterpret_cast<uintptr_t>(storage.original())+size_t{original_slots}*header_size);
    out.add({0x4c,0x39,0xdf,0x75,10});
    movabs(out,7,reinterpret_cast<uintptr_t>(storage.extra()));
    out.add({0x9d,0x41,0x5b,0xc3});return code.function(out,{{2,2},{10,2}});
}
inline uintptr_t count_bridge(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;out.add({0x41,0x53});movabs(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x41,0x8b,0x33,0x41,0x5b,0xc3});return code.function(out,{{2,2}});
}
inline uintptr_t bound_bridge(native_bridge::Code& code,const Storage& storage) {
    native_bridge::Bytes out;out.add({0x41,0x53});movabs(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
    out.add({0x45,0x8b,0x1b,0x41,0xff,0xcb,0x44,0x39,0xda,0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}
inline uintptr_t distance_bridge(native_bridge::Code& code,const Storage& storage,bool write) {
    native_bridge::Bytes out;out.add({0x41,0x53});movabs(out,11,reinterpret_cast<uintptr_t>(storage.distances()));
    out.add({0xf3,0x41,0x0f,static_cast<unsigned char>(write?0x11:0x10),0x0c,0x83,0x41,0x5b,0xc3});
    return code.function(out,{{2,2}});
}

// The renderer's sorted material list. Material_Sort collects every material
// into it (native limit 22,528 entries), sorts them and writes each one's list
// index into its draw-surface key (16 bits). Draw-surface consumers read the
// material back through that index. Above 22,528 materials the native list
// left the rest unsorted with stale indices, drawing surfaces with another
// material ("Vertex type ... doesn't have the information used by shader").
// The list moves to a 65,536-entry copy; fields after it stay where they are.
inline constexpr uint32_t sorted_slots=65536;

struct State {
    Storage storage;
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    std::unique_ptr<uintptr_t[]> sorted;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    std::array<native_compat::AddressRange,14> ranges{};
    bool quiescent(native_compat::PausedThreads& threads) const {
        return image && threads.outside(ranges,true);
    }
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        std::array<unsigned char,256> scratch{};
        const auto check=[&](const auto& guards,const auto& bytes) {
            for(const auto& guard:guards)for(size_t offset=0;offset<guard.size;offset+=scratch.size()) {
                const auto count=std::min(scratch.size(),guard.size-offset);
                if(!read(image+guard.rva+offset,scratch.data(),count) ||
                   memcmp(scratch.data(),bytes.data()+guard.offset+offset,count)) {failed_guard=guard.rva;return false;}
            }
            return true;
        };
        if(!(legacy?check(profile::guards_21201493,profile::guards_bytes_21201493):
                    check(profile::guards_24784313,profile::guards_bytes_24784313)) ||
           !(legacy?check(profile::sort_guards_21201493,profile::sort_guards_bytes_21201493):
                    check(profile::sort_guards_24784313,profile::sort_guards_bytes_24784313)))return false;
        return image && !edits.empty();
    }
    // Call under native quiescence after preparation. Refresh the live scratch
    // snapshot here, since renderer jobs may have changed it during preparation.
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write) {
        asset_capacity::Pool pool{};
        if(active.load() || !validate_guards(absolute) ||
           !absolute(image+0x93883f0+6*32,&pool,sizeof(pool)) || pool.original!=storage.original() ||
           pool.item_size!=header_size || pool.capacity!=original_slots || pool.singleton ||
           pool.allocated<0 || pool.allocated>pool.capacity ||
           !absolute(image+distance_rva,storage.distances(),size_t{original_slots}*4) ||
           // The current sort stays valid until the next one fills the new list.
           !absolute(image+profile::sorted_rva,sorted.get(),size_t{profile::sorted_original}*8))return false;
        memset(storage.distances()+original_slots,0x7f,size_t{maximum_slots-original_slots}*4);
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        // Once native headers beyond the original range exist, reverting their
        // readers would invalidate live pointers. Startup rollback precedes any
        // allocator activation; ordinary unload returns headers to the free list.
        if(storage.capacity()!=original_slots || !transaction.restore(edits,read,write))return false;
        // With at most the native count, the last sort fits the native list.
        if(!write(profile::sorted_rva,reinterpret_cast<const unsigned char*>(sorted.get()),size_t{profile::sorted_original}*8))return false;
        active.store(false);return true;
    }
    // Preparation does not mutate game code or publish header growth. The
    // integrator applies this whole manifest under native quiescence, then
    // routes type-6 allocation exhaustion to storage.grow().
    bool prepare(uintptr_t base,bool old,std::span<unsigned char> original,std::span<const uint32_t> distances) {
        if(image || reinterpret_cast<uintptr_t>(original.data())!=base+pool_rva)return false;
        sorted.reset(new(std::nothrow) uintptr_t[sorted_slots]{});
        if(!sorted || !storage.prepare(original,distances) || !code.prepare(base))return false;
        image=base;legacy=old;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        for(size_t i=0;i<guards.size();++i)ranges[i]={base+guards[i].rva,base+guards[i].rva+guards[i].size};
        const auto& sort_guards=legacy?profile::sort_guards_21201493:profile::sort_guards_24784313;
        static_assert(profile::guards_24784313.size()+profile::sort_guards_24784313.size()+1==std::tuple_size_v<decltype(ranges)>);
        for(size_t i=0;i<sort_guards.size();++i)
            ranges[guards.size()+i]={base+sort_guards[i].rva,base+sort_guards[i].rva+sort_guards[i].size};
        // Include the old array's one-past-end pointer: a worker can retain it
        // as an iteration boundary while its current pointer is elsewhere.
        ranges.back()={base+distance_rva,base+distance_rva+size_t{original_slots}*4+1};
        const auto distance_cell=code.pointer(reinterpret_cast<uintptr_t>(storage.distances()));
        const auto& sites=legacy?profile::sites_21201493:profile::sites_24784313;
        for(const auto& site:sites) {
            weapon_patch::Edit edit{};edit.rva=site.rva;edit.size=site.size;edit.original=site.bytes;
            edit.replacement.fill(0x90);
            uintptr_t target{};
            switch(site.kind) {
            case profile::Kind::offset:target=offset_bridge(code,storage,site.reg,{site.bytes.data(),site.size});break;
            case profile::Kind::reverse:target=reverse_bridge(code,storage);break;
            case profile::Kind::step:target=step_bridge(code,storage);break;
            case profile::Kind::count:target=count_bridge(code,storage);break;
            case profile::Kind::bound:target=bound_bridge(code,storage);break;
            case profile::Kind::read:target=distance_bridge(code,storage,false);break;
            case profile::Kind::write:target=distance_bridge(code,storage,true);break;
            case profile::Kind::distance:
                edit.replacement=site.bytes;edit.replacement[1]=0x8b;
                relative(edit,3,distance_cell,base+site.rva+site.size);break;
            case profile::Kind::reset:
                edit.replacement=site.bytes;
                {const uint32_t bytes=maximum_slots*4;memcpy(edit.replacement.data()+2,&bytes,4);}break;
            }
            if(target){edit.replacement[0]=0xe8;relative(edit,1,target,base+site.rva+5);}
            edits.push_back(edit);
        }
        // `lea reg,[sortedMaterials]` becomes `mov reg,[cell]`; the list limit
        // passed to the material collector becomes the new list's size.
        const auto sorted_cell=code.pointer(reinterpret_cast<uintptr_t>(sorted.get()));
        for(const auto& site:profile::sort_sites) {
            weapon_patch::Edit edit{};edit.rva=site.rva;edit.size=site.size;edit.original=site.bytes;
            edit.replacement=site.bytes;
            if(site.kind==profile::Kind::sorted) {
                edit.replacement[1]=0x8b;relative(edit,3,sorted_cell,base+site.rva+site.size);
            } else {
                const uint32_t limit=maximum_slots;memcpy(edit.replacement.data()+2,&limit,4);
            }
            edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
