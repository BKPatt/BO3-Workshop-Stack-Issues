#include "asset_entry_storage.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
struct Original {
    unsigned char* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr,
        asset_entry_storage::native_slots * asset_entry_storage::stride,
        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    ~Original() {if (memory) VirtualFree(memory, 0, MEM_RELEASE);}
};
}
int main() {
    using namespace asset_entry_storage;
    Original original;
    check(original.memory != nullptr, "Allocate original native pool fixture");
    const auto base = reinterpret_cast<uintptr_t>(original.memory);
    for (uint32_t i = 1; i < native_slots; ++i) {
        const uintptr_t next = i + 1 < native_slots ? base + (i + 1) * stride : 0;
        memcpy(original.memory + i * stride, &next, sizeof(next));
    }
    Storage storage;
    check(storage.prepare(base), "Prepare sparse indexed storage");
    check(!storage.contains(base) && !storage.contains(base + 1), "Reserved or unaligned entry accepted");
    uintptr_t head = base + stride;
    uint32_t allocated = 0;
    const Budget ample{16ull << 30, 16ull << 30, 32ull << 30};
    std::vector<uintptr_t> live;
    while (allocated < 1024 * 1024) {
        if (!head) {
            const std::vector<unsigned char> before(original.memory, original.memory + native_slots * stride);
            check(storage.grow(head, allocated, ample), "Grow beyond original 156672 entries");
            check(!memcmp(before.data(), original.memory, before.size()), "Growth modified original entries");
        }
        check(storage.contains(head) && storage.address(storage.index(head)) == head, "Sparse index lost its address");
        live.push_back(head);
        memcpy(&head, reinterpret_cast<void*>(head), sizeof(head));
        ++allocated;
    }
    check(storage.base() == base && storage.segments() > 1, "Growth moved the original base");
    // Native free prepends pointers directly. Mix segments and original entries,
    // then consume the entire list; every address must remain uniquely usable.
    while (head) {
        live.push_back(head);
        memcpy(&head, reinterpret_cast<void*>(head), sizeof(head));
        ++allocated;
    }
    check(allocated == storage.slots() - 1, "Missing or duplicate free entries");
    const auto capacity = storage.slots();
    const auto bytes = storage.committed();
    unsigned attempts = 0;
    check(!storage.grow(head, allocated, ample, [&](void*, size_t) -> void* {++attempts; return nullptr;}),
        "Allocation failure accepted");
    check(attempts && !head && storage.slots() == capacity && storage.committed() == bytes,
        "Failed allocation changed published state");
    check(!storage.grow(head, allocated, {0, 0, 32ull << 30}), "Low memory accepted growth");
    check(!storage.grow(head, allocated - 1, ample), "Inconsistent allocation count accepted");
    for (const auto pointer : live) {
        memcpy(reinterpret_cast<void*>(pointer), &head, sizeof(head));
        head = pointer;
        --allocated;
    }
    check(!allocated && !storage.grow(head, allocated, ample), "Nonempty free list expanded");
    for (auto it = live.rbegin(); it != live.rend(); ++it) {
        check(head == *it && storage.address(storage.index(head)) == head, "Unload/reuse lost native list order");
        memcpy(&head, reinterpret_cast<void*>(head), sizeof(head));
    }
    check(!head && storage.slots() == capacity && storage.committed() == bytes, "Reuse changed storage ownership");
    Storage invalid;
    check(!invalid.prepare(base + 1) && !invalid.prepare(UINTPTR_MAX - 31), "Unrepresentable base accepted");
    std::cout << "Sparse indexed storage passed 1048576 allocations, original-address preservation, mixed-segment reuse and allocation-failure checks\n";
}
