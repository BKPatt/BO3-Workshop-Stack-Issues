#pragma once
#include "sound_bank_loading.hpp"

namespace sound_bank_expansion {
inline constexpr uint32_t records_rva=0x18075ee0,critical_rva=0x17dcc980;
struct Callbacks {uintptr_t ensure,sort,bind,error_jump,refresh;};
// One manifest for loading, iteration, sorting, refresh entry/accesses and
// error-jump cleanup. The runtime validates native state and quiescence before
// activation; sound-header growth is gated on this complete transaction.
struct State {
    native_bridge::Code code;
    sound_bank_storage::Storage storage;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    uintptr_t original_refresh{};
    template<size_t N> bool add(uint32_t current,uint32_t old,uint8_t size,
        const std::array<unsigned char,N>& bytes,uintptr_t function) {
        if(size<5 || size>15 || size>N || !function)return false;
        weapon_patch::Edit edit;edit.rva=legacy?old:current;edit.size=size;
        std::copy_n(bytes.begin(),size,edit.original.begin());
        std::fill_n(edit.replacement.begin(),size,static_cast<unsigned char>(0x90));
        const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
        if(delta<INT32_MIN || delta>INT32_MAX)return false;
        const auto relative=static_cast<int32_t>(delta);
        edit.replacement[0]=0xe8;std::memcpy(edit.replacement.data()+1,&relative,4);
        edits.push_back(edit);return true;
    }
    bool add(const sound_bank_profile::Fragment& site,uintptr_t function) {
        return add(site.current,site.legacy,site.size,legacy?site.legacy_bytes:site.current_bytes,function);
    }
    bool prepare(uintptr_t base,bool old,std::span<sound_bank_storage::Record> native,Callbacks callbacks) {
        if(image || !base || !callbacks.ensure || !callbacks.sort || !callbacks.bind || !callbacks.error_jump || !callbacks.refresh ||
            reinterpret_cast<uintptr_t>(native.data())!=base+records_rva)return false;
        image=base;legacy=old;
        if(!code.prepare(image) || !storage.prepare(native))return false;
        using namespace sound_bank_profile;
        for(const auto& site:forward_sites)
            if(!add(site.current,site.legacy,site.size,site.bytes,sound_bank_bridges::forward(code,site,storage).address))return false;
        for(const auto& site:index_sites)
            if(!add(site.current,site.legacy,static_cast<uint8_t>(site.bytes.size()),site.bytes,
                sound_bank_bridges::indexed(code,site,storage).address))return false;
        for(const auto& site:countdown_sites)
            if(!add(site.current,site.legacy,site.size,site.bytes,sound_bank_bridges::countdown(code,site,storage).address))return false;
        if(!add(countdown_start,sound_bank_bridges::counter_start(code,false,storage).address) ||
            !add(progress_start,sound_bank_bridges::counter_start(code,true,storage).address) ||
            !add(reverse_start,sound_bank_bridges::reverse_start(code,storage).address) ||
            !add(reverse_step,sound_bank_bridges::reverse_step(code,storage).address) ||
            !add(refresh_bound,sound_bank_bridges::refresh_bound(code,storage).address))return false;
        for(const auto& site:refresh_accesses)
            if(!add(site.current,site.legacy,site.size,site.bytes,
                sound_bank_refresh::access(code,static_cast<sound_bank_refresh::Access>(site.operation)).address))return false;
        if(!add(ensure_site,sound_bank_loading::allocator(code,callbacks.ensure,storage).address) ||
            !add(sort_site,sound_bank_loading::tail(code,callbacks.sort)) ||
            !add(bind_site,sound_bank_loading::tail(code,callbacks.bind)) ||
            !add(error_jump_site,sound_bank_loading::tail(code,callbacks.error_jump)))return false;
        // The entry and its dependent interior edits are one transaction. Its
        // six displaced bytes have no RIP-relative operands. Retain the native
        // entry RSP in RAX and both pushes before returning to native code.
        const auto& refresh_body=legacy?legacy_refresh_body:current_refresh_body;
        native_bridge::Bytes trampoline;
        trampoline.insert(trampoline.end(),refresh_body.begin(),refresh_body.begin()+6);
        // R11 is volatile and has no input use in the guarded native body.
        // A register jump also avoids Windows mistaking an indirect RIP jump
        // for a completed epilogue while these native pushes remain live.
        trampoline.add({0x49,0xbb});
        trampoline.number(image+(legacy?legacy_refresh:current_refresh)+6);
        trampoline.add({0x41,0xff,0xe3});
        original_refresh=code.function(trampoline,{{4,0x70},{6,0xc0}});
        if(!add(current_refresh,legacy_refresh,6,refresh_body,sound_bank_loading::tail(code,callbacks.refresh)))return false;
        edits.back().replacement[0]=0xe9;
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    template<class Read> bool validate_guards(Read& read) {
        using namespace sound_bank_profile;
        failed_guard=0;
        const auto verify=[&](uint32_t current,uint32_t old,const auto& current_bytes,const auto& legacy_bytes) {
            std::array<unsigned char,current_add_bank_body.size()> actual{};
            const auto at=legacy?old:current;
            const auto& expected=legacy?legacy_bytes:current_bytes;
            if(expected.size()>actual.size() || !read(image+at,actual.data(),expected.size()) ||
                std::memcmp(actual.data(),expected.data(),expected.size())) {failed_guard=at;return false;}
            return true;
        };
        return verify(current_add_bank,legacy_add_bank,current_add_bank_body,legacy_add_bank_body) &&
            verify(current_update_banks,legacy_update_banks,current_update_banks_body,legacy_update_banks_body) &&
            verify(current_refresh,legacy_refresh,current_refresh_body,legacy_refresh_body) &&
            verify(current_comparator,legacy_comparator,comparator_bytes,comparator_bytes) &&
            verify(current_error_tail,legacy_error_tail,current_error_tail_body,legacy_error_tail_body) &&
            verify(current_long_jump,legacy_long_jump,current_long_jump_body,legacy_long_jump_body);
    }
};
}
