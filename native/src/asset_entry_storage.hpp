#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace asset_entry_storage {
inline constexpr size_t stride = 32;
inline constexpr uint32_t native_slots = 0x26400;
inline constexpr uint32_t maximum_slots = std::numeric_limits<int32_t>::max();
struct Budget {uint64_t physical, commit, total_physical;};

// Native links encode (entry - original_base) / 32 in a DWORD. Additional
// segments within that signed index window preserve every existing pointer,
// index, hash bucket and stash. The gaps are never put on the native free list.
// The database already serializes allocation/free; use this at exhaustion on
// that same thread. Published blocks must remain alive for the game session.
class Storage {
    struct Release {
        void operator()(void* memory) const noexcept {
            if (memory) VirtualFree(memory, 0, MEM_RELEASE);
        }
    };
    struct Block {
        std::unique_ptr<void, Release> memory;
        size_t bytes;
    };
    uintptr_t base_{};
    uint32_t initial_{}, slots_{};
    std::vector<Block> blocks_;
    size_t committed_{};

    template<class Allocate>
    void* allocate_near(size_t bytes, Allocate& allocate) const {
        const auto limit = base_ + static_cast<uintptr_t>(maximum_slots) * stride;
        // Wine can report free space whose first address a host mapping owns;
        // step past a refused address instead of skipping the whole region.
        uint32_t refusals = 0;
        for (auto cursor = base_ + static_cast<size_t>(initial_) * stride; cursor < limit;) {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &region, sizeof(region))) return nullptr;
            const auto end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
            const auto address = (cursor + 65535) & ~uintptr_t{65535};
            if (region.State == MEM_FREE && address < limit && bytes <= limit - address &&
                address < end && bytes <= end - address) {
                if (auto* memory = allocate(reinterpret_cast<void*>(address), bytes)) return memory;
                if (++refusals < 0x10000) {cursor = address + 65536; continue;}
            }
            if (end <= cursor) return nullptr;
            cursor = end;
        }
        return nullptr;
    }
public:
    Storage() = default;
    Storage(const Storage&) = delete;
    bool prepare(uintptr_t base, uint32_t initial = native_slots) {
        if (base_ || !base || base % stride || initial < 2 || initial > maximum_slots ||
            base > UINTPTR_MAX - static_cast<uintptr_t>(maximum_slots) * stride) return false;
        blocks_.reserve(16);
        base_ = base;
        initial_ = slots_ = initial;
        return true;
    }
    uintptr_t base() const {return base_;}
    uint32_t slots() const {return slots_;}
    size_t committed() const {return committed_;}
    size_t segments() const {return blocks_.size();}
    bool contains(uintptr_t pointer) const {
        if (!base_ || pointer <= base_ || (pointer - base_) % stride) return false;
        if (pointer - base_ < static_cast<size_t>(initial_) * stride) return true;
        for (const auto& block : blocks_) {
            const auto first = reinterpret_cast<uintptr_t>(block.memory.get());
            if (pointer >= first && pointer - first < block.bytes) return true;
        }
        return false;
    }
    uint32_t index(uintptr_t pointer) const {
        return contains(pointer) ? static_cast<uint32_t>((pointer - base_) / stride) : 0;
    }
    uintptr_t address(uint32_t index) const {
        if (!base_ || !index || index >= maximum_slots) return 0;
        const auto result = base_ + static_cast<uintptr_t>(index) * stride;
        return contains(result) ? result : 0;
    }
    template<class Allocate>
    bool grow(uintptr_t& head, uint32_t allocated, Budget budget, Allocate allocate) noexcept {
        if (!base_ || head || allocated != slots_ - 1 || slots_ == maximum_slots) return false;
        // MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file
        // cache and routinely drops below 1 GiB during .ff/.xpak streaming even
        // when several GiB of Standby RAM and commit charge remain available.
        const auto reserve = std::min<uint64_t>(1024ull * 1024 * 1024, budget.total_physical / 8);
        if (budget.commit <= reserve) return false;
        const auto room = (budget.commit - reserve) / 8;
        auto count = std::min<uint64_t>({std::max<uint64_t>(2048, slots_ / 2),
            maximum_slots - slots_, room / stride});
        // Windows commits whole pages. Account for the actual allocation and
        // shrink retries down to one page without exceeding memory headroom.
        constexpr size_t page_slots = 4096 / stride;
        count -= count % page_slots;
        for (; count >= page_slots; count = (count / 2 / page_slots) * page_slots) {
            const auto bytes = static_cast<size_t>(count) * stride;
            std::unique_ptr<void, Release> memory(allocate_near(bytes, allocate));
            if (!memory) continue;
            const auto first = reinterpret_cast<uintptr_t>(memory.get());
            const auto limit = base_ + static_cast<uintptr_t>(maximum_slots) * stride;
            if (first < base_ + static_cast<size_t>(initial_) * stride || first % stride ||
                first >= limit || bytes > limit - first) return false;
            for (size_t offset = 0; offset < bytes; offset += stride) {
                const uintptr_t next = offset + stride < bytes ? first + offset + stride : 0;
                memcpy(reinterpret_cast<void*>(first + offset), &next, sizeof(next));
            }
            try {
                blocks_.push_back({std::move(memory), bytes});
            } catch (...) {
                return false;
            }
            // No fallible work after publication. The original allocator pops
            // this list, and native free/unload can mix old and new entries.
            slots_ += static_cast<uint32_t>(count);
            committed_ += bytes;
            head = first;
            return true;
        }
        return false;
    }
    bool grow(uintptr_t& head, uint32_t allocated, Budget budget) noexcept {
        return grow(head, allocated, budget, [](void* address, size_t bytes) {
            return VirtualAlloc(address, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        });
    }
};
}
