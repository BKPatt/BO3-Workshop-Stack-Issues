#pragma once
#include "model_mesh_bridges.hpp"
#include "model_mesh_mesh_storage.hpp"
#include "model_mesh_mesh_profile.hpp"
#include "weapon_patch_transaction.hpp"
#include "paused_threads.hpp"
#include <atomic>

namespace model_mesh_mesh_expansion {
using namespace model_mesh_mesh_storage;
// The native routine contains both components' local bitmaps. Its final frame
// is one coordinated layout; activation requires the prepared image peer.
struct SharedFrame {
    uint32_t entry,allocation,mesh_bitmap_offset,mesh_bitmap_bytes,image_bitmap_offset,image_bitmap_bytes,cookie_offset;
};
inline constexpr SharedFrame shared_frame{0x1cfb0f0,0xa0b0,0xc0,0x2000,0x20c0,0x7f80,0xa040};
struct State {
    Storage storage;
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    std::array<native_compat::AddressRange,model_mesh_mesh_profile::ranges.size()+table_count*2+1> ranges{};
    std::atomic<bool> active{};
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    asset_capacity::Pool* native_pool{};
    uintptr_t conversion(const model_mesh_mesh_profile::Conversion& item,std::span<const unsigned char> original) {
        using namespace model_mesh_bridges;
        const auto reg=item.reg;const unsigned scratch=reg==11?10:11;
        Bytes out;out.add({0x41,static_cast<unsigned char>(0x50+(scratch&7))});
        const auto begin=item.pointer?storage.extra():original_slots;
        const auto end=item.pointer?storage.extra()+(slots-original_slots)*stride:slots;
        absolute(out,scratch,begin);cmp(out,reg,scratch);out.add({0x72,0});const auto lower=out.size()-1;
        absolute(out,scratch,end);cmp(out,reg,scratch);out.add({0x73,0});const auto upper=out.size()-1;
        const uintptr_t bias=storage.extra()-storage.original()-original_slots*stride;
        const auto suffix=original.subspan(item.first_size);
        const bool suffix_add=!item.pointer && suffix.size()==3 && suffix[1]==0x03;
        const auto native=[&](bool extended) {
            if(extended && item.pointer) {absolute(out,scratch,uintptr_t{0}-bias);lea_sum(out,reg,scratch);}
            if(item.rva==0x25d5268) {
                // This LEA and IMUL form one call-sized native span. The
                // following native jump still adds RAX to the biased offset.
                absolute(out,0,storage.original()+72);
                out.insert(out.end(),original.begin()+7,original.begin()+item.first_size);
            } else out.insert(out.end(),original.begin(),original.begin()+item.first_size);
            if(extended && !item.pointer && !suffix_add) {absolute(out,scratch,bias);lea_sum(out,reg,scratch);}
            if(item.rva==0x1cf892d)absolute(out,1,storage.table(2));
            else out.insert(out.end(),suffix.begin(),suffix.end());
            if(extended && !item.pointer && suffix_add) {absolute(out,scratch,bias);lea_sum(out,reg,scratch);}
            out.add({0x41,static_cast<unsigned char>(0x58+(scratch&7)),0xc3});
        };
        native(true);target(out,lower,out.size());target(out,upper,out.size());native(false);
        return code.function(out,{{2,2}});
    }
    uintptr_t reindex_step() {
        using namespace model_mesh_bridges;
        Bytes out;out.add({0x41,0x53,0x48,0x83,0xc3,0x78}); // PUSH R11; ADD RBX,120.
        absolute(out,11,storage.original()+original_slots*stride+96);
        cmp(out,3,11);out.add({0x75,0});const auto not_boundary=out.size()-1;
        absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
        out.add({0x41,0x81,0x3b});out.number(original_slots);
        out.add({0x76,0});const auto not_grown=out.size()-1;
        absolute(out,3,storage.extra()+96);
        target(out,not_boundary,out.size());target(out,not_grown,out.size());
        absolute(out,11,reinterpret_cast<uintptr_t>(storage.capacity_address()));
        out.add({0x41,0x3b,0x3b,0x41,0x5b,0xc3}); // CMP EDI,[R11]; POP R11; RET.
        return code.function(out,{{2,2}});
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base)return false;
        image=base;legacy=old;
        if(!storage.prepare(image) || !code.prepare(image))return false;
        using namespace model_mesh_mesh_profile;
        for(const auto& item:model_mesh_mesh_profile::edits) {
            weapon_patch::Edit edit{legacy?item.old_rva:item.rva,item.size,legacy?item.old_bytes:item.bytes,{}};
            edit.replacement=edit.original;
            if(item.kind==Kind::conversion || item.kind==Kind::queue_transition || item.kind==Kind::reindex_step) {
                uintptr_t function{};
                if(item.kind==Kind::conversion) {
                    const auto conversion_item=std::find_if(conversions.begin(),conversions.end(),[&](const auto& value){return value.rva==item.rva;});
                    if(conversion_item==conversions.end())return false;
                    function=conversion(*conversion_item,{edit.original.data(),edit.size});
                } else if(item.kind==Kind::reindex_step) {
                    function=reindex_step();
                } else {
                    native_bridge::Bytes bytes;model_mesh_bridges::absolute(bytes,7,storage.table(17));
                    bytes.insert(bytes.end(),edit.original.begin(),edit.original.begin()+edit.size);bytes.push_back(0xc3);
                    function=code.function(bytes);
                }
                const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
                if(delta<INT32_MIN || delta>INT32_MAX)return false;
                const auto relative=static_cast<int32_t>(delta);
                std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));
                edit.replacement[0]=0xe8;std::memcpy(edit.replacement.data()+1,&relative,4);
            } else {
                int64_t value=item.value;
                if(item.kind!=Kind::literal) {
                    value=static_cast<int64_t>(storage.table(item.table)+item.table_offset)-static_cast<int64_t>(image);
                    if(item.kind==Kind::table_rip)value-=edit.rva+edit.size;
                    else if(item.kind==Kind::table_stream)value-=stream_rva;
                }
                if(value<INT32_MIN || value>INT32_MAX || item.offset+4>edit.size)return false;
                const auto value32=static_cast<int32_t>(value);std::memcpy(edit.replacement.data()+item.offset,&value32,4);
            }
            edits.push_back(edit);
        }
        for(const auto& item:unwind)if(item.old==legacy) {
            weapon_patch::Edit edit{};edit.rva=item.rva;edit.size=item.size;
            std::copy_n(item.bytes.begin(),item.size,edit.original.begin());
            std::copy_n(item.replacement.begin(),item.size,edit.replacement.begin());edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(edits) || !code.seal())return false;
        size_t n=0;
        for(const auto& range:model_mesh_mesh_profile::ranges) {
            const auto shift=legacy && range.begin>=0x2200000?0x6c0:0;
            ranges[n++]={image+range.begin+shift,image+range.end+shift};
        }
        for(unsigned bank=0;bank<table_count;++bank) {
            ranges[n++]={image+Storage::original_rva(bank),image+Storage::original_rva(bank)+Storage::original_bytes(bank)+1};
            ranges[n++]={storage.table(bank),storage.table(bank)+Storage::bytes(bank)+1};
        }
        ranges[n++]={reinterpret_cast<uintptr_t>(code.data()),reinterpret_cast<uintptr_t>(code.data())+code.size()};
        return n==ranges.size();
    }
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;std::array<unsigned char,64> actual{};
        for(const auto& guard:model_mesh_mesh_profile::guards) {
            const auto rva=legacy?guard.old_rva:guard.rva;
            const auto& expected=legacy?guard.old_bytes:guard.bytes;
            if(!read(rva,actual.data(),guard.size) || std::memcmp(actual.data(),expected.data(),guard.size)) {
                failed_guard=rva;return false;
            }
        }
        return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {
        // The leading profile ranges are native routines; tables and owned
        // stubs follow.
        return threads.outside(ranges,true,nullptr,std::span(ranges.data(),model_mesh_mesh_profile::ranges.size()));
    }
    // All callback addresses are RVAs. Keep native users paused/quiescent from
    // the snapshots through owned writes, including the native unwind metadata.
    template<class Read,class Write> bool apply(asset_capacity::Pool& pool,Read& read,Write& write,bool shared_image_frame_ready) {
        if(!shared_image_frame_ready || active.load() || !validate_guards(read) || !storage.activate(pool))return false;
        native_pool=&pool;
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(native_pool && !storage.can_restore(*native_pool))return false;
        if(!transaction.restore(edits,read,write))return false;
        if(native_pool)storage.restore_tables();active.store(false);return true;
    }
    bool grow(asset_capacity::Pool& pool) noexcept{return active.load() && storage.grow(pool);}
};
}

