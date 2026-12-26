#pragma once
#include "asset_entry_profile.hpp"
#include "asset_names.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include <algorithm>
#include <array>
#include <unordered_set>

namespace asset_name_lifetime {
inline constexpr uint32_t getters_rva = 0x32a9720;
inline constexpr uint32_t setters_rva = 0x32a8d40;
inline constexpr uint32_t buckets_rva = 0x9391980;
inline constexpr size_t type_count = 107, bucket_count = 0x26400;
struct Entry {
    uint32_t type, zone;
    uintptr_t header;
    unsigned char flags[4];
    uint32_t next, type_next, stash;
};
static_assert(sizeof(Entry) == 32);

struct Accessors {
    std::array<uintptr_t, type_count> pointers{};
    std::array<uintptr_t, type_count> setters{};
    std::array<std::array<unsigned char, 11>, type_count> code{};
    std::array<std::array<unsigned char, 11>, type_count> setter_code{};
    std::array<int, type_count> offsets{};
    template<class Read>
    bool capture(uintptr_t image, Read& read) {
        offsets.fill(-1);
        if (!read(image + getters_rva, pointers.data(), sizeof(pointers)) ||
            !read(image + setters_rva, setters.data(), sizeof(setters))) return false;
        for (size_t i = 0; i < type_count; ++i) {
            if (!pointers[i] || !setters[i] || !read(pointers[i], code[i].data(), code[i].size()) ||
                !read(setters[i], setter_code[i].data(), setter_code[i].size())) continue;
            const auto offset = asset_names::offset(code[i]);
            if (!offset) continue;
            // The corresponding native setter must store RDX into precisely
            // the field used by the verified getter.
            native_bridge::Bytes expected;
            expected.add({0x48,0x8b,0x01,0x48,0x89});
            if (!*offset) expected.add({0x10});
            else if (*offset == 8) expected.add({0x50,8});
            else { expected.add({0x90}); expected.number(static_cast<uint32_t>(*offset)); }
            expected.add({0xc3});
            if (!memcmp(setter_code[i].data(), expected.data(), expected.size())) offsets[i] = static_cast<int>(*offset);
        }
        return true;
    }
    template<class Read>
    bool matches(uintptr_t image, Read& read) const {
        std::array<uintptr_t, type_count> current{};
        if (!read(image + getters_rva, current.data(), sizeof(current)) || current != pointers) return false;
        if (!read(image + setters_rva, current.data(), sizeof(current)) || current != setters) return false;
        for (size_t i = 0; i < type_count; ++i) if (offsets[i] >= 0) {
            std::array<unsigned char, 11> bytes{};
            if (!read(pointers[i], bytes.data(), bytes.size()) || bytes != code[i]) return false;
            if (!read(setters[i], bytes.data(), bytes.size()) || bytes != setter_code[i]) return false;
        }
        return true;
    }
    template<class Read>
    bool eligible(uintptr_t image, uint32_t type, Read& read) const {
        if (type >= type_count || offsets[type] < 0) return false;
        uintptr_t pointer{};
        std::array<unsigned char, 11> bytes{};
        if (!read(image + getters_rva + type * sizeof(pointer), &pointer, sizeof(pointer)) ||
            pointer != pointers[type] || !read(pointer, bytes.data(), bytes.size()) || bytes != code[type]) return false;
        return read(image + setters_rva + type * sizeof(pointer), &pointer, sizeof(pointer)) &&
            pointer == setters[type] && read(pointer, bytes.data(), bytes.size()) && bytes == setter_code[type];
    }
};

// The native GC has already finished unlinking/freeing headers. Its original
// SL shutdown runs first; then this read-only walk supplies the equivalent
// roots for owned text. Header swaps/promotions need no special recipes.
template<class Address, class Read, class Mark>
bool enumerate(uintptr_t image, uint32_t allocated, const Accessors& accessors,
    Address address, Read& read, Mark mark) {
    if (!accessors.matches(image, read)) return false;
    std::vector<uint32_t> buckets(bucket_count);
    if (!read(image + buckets_rva, buckets.data(), buckets.size() * sizeof(uint32_t))) return false;
    std::unordered_set<uint32_t> visited;
    visited.reserve(allocated);
    const auto visit = [&](uint32_t index, Entry& entry) {
        const auto pointer = address(index);
        if (!pointer || visited.size() >= allocated || !visited.insert(index).second ||
            !read(pointer, &entry, sizeof(entry)) || entry.type >= type_count || !entry.header) return false;
        if (accessors.offsets[entry.type] >= 0) {
            const char* name{};
            if (!read(entry.header + accessors.offsets[entry.type], &name, sizeof(name))) return false;
            mark(name);
        }
        return true;
    };
    for (auto index : buckets) while (index) {
        Entry active{};
        if (!visit(index, active)) return false;
        for (auto stash = active.stash; stash;) {
            Entry entry{};
            if (!visit(stash, entry)) return false;
            stash = entry.stash;
        }
        index = active.next;
    }
    // Unlinked but allocated entries may still be under construction. Do not
    // collect from an incomplete view, even if the visible chains are valid.
    return visited.size() == allocated;
}

struct State {
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    Accessors accessors;
    bool legacy{}, active{};
    uintptr_t image{};
    uint32_t failed_rva{};

