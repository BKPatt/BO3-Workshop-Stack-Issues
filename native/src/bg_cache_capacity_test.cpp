#include "bg_cache_capacity.hpp"
#include "fx_capacity.hpp"
#include "page_arena.hpp"
#include "game_build.hpp"
#include "compat_transaction.hpp"
#include "menu_capacity.hpp"
#include "weapon_expansion_sites.hpp"
#include "hunk_expansion.hpp"
#include "sound_allocation_profile.hpp"
#include "material_image_profile.hpp"
#include "empty_image_requests.hpp"
#include "zone_info_table.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>

void check(bool value, const char* message) {
    if(!value)throw std::runtime_error(message);
}

// Every instruction of the trigger, localized and debug string categories and
// their config-string namespaces (row references, counts, namespace starts and
// ends, the hint-string registration bound and the type table).  The trigger
// index is stored in one byte per entity and the rows feed the network
// checksum, so none of these may be patched (GitHub #21 and #22).
constexpr uint32_t native_string_sites[]{
    0xa40c9, 0xa4129, 0xa8037, 0xa8087, 0xa8d47, 0xa8d4e, 0xaa41d, 0xaa593, 0xaaaec, 0xaac2e, 0xaad47, 0xa9424,
    0xa747c, 0xa40d8, 0xa413a, 0xa7483, 0xa8048, 0xa8d5c, 0xa9434, 0xaa443, 0xaa59f, 0xaaaf8, 0xaac55, 0xaad66,
    0xaadc3, 0xaac27, 0xaaa65, 0xaaa6d, 0xaab98, 0xaabaf, 0xaabde, 0xaabf5, 0xaa2e5, 0x1b6f483, 0x3256a38,
    0x3256a60, 0xa3f9a, 0xa4708, 0xaa527, 0xaaa88, 0xaabe4, 0xaac12,
    // Checksum producer, consumer and client scan.
    0xa9e04, 0xaac64, 0xf83c28,
};

