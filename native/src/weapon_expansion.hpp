#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include "weapon_encoding.hpp"
#include "native_bridge.hpp"
#include "far_access.hpp"
#include "weapon_expansion_sites.hpp"
#include "weapon_patch_transaction.hpp"
#include "weapon_auxiliary.hpp"

// Expanded weapon registry: 65,534 usable weapons (16-bit packed index)
// instead of 511. The tables live in ordinary far memory; every native
// instruction that addressed them through a 32-bit displacement becomes a
// call to a small near stub (far_access). Only the stubs need memory within
// 2 GB of the image, so the expansion also works where the game's own heap
// fills that area (Wine/Proton). If anything cannot be prepared, the caller
// keeps native capacity and the 511-weapon guard.
namespace weapon_expansion {
inline constexpr unsigned slots=weapon_encoding::Expanded::slots;
inline constexpr unsigned undefined=slots-1;
inline constexpr size_t bank_stride=0x45fe00;
inline constexpr size_t table_stride=slots*sizeof(void*);
inline constexpr size_t flags_offset=4*table_stride;
inline constexpr size_t render_offset=(flags_offset+bank_stride+slots*sizeof(unsigned)+0xfff)&~size_t{0xfff};
inline constexpr size_t render_size=slots*0x38;
inline constexpr size_t auxiliary_offset=render_offset+2*render_size;
inline constexpr size_t storage_size=auxiliary_offset+weapon_auxiliary::storage_size;
static_assert(flags_offset+bank_stride+slots*4<=render_offset);

// Storage survives the DLL's entire process lifetime. The original hunk-owned
// client caches are retained until the engine frees them through its own API.
struct State {
    // The 9 MSG_* fixed_sites instructions that control on-wire weapon index
    // bit width (6 bit-count immediates plus 3 writer 9-bit/16-bit masks).
    static constexpr std::array<uint32_t,9> wire_current_rvas{
        0x20fd770,0x20feee2,0x20feeeb,0x21053f9,0x21065e9,0x2127360,0x2127369,0x2128b62,0x2128b68};
    static constexpr uint32_t wire_legacy_shift=0x6c0;

    native_bridge::Code code;
    unsigned char* storage{};
    unsigned char* near_tables{};
    // The following two globals are separate hunk allocations, not clients.
    std::array<void*,2> original_render{};
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    weapon_auxiliary::State auxiliary;
    std::array<size_t,9> wire_edits{};
    bool wire_prepared{},wire_expanded{true};
    bool active{},captured{};
    const char* failure{};
    uint32_t failed_rva{};

    State()=default;
    State(const State&)=delete;
    State& operator=(const State&)=delete;
    ~State() {
        if(active || auxiliary.storage_published)return;
        const auto release=[](unsigned char*& block) noexcept {
            if(!block)return;
            MEMORY_BASIC_INFORMATION info{};
            if(VirtualQuery(block,&info,sizeof(info)) && info.State!=MEM_FREE && info.AllocationBase==block)
                VirtualFree(block,0,MEM_RELEASE);
            block=nullptr;
        };
        release(near_tables);
        release(storage);
    }

    unsigned char* tables() const {return near_tables?near_tables:storage;}
    void* render(unsigned client) const {return storage+render_offset+client*render_size;}
    unsigned* flags(unsigned bank) const {return reinterpret_cast<unsigned*>(storage+flags_offset+bank*bank_stride);}

    bool is_wire_edit(size_t index) const {
        return wire_prepared && std::find(wire_edits.begin(),wire_edits.end(),index)!=wire_edits.end();
    }
    std::array<native_compat::AddressRange,6> wire_quiescence_ranges(uintptr_t image,bool legacy) const {
        const uintptr_t shift=legacy?wire_legacy_shift:0;
        return {{
            {image+0x20fd750+shift,image+0x20fd8b0+shift},
            {image+0x20feeb0+shift,image+0x20ff330+shift},
            {image+0x21053d0+shift,image+0x2105560+shift},
            {image+0x21065a0+shift,image+0x2106750+shift},
            {image+0x2127340+shift,image+0x2127460+shift},
            {image+0x2128b40+shift,image+0x2128c70+shift},
        }};
    }

