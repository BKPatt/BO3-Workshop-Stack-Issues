#pragma once

#include <windows.h>
#include "near_memory.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "weapon_patch_transaction.hpp"
#include "paused_threads.hpp"

namespace bg_cache_capacity {

// Only the client FX table grows. Every other BG-cache category keeps its
// native rows, size and config-string range:
//  - Relocating the trigger (hint) string rows and shifting the localized and
//    debug config strings left interaction prompts blank, or showing only
//    "New", from round 1 with 78 hint strings in use (GitHub #22, AAE).
//  - Trigger strings are also stored in one byte per entity (setHintString at
//    0x1ab0000 writes [ent+0x1eb]), with 0xff meaning "no hint", so the
//    category cannot pass 255 entries.
//  - Trigger, localized and debug strings travel as config strings from
//    0x1af to the checksum slot 0xca9, and the client's BG-cache checksum
//    (0xa71a0) covers their rows, so any other layout disconnects a stock
//    client with "Client/Server Index Mismatch".
//  - FX indexes travel in 8-bit event fields.
inline constexpr size_t bank_stride = 0x45fe00;
inline constexpr uintptr_t original_root = 0x36051f0;
inline constexpr uintptr_t original_types = 0x3256720;

// Client FX (BG-cache type 0x1b) is client-only: it has no config-string
// namespace and is not part of the checksum.  Its native 1024-row table in
// each bank is relocated to owned storage at the same bank stride, so the
// native (bank * 0x45fe0 + index) * 16 row arithmetic stays valid.
inline constexpr unsigned original_client_fx_slots = 0x400;
inline constexpr unsigned client_fx_slots = 0x2000;
inline constexpr size_t client_fx_row_size = 0x10;
inline constexpr uintptr_t original_client_fx_rows = 0x3648df0;
static_assert(original_client_fx_rows == original_root + 0x43c00);

// Bank 0's rows begin the storage and bank 1's begin one native bank stride
// later.  The unused gap is deliberate: all existing bank arithmetic remains
// valid after the row references are redirected to this owned allocation.
inline constexpr size_t client_fx_bytes = client_fx_slots * client_fx_row_size;
inline constexpr size_t storage_size = bank_stride + client_fx_bytes;
static_assert(client_fx_bytes <= bank_stride);

struct Relocation {
    uint32_t current, legacy;
    std::array<unsigned char, 7> original;
    bool relative;
    uint32_t storage_offset;
};

// Both supported Steam profiles have the same BG-cache instructions.  The
// profile fields are retained so an address/profile mismatch still fails
// closed in the same way as the other capacity bridges.
//
// Client FX release, index lookups, registration, bank comparison and the
// overflow diagnostic dump.  These are every reference to the rows.
inline constexpr Relocation relocations[]{
    {0xa4559, 0xa4559, {0x4c, 0x8d, 0x05, 0x90, 0x48, 0x5a, 0x03}, true, 0},
    {0xa7720, 0xa7720, {0x48, 0x8d, 0x0d, 0xc9, 0x16, 0x5a, 0x03}, true, 0},
    {0xa7737, 0xa7737, {0x48, 0x8d, 0x05, 0xb2, 0x16, 0x5a, 0x03}, true, 0},
    {0xa7773, 0xa7773, {0x48, 0x8d, 0x0d, 0x76, 0x16, 0x5a, 0x03}, true, 0},
    {0xa8dfb, 0xa8dfb, {0x4c, 0x8d, 0x05, 0xee, 0xfd, 0x9f, 0x03}, true, bank_stride},
    {0xa8e02, 0xa8e02, {0x48, 0x8d, 0x15, 0xe7, 0xff, 0x59, 0x03}, true, 0},
    {0xa9f5a, 0xa9f5a, {0x48, 0x8d, 0x0d, 0x8f, 0xee, 0x59, 0x03}, true, 0},
    {0xa9538, 0xa9538, {0x48, 0x81, 0xc5, 0x08, 0x3c, 0x04, 0x00}, false, 8},
};

// Client FX release, registration, bank comparison and diagnostic dump counts,
// plus both client-script validity checks (1..count-1).  Every count is
// patched together with the relocated rows.
inline constexpr weapon_patch::Edit fixed[]{
    {0xa456a, 6, {0x41, 0xb9, 0x00, 0x04, 0x00, 0x00}, {0x41, 0xb9, 0x00, 0x20, 0x00, 0x00}},
    {0xa7748, 6, {0x41, 0xb9, 0x00, 0x04, 0x00, 0x00}, {0x41, 0xb9, 0x00, 0x20, 0x00, 0x00}},
    {0xa8e10, 6, {0x41, 0xb9, 0x00, 0x04, 0x00, 0x00}, {0x41, 0xb9, 0x00, 0x20, 0x00, 0x00}},
    {0xa9f73, 6, {0x41, 0xb9, 0x00, 0x04, 0x00, 0x00}, {0x41, 0xb9, 0x00, 0x20, 0x00, 0x00}},
    {0xa957a, 6, {0x81, 0xfb, 0x00, 0x04, 0x00, 0x00}, {0x81, 0xfb, 0x00, 0x20, 0x00, 0x00}},
    {0x36945b, 6, {0x81, 0xf9, 0xfe, 0x03, 0x00, 0x00}, {0x81, 0xf9, 0xfe, 0x1f, 0x00, 0x00}},
    {0x3b8c57, 6, {0x81, 0xf9, 0xfe, 0x03, 0x00, 0x00}, {0x81, 0xf9, 0xfe, 0x1f, 0x00, 0x00}},
};
static_assert(client_fx_slots == 0x2000, "Client FX immediates encode 0x2000");

inline constexpr size_t edit_count = std::size(relocations) + std::size(fixed);
static_assert(edit_count == 15);

template<class Os>
unsigned char* allocate_storage_with(const Os& os, uintptr_t image, bool legacy = false) noexcept {
    if(!image)return nullptr;
    constexpr uintptr_t preferred_first = 0x20000000;
    constexpr uintptr_t preferred_last = 0x60000000;
    if(image <= UINTPTR_MAX - (preferred_last + storage_size)) {
        if(auto* memory = static_cast<unsigned char*>(
                near_memory::allocate_with(os, image + preferred_first, image + preferred_last,
                                           image + preferred_last + storage_size, storage_size,
                                           MEM_RESERVE | MEM_COMMIT))) {
            return memory;
        }
    }
    uintptr_t min_rel_origin = UINTPTR_MAX;
    uintptr_t max_rel_origin = 0;
    for(const auto& site : relocations) {
        const uint32_t rva = legacy ? site.legacy : site.current;
        const uintptr_t off = site.relative ? (uintptr_t{rva} + 7) : original_root;
        if(off < min_rel_origin)min_rel_origin = off;
        if(off > max_rel_origin)max_rel_origin = off;
    }
    if(image > UINTPTR_MAX - max_rel_origin)return nullptr;
    const uintptr_t origin_min = image + min_rel_origin;
    const uintptr_t origin_max = image + max_rel_origin;
    constexpr uintptr_t reach = 0x7ff00000;
    const uintptr_t low = origin_max > reach
        ? std::max<uintptr_t>(near_memory::granularity, origin_max - reach)
        : near_memory::granularity;
    const uintptr_t limit = origin_min <= UINTPTR_MAX - reach
        ? origin_min + reach
        : (UINTPTR_MAX & ~(near_memory::granularity - 1));
    const size_t span = (storage_size + 0xfff) & ~size_t{0xfff};
    if(limit <= low || span >= limit - low)return nullptr;
    return static_cast<unsigned char*>(
        near_memory::allocate_with(os, low, limit - storage_size, limit,
                                   storage_size, MEM_RESERVE | MEM_COMMIT));
}

inline unsigned char* allocate_storage(uintptr_t image, bool legacy = false) noexcept {
    return allocate_storage_with(near_memory::Windows{}, image, legacy);
}

struct State {
    unsigned char* storage{};
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    bool active{};