void run() {
    for(const bool legacy : {false, true}) {
        const auto image = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 0x4000000,
            MEM_RESERVE, PAGE_READWRITE));
        check(image != 0, "Reserve modeled image");
        const auto commit = [&](uintptr_t rva, size_t size) {
            check(VirtualAlloc(reinterpret_cast<void*>(image + rva), size,
                MEM_COMMIT, PAGE_READWRITE) != nullptr, "Commit modeled native pages");
        };

        bg_cache_capacity::State state;
        check(state.prepare(image, legacy), "Prepare complete client FX manifest");
        check(state.edits.size() == bg_cache_capacity::edit_count && state.edits.size() == 15,
            "Manifest contains every client FX producer and consumer");
        for(const auto& edit : state.edits) {
            commit(edit.rva, edit.size);
            memcpy(reinterpret_cast<void*>(image + edit.rva), edit.original.data(), edit.size);
        }
        for(const auto site : native_string_sites)
            check(std::none_of(state.edits.begin(), state.edits.end(), [&](const auto& edit) {
                return site < edit.rva + edit.size && edit.rva < site + 7;
            }), "String categories, their config strings and the checksum keep native instructions");

        for(unsigned bank = 0; bank < 2; ++bank) {
            const auto fx_rva = bg_cache_capacity::original_client_fx_rows + bank * bg_cache_capacity::bank_stride;
            constexpr size_t fx_bytes = bg_cache_capacity::original_client_fx_slots * bg_cache_capacity::client_fx_row_size;
            commit(fx_rva, fx_bytes + 16);
            auto* fx = reinterpret_cast<unsigned char*>(image + fx_rva);
            for(size_t at = 0; at < fx_bytes; ++at)fx[at] = static_cast<unsigned char>(bank * 31 + at);
            memset(fx + fx_bytes, 0x6b, 16);
        }

        auto read = [&](uintptr_t rva, void* out, size_t size) {
            memcpy(out, reinterpret_cast<void*>(image + rva), size);
            return true;
        };
        auto write = [&](uintptr_t rva, const unsigned char* bytes, size_t size) {
            memcpy(reinterpret_cast<void*>(image + rva), bytes, size);
            return true;
        };
        check(state.supported(read), "Complete original client FX profile supports expansion");
        *reinterpret_cast<unsigned char*>(image + state.edits.front().rva) ^= 1;
        check(!state.supported(read), "Changed client FX instruction refuses activation");
        *reinterpret_cast<unsigned char*>(image + state.edits.front().rva) ^= 1;

        check(state.capture(read), "Capture both original client FX banks");
        for(unsigned bank = 0; bank < 2; ++bank) {
            const auto* fx = state.client_fx(bank);
            constexpr size_t fx_bytes = bg_cache_capacity::original_client_fx_slots * bg_cache_capacity::client_fx_row_size;
            for(size_t at = 0; at < fx_bytes; ++at)
                check(fx[at] == static_cast<unsigned char>(bank * 31 + at), "Capture retains every original client FX row");
            check(std::all_of(fx + fx_bytes, fx + bg_cache_capacity::client_fx_bytes,
                [](const auto value) { return value == 0; }), "Expanded client FX rows begin empty");
        }
        // Both banks keep the native (bank * stride + index * 16) arithmetic.
        check(state.client_fx(1) - state.client_fx(0) == static_cast<ptrdiff_t>(bg_cache_capacity::bank_stride) &&
            state.client_fx(0) + bg_cache_capacity::client_fx_bytes <= state.client_fx(1) &&
            state.client_fx(1) + bg_cache_capacity::client_fx_bytes <= state.storage + bg_cache_capacity::storage_size,
            "Client FX banks stay disjoint and inside owned storage");

        const auto original_count = *reinterpret_cast<unsigned char*>(image + 0xa9f73 + 3);
        *reinterpret_cast<unsigned char*>(image + 0xa9f73 + 3) ^= 1;
        check(!state.transaction.apply(state.edits, read, write) && state.transaction.applied == 0,
            "Changed client FX count refuses partial patching");
        *reinterpret_cast<unsigned char*>(image + 0xa9f73 + 3) = original_count;
        check(state.transaction.apply(state.edits, read, write), "Apply client FX rows and counts together");

        for(const auto& site : bg_cache_capacity::relocations) {
            const auto rva = legacy ? site.legacy : site.current;
            int32_t displacement{};
            memcpy(&displacement, reinterpret_cast<void*>(image + rva + 3), sizeof(displacement));
            const auto resolved = image + (site.relative ? rva + 7 : bg_cache_capacity::original_root) + displacement;
            check(resolved == reinterpret_cast<uintptr_t>(state.storage) + site.storage_offset,
                "Every client FX row consumer resolves to owned storage");
        }
        for(const auto& edit : bg_cache_capacity::fixed)
            check(!memcmp(reinterpret_cast<void*>(image + edit.rva), edit.replacement.data(), edit.size),
                "Every client FX count uses the expanded contract");
        for(const auto rva : {0x36945bu, 0x3b8c57u}) {
            uint32_t bound{};memcpy(&bound, reinterpret_cast<void*>(image + rva + 2), sizeof(bound));
            check(bound == bg_cache_capacity::client_fx_slots - 2, "Client script FX validity checks accept 1..count-1");
        }
        for(const auto rva : {0xa456au, 0xa7748u, 0xa8e10u, 0xa9f73u}) {
            uint32_t count{};memcpy(&count, reinterpret_cast<void*>(image + rva + 2), sizeof(count));
            check(count == bg_cache_capacity::client_fx_slots, "Every client FX helper receives the expanded count");
        }
        {
            // The overflow dump starts at the second field of row zero.
            int32_t delta{};memcpy(&delta, reinterpret_cast<void*>(image + 0xa9538 + 3), sizeof(delta));
            check(image + bg_cache_capacity::original_root + delta ==
                reinterpret_cast<uintptr_t>(state.client_fx(0)) + 8, "Client FX dump reads relocated rows");
        }
        {
            // The bank-1 comparison addresses bank 1 directly.
            int32_t delta{};memcpy(&delta, reinterpret_cast<void*>(image + 0xa8dfb + 3), sizeof(delta));
            check(image + 0xa8dfb + 7 + delta == reinterpret_cast<uintptr_t>(state.client_fx(1)),
                "Client FX bank comparison reads relocated bank 1");
        }

        state.active = true;
        constexpr size_t fx_last = (bg_cache_capacity::client_fx_slots - 1) * bg_cache_capacity::client_fx_row_size;
        state.client_fx(0)[fx_last] = 0x11;
        state.client_fx(1)[fx_last] = 0x22;
        state.reset(-1);
        state.reset(2);
        check(state.client_fx(0)[fx_last] == 0x11 && state.client_fx(1)[fx_last] == 0x22,
            "Invalid bank reset leaves both client FX banks untouched");
        state.reset(0);
        check(state.client_fx(0)[fx_last] == 0 && state.client_fx(1)[fx_last] == 0x22,
            "Reset clears only the selected bank's client FX rows");
        state.active = false;

        check(state.transaction.restore(state.edits, read, write),
            "Rollback restores every owned client FX instruction");
        for(const auto& edit : state.edits)
            check(!memcmp(reinterpret_cast<void*>(image + edit.rva), edit.original.data(), edit.size),
                "Rollback leaves the complete original client FX profile");
        for(unsigned bank = 0; bank < 2; ++bank) {
            auto* fx_after = reinterpret_cast<unsigned char*>(image + bg_cache_capacity::original_client_fx_rows +
                bank * bg_cache_capacity::bank_stride +
                bg_cache_capacity::original_client_fx_slots * bg_cache_capacity::client_fx_row_size);
            check(std::all_of(fx_after, fx_after + 16, [](const auto value) { return value == 0x6b; }),
                "Neighboring native client tag FX data remains untouched");
        }
        native_compat::PausedThreads missing;
        check(!state.quiescent(missing), "Client FX migration fails closed without a paused-thread proof");
        VirtualFree(state.storage, 0, MEM_RELEASE);
        VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE);
    }
    // The 1.1.1 line applies the BG-cache, hunk, menu, weapon and native
    // compatibility edits as separate transactions; no two components may
    // share a byte on either Steam build.
    for(const bool legacy : {false, true}) {
        struct Range {uint32_t start, end; const char* owner;};
        std::vector<Range> ranges;
        for(const auto& edit : bg_cache_capacity::fixed)ranges.push_back({edit.rva, edit.rva + edit.size, "BG cache"});
        for(const auto& site : bg_cache_capacity::relocations) {
            const auto rva = legacy ? site.legacy : site.current;
            ranges.push_back({rva, rva + 7, "BG cache"});
        }
        for(const auto& edit : fx_capacity::fixed)ranges.push_back({edit.rva, edit.rva + edit.size, "fx"});
        for(const auto& site : fx_capacity::relocations)ranges.push_back({site.rva, site.rva + 7, "fx"});
        ranges.push_back({fx_capacity::checksum_rva, fx_capacity::checksum_rva + uint32_t(fx_capacity::checksum_entry_size), "fx checksum hook"});
        for(const auto& edit : menu_capacity::fixed)ranges.push_back({edit.rva, edit.rva + edit.size, "menu"});
        for(const auto& site : menu_capacity::relocations)ranges.push_back({site.rva, site.rva + 7, "menu"});
        for(const auto& site : weapon_expansion::fixed_sites)
            ranges.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size, "weapon"});
        for(const auto& site : weapon_expansion::bridge_sites)
            ranges.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size, "weapon"});
        for(const auto& site : weapon_expansion::relocation_sites)
            ranges.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size, "weapon"});
        {
            const auto& profile = hunk_profile::profiles[legacy ? 1 : 0];
            const auto& memory = package_memory::profiles[legacy ? 1 : 0];
            ranges.push_back({profile.begin, profile.begin + 7, "hunk"});
            ranges.push_back({profile.reader, profile.reader + 15, "hunk"});
            constexpr unsigned char release_bytes[]{0x49, 0x89, 0x36, 0xff, 0x4f, 0x38};
            const auto release = std::search(profile.release.begin(), profile.release.end(), std::begin(release_bytes), std::end(release_bytes));
            check(release != profile.release.end(), "Hunk release site present");
            const auto release_rva = profile.release_entry + static_cast<uint32_t>(release - profile.release.begin());
            ranges.push_back({release_rva, release_rva + 6, "hunk"});
            ranges.push_back({memory.allocator + 0x135, memory.allocator + 0x135 + 10, "hunk"});
        }
        {
            const uint32_t shift = legacy ? 0x6c0 : 0;
            for(const auto& site : sound_allocation_profile::sites)
                ranges.push_back({site.rva + shift, site.rva + shift + site.size, "sound allocation"});
            const std::pair<uint32_t, uint32_t> entries[]{{0x2208cf0, 13}, {0x2209180, 13}, {0x22090c0, 6}};
            for(const auto& [rva, size] : entries)ranges.push_back({rva + shift, rva + shift + size, "sound allocation"});
        }
        const auto& build = legacy ? game_build::legacy : game_build::updated;
        for(const auto& site : build.sites)
            ranges.push_back({site.rva, site.rva + static_cast<uint32_t>(native_compat::length(site.kind)), "compat"});
        ranges.push_back({static_cast<uint32_t>(build.addresses.reset_bg_cache),
            static_cast<uint32_t>(build.addresses.reset_bg_cache + 7), "reset hook"});
        ranges.push_back({page_arena::lookup_rva, page_arena::lookup_rva + 5, "page owner hook"});
        for(const auto& site : legacy ? material_capacity::profile::sites_21201493 : material_capacity::profile::sites_24784313)
            ranges.push_back({site.rva, site.rva + site.size, "material"});
        for(const auto& site : empty_image::sites)ranges.push_back({site.rva, site.rva + site.size, "empty image"});
        ranges.push_back({zone_info::post_load_rva, zone_info::post_load_rva + 6, "zone info"});
        ranges.push_back({zone_info::free_call_rva, zone_info::free_call_rva + 5, "zone info"});
        std::sort(ranges.begin(), ranges.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        for(size_t i = 0; i < ranges.size(); ++i)
            for(size_t j = i + 1; j < ranges.size() && ranges[j].start < ranges[i].end; ++j)
                if(strcmp(ranges[i].owner, ranges[j].owner)) {
                    std::cerr << ranges[i].owner << " " << std::hex << ranges[i].start << " overlaps " << ranges[j].owner << " " << ranges[j].start << '\n';
                    check(false, "Capacity components never share a patched byte");
                }
        // The other components must not touch the native string categories
        // either.
        for(const auto site : native_string_sites)
            for(const auto& range : ranges)
                if(site < range.end && range.start < site + 7) {
                    std::cerr << range.owner << " " << std::hex << range.start << " touches string site " << site << '\n';
                    check(false, "No capacity component patches a BG-cache string category");
                }
    }
    std::cout << "Both BG-cache profiles expand only client FX and keep native string categories.\n";
}

