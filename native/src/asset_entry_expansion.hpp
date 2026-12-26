#pragma once
#include "asset_entry_profile.hpp"
#include "asset_entry_storage.hpp"
#include <array>
#include <atomic>

namespace asset_entry_expansion {
inline constexpr uint32_t pool_rva = 0x9448b80;
inline constexpr uint32_t head_rva = 0x9448b70;
inline constexpr uint32_t allocated_rva = 0x939194c;
inline constexpr uint32_t initialized_rva = 0x9391940;
inline constexpr uint32_t allocator_rva = 0x141f5e0;

struct State {
    asset_entry_storage::Storage storage;
    uintptr_t* head{};
    const uint32_t* allocated{};
    std::atomic<bool> active{};
    uint32_t failed_rva{};

    template<class Read>
    bool verify(bool legacy, Read& read) {
        const auto& profile = asset_entry_profile::profiles[legacy ? 1 : 0];
        std::array<unsigned char, 256> bytes{};
        for (const auto& range : profile.ranges) {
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
    template<class Read>
    bool prepare(uintptr_t image, bool legacy, Read& read) {
        if (!verify(legacy, read) || !storage.prepare(image + pool_rva)) return false;
        head = reinterpret_cast<uintptr_t*>(image + head_rva);
        allocated = reinterpret_cast<const uint32_t*>(image + allocated_rva);
        return true;
    }
    // Called during the existing DB pause after the zone migration has checked
    // every original live entry and the complete native free chain. Native init
    // is guarded by its one-time flag; unload returns entries without reset.
    template<class Read>
    bool capture(Read& read) const {
        unsigned char initialized{};
        uintptr_t current_head{};
        uint32_t current_count{};
        if (active.load() || !head || !allocated ||
            !read(initialized_rva, &initialized, 1) || initialized != 1 ||
            !read(head_rva, &current_head, sizeof(current_head)) ||
            !read(allocated_rva, &current_count, sizeof(current_count)) ||
            current_count >= asset_entry_storage::native_slots) return false;
        return current_head ? storage.contains(current_head) : current_count == asset_entry_storage::native_slots - 1;
    }
    bool grow(asset_entry_storage::Budget budget) noexcept {
        return active.load() && head && allocated && storage.grow(*head, *allocated, budget);
    }
};
}
