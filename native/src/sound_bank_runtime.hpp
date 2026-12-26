#pragma once
#include "sound_bank_expansion.hpp"
#include "paused_threads.hpp"
#include "sound_bank_quiescence.hpp"
#include "sound_bank_collector.hpp"
#include "asset_capacity.hpp"
#include <atomic>
#include <cstring>

namespace sound_bank_runtime {
using Sort=void(*)(void*,size_t,size_t,sound_bank_storage::Storage::Compare);
using Jump=void(*)(void*,int);
using Error=void(*)(const char*);
struct Runtime;
inline Runtime* runtime{};
// Same-named banks from different Workshop providers coexist under distinct
// DB names. Their native sort keys are equal, and CRT qsort leaves equal keys
// in arbitrary order, while alias lookup returns the first loaded record. For
// equal native keys only, order banks by Workshop Stack priority so the
// higher-priority provider's alias wins. Unranked banks keep native ties.
using Rank=size_t(*)(uintptr_t header);
inline constexpr size_t unranked=SIZE_MAX;
inline std::atomic<Rank> tie_rank{};
inline sound_bank_storage::Storage::Compare native_compare{};
inline int ranked_compare(const void* first,const void* second) {
    const int result=native_compare(first,second);
    const auto rank=tie_rank.load(std::memory_order_acquire);
    if(result || !rank)return result;
    uintptr_t left{},right{};
    std::memcpy(&left,first,sizeof(left));std::memcpy(&right,second,sizeof(right));
    if(!left || !right)return result;
    const auto a=rank(left),b=rank(right);
    if(a==unranked || b==unranked)return result;
    return a<b?-1:(a>b?1:0);
}

struct Runtime {
    sound_bank_expansion::State state;
    sound_bank_collector::Component collector;
    sound_bank_refresh::NativeRefresh original_refresh{};
    Sort original_sort{};
    Jump original_jump{};
    Error error{};
    std::atomic<bool> active{};

    static void ensure(sound_bank_storage::Storage* storage,uint32_t patch) noexcept {
        // The guarded caller already owns BO3's sound lock. A refused growth
        // leaves its existing full-table error path and native state intact.
        if(storage)storage->ensure_slots(patch?2u:1u);
    }
    static void sort(void* records,size_t count,size_t size,sound_bank_storage::Storage::Compare compare) {
        auto& owner=*runtime;
        const auto expected=owner.state.image+(owner.state.legacy?
            sound_bank_profile::legacy_comparator:sound_bank_profile::current_comparator);
        if(records!=owner.state.storage.original() || count!=sound_bank_storage::original_records ||
            size!=sound_bank_storage::record_size || reinterpret_cast<uintptr_t>(compare)!=expected ||
            !(native_compare=compare,owner.state.storage.sort(ranked_compare,owner.original_sort))) {
            owner.error("The sound loading table could not be sorted. Restart BO3 before retrying.");
        }
    }
    static void* bind(void* tail,int value,size_t size) {
        if(auto* result=sound_bank_refresh::bind(tail,value,size))return result;
        runtime->error("The sound refresh state could not be prepared. Restart BO3 before retrying.");
        return nullptr;
    }
    static void refresh(const char* zone) {
        auto& owner=*runtime;
        if(!owner.active.load(std::memory_order_acquire)) {
            owner.original_refresh(zone);
            return;
        }
        if(!sound_bank_refresh::invoke(owner.state.storage,owner.original_refresh,zone))
            owner.error("There is not enough memory to refresh the loaded sounds. Load fewer mods.");
    }
    static void error_jump(void* buffer,int result) {
        uintptr_t destination{};
        // This layout and the native jump body are part of the full profile
        // guards. Preserve all saved registers and the native recovery target.
        std::memcpy(&destination,static_cast<unsigned char*>(buffer)+0x10,sizeof(destination));
        sound_bank_refresh::discard_to(destination);
        runtime->original_jump(buffer,result);
    }
    bool prepare(uintptr_t image,bool legacy,Error report) {
        if(runtime || !report)return false;
        const auto shift=legacy?0x6c0u:0u;
        original_sort=reinterpret_cast<Sort>(image+sound_bank_profile::current_sort+shift);
        original_jump=reinterpret_cast<Jump>(image+sound_bank_profile::current_long_jump+shift);
        error=report;
        if(!state.prepare(image,legacy,{reinterpret_cast<sound_bank_storage::Record*>(
            image+sound_bank_expansion::records_rva),sound_bank_storage::original_records},
            {reinterpret_cast<uintptr_t>(&ensure),reinterpret_cast<uintptr_t>(&sort),
             reinterpret_cast<uintptr_t>(&bind),reinterpret_cast<uintptr_t>(&error_jump),
             reinterpret_cast<uintptr_t>(&refresh)}))return false;
        if(!collector.prepare(image,legacy,state.storage) || !collector.append_to(state.edits))return false;
        original_refresh=reinterpret_cast<sound_bank_refresh::NativeRefresh>(state.original_refresh);
        runtime=this;
        return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {
        return state.image && threads.outside(sound_bank_quiescence::ranges(state.image,state.legacy),true) &&
            collector.quiescent(threads);
    }
    template<class Read> bool validate_native(Read& read) {
        asset_capacity::Pool pool{};
        std::array<uint32_t,2> globals{};
        if(!read(state.image+0x93883f0+10*sizeof(pool),&pool,sizeof(pool)) ||
            !read(state.image+0x18061e80,globals.data(),sizeof(globals)))return false;
        const auto first=state.image+0x8109100;
        const auto free=reinterpret_cast<uintptr_t>(pool.free_head);
        return reinterpret_cast<uintptr_t>(pool.original)==first && pool.item_size==139440 &&
            pool.capacity==32 && !pool.singleton && pool.allocated>=0 && pool.allocated<=32 &&
            (!free || (free>=first && free-first<32ull*139440 && (free-first)%139440==0)) &&
            globals[0]==0x12233445 && globals[1]<=32 && state.validate_guards(read) &&
            collector.validate_guards(read) && collector.capture(read);
    }
};
}
