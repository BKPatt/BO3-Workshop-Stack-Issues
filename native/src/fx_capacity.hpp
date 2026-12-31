#pragma once

#include <windows.h>
#include "near_memory.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "weapon_patch_transaction.hpp"
#include "paused_threads.hpp"

// The networked BG-cache 'fx' category (type 0x18) has 256 rows per bank, so
// a map plus several mods could stop with "Exceeded '256' items for type
// 'fx'" (Town Reimagined with nine mods needed 267). This raises it to 1,000
// rows; index 0 stays reserved, so 999 effects fit.
//
// The index reaches clients through three paths, all widened together:
//  - PlayFX and PlayFXOnCamera temp events store it in eventParm (+0x198),
//    which the entity tables already send with 57 bits; only the server's
//    `movzx eax,dil` truncated it, and the client accepts 1..1023.
//  - Persistent fx entities (SpawnFX eType 8, PlayLoopedFX eType 9) and the
//    dynent temp event (0x6b) stored it in the one-byte un1 (+0x1eb). They
//    now store it in their eventParm instead, and the two client readers read
//    16 bits of it. The client event code saves and restores a persistent
//    entity's eventParm around its events.
//  - PlayFXOnTag sends "%03d<tag>" config strings: three decimal digits, so
//    the index stays below 1,000. Both the server's precache check and the
//    client's limit check accept 1..999.
// Server and client compute the BG-cache checksum (0xa71a0) over rows 0..255;
// the checksum hook folds in every used row from 256 on with the engine's own
// hash, so a stack that stays within 256 effects keeps the native checksum.
// Every player needs this layout ("f" in the Stack network layout).
namespace fx_capacity {
inline constexpr size_t bank_stride = 0x45fe00;
inline constexpr uintptr_t original_root = 0x36051f0;
inline constexpr uintptr_t original_rows = original_root + 0x42c00;
static_assert(original_rows == 0x3647df0);
inline constexpr unsigned original_slots = 0x100;
inline constexpr unsigned slots = 1000;
inline constexpr size_t row_size = 0x10;
// The fx-entity readers take 16 bits and the asset getter has no bound, so
// each bank owns 65,536 zeroed rows: any 16-bit index stays inside storage.
inline constexpr unsigned storage_rows = 0x10000;
inline constexpr size_t bank_bytes = storage_rows * row_size;
inline constexpr size_t storage_size = bank_stride + bank_bytes;
static_assert(bank_bytes <= bank_stride);

inline constexpr uint32_t checksum_rva = 0xa71a0;
// mov [rsp+8],rbx; mov [rsp+0x10],rbp; mov [rsp+0x18],rsi
inline constexpr char checksum_entry[] = "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18";
inline constexpr size_t checksum_entry_size = sizeof(checksum_entry) - 1;
// The checksum's first hash call; its target is the engine hash (it differs
// between builds): uint32_t hash(const void* bytes, int size, uint32_t seed).
// mov r8d,eax; mov edx,4; mov rcx,rbx; call rel32
inline constexpr uint32_t hash_context_rva = 0xa71f0;
inline constexpr std::array<unsigned char, 12> hash_call_context{
    0x44, 0x8b, 0xc0, 0xba, 0x04, 0x00, 0x00, 0x00, 0x48, 0x8b, 0xcb, 0xe8};
inline constexpr uint32_t hash_call_rva = hash_context_rva + 11;
// Resolves the hash target from the verified call, or 0.
inline uintptr_t hash_target(uintptr_t image, const unsigned char* context, int32_t displacement) {
    if(memcmp(context, hash_call_context.data(), hash_call_context.size()))return 0;
    return image + hash_call_rva + 5 + intptr_t(displacement);
}

struct Relocation {
    uint32_t rva;
    std::array<unsigned char, 7> original;
    bool relative;
    uint32_t storage_offset;
};

// Every reference to the fx rows: release, asset getter, index lookup, name
// getter, bank comparison and dump, registration; then the overflow dump and
// the checksum loop, which address the rows from the bank root.
inline constexpr Relocation relocations[]{
    {0xa4279, {0x4c, 0x8d, 0x05, 0x70, 0x3b, 0x5a, 0x03}, true, 0},
    {0xa7e20, {0x48, 0x8d, 0x0d, 0xc9, 0xff, 0x59, 0x03}, true, 0},
    {0xa7e37, {0x48, 0x8d, 0x05, 0xb2, 0xff, 0x59, 0x03}, true, 0},
    {0xa7e73, {0x48, 0x8d, 0x0d, 0x76, 0xff, 0x59, 0x03}, true, 0},
    {0xa8d8f, {0x4c, 0x8d, 0x05, 0x5a, 0xee, 0x9f, 0x03}, true, bank_stride},
    {0xa8d96, {0x48, 0x8d, 0x15, 0x53, 0xf0, 0x59, 0x03}, true, 0},
    {0xaa16a, {0x48, 0x8d, 0x0d, 0x7f, 0xdc, 0x59, 0x03}, true, 0},
    {0xa9485, {0x48, 0x81, 0xc5, 0x08, 0x2c, 0x04, 0x00}, false, 8},
    {0xa72c9, {0x48, 0x8d, 0x9e, 0x08, 0x2c, 0x04, 0x00}, false, 8},
};

// Row counts (release, lookup, bank dump, registration, overflow dump), the
// network producers and the client consumers. Same RVAs and bytes on both
// Steam profiles.
inline constexpr weapon_patch::Edit fixed[]{
    {0xa428a, 6, {0x41, 0xb9, 0x00, 0x01, 0x00, 0x00}, {0x41, 0xb9, 0xe8, 0x03, 0x00, 0x00}},
    {0xa7e48, 6, {0x41, 0xb9, 0x00, 0x01, 0x00, 0x00}, {0x41, 0xb9, 0xe8, 0x03, 0x00, 0x00}},
    {0xa8da4, 6, {0x41, 0xb9, 0x00, 0x01, 0x00, 0x00}, {0x41, 0xb9, 0xe8, 0x03, 0x00, 0x00}},
    {0xa94ca, 6, {0x81, 0xfb, 0x00, 0x01, 0x00, 0x00}, {0x81, 0xfb, 0xe8, 0x03, 0x00, 0x00}},
    {0xaa183, 6, {0x41, 0xb9, 0x00, 0x01, 0x00, 0x00}, {0x41, 0xb9, 0xe8, 0x03, 0x00, 0x00}},
    // Client: fx entity (eType 8/9) reads eventParm's low 16 bits, not un1.
    {0x1eaef4, 7, {0x0f, 0xb6, 0x97, 0xe3, 0x05, 0x00, 0x00}, {0x0f, 0xb7, 0x97, 0x90, 0x05, 0x00, 0x00}},
    // Client: dynent event 0x6b reads eventParm's low 16 bits.
    {0x7b5a4d, 7, {0x0f, 0xb6, 0x91, 0xeb, 0x01, 0x00, 0x00}, {0x0f, 0xb7, 0x91, 0x98, 0x01, 0x00, 0x00}},
    // Client: PlayFXOnTag accepts 1..999.
    {0x7f90ad, 5, {0x3d, 0xff, 0x00, 0x00, 0x00}, {0x3d, 0xe6, 0x03, 0x00, 0x00}},
    // Server: CreateDynEnt event 0x6b stores the index in eventParm.
    {0x1a7bc77, 6, {0x88, 0x98, 0xeb, 0x01, 0x00, 0x00}, {0x89, 0x98, 0x98, 0x01, 0x00, 0x00}},
    // Server: PlayFX and PlayFXOnCamera keep the whole index.
    {0x1af2e64, 4, {0x40, 0x0f, 0xb6, 0xc7}, {0x89, 0xf8, 0x66, 0x90}},
    {0x1af3114, 4, {0x40, 0x0f, 0xb6, 0xc7}, {0x89, 0xf8, 0x66, 0x90}},
    // Server: PlayFXOnTag accepts 1..999 ("%03d").
    {0x1af3338, 5, {0x3d, 0xfe, 0x00, 0x00, 0x00}, {0x3d, 0xe6, 0x03, 0x00, 0x00}},
    // Server: PlayLoopedFX and SpawnFX store the index in eventParm.
    {0x1af368c, 7, {0x40, 0x88, 0xbb, 0xeb, 0x01, 0x00, 0x00}, {0x89, 0xbb, 0x98, 0x01, 0x00, 0x00, 0x90}},
    {0x1af7697, 7, {0x40, 0x88, 0xb3, 0xeb, 0x01, 0x00, 0x00}, {0x89, 0xb3, 0x98, 0x01, 0x00, 0x00, 0x90}},
};
static_assert(slots == 0x3e8, "Row-count immediates encode 1000");
static_assert(slots - 1 == 0x3e7 && 0x3e6 == slots - 2, "Index checks take index-1 <= 998");

inline constexpr size_t edit_count = std::size(relocations) + std::size(fixed);
static_assert(edit_count == 23);

// Network fields that carry the index: every fx table must send eventParm
// (8 bytes at +0x198) with at least 16 bits, and nothing else may overlap it.
inline constexpr int32_t event_parm_offset = 0x198, event_parm_size = 8;
struct NetField {uint64_t name{};int32_t offset{},size{},bits{},hints{};};
static_assert(sizeof(NetField) == 0x18);
// Netfield bit counts are positive widths or negative encodings; -93 is the
// inspected 57-bit eventParm encoding (writer 0x2127806 writes 0x39 bits).
inline bool sends_event_parm(const std::vector<NetField>& table) {
    int found = 0;
    for(const auto& field : table) {
        const bool overlaps = field.offset < event_parm_offset + event_parm_size &&
            field.offset + std::max(field.size, 1) > event_parm_offset;
        if(!overlaps)continue;
        if(field.offset != event_parm_offset || field.size != event_parm_size ||
           !(field.bits == -93 || (field.bits >= 16 && field.bits <= 64)))return false;
        ++found;
    }
    return found == 1;
}

// Folds every used row from 256 on into the native checksum, in index order,
// hashing the same 4-byte name field (+8) the native loop hashes.
template<class Hash>
uint32_t fold(uint32_t checksum, const unsigned char* rows, Hash&& hash) {
    for(unsigned i = original_slots; i < slots; ++i) {
        const auto* name = rows + size_t(i) * row_size + 8;
        uint32_t value{};
        memcpy(&value, name, sizeof(value));
        if(value)checksum = hash(name, 4, checksum);
    }
    return checksum;
}

template<class Os>
unsigned char* allocate_storage_with(const Os& os, uintptr_t image) noexcept {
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
        const uintptr_t off = site.relative ? (uintptr_t{site.rva} + 7) : original_root;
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

inline unsigned char* allocate_storage(uintptr_t image) noexcept {
    return allocate_storage_with(near_memory::Windows{}, image);
}

struct State {
    static constexpr std::array<uint32_t, 5> wire_rvas{0x1eaef4, 0x7b5a4d, 0x1a7bc77, 0x1af368c, 0x1af7697};

    unsigned char* storage{};
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    std::array<size_t, 5> wire_edits{};
    bool wire_prepared{}, wire_expanded{true};
    bool active{};

    unsigned char* rows(unsigned bank) const {
        return storage + bank * bank_stride;
    }
    // The bank whose root the checksum was given, or -1.
    int bank_of_root(uintptr_t image, uintptr_t root) const {
        for(unsigned bank = 0; bank < 2; ++bank)
            if(root == image + original_root + bank * bank_stride)return int(bank);
        return -1;
    }
    bool is_wire_edit(size_t index) const {
        return wire_prepared && std::find(wire_edits.begin(), wire_edits.end(), index) != wire_edits.end();
    }

    template<class Os>
    bool prepare_with(const Os& os, uintptr_t image) {
        if(storage)return false;
        storage = allocate_storage_with(os, image);
        if(!storage)return false;

        edits.assign(std::begin(fixed), std::end(fixed));
        for(const auto& site : relocations) {
            weapon_patch::Edit edit{site.rva, 7, {}, {}};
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
        for(size_t k = 0; k < wire_rvas.size(); ++k) {
            const auto found = std::lower_bound(edits.begin(), edits.end(), wire_rvas[k],
                [](const weapon_patch::Edit& edit, uint32_t wanted) { return edit.rva < wanted; });
            if(found == edits.end() || found->rva != wire_rvas[k])return false;
            wire_edits[k] = static_cast<size_t>(found - edits.begin());
        }
        wire_prepared = true;
        wire_expanded = true;

        // The original rows, the BG-cache routines and every patched
        // producer/consumer instruction stay unused while threads migrate.
        for(unsigned bank = 0; bank < 2; ++bank) {
            const auto start = image + original_rows + bank * bank_stride;
            ranges.push_back({start, start + original_slots * row_size});
        }
        ranges.push_back({image + 0xa3000, image + 0xab300});
        for(const auto& edit : fixed)
            if(edit.rva >= 0xab300)ranges.push_back({image + edit.rva - 0x40, image + edit.rva + edit.size + 0x40});
        return weapon_patch::Transaction::valid(edits);
    }

    bool prepare(uintptr_t image) {
        return prepare_with(near_memory::Windows{}, image);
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
            memset(rows(bank), 0, bank_bytes);
            if(!read(static_cast<unsigned>(original_rows + bank * bank_stride), rows(bank),
                original_slots * row_size))return false;
        }
        return true;
    }

    void reset(int bank) {
        if(active && bank >= 0 && bank < 2)memset(rows(static_cast<unsigned>(bank)), 0, bank_bytes);
    }

    // Call while threads are paused and `quiescent(threads)` holds.
    // Toggles the 5 FX wire sites between eventParm (`edit.replacement`) and
    // native un1 (`edit.original`), updating `transaction.owned[idx]` so
    // `Transaction::valid(edits)` and `capacity_guard_read` stay valid.
    template<class Read, class Write>
    bool set_wire_expanded(bool expanded, Read&& read, Write&& write) {
        if(!active || !wire_prepared)return false;
        if(wire_expanded == expanded)return true;
        std::array<unsigned char, 15> bytes{};
        for(const size_t idx : wire_edits) {
            if(idx >= edits.size() || transaction.owned[idx] != wire_expanded)return false;
            const auto& edit = edits[idx];
            const auto& expected = wire_expanded ? edit.replacement : edit.original;
            if(!read(edit.rva, bytes.data(), edit.size) ||
                memcmp(bytes.data(), expected.data(), edit.size))return false;
        }
        for(size_t k = 0; k < wire_edits.size(); ++k) {
            const auto& edit = edits[wire_edits[k]];
            const auto& target = expanded ? edit.replacement : edit.original;
            if(!write(edit.rva, target.data(), edit.size)) {
                for(size_t r = k; r-- > 0;) {
                    const auto& prior = edits[wire_edits[r]];
                    const auto& previous = wire_expanded ? prior.replacement : prior.original;
                    write(prior.rva, previous.data(), prior.size);
                }
                return false;
            }
        }
        for(const size_t idx : wire_edits)transaction.owned[idx] = expanded;
        wire_expanded = expanded;
        return true;
    }

    template<class Read, class Write>
    bool restore(Read&& read, Write&& write) {
        if(active) {
            std::array<unsigned char, 15> bytes{};
            for(size_t i = 0; i < edits.size(); ++i) {
                const auto& edit = edits[i];
                if(transaction.owned[i]) {
                    if(!read(edit.rva, bytes.data(), edit.size) ||
                        memcmp(bytes.data(), edit.replacement.data(), edit.size))return false;
                } else if(!wire_expanded && is_wire_edit(i)) {
                    if(!read(edit.rva, bytes.data(), edit.size) ||
                        memcmp(bytes.data(), edit.original.data(), edit.size))return false;
                }
            }
        }
        if(!transaction.restore(edits, read, write))return false;
        active = false;
        wire_expanded = true;
        return true;
    }
};

static_assert([] {
    for(const auto rva : State::wire_rvas) {
        bool found = false;
        for(const auto& edit : fixed)
            if(edit.rva == rva){found = true; break;}
        if(!found)return false;
    }
    return true;
}(), "All 5 FX wire RVAs must exist in fx_capacity::fixed");

}