// Networked fx: 1,000 rows, indexes in eventParm, checksum folding.
void run_fx() {
    const auto image = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 0x4000000, MEM_RESERVE, PAGE_READWRITE));
    check(image != 0, "Reserve modeled image");
    const auto commit = [&](uintptr_t rva, size_t size) {
        check(VirtualAlloc(reinterpret_cast<void*>(image + rva), size, MEM_COMMIT, PAGE_READWRITE) != nullptr,
            "Commit modeled native pages");
    };
    fx_capacity::State state;
    check(state.prepare(image), "Prepare complete fx manifest");
    check(state.edits.size() == fx_capacity::edit_count, "Manifest contains every fx row, count, producer and consumer");
    for(const auto& edit : state.edits) {
        commit(edit.rva, edit.size);
        memcpy(reinterpret_cast<void*>(image + edit.rva), edit.original.data(), edit.size);
    }
    // Client FX (the other BG-cache expansion) keeps its own instructions.
    for(const auto& edit : state.edits) {
        for(const auto& other : bg_cache_capacity::fixed)
            check(!(edit.rva < other.rva + other.size && other.rva < edit.rva + edit.size), "fx and client FX edits are disjoint");
        for(const auto& other : bg_cache_capacity::relocations)
            check(!(edit.rva < other.current + 7 && other.current < edit.rva + edit.size), "fx and client FX rows are disjoint");
    }
    constexpr size_t native_bytes = fx_capacity::original_slots * fx_capacity::row_size;
    for(unsigned bank = 0; bank < 2; ++bank) {
        const auto rva = fx_capacity::original_rows + bank * fx_capacity::bank_stride;
        commit(rva, native_bytes + 16);
        auto* rows = reinterpret_cast<unsigned char*>(image + rva);
        for(size_t at = 0; at < native_bytes; ++at)rows[at] = static_cast<unsigned char>(bank * 17 + at);
        memset(rows + native_bytes, 0x5c, 16);
    }
    auto read = [&](uintptr_t rva, void* out, size_t size) {
        memcpy(out, reinterpret_cast<void*>(image + rva), size);
        return true;
    };
    auto write = [&](uintptr_t rva, const unsigned char* bytes, size_t size) {
        memcpy(reinterpret_cast<void*>(image + rva), bytes, size);
        return true;
    };
    check(state.supported(read), "Complete original fx profile supports expansion");
    *reinterpret_cast<unsigned char*>(image + 0x1af7697) ^= 1;
    check(!state.supported(read), "Changed fx producer refuses activation");
    *reinterpret_cast<unsigned char*>(image + 0x1af7697) ^= 1;
    check(state.capture(read), "Capture both native fx banks");
    for(unsigned bank = 0; bank < 2; ++bank) {
        const auto* rows = state.rows(bank);
        for(size_t at = 0; at < native_bytes; ++at)
            check(rows[at] == static_cast<unsigned char>(bank * 17 + at), "Capture keeps every native fx row");
        check(std::all_of(rows + native_bytes, rows + fx_capacity::bank_bytes, [](auto value) { return value == 0; }),
            "Expanded fx rows (and the 16-bit guard rows) begin empty");
    }
    check(state.rows(1) - state.rows(0) == static_cast<ptrdiff_t>(fx_capacity::bank_stride) &&
        state.rows(1) + fx_capacity::bank_bytes <= state.storage + fx_capacity::storage_size,
        "fx banks keep the native stride inside owned storage");
    check(state.transaction.apply(state.edits, read, write), "Apply fx rows, counts and network fields together");
    for(const auto& site : fx_capacity::relocations) {
        int32_t displacement{};
        memcpy(&displacement, reinterpret_cast<void*>(image + site.rva + 3), sizeof(displacement));
        const auto resolved = image + (site.relative ? site.rva + 7 : fx_capacity::original_root) + displacement;
        check(resolved == reinterpret_cast<uintptr_t>(state.storage) + site.storage_offset, "Every fx row reference resolves to owned storage");
    }
    // Bank 1 through the checksum's root-relative loop.
    {
        int32_t displacement{};
        memcpy(&displacement, reinterpret_cast<void*>(image + 0xa72c9 + 3), sizeof(displacement));
        const auto bank1_root = image + fx_capacity::original_root + fx_capacity::bank_stride;
        check(bank1_root + displacement == reinterpret_cast<uintptr_t>(state.rows(1)) + 8, "Checksum loop hashes bank 1's relocated names");
        check(state.bank_of_root(image, bank1_root) == 1 && state.bank_of_root(image, image + fx_capacity::original_root) == 0 &&
            state.bank_of_root(image, bank1_root + 8) == -1, "Checksum roots map to their banks only");
    }
    for(const auto rva : {0xa428au, 0xa7e48u, 0xa8da4u, 0xaa183u}) {
        uint32_t count{};memcpy(&count, reinterpret_cast<void*>(image + rva + 2), sizeof(count));
        check(count == fx_capacity::slots, "Every fx helper receives 1,000 rows");
    }
    for(const auto rva : {0x1af3338u, 0x7f90adu}) {
        uint32_t bound{};memcpy(&bound, reinterpret_cast<void*>(image + rva + 1), sizeof(bound));
        check(bound == 998, "PlayFXOnTag accepts indexes 1..999 (three digits)");
    }
    // Producers write the index's dword into eventParm (+0x198); readers take
    // its low 16 bits from the state (+0x198) or the client entity (+0x590).
    {
        const auto* spawn = reinterpret_cast<const unsigned char*>(image + 0x1af7697);
        int32_t offset{};memcpy(&offset, spawn + 2, 4);
        check(spawn[0] == 0x89 && offset == fx_capacity::event_parm_offset && spawn[6] == 0x90, "SpawnFX stores esi in eventParm");
        const auto* entity = reinterpret_cast<const unsigned char*>(image + 0x1eaef4);
        memcpy(&offset, entity + 3, 4);
        check(entity[1] == 0xb7 && offset == 0x3f8 + fx_capacity::event_parm_offset, "fx entity reader takes 16 bits of eventParm");
    }
    // Checksum: rows within 256 keep the native value; a used row past 255
    // changes it, the same way on both banks.
    {
        state.active = true;
        unsigned calls{};
        auto hash = [&](const void* bytes, int size, uint32_t seed) {
            ++calls;
            uint32_t value{};memcpy(&value, bytes, 4);
            check(size == 4, "Folded rows hash their 4-byte name");
            return seed * 31 + value;
        };
        check(fx_capacity::fold(7, state.rows(0), hash) == 7 && calls == 0, "Within 256 fx the checksum stays native");
        const uint32_t name = 0x1234;
        memcpy(state.rows(0) + 300 * fx_capacity::row_size + 8, &name, 4);
        memcpy(state.rows(1) + 300 * fx_capacity::row_size + 8, &name, 4);
        const auto server = fx_capacity::fold(7, state.rows(0), hash), client = fx_capacity::fold(7, state.rows(1), hash);
        check(server == 7 * 31 + 0x1234 && server == client, "Server and client fold the same used rows");
        memcpy(state.rows(0) + 999 * fx_capacity::row_size + 8, &name, 4);
        check(fx_capacity::fold(7, state.rows(0), hash) != client, "A row only one side registered changes its checksum");
        state.reset(5);
        check(state.rows(0)[999 * fx_capacity::row_size + 8] == 0x34, "Invalid bank reset leaves rows");
        state.reset(0);
        check(std::all_of(state.rows(0), state.rows(0) + fx_capacity::bank_bytes, [](auto v) { return v == 0; }) &&
            state.rows(1)[300 * fx_capacity::row_size + 8] == 0x34, "Reset clears only the selected fx bank");
        state.active = false;
    }
    {
        using fx_capacity::NetField;
        std::vector<NetField> fields{{0, 0x1eb, 1, 8, 0}, {0, 0x198, 8, -93, 0}, {0, 0x1a0, 2, -58, 0}};
        check(fx_capacity::sends_event_parm(fields), "fx table sending 57-bit eventParm qualifies");
        auto narrow = fields; narrow[1].bits = 8;
        check(!fx_capacity::sends_event_parm(narrow), "An 8-bit eventParm refuses");
        auto missing = fields; missing.erase(missing.begin() + 1);
        check(!fx_capacity::sends_event_parm(missing), "A table without eventParm refuses");
        auto overlap = fields; overlap.push_back({0, 0x19c, 4, 32, 0});
        check(!fx_capacity::sends_event_parm(overlap), "Another field inside eventParm refuses");
    }
    {
        std::array<unsigned char, 12> context{};
        std::copy(fx_capacity::hash_call_context.begin(), fx_capacity::hash_call_context.end(), context.begin());
        check(fx_capacity::hash_target(0x140000000, context.data(), 0x234dc90) == 0x140000000 + 0x23f4e90,
            "Hash call resolves the 21201493 engine hash");
        context[3] = 0xbb;
        check(!fx_capacity::hash_target(0x140000000, context.data(), 0x234dc90), "Changed hash call context refuses");
    }
    check(state.transaction.restore(state.edits, read, write), "Rollback restores every owned fx instruction");
    for(const auto& edit : state.edits)
        check(!memcmp(reinterpret_cast<void*>(image + edit.rva), edit.original.data(), edit.size), "Rollback leaves the original fx profile");
    for(unsigned bank = 0; bank < 2; ++bank) {
        const auto* after = reinterpret_cast<unsigned char*>(image + fx_capacity::original_rows + bank * fx_capacity::bank_stride + native_bytes);
        check(std::all_of(after, after + 16, [](auto value) { return value == 0x5c; }), "Neighboring native rows stay untouched");
    }
    native_compat::PausedThreads missing;
    check(!state.quiescent(missing), "fx migration fails closed without a paused-thread proof");
    VirtualFree(state.storage, 0, MEM_RELEASE);
    VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE);
    std::cout << "Networked fx grows to 1,000 rows with indexes in eventParm and a compatible checksum.\n";
}

