#include "asset_entry_expansion.hpp"
#include "native_bridge.hpp"
#include "MinHook.h"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
struct Image {
    unsigned char* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x20000000, MEM_RESERVE, PAGE_READWRITE));
    ~Image() {if (memory) VirtualFree(memory, 0, MEM_RELEASE);}
    uintptr_t base() const {return reinterpret_cast<uintptr_t>(memory);}
    void commit(uint32_t at, size_t bytes) {
        check(VirtualAlloc(memory + at, bytes, MEM_COMMIT, PAGE_EXECUTE_READWRITE) != nullptr, "Commit native fixture");
    }
    void write(uint32_t at, const void* source, size_t bytes) {
        commit(at, bytes);
        memcpy(memory + at, source, bytes);
        FlushInstructionCache(GetCurrentProcess(), memory + at, bytes);
    }
};
using Allocate = void*(*)(int, unsigned);
Allocate original_allocate{};
asset_entry_expansion::State* active{};
unsigned growths{};
void* allocate(int type, unsigned zone) {
    if (active->active.load() && !*active->head) {
        check(active->grow({16ull << 30, 16ull << 30, 32ull << 30}), "Native callback failed to grow entries");
        ++growths;
    }
    return original_allocate(type, zone);
}
}
int main() {
    using namespace asset_entry_expansion;
    size_t cases = 0;
    check(MH_Initialize() == MH_OK, "Initialize native hook library");
    for (bool legacy : {false, true}) {
        Image image;
        State state;
        active = &state;
        check(image.memory != nullptr, "Reserve native executable fixture");
        const auto& profile = asset_entry_profile::profiles[legacy ? 1 : 0];
        for (const auto& range : profile.ranges) {
            image.write(range.rva, profile.bytes.data() + range.offset, range.size);
        }
        auto read = [&](unsigned at, void* data, size_t bytes) {
            memcpy(data, image.memory + at, bytes);
            return true;
        };
        check(state.verify(legacy, read), "Verify exact indexed-entry consumer profile");
        for (const auto& range : profile.ranges) {
            for (auto offset : {0u, range.size / 2, range.size - 1}) {
                image.memory[range.rva + offset] ^= 1;
                check(!state.verify(legacy, read), "Changed native reader accepted");
                image.memory[range.rva + offset] ^= 1;
                ++cases;
            }
        }
        auto unreadable = [](unsigned, void*, size_t) {return false;};
        check(!state.verify(legacy, unreadable), "Unreadable reader accepted");
        check(state.prepare(image.base(), legacy, read), "Prepare entry allocation callback");
        image.commit(0x9391000, 4096);
        image.commit(0x9448000, 0x4ca000);
        image.commit(0x9917000, 4096);
        const auto pool = image.base() + pool_rva;
        for (uint32_t i = 1; i < asset_entry_storage::native_slots; ++i) {
            const uintptr_t next = i + 1 < asset_entry_storage::native_slots ? pool + (i + 1) * 32 : 0;
            memcpy(reinterpret_cast<void*>(pool + i * 32), &next, 8);
        }
        *state.head = pool + 32;
        check(!state.capture(read), "Uninitialized native DB accepted");
        image.memory[initialized_rva] = 1;
        check(state.capture(read), "Capture initialized native free list");

        // Execute the original native allocator. Only its external
        // header/profiler callbacks are fixtures.
        const auto shift = legacy ? 0x6c0u : 0u;
        const unsigned char profiler[]{0x31, 0xc0, 0xc3};
        image.write(0x2241cc0 + shift, profiler, sizeof(profiler));
        image.write(0x2242070 + shift, profiler, sizeof(profiler));
        native_bridge::Bytes header;
        header.absolute(0, 0x12345678000ull);
        header.add({0xc3});
        image.write(0x141f6c0, header.data(), header.size());
        auto entry = reinterpret_cast<Allocate>(image.base() + allocator_rva);
        check(MH_CreateHook(reinterpret_cast<void*>(entry), reinterpret_cast<void*>(&allocate),
            reinterpret_cast<void**>(&original_allocate)) == MH_OK, "Create entry allocation detour");
        check(MH_EnableHook(reinterpret_cast<void*>(entry)) == MH_OK, "Enable entry allocation detour");
        const auto first = entry(47, 336);
        check(reinterpret_cast<uintptr_t>(first) == pool + 32 && !state.storage.committed(), "Inactive callback changed native allocation");
        state.active.store(true);
        std::array<unsigned char, 32> preserved{};
        memcpy(preserved.data(), first, preserved.size());
        const auto previous_growths = growths;
        for (uint32_t i = 1; i < 1024 * 1024; ++i) {
            const auto pointer = reinterpret_cast<uintptr_t>(entry(47, i % 65535 + 1));
            check(state.storage.contains(pointer), "Native allocator returned an unknown entry");
            check(state.storage.address(state.storage.index(pointer)) == pointer, "Native sparse entry lost address identity");
            const auto* words = reinterpret_cast<const uint32_t*>(pointer);
            check(words[0] == 47 && reinterpret_cast<const unsigned char*>(pointer)[0x10] == static_cast<unsigned char>(i % 65535 + 1),
                "Native type or zone initialization changed");
        }
        check(*state.allocated == 1024 * 1024 && growths > previous_growths, "Native allocation count did not cross original pool size");
        check(!memcmp(first, preserved.data(), preserved.size()), "Growth moved or overwrote an original live entry");
        check(MH_DisableHook(reinterpret_cast<void*>(entry)) == MH_OK, "Disable owned test detour");
        check(MH_RemoveHook(reinterpret_cast<void*>(entry)) == MH_OK, "Remove owned test detour");
        check(!memcmp(reinterpret_cast<const void*>(entry), "\x40\x57\x48\x83\xec\x30", 6), "Detour rollback lost native entry bytes");
        active = nullptr;
        cases += 1024 * 1024;
    }
    check(MH_Uninitialize() == MH_OK, "Release native hook library");
    std::cout << "Native indexed-entry callbacks passed both executable profiles: " << cases
              << " allocation/signature checks, " << growths << " growths; header/profiler callbacks stubbed\n";
}
