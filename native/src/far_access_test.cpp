#include "weapon_expansion.hpp"
#include "fx_capacity.hpp"
#include "capacity_guard_read.hpp"
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::string hex(std::span<const unsigned char> bytes) {
    std::string out;char buffer[3];
    for(const auto b:bytes){snprintf(buffer,sizeof(buffer),"%02x",b);out+=buffer;}
    return out;
}
bool matches_wildcard(const unsigned char* bytes,size_t available,std::string_view pattern) {
    size_t index=0;
    size_t pos=0;
    while(pos<pattern.size()) {
        while(pos<pattern.size() && pattern[pos]==' ')++pos;
        if(pos>=pattern.size())break;
        size_t end=pos;
        while(end<pattern.size() && pattern[end]!=' ')++end;
        if(index>=available)return false;
        const auto token=pattern.substr(pos,end-pos);
        if(token!="?" && token!="??") {
            unsigned value{};
            if(token.size()!=2 || sscanf_s(std::string(token).c_str(),"%x",&value)!=1)return false;
            if(bytes[index]!=static_cast<unsigned char>(value))return false;
        }
        ++index;
        pos=end;
    }
    return index>0;
}
void commit_span(uintptr_t image,uintptr_t rva,size_t size) {
    const uintptr_t begin=(image+rva)&~uintptr_t{0xfff};
    const uintptr_t end=(image+rva+size+0xfff)&~uintptr_t{0xfff};
    check(VirtualAlloc(reinterpret_cast<void*>(begin),end-begin,MEM_COMMIT,PAGE_READWRITE)!=nullptr,
        "Commit modeled image span");
}
const weapon_patch::Edit& find_edit(const std::vector<weapon_patch::Edit>& edits,uint32_t rva) {
    const auto it=std::lower_bound(edits.begin(),edits.end(),rva,
        [](const weapon_patch::Edit& edit,uint32_t target){return edit.rva<target;});
    check(it!=edits.end() && it->rva==rva,"Expected edit missing from manifest");
    return *it;
}
// Far target used for emitted stubs; the emulation maps data there.
constexpr uint64_t far_base=0x00007f1200000000ull;
// Modeled image base the emulation uses for per-bank (instance) sites.
constexpr uint64_t emulated_image=0x140000000ull;
int main(int argc,char** argv) try {
    using namespace weapon_expansion;
    if(argc==2 && std::string_view(argv[1])=="--emit") {
        // One line per site and build: build rva size relative subtract target_offset original stub
        const auto emit=[&](const char* build,uint32_t rva,size_t size,bool relative,uint32_t subtract,size_t offset,const unsigned char* original) {
            const auto stub=subtract?
                far_access::based_stub({original,size},static_cast<int64_t>(far_base+offset-(emulated_image+subtract))):
                far_access::stub({original,size},far_base+offset);
            check(stub.has_value(),"Site form not supported");
            printf("%s %x %zu %d %x %zx %s %s %u\n",build,rva,size,relative?1:0,subtract,offset,hex({original,size}).c_str(),
                hex(stub->code).c_str(),stub->push_length);
        };
        for(const auto& site:relocation_sites) {
            emit("current",site.current,site.size,site.relative,site.subtract,site.storage,site.original.data());
            emit("legacy",site.legacy,site.size,site.relative,site.subtract,site.storage,site.legacy_original.data());
        }
        for(const auto& site:weapon_auxiliary::sites) {
            const auto offset=auxiliary_offset+weapon_auxiliary::offset(site.table);
            emit("current",site.current,7,true,0,offset,site.current_bytes.data());
            emit("legacy",site.legacy,7,true,0,offset,site.legacy_bytes.data());
        }
        return 0;
    }
    // Every verified site has a supported form in both builds.
    size_t count=0;
    for(const auto& site:relocation_sites) {
        const auto supported=[&](const unsigned char* bytes) {
            return site.subtract?far_access::based_stub({bytes,site.size},0x1000).has_value():
                far_access::stub({bytes,site.size},far_base).has_value();
        };
        check(supported(site.original.data()),"Current relocation site unsupported");
        check(supported(site.legacy_original.data()),"Legacy relocation site unsupported");
        ++count;
    }
    // The BG-cache checksum (0xa71a0) and its debug dump address the weapon
    // flags from a per-bank base (root + bank * stride). They must keep that
    // base: an absolute address made the client bank hash the server bank's
    // flags, so every joiner failed with Client/Server Index Mismatch.
    size_t instance_sites=0;
    for(const auto& site:relocation_sites) {
        if(site.current==0xa753c || site.current==0xa90a6) {
            check(site.subtract==0x36051f0 && site.storage==flags_offset && site.legacy==site.current,"Per-bank flag site metadata wrong");
            ++instance_sites;
        }
    }
    check(instance_sites==2,"Per-bank flag sites missing");
    // lea rcx,[rsi+x] -> push rax; mov rax,delta; lea rcx,[rsi+rax]; pop rax; ret
    const unsigned char lea_rsi[]{0x48,0x8d,0x8e,0,0,4,0};
    const auto based_lea=far_access::based_stub(lea_rsi,0x10);
    check(based_lea && based_lea->push_length==1 && hex(based_lea->code)=="5048b81000000000000000488d0c0658c3","Per-bank lea encoding wrong");
    // add rbp,imm32 -> push rax; mov rax,rbp; add rax,imm (flags); mov rax,delta; lea rbp,[rbp+rax+0]; pop rax; ret
    const unsigned char add_base[]{0x48,0x81,0xc5,0,0,4,0};
    const auto based_add=far_access::based_stub(add_base,0x10);
    check(based_add && based_add->push_length==1 &&
        hex(based_add->code)=="504889e84881c00000040048b81000000000000000488d6c050058c3","Per-bank register adjust encoding wrong");
    for(const auto& site:weapon_auxiliary::sites) {
        check(far_access::stub({site.current_bytes.data(),7},far_base).has_value() &&
            far_access::stub({site.legacy_bytes.data(),7},far_base).has_value(),"Auxiliary site unsupported");
        ++count;
    }
    // Unsupported forms are refused rather than guessed.
    const unsigned char cmp_rip[]{0x48,0x3b,0x05,1,2,3,4};          // cmp rax,[rip+x]
    const unsigned char sub_reg[]{0x48,0x81,0xed,1,2,3,4};          // sub rbp,imm32
    const unsigned char disp8[]{0x48,0x8b,0x41,0x10};               // mov rax,[rcx+0x10]
    check(!far_access::stub(cmp_rip,far_base) && !far_access::stub(sub_reg,far_base) && !far_access::stub(disp8,far_base),
        "Unsupported instruction accepted");
    // lea rip -> mov r, imm64; ret
    const unsigned char lea_r14[]{0x4c,0x8d,0x35,1,2,3,4};
    const auto lea=far_access::stub(lea_r14,0x1122334455667788ull);
    check(lea && lea->push_length==0 && hex(lea->code)=="49be8877665544332211c3","lea encoding wrong");
    // mov dword [r14+rcx*4+x],1 -> push rax; mov rax,A; mov dword [rax+rcx*4],1; pop rax; ret
    const unsigned char store_imm[]{0x41,0xc7,0x84,0x8e,1,2,3,4,1,0,0,0};
    const auto imm=far_access::stub(store_imm,0x10);
    check(imm && imm->push_length==1 && hex(imm->code)=="5048b8100000000000000040c704880100000058c3","Indexed immediate store encoding wrong: ");
    // add rbp,imm32 -> push rax; mov rax,rbp; add rax,imm; pop rax; mov rbp,A; ret
    const unsigned char add_rbp[]{0x48,0x81,0xc5,0,0,4,0};
    const auto add=far_access::stub(add_rbp,0x20);
    check(add && hex(add->code)=="504889e84881c0000004005848bd2000000000000000c3","Register adjust encoding wrong");
    // The call site is a 5-byte call padded with NOPs, and refuses out-of-reach stubs.
    const auto call=far_access::call_site(0x140001000,7,0x140002000);
    check(call && (*call)[0]==0xe8 && (*call)[5]==0x90 && (*call)[6]==0x90,"Call site wrong");
    check(!far_access::call_site(0x140001000,7,0x140001000+0x100000000ull),"Out-of-reach stub accepted");
    // Script builtins that default or mask a weapon argument use the widened
    // undefined index. RadiusDamage without a weapon crashed ZM Bots matches.
    for(const uint32_t rva:{0x1a7d7abu,0x1aac73bu,0x191c945u,0x191e425u,0x17aaec6u}) {
        const auto site=std::find_if(std::begin(fixed_sites),std::end(fixed_sites),[&](const auto& s){return s.current==rva;});
        check(site!=std::end(fixed_sites) && site->legacy==rva && site->size==5,"Script weapon default site missing");
        check(site->original[1]==0xff && site->original[2]==0x01 && site->replacement[1]==0xff && site->replacement[2]==0xff &&
            site->original[0]==site->replacement[0],"Script weapon default not widened");
    }
    // A modeled image prepares near primary tables within RIP disp32 reach and
    // keeps far storage for flags, render caches and auxiliary pointer lists.
    for(bool legacy:{false,true}) {
        const auto image=reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr,0x1e000000,MEM_RESERVE,PAGE_READWRITE));
        check(image!=0,"Reserve modeled image");
        {
            State state;
            check(state.prepare(image,legacy),state.failure?state.failure:"Prepare failed");
            check(state.near_tables!=nullptr && state.tables()==state.near_tables && state.tables()!=state.storage,
                "Near primary weapon tables were not allocated");
            check(state.auxiliary.published_range_count==6 &&
                state.auxiliary.ranges[5].begin==reinterpret_cast<uintptr_t>(state.near_tables) &&
                state.auxiliary.ranges[5].end==reinterpret_cast<uintptr_t>(state.near_tables)+flags_offset,
                "Auxiliary quiescence did not record near primary weapon tables");
            check(state.edits.size()==std::size(fixed_sites)+std::size(relocation_sites)+std::size(bridge_sites)+std::size(weapon_auxiliary::sites),
                "Edit count wrong");
            for(const auto& edit:state.edits)check(edit.size>=5 || edit.replacement[0]!=0xe8,"Short call site");

            // 1 & 2. All 31 RIP-relative primary-table sites keep native opcodes
            // with in-place disp32 targeting state.tables(), and all 4 non-RIP
            // SIB-indexed primary-table sites target the exact same state.tables().
            size_t rip_primary=0,sib_primary=0,far_flags=0;
            for(const auto& site:relocation_sites) {
                const uint32_t rva=legacy?site.legacy:site.current;
                const auto& orig=legacy?site.legacy_original:site.original;
                const auto& edit=find_edit(state.edits,rva);
                if(site.storage<flags_offset && site.relative && !site.subtract) {
                    ++rip_primary;
                    check(edit.size==site.size && edit.replacement[0]!=0xe8,
                        "RIP primary-table site emitted E8 stub instead of in-place disp32");
                    check(!memcmp(edit.replacement.data(),orig.data(),site.offset),
                        "RIP primary-table site altered native opcode bytes");
                    int32_t disp{};
                    memcpy(&disp,edit.replacement.data()+site.offset,sizeof(disp));
                    const auto resolved=static_cast<uintptr_t>(static_cast<intptr_t>(image+rva+site.size)+disp);
                    check(resolved==reinterpret_cast<uintptr_t>(state.tables())+site.storage,
                        "RIP primary-table disp32 does not resolve to state.tables() + storage");
                } else if(site.storage<flags_offset) {
                    ++sib_primary;
                    check(!site.relative && edit.replacement[0]==0xe8,"SIB primary-table site form unexpected");
                    int32_t rel{};
                    memcpy(&rel,edit.replacement.data()+1,sizeof(rel));
                    const auto stub_at=static_cast<uintptr_t>(static_cast<intptr_t>(image+rva+5)+rel);
                    const auto expected_stub=far_access::stub({orig.data(),site.size},
                        reinterpret_cast<uintptr_t>(state.tables())+site.storage);
                    check(expected_stub.has_value(),"Expected SIB far_access stub");
                    check(stub_at>=reinterpret_cast<uintptr_t>(state.code.data()) &&
                        stub_at+expected_stub->code.size()<=reinterpret_cast<uintptr_t>(state.code.data())+state.code.size(),
                        "SIB primary-table stub outside near code arena");
                    check(!memcmp(reinterpret_cast<const void*>(stub_at),expected_stub->code.data(),expected_stub->code.size()),
                        "SIB primary-table stub does not target state.tables()");
                } else {
                    ++far_flags;
                    check(edit.replacement[0]==0xe8,"Far flags site must emit call stub");
                }
            }
            check(rip_primary==31 && sib_primary==4 && far_flags==7,"Primary/flags relocation site counts wrong");

            // The auxiliary guard skips only the non-function gap on each build.
            auto guard=state.auxiliary.original;
            const auto gap=(legacy?weapon_auxiliary::legacy_mutable_gap:weapon_auxiliary::current_mutable_gap)-state.auxiliary.guard_rva;
            check(state.auxiliary.guard_rva==(legacy?weapon_auxiliary::guard_legacy:weapon_auxiliary::guard_current),"Guard build wrong");
            check(state.auxiliary.first_difference(guard)==guard.size(),"Original guard refused");
            for(size_t i=0;i<weapon_auxiliary::mutable_gap_size;++i)guard[gap+i]^=0xff;
            check(state.auxiliary.first_difference(guard)==guard.size(),"Mutable gap refused");
            for(const size_t at:{size_t{0},size_t{gap-1},size_t{gap+weapon_auxiliary::mutable_gap_size},guard.size()-1}) {
                guard[at]^=1;
                check(state.auxiliary.first_difference(guard)==at,"Changed function byte accepted or misreported");
                guard[at]^=1;
            }

            // Commit modeled pages for edits, T7Overcharged signature tails and
            // native capture tables.
            for(const auto& edit:state.edits) {
                commit_span(image,edit.rva,edit.size+16);
                memcpy(reinterpret_cast<void*>(image+edit.rva),edit.original.data(),edit.size);
            }
            const uint32_t shift=legacy?0x6c0u:0u;
            const unsigned char variant_def_tail[]{0x48,0x8b,0x04,0xc8,0xc3};
            memcpy(reinterpret_cast<void*>(image+0x26712e0+shift+13),variant_def_tail,sizeof(variant_def_tail));
            const unsigned char hash_table_tail[]{0x44,0x8b,0xf3};
            memcpy(reinterpret_cast<void*>(image+0x267200f+shift+7),hash_table_tail,sizeof(hash_table_tail));

            commit_span(image,state.auxiliary.guard_rva,state.auxiliary.original.size());
            memcpy(reinterpret_cast<void*>(image+state.auxiliary.guard_rva),
                state.auxiliary.original.data(),state.auxiliary.original.size());
            for(const auto rva:weapon_auxiliary::native_counts) {
                commit_span(image,rva,sizeof(unsigned));
                const unsigned initial_count=12;
                memcpy(reinterpret_cast<void*>(image+rva),&initial_count,sizeof(initial_count));
            }
            for(const auto rva:weapon_auxiliary::native_tables) {
                commit_span(image,rva,0x1000);
                memset(reinterpret_cast<void*>(image+rva),0x2a,0x1000);
            }
            const std::array<std::pair<uintptr_t,size_t>,4> primary_sources{{
                {0x19bf4310,0},{0x19bf5330,table_stride},{0x19bf6330,2*table_stride},{0x4749a50,3*table_stride}}};
            for(size_t t=0;t<primary_sources.size();++t) {
                commit_span(image,primary_sources[t].first,0x1000);
                memset(reinterpret_cast<void*>(image+primary_sources[t].first),static_cast<int>(0x51+t),0x1000);
            }
            for(unsigned bank=0;bank<2;++bank) {
                commit_span(image,0x36451f0+bank*bank_stride,0x800);
                memset(reinterpret_cast<void*>(image+0x36451f0+bank*bank_stride),static_cast<int>(0x70+bank),0x800);
            }
            commit_span(image,0x495a410,sizeof(state.original_render));
            memset(reinterpret_cast<void*>(image+0x495a410),0,sizeof(state.original_render));

            check(state.capture(image),state.failure?state.failure:"Capture failed");
            for(size_t t=0;t<primary_sources.size();++t) {
                check(state.tables()[primary_sources[t].second]==static_cast<unsigned char>(0x51+t) &&
                    state.tables()[primary_sources[t].second+0xfff]==static_cast<unsigned char>(0x51+t),
                    "Capture did not copy primary weapon table into state.tables()");
                check(state.storage[primary_sources[t].second]==0,
                    "Capture wrote primary weapon table to unused far prefix when near_tables active");
            }
            // Capture retry clears stale entries beyond the native 0x1000 prefix in near_tables.
            state.near_tables[0x1800]=0xee;
            check(state.capture(image),"Retry capture failed");
            check(state.near_tables[0x1800]==0,"Retry capture left stale data in near_tables");

            auto read=[&](uint32_t rva,void* out,size_t size) {
                memcpy(out,reinterpret_cast<const void*>(image+rva),size);
                return true;
            };
            auto write=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
                memcpy(reinterpret_cast<void*>(image+rva),bytes,size);
                return true;
            };
            check(!state.set_wire_expanded(false,read,write),"Inactive weapon state allowed wire toggle");
            check(state.transaction.apply(state.edits,read,write),"Apply near-tables weapon manifest");
            state.activate(image);

            // T7Overcharged.ff's 3 wildcard signatures match live patched code and
            // their RIP displacements resolve into state.tables().
            {
                const auto* fn_variant=reinterpret_cast<const unsigned char*>(image+0x26712e0+shift);
                check(matches_wildcard(fn_variant,18,"48 8D 05 ? ? ? ? 81 E1 ? ? ? ? 48 8B 04 C8 C3"),
                    "T7Overcharged BG_GetWeaponVariantDef signature broken");
                int32_t disp{};
                memcpy(&disp,fn_variant+3,sizeof(disp));
                check(static_cast<uintptr_t>(static_cast<intptr_t>(image+0x26712e0+shift+7)+disp)==
                    reinterpret_cast<uintptr_t>(state.tables()),"BG_GetWeaponVariantDef RIP target mismatch");

                const auto* fn_item=reinterpret_cast<const unsigned char*>(image+0x26712b0+shift);
                check(matches_wildcard(fn_item,9,"81 E1 ? ? ? ? 48 8D 05"),
                    "T7Overcharged BG_GetWeaponTableItemIndex signature broken");
                memcpy(&disp,fn_item+9,sizeof(disp));
                check(static_cast<uintptr_t>(static_cast<intptr_t>(image+0x26712b6+shift+7)+disp)==
                    reinterpret_cast<uintptr_t>(state.tables()),"BG_GetWeaponTableItemIndex RIP target mismatch");

                const auto* fn_hash=reinterpret_cast<const unsigned char*>(image+0x267200f+shift);
                check(matches_wildcard(fn_hash,10,"48 8D 15 ? ? ? ? 44 8B F3"),
                    "T7Overcharged bg_weaponVariantNameHashTable signature broken");
                memcpy(&disp,fn_hash+3,sizeof(disp));
                check(static_cast<uintptr_t>(static_cast<intptr_t>(image+0x267200f+shift+7)+disp)==
                    reinterpret_cast<uintptr_t>(state.tables())+table_stride,
                    "bg_weaponVariantNameHashTable RIP target mismatch");
            }

            // 5a. Weapon wire-width toggle (9 MSG_* sites) + quiescence ranges + restore.
            const auto wire_ranges=state.wire_quiescence_ranges(image,legacy);
            check(wire_ranges.size()==6,"Expected 6 MSG_* quiescence ranges");
            for(const auto& r:wire_ranges)check(r.begin<r.end,"Empty MSG_* quiescence range");
            for(const uint32_t base_rva:State::wire_current_rvas) {
                const uint32_t rva=base_rva+(legacy?State::wire_legacy_shift:0);
                const auto& edit=find_edit(state.edits,rva);
                const uintptr_t site_begin=image+rva,site_end=site_begin+edit.size;
                const bool covered=std::any_of(wire_ranges.begin(),wire_ranges.end(),
                    [&](const auto& r){return site_begin>=r.begin && site_end<=r.end;});
                check(covered,"Wire edit falls outside wire_quiescence_ranges");
                check(!memcmp(reinterpret_cast<const void*>(site_begin),edit.replacement.data(),edit.size),
                    "Initial activated wire site not 16-bit");
            }
            check(state.wire_expanded && state.set_wire_expanded(true,read,write),"Idempotent wide wire toggle failed");
            check(state.set_wire_expanded(false,read,write) && !state.wire_expanded,"Toggle weapon wire to 9-bit failed");
            for(const auto& edit:state.edits) {
                const bool is_wire=std::any_of(State::wire_current_rvas.begin(),State::wire_current_rvas.end(),
                    [&](uint32_t base_rva){return edit.rva==base_rva+(legacy?State::wire_legacy_shift:0);});
                const auto& expected=is_wire?edit.original:edit.replacement;
                check(!memcmp(reinterpret_cast<const void*>(image+edit.rva),expected.data(),edit.size),
                    "9-bit wire toggle wrote wrong bytes or disturbed non-wire edit");
            }
            // capacity_guard_read stays valid and presents original bytes in narrow wire mode.
            {
                const std::array manifests{capacity_guard_read::Manifest{state.edits,&state.transaction}};
                check(capacity_guard_read::disjoint(manifests),"Manifest invalid during 9-bit wire mode");
                const uint32_t wire0=State::wire_current_rvas[0]+(legacy?State::wire_legacy_shift:0);
                const auto& edit0=find_edit(state.edits,wire0);
                std::array<unsigned char,15> presented{};
                check(capacity_guard_read::original(wire0,presented.data(),edit0.size,manifests,read) &&
                    !memcmp(presented.data(),edit0.original.data(),edit0.size),
                    "capacity_guard_read failed on 9-bit wire site");
            }
            // External tamper in 9-bit mode refuses both re-widening and restore.
            {
                const uint32_t tamper_rva=State::wire_current_rvas[3]+(legacy?State::wire_legacy_shift:0);
                *reinterpret_cast<unsigned char*>(image+tamper_rva)^=0xff;
                check(!state.set_wire_expanded(true,read,write),"Tampered 9-bit wire site accepted re-widening");
                check(!state.restore(read,write),"Tampered 9-bit wire site accepted restore");
                *reinterpret_cast<unsigned char*>(image+tamper_rva)^=0xff;
            }
            // Mid-sequence write failure rolls back already-written wire sites atomically.
            {
                size_t writes=0;
                auto failing_write=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
                    if(writes++==4)return false;
                    return write(rva,bytes,size);
                };
                check(!state.set_wire_expanded(true,read,failing_write) && !state.wire_expanded,
                    "Partial weapon wire write failure was not refused");
                for(const uint32_t base_rva:State::wire_current_rvas) {
                    const uint32_t rva=base_rva+(legacy?State::wire_legacy_shift:0);
                    const auto& edit=find_edit(state.edits,rva);
                    check(!memcmp(reinterpret_cast<const void*>(image+rva),edit.original.data(),edit.size),
                        "Partial weapon wire write failure did not roll back to 9-bit");
                }
            }
            // Toggle back to 16-bit, test tamper refusal, then clean restore from 16-bit mode.
            check(state.set_wire_expanded(true,read,write) && state.wire_expanded,"Re-widen weapon wire to 16-bit failed");
            for(const uint32_t base_rva:State::wire_current_rvas) {
                const uint32_t rva=base_rva+(legacy?State::wire_legacy_shift:0);
                const auto& edit=find_edit(state.edits,rva);
                check(!memcmp(reinterpret_cast<const void*>(image+rva),edit.replacement.data(),edit.size),
                    "Re-widened weapon wire site did not match 16-bit replacement");
            }
            {
                const uint32_t tamper_rva=State::wire_current_rvas[5]+(legacy?State::wire_legacy_shift:0);
                *reinterpret_cast<unsigned char*>(image+tamper_rva)^=0xff;
                check(!state.set_wire_expanded(false,read,write),"Tampered 16-bit wire site accepted narrowing");
                check(!state.restore(read,write),"Tampered 16-bit wire site accepted restore");
                *reinterpret_cast<unsigned char*>(image+tamper_rva)^=0xff;
            }
            check(state.restore(read,write),"Restore weapon manifest from 16-bit wire mode failed");
            state.restore_initial_caches(image);
            for(const auto& edit:state.edits)
                check(!memcmp(reinterpret_cast<const void*>(image+edit.rva),edit.original.data(),edit.size),
                    "Restore from 16-bit wire mode left modified bytes");

            // Re-apply, narrow to 9-bit, and verify clean restore directly from 9-bit wire mode.
            check(state.transaction.apply(state.edits,read,write),"Re-apply weapon manifest failed");
            state.activate(image);
            check(state.set_wire_expanded(false,read,write) && !state.wire_expanded,"Second narrow toggle failed");
            check(state.restore(read,write),"Restore weapon manifest from 9-bit wire mode failed");
            state.restore_initial_caches(image);
            for(size_t i=0;i<state.edits.size();++i) {
                const auto& edit=state.edits[i];
                check(!state.transaction.owned[i] &&
                    !memcmp(reinterpret_cast<const void*>(image+edit.rva),edit.original.data(),edit.size),
                    "Restore from 9-bit wire mode left owned or modified bytes");
            }
            // Allow fixture destructor to release unactivated test allocations.
            state.auxiliary.storage_published=false;
        }

        // 3. Fallback (`allow_near_tables = false`): near_tables is null,
        // tables() == storage, all 42 relocation_sites emit 0xE8 far stubs,
        // and apply + restore round-trip cleanly.
        {
            State fallback;
            check(fallback.prepare(image,legacy,false),fallback.failure?fallback.failure:"Fallback prepare failed");
            check(fallback.near_tables==nullptr && fallback.tables()==fallback.storage,
                "Fallback prepare did not use far storage for primary tables");
            check(fallback.auxiliary.published_range_count==5,"Fallback prepare recorded a near_tables range");
            for(const auto& site:relocation_sites) {
                const uint32_t rva=legacy?site.legacy:site.current;
                const auto& edit=find_edit(fallback.edits,rva);
                check(edit.replacement[0]==0xe8,"Fallback relocation site did not emit 0xE8 far stub");
            }
            for(const auto& edit:fallback.edits) {
                commit_span(image,edit.rva,edit.size);
                memcpy(reinterpret_cast<void*>(image+edit.rva),edit.original.data(),edit.size);
            }
            auto read=[&](uint32_t rva,void* out,size_t size) {
                memcpy(out,reinterpret_cast<const void*>(image+rva),size);
                return true;
            };
            auto write=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
                memcpy(reinterpret_cast<void*>(image+rva),bytes,size);
                return true;
            };
            check(fallback.transaction.apply(fallback.edits,read,write),"Fallback apply failed");
            check(fallback.restore(read,write),"Fallback restore failed");
            for(const auto& edit:fallback.edits)
                check(!memcmp(reinterpret_cast<const void*>(image+edit.rva),edit.original.data(),edit.size),
                    "Fallback restore left modified bytes");
        }
        VirtualFree(reinterpret_cast<void*>(image),0,MEM_RELEASE);
    }

    // 5b. FX capacity wire-width toggle (5 un1 <-> eventParm sites) + restore.
    {
        const auto image=reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr,0x4000000,MEM_RESERVE,PAGE_READWRITE));
        check(image!=0,"Reserve modeled FX image");
        fx_capacity::State fx;
        check(fx.prepare(image),"Prepare FX capacity manifest");
        for(const auto& edit:fx.edits) {
            commit_span(image,edit.rva,edit.size);
            memcpy(reinterpret_cast<void*>(image+edit.rva),edit.original.data(),edit.size);
        }
        auto read=[&](uint32_t rva,void* out,size_t size) {
            memcpy(out,reinterpret_cast<const void*>(image+rva),size);
            return true;
        };
        auto write=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
            memcpy(reinterpret_cast<void*>(image+rva),bytes,size);
            return true;
        };
        check(!fx.set_wire_expanded(false,read,write),"Inactive FX state allowed wire toggle");
        check(fx.transaction.apply(fx.edits,read,write),"Apply FX manifest");
        fx.active=true;
        check(fx.wire_expanded && fx.set_wire_expanded(true,read,write),"Idempotent wide FX wire toggle failed");

        check(fx.set_wire_expanded(false,read,write) && !fx.wire_expanded,"Toggle FX wire to un1 failed");
        for(const auto& edit:fx.edits) {
            const bool is_wire=std::find(fx_capacity::State::wire_rvas.begin(),
                fx_capacity::State::wire_rvas.end(),edit.rva)!=fx_capacity::State::wire_rvas.end();
            const auto& expected=is_wire?edit.original:edit.replacement;
            check(!memcmp(reinterpret_cast<const void*>(image+edit.rva),expected.data(),edit.size),
                "FX narrow wire toggle wrote wrong bytes or disturbed non-wire edit");
        }
        {
            const std::array manifests{capacity_guard_read::Manifest{fx.edits,&fx.transaction}};
            check(capacity_guard_read::disjoint(manifests),"FX manifest invalid during narrow wire mode");
            const auto& edit0=find_edit(fx.edits,fx_capacity::State::wire_rvas[0]);
            std::array<unsigned char,15> presented{};
            check(capacity_guard_read::original(edit0.rva,presented.data(),edit0.size,manifests,read) &&
                !memcmp(presented.data(),edit0.original.data(),edit0.size),
                "capacity_guard_read failed on narrow FX wire site");
        }
        // Tamper in narrow mode refuses re-widening and restore.
        *reinterpret_cast<unsigned char*>(image+0x1af7697)^=0xff;
        check(!fx.set_wire_expanded(true,read,write),"Tampered narrow FX site accepted re-widening");
        check(!fx.restore(read,write),"Tampered narrow FX site accepted restore");
        *reinterpret_cast<unsigned char*>(image+0x1af7697)^=0xff;

        // Partial write failure rolls back atomically.
        {
            size_t writes=0;
            auto failing_write=[&](uint32_t rva,const unsigned char* bytes,size_t size) {
                if(writes++==3)return false;
                return write(rva,bytes,size);
            };
            check(!fx.set_wire_expanded(true,read,failing_write) && !fx.wire_expanded,
                "Partial FX wire write failure was not refused");
            for(const uint32_t rva:fx_capacity::State::wire_rvas) {
                const auto& edit=find_edit(fx.edits,rva);
                check(!memcmp(reinterpret_cast<const void*>(image+rva),edit.original.data(),edit.size),
                    "Partial FX wire write failure did not roll back to un1");
            }
        }
        // Re-widen to eventParm, test tamper refusal, then restore from wide mode.
        check(fx.set_wire_expanded(true,read,write) && fx.wire_expanded,"Re-widen FX wire to eventParm failed");
        for(const uint32_t rva:fx_capacity::State::wire_rvas) {
            const auto& edit=find_edit(fx.edits,rva);
            check(!memcmp(reinterpret_cast<const void*>(image+rva),edit.replacement.data(),edit.size),
                "Re-widened FX wire site did not match eventParm replacement");
        }
        *reinterpret_cast<unsigned char*>(image+0x1eaef4)^=0xff;
        check(!fx.set_wire_expanded(false,read,write),"Tampered wide FX site accepted narrowing");
        check(!fx.restore(read,write),"Tampered wide FX site accepted restore");
        *reinterpret_cast<unsigned char*>(image+0x1eaef4)^=0xff;

        check(fx.restore(read,write) && !fx.active,"Restore FX manifest from wide wire mode failed");
        for(const auto& edit:fx.edits)
            check(!memcmp(reinterpret_cast<const void*>(image+edit.rva),edit.original.data(),edit.size),
                "FX restore from wide wire mode left modified bytes");

        // Re-apply, narrow to un1, and restore cleanly from narrow wire mode.
        check(fx.transaction.apply(fx.edits,read,write),"Re-apply FX manifest failed");
        fx.active=true;
        check(fx.set_wire_expanded(false,read,write) && !fx.wire_expanded,"Second FX narrow toggle failed");
        check(fx.restore(read,write) && !fx.active,"Restore FX manifest from narrow wire mode failed");
        for(size_t i=0;i<fx.edits.size();++i) {
            const auto& edit=fx.edits[i];
            check(!fx.transaction.owned[i] &&
                !memcmp(reinterpret_cast<const void*>(image+edit.rva),edit.original.data(),edit.size),
                "FX restore from narrow wire mode left owned or modified bytes");
        }
        VirtualFree(fx.storage,0,MEM_RELEASE);
        VirtualFree(reinterpret_cast<void*>(image),0,MEM_RELEASE);
    }
    std::cout<<"Far access passed "<<count<<" verified site forms in both builds, near RIP primary weapon tables, T7Overcharged signatures, fallback far stubs, and dynamic weapon/FX wire toggles.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
