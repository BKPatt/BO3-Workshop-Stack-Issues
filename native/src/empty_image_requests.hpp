#pragma once
#include "empty_image_profile.hpp"
#include "address_range.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <atomic>
#include <stdexcept>

// Missing XPAK data can legitimately leave a streamed image with no parts
// (part count at header+0xa0). BO3 still requests part zero of such an image:
// the request-quality path floors its mip count to one, and every demand
// producer marks part zero unconditionally: the general and decal producers,
// the per-material walker that model LODs use, and the mark-and-test helpers.
// A part no XPAK can supply then stays required, so load progress never
// completes (a warm map load stuck at 0.41 with four zero-part images still
// required). The native failure path then
// wraps the byte count to 255 and a later reindex walks past the image's
// parts, overwriting neighbouring image headers (seen as a name-lookup fault
// in DB_FindXAssetEntry on a later map load). For an empty image only, each
// site takes the branch its own routine already uses to reject a request.
// Nonempty images keep the original comparison and flags; no header, worklist,
// residency bit or progress value is written.
namespace empty_image {
struct Site {uint32_t rva;uint8_t size;std::array<unsigned char,15> bytes;uint8_t header_reg;unsigned char empty_value;bool empty_equal;};
// header_reg: the x86 register number (0 RAX, 1 RCX, 2 RDX, 8 R8, 9 R9).
// After the bridge, an empty image leaves ZF so that the following native
// branch rejects: general producer JE (ZF=1), decal producer JNE (ZF=0),
// request quality JE to the clamping path (ZF=0). The material walker and
// mark-and-test sites JE to the branch each already takes for an image that
// is not streamed (no request; the helpers report it resident).
inline constexpr std::array<Site,8> sites{{ // Ascending, as transactions require.
    {0x1cf8c12,7,{0x80,0xb9,0xd2,0,0,0,0},1,0,true},
    {0x1cf8d12,7,{0x80,0xb9,0xd2,0,0,0,0},1,0,true},
    {0x1cf8e5f,7,{0x80,0xb8,0xd2,0,0,0,0},0,0,true},
    {0x1cf8fbf,7,{0x80,0xb8,0xd2,0,0,0,0},0,0,true},
    {0x1cfa250,7,{0x80,0xb9,0xd2,0,0,0,0},1,0,true},
    {0x1cfa423,8,{0x41,0x80,0xb9,0xd2,0,0,0,0},9,0,true},
    {0x1cfd776,7,{0x80,0xba,0xd2,0,0,0,2},2,1,false},
    {0x1d009cc,8,{0x41,0x80,0xb8,0xbd,0,0,0,0},8,1,false},
}};
static_assert(profile::guards_21201493.size()==sites.size() && profile::guards_24784313.size()==sites.size());
inline constexpr uint32_t part_count_offset=0xa0;

inline uintptr_t bridge(native_bridge::Code& code,const Site& site) {
    // cmp byte [reg+0xa0],0 ; jne original ; cmp byte [reg+0xa0],empty ; ret ;
    // original: <native cmp> ; ret
    native_bridge::Bytes out;
    const auto compare=[&](unsigned char value) {
        // cmp byte [reg+disp32],imm8 (80 /7); RSP/R12 would need a SIB byte.
        if(site.header_reg>15 || (site.header_reg&7)==4)throw std::runtime_error("Empty-image site register unsupported");
        if(site.header_reg>=8)out.push_back(0x41);
        out.add({0x80,static_cast<unsigned char>(0xb8+(site.header_reg&7))});
        out.number<uint32_t>(part_count_offset);out.push_back(value);
    };
    compare(0);out.add({0x75,0});const auto skip=out.size()-1;
    compare(site.empty_value);out.add({0xc3});
    out[skip]=static_cast<unsigned char>(out.size()-skip-1);
    out.insert(out.end(),site.bytes.begin(),site.bytes.begin()+site.size);out.add({0xc3});
    return code.function(out);
}

struct State {
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    std::array<native_compat::AddressRange,sites.size()> ranges{};
    bool quiescent(native_compat::PausedThreads& threads) const {return image && threads.outside(ranges,true);}
    // read(absolute address, out, size); other components' owned edits may be
    // presented as their original bytes by the caller.
    template<class Read> bool validate_guards(Read& read) {
        failed_guard=0;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
        std::array<unsigned char,512> scratch{};
        for(const auto& guard:guards) {
            if(guard.size>scratch.size() || !read(image+guard.rva,scratch.data(),guard.size) ||
               memcmp(scratch.data(),bytes.data()+guard.offset,guard.size)) {failed_guard=guard.rva;return false;}
        }
        return image && edits.size()==sites.size();
    }
    template<class ReadAbsolute,class Read,class Write>
    bool apply(ReadAbsolute& absolute,Read& read,Write& write) {
        if(active.load() || !validate_guards(absolute) || !transaction.apply(edits,read,write))return false;
        active.store(true);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(!transaction.restore(edits,read,write))return false;
        active.store(false);return true;
    }
    bool prepare(uintptr_t base,bool old) {
        if(image || !base || !code.prepare(base))return false;
        image=base;legacy=old;
        const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
        for(size_t i=0;i<guards.size();++i)ranges[i]={base+guards[i].rva,base+guards[i].rva+guards[i].size};
        for(const auto& site:sites) {
            weapon_patch::Edit edit{};edit.rva=site.rva;edit.size=site.size;edit.original=site.bytes;
            edit.replacement.fill(0x90);edit.replacement[0]=0xe8;
            const auto target=bridge(code,site);
            const auto delta=static_cast<intptr_t>(target)-static_cast<intptr_t>(base+site.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("Empty-image bridge outside relative reach");
            const auto value=static_cast<int32_t>(delta);memcpy(edit.replacement.data()+1,&value,4);
            edits.push_back(edit);
        }
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
};
}