    template<class Read>
    bool supported(Read& read) {
        std::array<unsigned char, 256> bytes{};
        const std::array<unsigned char,18> getter{0x48,0x63,0x01,0x48,0x8d,0x15,0x56,0xf9,0xeb,0x01,0x48,0x83,0xc1,0x08,0x48,0xff,0x24,0xc2};
        const std::array<unsigned char,18> setter{0x48,0x63,0x01,0x4c,0x8d,0x05,0x36,0xef,0xeb,0x01,0x48,0x83,0xc1,0x08,0x49,0xff,0x24,0xc0};
        for (const auto& [at, original] : {std::pair{0x13e9dc0u,getter},std::pair{0x13e9e00u,setter}})
            if (!read(at,bytes.data(),original.size()) || memcmp(bytes.data(),original.data(),original.size())) {
                failed_rva=at; return false;
            }
        const auto& profile = asset_entry_profile::profiles[legacy ? 1 : 0];
        for (const auto& range : profile.ranges) if (range.rva == 0x141fd70 || range.rva == 0x1421590) {
            for (uint32_t offset = 0; offset < range.size;) {
                const auto size = std::min<size_t>(bytes.size(), range.size - offset);
                if (!read(range.rva + offset, bytes.data(), size) ||
                    memcmp(bytes.data(), profile.bytes.data() + range.offset + offset, size)) {
                    failed_rva = range.rva + offset;
                    return false;
                }
                offset += static_cast<uint32_t>(size);
            }
        }
        failed_rva = 0;
        return true;
    }

    bool prepare(uintptr_t base, bool old, uintptr_t intern, uintptr_t collect) {
        if (image || !intern || !collect || !code.prepare(base)) return false;
        image = base; legacy = old;
        const auto add = [&](uint32_t rva, uint8_t size, uintptr_t target) {
            weapon_patch::Edit edit{}; edit.rva = rva; edit.size = size;
            const auto& profile = asset_entry_profile::profiles[legacy ? 1 : 0];
            bool found = false;
            for (const auto& range : profile.ranges) if (rva >= range.rva && rva + size <= range.rva + range.size) {
                memcpy(edit.original.data(), profile.bytes.data() + range.offset + rva - range.rva, size);
                found = true; break;
            }
            const auto distance = static_cast<intptr_t>(target) - static_cast<intptr_t>(image + rva + 5);
            if (!found || distance < INT32_MIN || distance > INT32_MAX) throw std::runtime_error("Asset name bridge out of range");
            edit.replacement.fill(0x90); edit.replacement[0] = 0xe8;
            const auto delta = static_cast<int32_t>(distance);
            memcpy(edit.replacement.data() + 1, &delta, 4);
            edits.push_back(edit);
        };
        for (bool create : {true, false}) {
            native_bridge::Bytes out;
            out.add({0x48,0x83,0xec,0x28});
            if (create) out.add({0x48,0x8b,0xcd,0x49,0x8b,0xd6}); // RBP name, R14 entry.
            else out.add({0x48,0x8b,0xc8,0x48,0x8b,0xd3}); // RAX name, RBX entry.
            out.absolute(0, intern); out.add({0xff,0xd0,0x48,0x83,0xc4,0x28,0xc3});
            add(create ? 0x141fe70 : 0x1421770, 15, code.function(out, {{4,0x42}}));
        }
        native_bridge::Bytes finish;
        finish.add({0x48,0x83,0xec,0x28});
        finish.absolute(0, image + 0x12d7f30); finish.add({0xff,0xd0}); // Original SL_ShutdownSystem(user 8).
        finish.absolute(0, collect); finish.add({0xff,0xd0,0x48,0x83,0xc4,0x28,0xc3});
        add(0x1421869, 5, code.function(finish, {{4,0x42}}));
        for (const auto& range : asset_entry_profile::profiles[legacy ? 1 : 0].ranges)
            ranges.push_back({image + range.rva, image + range.rva + range.size});
        ranges.push_back({reinterpret_cast<uintptr_t>(code.data()), reinterpret_cast<uintptr_t>(code.data()) + code.size()});
        ranges.push_back({image+0x13e9dc0,image+0x13e9e12});
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    bool quiescent(native_compat::PausedThreads& threads) const {
        return image && threads.outside(ranges, true);
    }
};
}
