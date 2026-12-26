#pragma once
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include "compat_sites.hpp"

namespace native_compat {
inline constexpr unsigned char signatures[3][8]={
    {0x8b,0x0c,0x8b,0x33,0x0c,0x82},
    {0x8b,0x0c,0x8b,0xf7,0xd9,0x03,0x0c,0x82},
    {0x8b,0x04,0x82,0x8b,0x14,0x8b}
};
inline constexpr unsigned char replacements[3][8]={
    {0x48,0x31,0xc9,0x90,0x90,0x90},
    {0x48,0x31,0xc9,0x90,0x90,0x90,0x90,0x90},
    {0x48,0x31,0xc0,0x48,0x31,0xd2}
};
// CleanOps 2.5.3 uses the same memory operand for both inputs: x ^ x and
// -x + x leave ECX zero. Recognized explicitly so logs can name the owner.
inline constexpr unsigned char cleanops_replacements[2][8]={
    {0x8b,0x0c,0x82,0x33,0x0c,0x82},
    {0x8b,0x0c,0x82,0xf7,0xd9,0x03,0x0c,0x82}
};
inline constexpr size_t length(unsigned kind){return kind==2?8:6;}
// The executable hash is verified before any site is inspected, so bytes that
// are neither original nor ours can only come from another runtime patcher
// (T7, CleanOps, a client). Those sites are shared with their owner: never
// written, never rolled back. This keeps future patcher releases working.
enum class SiteState { original, compatible, compatible_cleanops, foreign, unknown, unreadable };
enum class PatchError { none, unknown_bytes, unreadable, write_failed, active_transaction };

// No allocation occurs here: the caller can hold the game's threads suspended.
// A recognized patch is shared with its existing owner, never claimed or undone.
template<size_t N> struct Transaction {
    std::array<bool,N> owned{};
    std::array<SiteState,N> observed{};
    size_t applied{},reused{},cleanops{},foreign{};
    unsigned first_foreign_rva{};
    unsigned failed_rva{};
    PatchError error{PatchError::none};
    bool rollback_ok{true};

    bool owns_any() const noexcept {
        for(const bool value:owned)if(value)return true;
        return false;
    }
    bool owns_all() const noexcept {
        for(const bool value:owned)if(!value)return false;
        return true;
    }

    template<class Read> static SiteState inspect(const CompatSite& site,Read& read) {
        if(site.kind<1 || site.kind>3)return SiteState::unknown;
        unsigned char bytes[8]{};
        if(!read(site.rva,bytes,length(site.kind)))return SiteState::unreadable;
        if(!memcmp(bytes,signatures[site.kind-1],length(site.kind)))return SiteState::original;
        if(!memcmp(bytes,replacements[site.kind-1],length(site.kind)))return SiteState::compatible;
        if(site.kind<=2 && !memcmp(bytes,cleanops_replacements[site.kind-1],length(site.kind)))return SiteState::compatible_cleanops;
        return SiteState::foreign;
    }
    template<class Read,class Write> bool rollback(std::span<const CompatSite,N> sites,Read& read,Write& write) {
        bool ok=true;
        for(size_t i=N;i-->0;)if(owned[i]) {
            const auto state=inspect(sites[i],read);
            if(state==SiteState::original)owned[i]=false;
            else if(state==SiteState::compatible && write(sites[i].rva,signatures[sites[i].kind-1],length(sites[i].kind)))owned[i]=false;
            else ok=false; // Restore only our exact encoding; preserve later changes, even recognized ones.
        }
        return ok;
    }
    template<class Read,class Write> bool apply(std::span<const CompatSite,N> sites,Read& read,Write& write) {
        for(bool value:owned)if(value){error=PatchError::active_transaction;return false;}
        applied=reused=cleanops=foreign=0;failed_rva=first_foreign_rva=0;error=PatchError::none;rollback_ok=true;
        // Validate the complete set before writing anything, including mixed
        // original/prepatched states left by a compatible native patch.
        for(size_t i=0;i<N;i++) {
            observed[i]=inspect(sites[i],read);
            if(observed[i]==SiteState::unknown || observed[i]==SiteState::unreadable) {
                failed_rva=sites[i].rva;
                error=observed[i]==SiteState::unreadable?PatchError::unreadable:PatchError::unknown_bytes;
                return false;
            }
            if(observed[i]==SiteState::compatible || observed[i]==SiteState::compatible_cleanops)++reused;
            if(observed[i]==SiteState::compatible_cleanops)++cleanops;
            if(observed[i]==SiteState::foreign){if(!foreign++)first_foreign_rva=sites[i].rva;}
        }
        for(size_t i=0;i<N;i++)if(observed[i]==SiteState::original) {
            // Include the current site if a write copies bytes but cannot
            // restore its page protection. Rollback inspects it again.
            owned[i]=true;
            if(!write(sites[i].rva,replacements[sites[i].kind-1],length(sites[i].kind))) {
                failed_rva=sites[i].rva;error=PatchError::write_failed;
                rollback_ok=rollback(sites,read,write);return false;
            }
            ++applied;
        }
        return true;
    }
};
}