    unsigned char* client_fx(unsigned bank) const {
        return storage + bank * bank_stride;
    }

    template<class Os>
    bool prepare_with(const Os& os, uintptr_t image, bool legacy) {
        if(storage)return false;
        storage = allocate_storage_with(os, image, legacy);
        if(!storage)return false;

        edits.assign(std::begin(fixed), std::end(fixed));
        for(const auto& site : relocations) {
            weapon_patch::Edit edit{legacy ? site.legacy : site.current, 7, {}, {}};
            std::copy(site.original.begin(), site.original.end(), edit.original.begin());
            edit.replacement = edit.original;
            const auto target = static_cast<int64_t>(reinterpret_cast<uintptr_t>(storage) + site.storage_offset);
            const auto origin = static_cast<int64_t>(image + (site.relative ? uintptr_t{edit.rva} + 7 : original_root));
            const auto distance = target - origin;
            if(distance < INT32_MIN || distance > INT32_MAX)return false;
            const auto displacement = static_cast<int32_t>(distance);
            memcpy(edit.replacement.data() + 3, &displacement, sizeof(displacement));
            edits.push_back(edit);
        }
        std::sort(edits.begin(), edits.end(), [](const auto& a, const auto& b) { return a.rva < b.rva; });

        // Protect the original client FX rows and every patched routine while
        // threads are migrated.
        for(unsigned bank = 0; bank < 2; ++bank) {
            const auto start = image + original_client_fx_rows + bank * bank_stride;
            ranges.push_back({start, start + original_client_fx_slots * client_fx_row_size});
        }
        ranges.push_back({image + 0xa3000, image + 0xab300});
        ranges.push_back({image + 0x369440, image + 0x369470});
        ranges.push_back({image + 0x3b8c40, image + 0x3b8c70});
        return weapon_patch::Transaction::valid(edits);
    }

    bool prepare(uintptr_t image, bool legacy) {
        return prepare_with(near_memory::Windows{}, image, legacy);
    }

    bool quiescent(native_compat::PausedThreads& threads) const {
        return storage && !ranges.empty() && threads.outside(ranges, true);
    }

    template<class Read>
    bool supported(Read& read) const {
        if(!storage || active || edits.size() != edit_count)return false;
        std::array<unsigned char, 15> bytes{};
        for(const auto& edit : edits)
            if(!read(edit.rva, bytes.data(), edit.size) ||
                memcmp(bytes.data(), edit.original.data(), edit.size))return false;
        return true;
    }

    template<class Read>
    bool capture(Read& read) {
        if(!storage || active || !supported(read))return false;
        for(unsigned bank = 0; bank < 2; ++bank) {
            memset(client_fx(bank), 0, client_fx_bytes);
            if(!read(static_cast<unsigned>(original_client_fx_rows + bank * bank_stride), client_fx(bank),
                original_client_fx_slots * client_fx_row_size))return false;
        }
        return true;
    }

    bool capture(uintptr_t image) {
        auto read = [&](uintptr_t rva, void* target, size_t size) {
            SIZE_T count{};
            return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(image + rva), target, size, &count) &&
                count == size;
        };
        return capture(read);
    }

    void reset(int bank) {
        if(active && bank >= 0 && bank < 2)memset(client_fx(static_cast<unsigned>(bank)), 0, client_fx_bytes);
    }
};

}