    // One verified table access becomes a call to a stub that uses the far
    // address `target`. A site whose base register holds a per-bank instance
    // (`instance_root` nonzero: the native root of instance 0) keeps that
    // base and adds the distance to the relocated table, so each BG-cache bank
    // still reaches its own flags; an absolute address made the client
    // checksum hash the server bank (Client/Server Index Mismatch on joiners).
    bool relocate(uintptr_t image,uint32_t rva,const unsigned char* original,size_t size,uintptr_t target,uintptr_t instance_root=0) {
        weapon_patch::Edit edit{rva,static_cast<uint8_t>(size),{},{}};
        std::copy(original,original+size,edit.original.begin());
        const auto stub=instance_root?
            far_access::based_stub({original,size},static_cast<int64_t>(target-instance_root)):
            far_access::stub({original,size},target);
        if(!stub){failure="unsupported instruction form";return false;}
        std::vector<native_bridge::Code::Unwind> unwind;
        // A scratch PUSH is described as an 8-byte allocation.
        if(stub->push_length)unwind.push_back({stub->push_length,2});
        const auto address=code.function(stub->code,std::move(unwind));
        const auto call=far_access::call_site(image+rva,size,address);
        if(!call){failure="stub out of call reach";return false;}
        edit.replacement=*call;
        edits.push_back(edit);
        return true;
    }

