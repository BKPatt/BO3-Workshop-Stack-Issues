#pragma once
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <atomic>
#include <span>

namespace xpak_image_contract {
// Exact image-owned instructions superseded by the coordinated full-width
// XPAK key writer/comparators. This is an ownership transfer, not a guard mask.
inline constexpr std::array<uint32_t,9> image_sites{
    0x1d0061c,0x1d0ab6f,0x1d0ab77,0x1d0ac00,0x1d0ac08,
    0x1d0ac6a,0x1d0ac72,0x1d0acea,0x1d0acf2};
struct Owner {
    uintptr_t image{},keys{};
    uint32_t key_count{};
    bool legacy{};
    std::span<const weapon_patch::Edit> edits;
    const weapon_patch::Transaction* transaction{};
    const std::atomic<bool>* active{};
    bool covers(const weapon_patch::Edit& image_edit) const {
        if(!image || !keys || !transaction || !active || edits.empty())return false;
        for(uint32_t offset=0;offset<image_edit.size;++offset) {
            const auto at=image_edit.rva+offset;
            const auto found=std::find_if(edits.begin(),edits.end(),[&](const auto& e){return at>=e.rva && at-e.rva<e.size;});
            if(found==edits.end() || found->original[at-found->rva]!=image_edit.original[offset])return false;
        }
        return true;
    }
    template<class Read> bool ready(Read& read) const {
        if(!active || !active->load(std::memory_order_acquire) || !transaction || transaction->owned.size()<edits.size())return false;
        std::array<unsigned char,15> actual{};
        size_t delegated_count{};
        for(size_t i=0;i<edits.size();++i) {
            const auto& e=edits[i];
            const bool delegated=std::any_of(image_sites.begin(),image_sites.end(),[&](auto at){return e.rva<=at && at<e.rva+e.size;}) || e.rva==0x1d0061f;
            if(delegated) {
                ++delegated_count;
                if(!transaction->owned[i] || !e.size || e.size>actual.size() ||
                    !read(e.rva,actual.data(),e.size) || memcmp(actual.data(),e.replacement.data(),e.size))return false;
            }
        }
        return delegated_count==10;
    }
};
}