struct WineBlockedAboveOs {
    struct Region {
        uintptr_t begin, end;
        DWORD state;
    };
    std::vector<Region> regions;
    mutable std::vector<uintptr_t> granted;

    bool query(uintptr_t address, MEMORY_BASIC_INFORMATION& info) const noexcept {
        for(const auto& r : regions) {
            if(address >= r.begin && address < r.end) {
                const uintptr_t page = address & ~uintptr_t{0xfff};
                info = {};
                info.BaseAddress = reinterpret_cast<void*>(page);
                info.RegionSize = r.end - page;
                info.State = r.state;
                return true;
            }
        }
        return false;
    }
    bool available(uintptr_t at, size_t bytes) const noexcept {
        const uintptr_t end = at + ((bytes + 0xfff) & ~size_t{0xfff});
        for(const auto& r : regions) {
            if(at >= r.begin && end <= r.end && r.state == MEM_FREE)return true;
        }
        return false;
    }
    void* fixed(uintptr_t at, size_t bytes, DWORD) const noexcept {
        if((at % near_memory::granularity) != 0 || !available(at, bytes))return nullptr;
        granted.push_back(at);
        return reinterpret_cast<void*>(at);
    }
    void* bounded(uintptr_t lowest, uintptr_t highest_end, size_t bytes, DWORD) const noexcept {
        const size_t span = (bytes + 0xfff) & ~size_t{0xfff};
        for(uintptr_t at = lowest; at + span - 1 <= highest_end; at += near_memory::granularity) {
            if(available(at, bytes)) {
                granted.push_back(at);
                return reinterpret_cast<void*>(at);
            }
        }
        return nullptr;
    }
    void release(void*) const noexcept {}
};

