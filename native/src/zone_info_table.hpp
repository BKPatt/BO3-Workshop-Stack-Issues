#pragma once
#include "zone_info_profile.hpp"
#include "address_range.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

// BO3 keeps every loaded zone's info asset (type 0x37: the zone's dependency
// key/value list, including its "xpak_read" streaming packages) in one native
// table of 65 header pointers. The post-load routine adds the header that the
// asset database links, and the type's free callback removes the header of the
// entry being unloaded. When several loaded zones carry an info asset with the
// same name (every mod's core_mod / zm_mod), each load adds the same linked
// header again, while a displaced duplicate is later freed with its own header,
// which the table never held. Each such load leaks a slot. After enough stack
// changes the table is full, a newly loaded map's info is dropped, its XPAKs
// are never registered, and its streamed images (lighting probes, reflection
// probes, skies) stay empty: a black world.
//
// This component keeps the native table and its lookup unchanged and makes
// each linked header occupy at most one slot, held by a count of the loaded
// zones that resolve to it. The post-load routine only sees the zone's stream
// copy of the header, so a displaced duplicate is recognized when it is freed
// by its asset name: the database links exactly one header per name, and the
// header being freed still holds its name. The slot is cleared when the last
// holder is freed. Headers the component did not see added (loaded before
// activation are seeded; a header dropped by a full table) keep the native
// first-match removal.
namespace zone_info {
inline constexpr uint32_t table_rva=0x16d7b3e0,post_load_rva=0x1426150,free_call_rva=0x141f394,add_asset_rva=0x141f4e0;
inline constexpr size_t slots=65;
inline constexpr int asset_type=0x37;

// Zone-info headers begin with their name pointer.
inline std::string_view header_name(uintptr_t header) {
    if(!header)return {};
    const auto* name=*reinterpret_cast<const char* const*>(header);
    return name?std::string_view(name,strnlen_s(name,256)):std::string_view{};
}

// Bookkeeping over the native pointer table; callers serialize access.
class Ledger {
    std::map<uintptr_t,uint32_t> holders_; // linked header -> loaded zones resolving to it
    std::map<std::string,uintptr_t,std::less<>> linked_; // asset name -> linked header
    static uintptr_t* find(uintptr_t* table,uintptr_t header) {
        const auto found=std::find(table,table+slots,header);
        return found==table+slots?nullptr:found;
    }
    void forget(uintptr_t linked) {
        for(auto it=linked_.begin();it!=linked_.end();)it=it->second==linked?linked_.erase(it):std::next(it);
    }
public:
    enum class Added { inserted, shared, full };
    // Headers already present (loaded before activation) count once per slot.
    template<class Name> void seed(uintptr_t* table,Name&& name) {
        for(size_t i=0;i<slots;++i) {
            if(!table[i])continue;
            ++holders_[table[i]];
            if(const auto key=name(table[i]);!key.empty())linked_.insert_or_assign(std::string(key),table[i]);
        }
    }
    Added added(uintptr_t* table,uintptr_t linked,std::string_view name) {
        if(!linked)return Added::full;
        if(find(table,linked)) {
            auto& count=holders_[linked];
            if(!count)count=static_cast<uint32_t>(std::count(table,table+slots,linked));
            ++count;
            if(!name.empty())linked_.insert_or_assign(std::string(name),linked);
            return Added::shared;
        }
        auto* empty=find(table,0);
        if(!empty) {holders_.erase(linked);forget(linked);return Added::full;}
        *empty=linked;holders_[linked]=1;
        if(!name.empty())linked_.insert_or_assign(std::string(name),linked);
        return Added::inserted;
    }
    // Returns the number of slots cleared.
    size_t removed(uintptr_t* table,uintptr_t header,std::string_view name) {
        uintptr_t linked=header;
        if(!holders_.contains(header) && !name.empty()) {
            if(const auto same=linked_.find(name);same!=linked_.end())linked=same->second;
        }
        const auto held=holders_.find(linked);
        if(held==holders_.end()) {
            // Not seen added: the native removal of the first matching slot.
            if(auto* slot=find(table,header)){*slot=0;return 1;}
            return 0;
        }
        if(--held->second)return 0;
        holders_.erase(held);forget(linked);
        size_t cleared{};
        for(size_t i=0;i<slots;++i)if(table[i]==linked){table[i]=0;++cleared;}
        return cleared;
    }
    uint32_t holders(uintptr_t header) const {const auto found=holders_.find(header);return found==holders_.end()?0:found->second;}
    size_t names() const {return linked_.size();}
};

using AddAsset=void*(__fastcall*)(int,void*);
struct State;
inline std::atomic<State*> current{};

struct State {
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    std::array<native_compat::AddressRange,2> ranges{};
    // Native entry points; tests substitute their own.
    AddAsset add_asset{};
    uintptr_t* table{};
    std::mutex lock;
    Ledger ledger;
    std::atomic<uint64_t> shared{},full{};

