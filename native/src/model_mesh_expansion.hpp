#pragma once
#include "model_mesh_bridges.hpp"
#include "model_mesh_loading.hpp"
#include "model_mesh_profile.hpp"
#include "weapon_patch_transaction.hpp"
#include "paused_threads.hpp"
#include <atomic>

namespace model_mesh_expansion {
struct State {
    native_bridge::Code code;
    model_mesh_storage::Models models;
    model_mesh_loading::Callbacks lod{};
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    std::atomic<bool> active{};
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    asset_capacity::Pool* native_pool{};
    std::array<native_compat::AddressRange,model_mesh_profile::consumer_ranges.size()+6> ranges{};
    bool add(const model_mesh_profile::Fragment& site,uintptr_t function,bool jump=false) {
        if(!function || site.size<5)return false;
        weapon_patch::Edit edit{site.rva,site.size,site.bytes,{}};
        std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));
        const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
        if(delta<INT32_MIN || delta>INT32_MAX)return false;
        const auto relative=static_cast<int32_t>(delta);
        edit.replacement[0]=jump?0xe9:0xe8;std::memcpy(edit.replacement.data()+1,&relative,4);
        edits.push_back(edit);return true;
    }
    bool replace(const model_mesh_profile::Fragment& site,unsigned at,uint32_t value) {
        if(at+4>site.size)return false;
        weapon_patch::Edit edit{site.rva,site.size,site.bytes,site.bytes};
        std::memcpy(edit.replacement.data()+at,&value,4);edits.push_back(edit);return true;
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base)return false;
        image=base;legacy=old;
        if(!models.prepare(image+model_mesh_storage::model_base_rva) || !code.prepare(image))return false;
        using namespace model_mesh_profile;
        using namespace model_mesh_bridges;
        for(const auto& item:conversions)
            if(!add(item.site,convert(code,item.reg,item.from_pointer,
                {item.site.bytes.data(),item.site.size},models).address))return false;
        for(const auto& item:metrics)
            if(!add(item.site,metric(code,item.column,item.xmm,item.write,models).address))return false;
        if(!add(clear_a,load_address(code,1,models.metric(0)).address) ||
            !add(clear_b,load_address(code,1,models.metric(1)).address) ||
            !replace(clear_size_a,2,model_mesh_storage::model_slots*4) ||
            !replace(clear_size_b,2,model_mesh_storage::model_slots*4))return false;
        const std::array<unsigned char,3> zero_xmm5{0x0f,0x57,0xed};
        if(!add(iteration_base,load_address(code,7,models.metric(0),zero_xmm5).address) ||
            !replace(iteration_metric_b,4,model_mesh_storage::model_slots*4) ||
            !add(iteration_bound,bound(code,models).address))return false;
        const uintptr_t shift=legacy?0x6c0:0;
        lod={reinterpret_cast<int(*)(void*)>(image+0x2261d40+shift),
            reinterpret_cast<void**>(image+0xae16038),
            reinterpret_cast<int(*)(int,void**,int)>(image+0x224f180+shift),
            reinterpret_cast<int8_t(*)(void*)>(image+0x22e0390+shift),
            reinterpret_cast<bool(*)(void*)>(image+0x22e0440+shift),
            reinterpret_cast<void(*)(void*,int)>(image+0x1d00450),models.capacity_address()};
        Bytes tail;absolute(tail,1,reinterpret_cast<uintptr_t>(&lod));
        absolute(tail,0,reinterpret_cast<uintptr_t>(&model_mesh_loading::refresh_lods));tail.add({0xff,0xe0});
        if(!add(lod_refresh,code.function(tail),true))return false;
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(edits.size()!=39 || !weapon_patch::Transaction::valid(edits) || !code.seal())return false;
        size_t range=0;
        for(const auto& consumer:consumer_ranges)ranges[range++]={image+consumer.begin,image+consumer.end};
        ranges[range++]={image+model_mesh_storage::metric_a_rva,
            image+model_mesh_storage::metric_a_rva+model_mesh_storage::original_models*4+1};
        ranges[range++]={image+model_mesh_storage::metric_b_rva,
            image+model_mesh_storage::metric_b_rva+model_mesh_storage::original_models*4+1};
        for(unsigned column=0;column<2;++column)
            ranges[range++]={models.metric(column),models.metric(column)+model_mesh_storage::model_slots*4+1};
        ranges[range++]={reinterpret_cast<uintptr_t>(code.data()),reinterpret_cast<uintptr_t>(code.data())+code.size()};
        DWORD64 function_image{};
        const auto* refresh=RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(&model_mesh_loading::refresh_lods),&function_image,nullptr);
        if(!refresh)return false;
        ranges[range++]={function_image+refresh->BeginAddress,function_image+refresh->EndAddress};
        return range==ranges.size();
    }
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        std::array<unsigned char,model_mesh_profile::current_lod_body.size()> actual{};
        for(const auto& guard:model_mesh_profile::guards) {
            const auto& expected=legacy?guard.legacy_bytes:guard.current_bytes;
            if(!read(guard.rva,actual.data(),guard.size) ||
                std::memcmp(actual.data(),expected.data(),guard.size)) {failed_guard=guard.rva;return false;}
        }
        const auto& expected=legacy?model_mesh_profile::legacy_lod_body:model_mesh_profile::current_lod_body;
        if(!read(0x1d03b40,actual.data(),expected.size()) ||
            std::memcmp(actual.data(),expected.data(),expected.size())) {failed_guard=0x1d03b40;return false;}
        return true;
    }
    // Call only with native database and renderer users quiescent. Do not free
    // this state or remove its conversions after extra headers become live.
    template<class Read,class Write> bool apply(asset_capacity::Pool& pool,Read& read,Write& write) {
        if(active.load() || !validate_guards(read) ||
            !models.activate(pool,reinterpret_cast<void*>(image+model_mesh_storage::metric_a_rva),
                reinterpret_cast<void*>(image+model_mesh_storage::metric_b_rva)))return false;
        native_pool=&pool;
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {return threads.outside(ranges,true);}
    // Startup rollback is valid only before publishing any extended header.
    // Caller retains the same paused/quiescent native users through this call.
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(native_pool && !models.can_restore(*native_pool))return false;
        if(!transaction.restore(edits,read,write))return false;
        if(native_pool)models.restore_metrics(reinterpret_cast<void*>(image+model_mesh_storage::metric_a_rva),
            reinterpret_cast<void*>(image+model_mesh_storage::metric_b_rva));
        active.store(false);return true;
    }
    bool grow(asset_capacity::Pool& pool) noexcept{return active.load() && models.grow(pool);}
};
}
