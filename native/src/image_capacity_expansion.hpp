#pragma once
#include "image_capacity_bridges.hpp"
#include "image_capacity_table_profile.hpp"
#include "paused_threads.hpp"
#include "xpak_image_contract.hpp"
#include <atomic>

namespace image_capacity {
struct SharedFrameRequirement {
    uint32_t entry,allocation,image_bitmap_offset,image_bitmap_bytes,cookie_offset;
};
inline constexpr SharedFrameRequirement shared_frame{0x1cfb0f0,0xa0b0,0x20c0,maximum_mips/8,0xa040};
struct State {
    Storage storage;
    HeaderReaders headers;
    native_bridge::Code table_code;
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    size_t code_ranges{};  // leading entries of ranges: guarded native routines
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    xpak_image_contract::Owner xpak_keys;

    bool require_xpak_keys(const xpak_image_contract::Owner& owner) {
        if(!image || active.load() || xpak_keys.image || owner.image!=image || owner.legacy!=legacy ||
            owner.key_count<maximum_mips)return false;
        if(std::any_of(transaction.owned.begin(),transaction.owned.end(),[](bool value){return value;}))return false;
        // Check every handoff before changing the prepared manifest.
        for(const auto at:xpak_image_contract::image_sites) {
            const auto found=std::find_if(edits.begin(),edits.end(),[&](const auto& e){return e.rva==at;});
            if(found==edits.end() || !owner.covers(*found))return false;
        }
        std::erase_if(edits,[](const auto& e){return std::find(xpak_image_contract::image_sites.begin(),
            xpak_image_contract::image_sites.end(),e.rva)!=xpak_image_contract::image_sites.end();});
        xpak_keys=owner;return weapon_patch::Transaction::valid(edits);
    }

    bool quiescent(native_compat::PausedThreads& threads) const {
        return image && threads.outside(ranges,true,nullptr,std::span(ranges.data(),code_ranges));
    }
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        const auto& guards=legacy?table_profile::guards_21201493:table_profile::guards_24784313;
        const auto& bytes=legacy?table_profile::guard_bytes_21201493:table_profile::guard_bytes_24784313;
        std::array<unsigned char,256> scratch{};
        for(const auto& guard:guards)for(size_t offset=0;offset<guard.size;offset+=scratch.size()) {
            const auto count=std::min(scratch.size(),guard.size-offset);
            if(!read(image+guard.rva+offset,scratch.data(),count) ||
               memcmp(scratch.data(),bytes.data()+guard.offset+offset,count)) {
                failed_guard=guard.rva;return false;
            }
        }
        return image && !edits.empty();
    }
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write,bool shared_frame_ready) {
        if(!shared_frame_ready || active.load() || (xpak_keys.image && !xpak_keys.ready(read)) ||
           !validate_guards(absolute) || !storage.capture(absolute) ||
           !transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    // Startup rollback runs while the same workers remain paused. Once a new
    // header has been published its native readers cannot be rolled back.
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(storage.capacity()!=original_images || !transaction.restore(edits,read,write))return false;
        active.store(false);return true;
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !storage.prepare(base) || !headers.prepare(base,old,storage) || !table_code.prepare(base))return false;
        image=base;legacy=old;edits=headers.edits;
        for(const auto& site:table_profile::sites) {
            weapon_patch::Edit edit{};edit.rva=old?site.legacy:site.current;edit.size=site.size;
            std::copy_n(site.bytes.begin(),site.size,edit.original.begin());edit.replacement=edit.original;
            if(site.kind==table_profile::Kind::ring) {
                native_bridge::Bytes bytes;
                bytes.add({static_cast<unsigned char>(0x48|((site.destination>>3)<<2)|(site.source>>3)),
                    0x69,static_cast<unsigned char>(0xc0|((site.destination&7)<<3)|(site.source&7))});
                bytes.number<uint32_t>(maximum_mips/8);
                if(site.base_load)absolute(bytes,0,storage.table(Table::mip_bits_5));
                else bytes.insert(bytes.end(),site.bytes.begin()+4,site.bytes.begin()+4+site.middle_size);
                bytes.add({0xc3});
                const auto bridge=table_code.function(bytes);
                edit.replacement.fill(0x90);edit.replacement[0]=0xe8;relative(edit,1,bridge,image+edit.rva+5);
            } else {
                int64_t value=site.target;
                if(site.kind==table_profile::Kind::address) {
                    uintptr_t target{};
                    if(site.end_relative) {
                        const auto& queue=layouts[static_cast<size_t>(Table::sort_b)];
                        target=storage.table(Table::sort_b)+queue.bytes+
                            static_cast<int64_t>(site.target)-(queue.rva+queue.original_bytes);
                    } else target=storage.remap(image+site.target);
                    auto anchor=storage.remap(image+site.anchor);
                    if(!anchor)anchor=image+site.anchor;
                    if(!target)return false;
                    value=(static_cast<int64_t>(target)-static_cast<int64_t>(anchor))/site.divisor;
                    if((static_cast<int64_t>(target)-static_cast<int64_t>(anchor))%site.divisor)return false;
                }
                if(value<INT32_MIN || value>INT32_MAX || site.offset+4>site.size)return false;
                const auto immediate=static_cast<int32_t>(value);
                memcpy(edit.replacement.data()+site.offset,&immediate,4);
            }
            edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(edits) || !table_code.seal())return false;
        const auto& guards=old?table_profile::guards_21201493:table_profile::guards_24784313;
        for(const auto& guard:guards)ranges.push_back({image+guard.rva,image+guard.rva+guard.size});
        code_ranges=ranges.size();
        for(const auto& layout:layouts)ranges.push_back({image+layout.rva,image+layout.rva+layout.original_bytes+1});
        return true;
    }
};
}