void run_wine_below_image() {
    constexpr uintptr_t wine_image = 0x140000000ull;
    WineBlockedAboveOs os;
    os.regions = {
        {0x00010000ull, 0x100000000ull, MEM_COMMIT},
        {0x100000000ull, wine_image, MEM_FREE},
        {wine_image, wine_image + 0x80000000ull, MEM_COMMIT},
    };

    for(const bool legacy : {false, true}) {
        bg_cache_capacity::State bg;
        check(bg.prepare_with(os, wine_image, legacy), "Wine below-image client FX prepare failed");
        const auto storage_addr = reinterpret_cast<uintptr_t>(bg.storage);
        check(storage_addr >= 0x100000000ull && storage_addr + bg_cache_capacity::storage_size <= wine_image,
            "Wine client FX storage was not placed in free [0x100000000, 0x140000000) window");
        for(const auto& site : bg_cache_capacity::relocations) {
            const uint32_t rva = legacy ? site.legacy : site.current;
            const auto it = std::find_if(bg.edits.begin(), bg.edits.end(),
                [&](const weapon_patch::Edit& e) { return e.rva == rva; });
            check(it != bg.edits.end(), "Missing client FX relocation edit");
            int32_t disp{};
            memcpy(&disp, it->replacement.data() + 3, sizeof(disp));
            check(disp < 0, "Below-image client FX displacement must be negative");
            const int64_t origin = static_cast<int64_t>(wine_image) +
                static_cast<int64_t>(site.relative ? uintptr_t{rva} + 7 : bg_cache_capacity::original_root);
            check(origin + disp == static_cast<int64_t>(storage_addr + site.storage_offset),
                "Below-image client FX signed displacement did not resolve to target");
        }
    }

    fx_capacity::State fx;
    check(fx.prepare_with(os, wine_image), "Wine below-image networked FX prepare failed");
    const auto fx_addr = reinterpret_cast<uintptr_t>(fx.storage);
    check(fx_addr >= 0x100000000ull && fx_addr + fx_capacity::storage_size <= wine_image,
        "Wine networked FX storage was not placed in free [0x100000000, 0x140000000) window");
    for(const auto& site : fx_capacity::relocations) {
        const auto it = std::find_if(fx.edits.begin(), fx.edits.end(),
            [&](const weapon_patch::Edit& e) { return e.rva == site.rva; });
        check(it != fx.edits.end(), "Missing networked FX relocation edit");
        int32_t disp{};
        memcpy(&disp, it->replacement.data() + 3, sizeof(disp));
        check(disp < 0, "Below-image networked FX displacement must be negative");
        const int64_t origin = static_cast<int64_t>(wine_image) +
            static_cast<int64_t>(site.relative ? uintptr_t{site.rva} + 7 : fx_capacity::original_root);
        check(origin + disp == static_cast<int64_t>(fx_addr + site.storage_offset),
            "Below-image networked FX signed displacement did not resolve to target");
    }
    std::cout << "Wine/Proton 0x140000000 below-image BG-cache and networked FX relocations passed.\n";
}

int main() {
    try {
        run();
        run_fx();
        run_wine_below_image();
        return 0;
    } catch(const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
