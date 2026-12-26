#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include "address_range.hpp"
#include "weapon_auxiliary_profile.hpp"
#include "weapon_encoding.hpp"

namespace weapon_auxiliary {
inline constexpr unsigned original_slots = 512;
// A registration can add its base header plus 64 unique-attachment headers to
// the first list. The projectile list has a base header plus 16 groups of four
// attachment variants. Display-name definitions add at most one per weapon.
// These are pointer-list indexes, not packed/network Weapon values.
inline constexpr std::array<unsigned,3> registration_rows{65, 1, 65};
inline constexpr std::array<uint32_t,3> native_tables{0x19be74a0, 0x19be84a0, 0x19be94b0};
inline constexpr std::array<uint32_t,3> native_counts{0x19be749c, 0x19be94a0, 0x19be94a4};
// Steam 24784313 rewrites bytes between two native functions before any mod
// is loaded: its .pdata ends one at 0x266e18a and starts the next at 0x266e190.
// Steam 21201493 has the same non-function gap 0x6c0 lower and was seen to
// fail this guard in one session. Compare every byte of the surrounding
// functions and skip only that gap on each build.
inline constexpr uint32_t current_mutable_gap = 0x266e18a;
inline constexpr uint32_t legacy_mutable_gap = 0x266e84a;
inline constexpr size_t mutable_gap_size = 6;
static_assert(current_mutable_gap >= guard_current &&
    current_mutable_gap + mutable_gap_size <= guard_current + guard_size);
static_assert(legacy_mutable_gap - guard_legacy == current_mutable_gap - guard_current);
inline constexpr size_t capacity(unsigned table) {
    return size_t{weapon_encoding::Expanded::slots} * registration_rows[table];
}
inline constexpr size_t offset(unsigned table) {
    size_t result = 0;
    for(unsigned i = 0; i < table; ++i)result += capacity(i) * sizeof(void*);
    return result;
}
inline constexpr size_t storage_size = offset(3);
static_assert(storage_size == 68681728);
static_assert(capacity(0) < INT32_MAX && capacity(2) < INT32_MAX);

struct State {
    static constexpr size_t native_range_count = 1 + native_tables.size();
    std::array<unsigned char,guard_size> original{};
    std::array<native_compat::AddressRange,6> ranges{};
    size_t published_range_count{native_range_count + 1};
    uint32_t guard_rva{};

    void prepare(uintptr_t image, bool legacy, uintptr_t storage, uintptr_t near_tables = 0, size_t near_tables_size = 0) {
        guard_rva = legacy ? guard_legacy : guard_current;
        const auto hex = legacy ? guard_legacy_hex : guard_current_hex;
        const auto digit = [](char value) {return value <= '9' ? value-'0' : value-'a'+10;};
        for(size_t i = 0; i < original.size(); ++i)
            original[i] = static_cast<unsigned char>((digit(hex[i*2]) << 4) | digit(hex[i*2+1]));
        ranges[0] = {image+guard_rva, image+guard_rva+guard_size};
        for(unsigned i = 0; i < native_tables.size(); ++i)
            ranges[i+1] = {image+native_tables[i], image+native_tables[i]+original_slots*sizeof(void*)};
        ranges[4] = {storage,storage+storage_size};
        if(near_tables && near_tables_size) {
            ranges[5] = {near_tables,near_tables+near_tables_size};
            published_range_count = 6;
        } else {
            ranges[5] = {};
            published_range_count = 5;
        }
    }

    template<class Read> bool supported(Read&& read) const {
        std::array<unsigned char,guard_size> current{};
        if(!guard_rva || !read(guard_rva,current.data(),current.size()))return false;
        return first_difference(current)==guard_size;
    }
    // Index of the first guarded byte that differs, or guard_size if none.
    size_t first_difference(const std::array<unsigned char,guard_size>& current) const {
        const auto gap = static_cast<size_t>(current_mutable_gap-guard_current);
        for(size_t i = 0; i < guard_size; ++i)
            if(current[i]!=original[i] && (i<gap || i>=gap+mutable_gap_size))return i;
        return guard_size;
    }

    // Counts stay at their native addresses. Their original reset runs and all
    // eleven pointer producers/consumers move in the owning weapon transaction.
    template<class Read> bool capture(unsigned char* storage, Read&& read) const {
        std::array<unsigned,3> counts{};
        for(unsigned i = 0; i < counts.size(); ++i)
            if(!read(native_counts[i],&counts[i],sizeof(counts[i])) || counts[i]>original_slots)return false;
        for(unsigned i = 0; i < counts.size(); ++i)
            if(!read(native_tables[i],storage+offset(i),original_slots*sizeof(void*)))return false;
        return true;
    }

    // A startup rollback cannot shrink a live registry that has grown past the
    // original contract. Keep its owned patches/storage resident on refusal.
    template<class Read,class Write> bool restore_storage(const unsigned char* storage, Read&& read, Write&& write) const {
        for(const auto address:native_counts) {
            unsigned count{};
            if(!read(address,&count,sizeof(count)) || count>original_slots)return false;
        }
        for(unsigned i = 0; i < native_tables.size(); ++i)
            if(!write(native_tables[i],storage+offset(i),original_slots*sizeof(void*)))return false;
        return true;
    }

    // Set once the weapon transaction has run with the owned storage; it stays
    // set after a rollback, when a thread may still hold a pointer into it.
    bool storage_published{};

    // Before that, no game code knows the owned storage's address, so a stack
    // value inside it is only coincidence (a seen case: two packed ints, -4
    // and 488, read as 0x1e8fffffffc). Checking it then made the expansion
    // depend on where VirtualAlloc happened to place the storage, so the
    // network layout could differ between two co-op players.
    template<class Threads> bool quiescent(Threads& threads) const {
        return threads.outside(std::span(ranges).first(storage_published?published_range_count:native_range_count),true);
    }
};
}