    bool prepare(uintptr_t image,bool legacy,bool allow_near_tables=true) {
        if(storage || near_tables)return false;
        if(!code.prepare(image)){failure="no near code memory";return false;}
        // Far storage: any address is valid.
        storage=static_cast<unsigned char*>(VirtualAlloc(nullptr,storage_size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!storage){failure="storage allocation failed";return false;}
        // Primary weapon tables (2 MiB): allocate within RIP disp32 reach of
        // the native accessors so their instruction opcodes stay intact for
        // co-loaded signature scanners (GitHub #53). Fall back to far stubs if
        // the 2 GB window is full. Never dereference `image` here.
        if(allow_near_tables) {
            if(image<=UINTPTR_MAX-uintptr_t(INT32_MAX)) {
                const auto limit=std::min(image+uintptr_t{0x70000000}+flags_offset,image+uintptr_t(INT32_MAX));
                near_tables=static_cast<unsigned char*>(
                    near_memory::allocate(image+0x20000000,image+0x70000000,limit,flags_offset));
            }
            if(!near_tables && image<=UINTPTR_MAX-uintptr_t{0x7ff00000}) {
                constexpr uintptr_t primary_code_span=0x2680000;
                constexpr uintptr_t reach=0x7ff00000;
                const uintptr_t low=image+primary_code_span>reach?image+primary_code_span-reach:uintptr_t{0x10000};
                const uintptr_t high=image+reach;
                near_tables=static_cast<unsigned char*>(near_memory::allocate(low,high,high,flags_offset));
            }
        }
        auxiliary.prepare(image,legacy,reinterpret_cast<uintptr_t>(storage)+auxiliary_offset,
            reinterpret_cast<uintptr_t>(near_tables),near_tables?flags_offset:0);
        edits.reserve(std::size(fixed_sites)+std::size(relocation_sites)+std::size(bridge_sites)+std::size(weapon_auxiliary::sites));
        for(const auto& site:fixed_sites)
            edits.push_back({legacy?site.legacy:site.current,site.size,site.original,site.replacement});
        for(const auto& site:relocation_sites) {
            const auto rva=legacy?site.legacy:site.current;
            const auto& original=legacy?site.legacy_original:site.original;
            const unsigned char* base_ptr=site.storage<flags_offset?tables():storage;
            const uintptr_t target=reinterpret_cast<uintptr_t>(base_ptr)+site.storage;
            if(site.storage<flags_offset && near_tables && site.relative && !site.subtract &&
               site.offset+sizeof(int32_t)==site.size) {
                const int64_t delta=static_cast<int64_t>(target)-static_cast<int64_t>(image+rva+site.size);
                if(delta>=INT32_MIN && delta<=INT32_MAX) {
                    const auto disp=static_cast<int32_t>(delta);
                    weapon_patch::Edit edit{rva,site.size,original,original};
                    memcpy(edit.replacement.data()+site.offset,&disp,sizeof(disp));
                    if(memcmp(edit.original.data(),edit.replacement.data(),site.size)!=0) {
                        edits.push_back(edit);
                        continue;
                    }
                }
            }
            if(!relocate(image,rva,original.data(),site.size,target,site.subtract?image+site.subtract:0))return false;
        }
        for(const auto& site:weapon_auxiliary::sites) {
            const auto& bytes=legacy?site.legacy_bytes:site.current_bytes;
            if(!relocate(image,legacy?site.legacy:site.current,bytes.data(),bytes.size(),
                reinterpret_cast<uintptr_t>(storage)+auxiliary_offset+weapon_auxiliary::offset(site.table)))return false;
        }
        for(const auto& site:bridge_sites) {
            std::vector<native_bridge::Code::Unwind> unwind;
            if(site.stack_allocation) {
                if(site.stack_allocation!=8){failure="unexpected bridge stack";return false;}
                // The bridge saves one volatile extended register with a
                // two-byte PUSH. Native flags survive POP and RET.
                unwind.push_back({2,2});
            }
            const auto target=code.function({site.code.begin(),site.code.begin()+site.code_size},std::move(unwind));
            weapon_patch::Edit edit{legacy?site.legacy:site.current,site.size,site.original,{}};
            const auto call=far_access::call_site(image+edit.rva,edit.size,target);
            if(!call){failure="bridge out of call reach";return false;}
            edit.replacement=*call;
            edits.push_back(edit);
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        for(size_t k=0;k<wire_current_rvas.size();++k) {
            const uint32_t rva=wire_current_rvas[k]+(legacy?wire_legacy_shift:0);
            const auto found=std::lower_bound(edits.begin(),edits.end(),rva,
                [](const weapon_patch::Edit& edit,uint32_t wanted){return edit.rva<wanted;});
            if(found==edits.end() || found->rva!=rva){failure="missing wire edit";return false;}
            wire_edits[k]=static_cast<size_t>(found-edits.begin());
        }
        wire_prepared=true;
        wire_expanded=true;
        if(!weapon_patch::Transaction::valid(edits)){failure="overlapping edits";return false;}
        if(!code.seal()){failure="code arena could not be sealed";return false;}
        return true;
    }

    // Call only while engine threads are paused. No allocation or engine calls.
    bool capture(uintptr_t image) {
        const auto read=[&](uintptr_t source,void* target,size_t size) {
            SIZE_T count{};
            return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(source),target,size,&count) && count==size;
        };
        const auto auxiliary_read=[&](unsigned rva,void* target,size_t size){return read(image+rva,target,size);};
        if(active)return false;
        // A startup retry captures again after rollback. Only the native-sized
        // prefix of each table is copied, so clear everything a previous
        // attempt may have written beyond it; fresh storage is all zero.
        if(captured) {
            memset(storage,0,auxiliary_offset);
            if(near_tables)memset(near_tables,0,flags_offset);
        }
        captured=true;
        failed_rva=0;
        const auto refuse=[&](const char* reason,uint32_t rva){failure=reason;failed_rva=rva;return false;};
        {
            std::array<unsigned char,weapon_auxiliary::guard_size> guard{};
            if(!auxiliary.guard_rva || !auxiliary_read(auxiliary.guard_rva,guard.data(),guard.size()))
                return refuse("auxiliary guard unreadable",auxiliary.guard_rva);
            if(const auto at=auxiliary.first_difference(guard);at!=guard.size())
                return refuse("auxiliary guard changed",auxiliary.guard_rva+static_cast<uint32_t>(at));
        }
        if(!auxiliary.capture(storage+auxiliary_offset,auxiliary_read))return refuse("auxiliary count above native limit",0);
        for(const auto [source,destination]:std::array<std::pair<uintptr_t,size_t>,4>{{
                {0x19bf4310,0},{0x19bf5330,table_stride},{0x19bf6330,2*table_stride},{0x4749a50,3*table_stride}}})
            if(!read(image+source,tables()+destination,0x1000))return refuse("native table unreadable",static_cast<uint32_t>(source));
        for(unsigned bank=0;bank<2;++bank)
            if(!read(image+0x36451f0+bank*bank_stride,flags(bank),0x800))return refuse("native flags unreadable",0x36451f0+bank*bank_stride);
        if(!read(image+0x495a410,original_render.data(),sizeof(original_render)))return refuse("render pointers unreadable",0x495a410);
        for(unsigned client=0;client<original_render.size();++client)if(original_render[client]) {
            if(!read(reinterpret_cast<uintptr_t>(original_render[client]),render(client),0x7000))return refuse("render cache unreadable",client);
            for(unsigned index=0;index<512;++index) {
                auto* value=reinterpret_cast<uint64_t*>(static_cast<unsigned char*>(render(client))+index*0x38+0x18);
                // Padding in native cache entries is unspecified; only the
                // index and eight attachment fields participate in migration.
                *value=(*value&511)|((*value&weapon_encoding::Original::value_mask&~uint64_t{511})<<
                    (weapon_encoding::expanded_index_bits-weapon_encoding::original_index_bits));
            }
        }
        return true;
    }
    void activate(uintptr_t image) {
        auto* caches=reinterpret_cast<void**>(image+0x495a410);
        for(unsigned client=0;client<original_render.size();++client)
            if(original_render[client])caches[client]=render(client);
        auxiliary.storage_published=true;
        wire_expanded=true;
        active=true;
    }
    // Call while threads are paused and outside `wire_quiescence_ranges`.
    // Toggles the 9 MSG_* wire sites between 16-bit (`edit.replacement`) and
    // native 9-bit (`edit.original`). Keeping `edits` immutable while updating
    // `transaction.owned[idx]` preserves `Transaction::valid(edits)` for
    // `Transaction::restore` and `capacity_guard_read::disjoint`, while
    // `capacity_guard_read::original` reads native bytes directly when unowned.
    template<class Read,class Write> bool set_wire_expanded(bool expanded,Read&& read,Write&& write) {
        if(!active || !wire_prepared)return false;
        if(wire_expanded==expanded)return true;
        std::array<unsigned char,15> bytes{};
        for(const size_t idx:wire_edits) {
            if(idx>=edits.size() || transaction.owned[idx]!=wire_expanded)return false;
            const auto& edit=edits[idx];
            const auto& expected=wire_expanded?edit.replacement:edit.original;
            if(!read(edit.rva,bytes.data(),edit.size) ||
                memcmp(bytes.data(),expected.data(),edit.size))return false;
        }
        for(size_t k=0;k<wire_edits.size();++k) {
            const auto& edit=edits[wire_edits[k]];
            const auto& target=expanded?edit.replacement:edit.original;
            if(!write(edit.rva,target.data(),edit.size)) {
                for(size_t r=k;r-->0;) {
                    const auto& prior=edits[wire_edits[r]];
                    const auto& previous=wire_expanded?prior.replacement:prior.original;
                    write(prior.rva,previous.data(),prior.size);
                }
                return false;
            }
        }
        for(const size_t idx:wire_edits)transaction.owned[idx]=expanded;
        wire_expanded=expanded;
        return true;
    }
    template<class Read,class Write> bool restore(Read&& read,Write&& write) {
        if(active) {
            // Verify ownership before touching either the old storage or code.
            std::array<unsigned char,15> bytes{};
            for(size_t i=0;i<edits.size();++i) {
                const auto& edit=edits[i];
                if(transaction.owned[i]) {
                    if(!read(edit.rva,bytes.data(),edit.size) ||
                        memcmp(bytes.data(),edit.replacement.data(),edit.size))return false;
                } else if(!wire_expanded && is_wire_edit(i)) {
                    if(!read(edit.rva,bytes.data(),edit.size) ||
                        memcmp(bytes.data(),edit.original.data(),edit.size))return false;
                }
            }
            if(!auxiliary.restore_storage(storage+auxiliary_offset,read,write))return false;
        }
        if(!transaction.restore(edits,read,write))return false;
        wire_expanded=true;
        return true;
    }
    void restore_initial_caches(uintptr_t image) {
        auto* caches=reinterpret_cast<void**>(image+0x495a410);
        for(unsigned client=0;client<original_render.size();++client)
            if(caches[client]==render(client))caches[client]=original_render[client];
        wire_expanded=true;
        active=false;
    }
    void* original_allocation(void* pointer) {
        if(storage)for(unsigned client=0;client<original_render.size();++client)
            if(pointer==render(client))return original_render[client];
        return pointer;
    }
};
static_assert([] {
    for(const auto rva:State::wire_current_rvas) {
        bool found=false;
        for(const auto& site:fixed_sites)
            if(site.current==rva && site.legacy==rva+State::wire_legacy_shift){found=true;break;}
        if(!found)return false;
    }
    return true;
}(),"All 9 MSG_* wire sites must exist in fixed_sites with +0x6c0 legacy shift");
}