    static void __fastcall post_load(void** slot) {
        auto* state=current.load(std::memory_order_acquire);
        void* const linked=state->add_asset(asset_type,*slot);
        *slot=linked;
        const auto header=reinterpret_cast<uintptr_t>(linked);
        std::lock_guard guard(state->lock);
        switch(state->ledger.added(state->table,header,header_name(header))) {
            case Ledger::Added::shared:state->shared.fetch_add(1,std::memory_order_relaxed);break;
            case Ledger::Added::full:state->full.fetch_add(1,std::memory_order_relaxed);break;
            default:break;
        }
    }
    static void __fastcall free_callback(void* header) {
        auto* state=current.load(std::memory_order_acquire);
        std::lock_guard guard(state->lock);
        const auto freed=reinterpret_cast<uintptr_t>(header);
        state->ledger.removed(state->table,freed,header_name(freed));
    }

    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
        std::array<unsigned char,64> scratch{};
        for(const auto& guard:guards) {
            if(guard.size>scratch.size() || !read(image+guard.rva,scratch.data(),guard.size) ||
               memcmp(scratch.data(),bytes.data()+guard.offset,guard.size)) {failed_guard=guard.rva;return false;}
        }
        return image && edits.size()==2;
    }
    // Activation seeds the ledger from the live table while engine threads are
    // paused, then installs both edits.
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write) {
        if(active.load() || !validate_guards(absolute))return false;
        {
            std::lock_guard guard(lock);
            ledger=Ledger{};ledger.seed(table,header_name);
        }
        current.store(this,std::memory_order_release);
        if(!transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(!transaction.restore(edits,read,write))return false;
        active.store(false);return true;
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base || !code.prepare(base))return false;
        image=base;legacy=old;
        add_asset=reinterpret_cast<AddAsset>(base+add_asset_rva);
        table=reinterpret_cast<uintptr_t*>(base+table_rva);
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        ranges[0]={base+guards[0].rva,base+guards[0].rva+guards[0].size};
        ranges[1]={base+guards[1].rva,base+guards[1].rva+guards[1].size};
        const auto jump=[&](void* target) {
            native_bridge::Bytes out;out.absolute(0,reinterpret_cast<uintptr_t>(target));out.add({0xff,0xe0});
            return code.function(out);
        };
        const auto relative=[&](uint32_t rva,uintptr_t target) {
            const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(base+rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Zone-info bridge outside relative reach");
            return static_cast<int32_t>(delta);
        };
        // post-load entry: push rbx; sub rsp,20h -> jmp bridge; nop
        weapon_patch::Edit entry{};entry.rva=post_load_rva;entry.size=6;
        std::copy_n((legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313).begin()+guards[0].offset,6,entry.original.begin());
        entry.replacement.fill(0x90);entry.replacement[0]=0xe9;
        const auto to_post=relative(post_load_rva,jump(reinterpret_cast<void*>(&State::post_load)));
        memcpy(entry.replacement.data()+1,&to_post,4);
        // free callback: call table_remove -> call bridge
        weapon_patch::Edit release{};release.rva=free_call_rva;release.size=5;
        std::copy_n((legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313).begin()+guards[1].offset+4,5,release.original.begin());
        release.replacement[0]=0xe8;
        const auto to_free=relative(free_call_rva,jump(reinterpret_cast<void*>(&State::free_callback)));
        memcpy(release.replacement.data()+1,&to_free,4);
        edits={release,entry}; // ascending addresses
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
