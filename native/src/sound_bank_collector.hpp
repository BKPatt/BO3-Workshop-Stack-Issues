#pragma once
#include "sound_bank_bridges.hpp"
#include "sound_bank_collector_profile.hpp"
#include "paused_threads.hpp"

namespace sound_bank_collector {
inline constexpr uint32_t pointers_rva=0x34bfa18,count_rva=0x34bfa58;
inline constexpr uint32_t original_pointer_count=8;
struct alignas(64) Cache {
    std::array<uintptr_t,sound_bank_storage::maximum_records> pointers{};
    uint32_t count{};
};

// Appended to the sound-bank owner's transaction. This component cannot
// activate or publish capacity independently. Native collection retains its
// original lock, filter, stable record order and position-selection routine.
struct Component {
    native_bridge::Code code;
    std::unique_ptr<Cache> cache;
    std::vector<weapon_patch::Edit> edits;
    std::array<native_compat::AddressRange,7> ranges{};
    const sound_bank_storage::Storage* banks{};
    uintptr_t image{};
    bool legacy{},captured{};
    uint32_t failed_guard{};

    uintptr_t count_reader(bool start) {
        native_bridge::Bytes bytes;bytes.add({0x41,0x53});
        sound_bank_bridges::absolute(bytes,11,start?reinterpret_cast<uintptr_t>(banks->capacity_address()):
            reinterpret_cast<uintptr_t>(&cache->count));
        bytes.add({0x41,0x8b,0x13}); // EDX, preserve flags and R11.
        if(start) {
            // Original MOV [RSP+28h],R9 follows the displaced LEA. The CALL's
            // return address and saved R11 move that slot to RSP+38h. Store
            // before POP so the bridge retains a recognized unwind epilogue.
            bytes.add({0x4c,0x89,0x4c,0x24,0x38});
        }
        bytes.add({0x41,0x5b,0xc3});return code.function(bytes,{{2,2}});
    }
    bool prepare(uintptr_t base,bool old,const sound_bank_storage::Storage& storage) {
        if(image || !base || reinterpret_cast<uintptr_t>(storage.original())!=base+0x18075ee0 ||
            storage.capacity()!=sound_bank_storage::original_records)return false;
        cache.reset(new(std::nothrow) Cache);
        if(!cache || !code.prepare(base))return false;
        banks=&storage;image=base;legacy=old;
        const auto pointer_cell=code.pointer(reinterpret_cast<uintptr_t>(cache->pointers.data()));
        const auto count_cell=code.pointer(reinterpret_cast<uintptr_t>(&cache->count));
        for(const auto& site:profile::sites) {
            weapon_patch::Edit edit{};edit.rva=old?site.legacy:site.current;edit.size=site.size;
            edit.original=old?site.old_bytes:site.bytes;edit.replacement=edit.original;
            uintptr_t target{};
            if(site.kind==profile::Kind::maximum) {
                constexpr uint32_t maximum=sound_bank_storage::maximum_records;
                std::memcpy(edit.replacement.data()+2,&maximum,4);
            } else if(site.kind==profile::Kind::count || site.kind==profile::Kind::start) {
                target=count_reader(site.kind==profile::Kind::start);
            } else if(site.kind==profile::Kind::step) {
                sound_bank_profile::CountdownSite countdown{};
                countdown.current=site.current;countdown.legacy=site.legacy;
                countdown.pointer=1;countdown.counter=2;countdown.field=0;
                countdown.add_size=7;countdown.size=site.size;countdown.bytes=edit.original;
                target=sound_bank_bridges::countdown(code,countdown,storage).address;
            } else {
                const auto cell=site.kind==profile::Kind::pointers?pointer_cell:count_cell;
                const auto delta=static_cast<intptr_t>(cell)-static_cast<intptr_t>(base+edit.rva+edit.size);
                if(delta<INT32_MIN || delta>INT32_MAX || edit.size!=7 || edit.original[1]!=0x8d)return false;
                const auto relative=static_cast<int32_t>(delta);
                edit.replacement[1]=0x8b; // Same destination, load owned pointer cell.
                std::memcpy(edit.replacement.data()+3,&relative,4);
            }
            if(target) {
                const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(base+edit.rva+5);
                if(delta<INT32_MIN || delta>INT32_MAX)return false;
                const auto relative=static_cast<int32_t>(delta);
                edit.replacement.fill(0x90);edit.replacement[0]=0xe8;
                std::memcpy(edit.replacement.data()+1,&relative,4);
            }
            edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(edits) || !code.seal())return false;
        size_t n=0;const uintptr_t shift=old?0x6c0:0;
        for(const auto& guard:profile::guards)ranges[n++]={base+guard.begin+shift,base+guard.end+shift};
        // Include retained original/owned cache pointers and one-past-end.
        ranges[n++]={base+pointers_rva,base+count_rva+sizeof(uint32_t)+1};
        ranges[n++]={reinterpret_cast<uintptr_t>(cache.get()),reinterpret_cast<uintptr_t>(cache.get())+sizeof(Cache)+1};
        ranges[n++]={reinterpret_cast<uintptr_t>(code.data()),reinterpret_cast<uintptr_t>(code.data())+code.size()};
        return n==ranges.size();
    }
    bool append_to(std::vector<weapon_patch::Edit>& owner) const {
        if(!image || !weapon_patch::Transaction::valid(edits) || !weapon_patch::Transaction::valid(owner))return false;
        auto combined=owner;combined.insert(combined.end(),edits.begin(),edits.end());
        std::sort(combined.begin(),combined.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(combined))return false;
        owner=std::move(combined);return true;
    }
    template<class Read> bool validate_guards(Read& read) {
        if(!image)return false;
        failed_guard=0;std::array<unsigned char,256> actual{};
        const auto& expected=legacy?profile::bytes_21201493:profile::bytes_24784313;
        const uintptr_t shift=legacy?0x6c0:0;
        for(const auto& guard:profile::guards)for(size_t offset=0;offset<guard.end-guard.begin;offset+=actual.size()) {
            const auto size=std::min(actual.size(),guard.end-guard.begin-offset);
            if(!read(image+guard.begin+shift+offset,actual.data(),size) ||
                std::memcmp(actual.data(),expected.data()+guard.offset+offset,size)) {
                failed_guard=guard.begin+static_cast<uint32_t>(shift);return false;
            }
        }
        return true;
    }
    // Refresh only while the same native users are quiescent. All six original
    // cache references are redirected together; original bytes stay intact for
    // raw ownership rollback, including when a later component fails startup.
    template<class Read> bool capture(Read& read) {
        captured=false;
        if(!image || !banks || banks->capacity()!=sound_bank_storage::original_records)return false;
        std::array<uintptr_t,original_pointer_count> original{};uint32_t count{};
        if(!read(image+pointers_rva,original.data(),sizeof(original)) ||
            !read(image+count_rva,&count,sizeof(count)) || count>original.size())return false;
        cache->pointers.fill(0);std::copy(original.begin(),original.end(),cache->pointers.begin());
        cache->count=count;captured=true;return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
};
}
