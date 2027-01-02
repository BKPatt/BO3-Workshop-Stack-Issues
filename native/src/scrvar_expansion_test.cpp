#include "scrvar_expansion.hpp"
#include "capacity_guard_read.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct Memory {
    std::map<uint32_t, std::vector<unsigned char>> rows;

    unsigned char* at(uint32_t rva, size_t size) {
        auto it = rows.upper_bound(rva);
        if (it == rows.begin()) return nullptr;
        --it;
        const auto offset = uint64_t{rva} - it->first;
        return offset + size <= it->second.size() ? it->second.data() + offset : nullptr;
    }

    bool read(uint32_t rva, void* out, size_t size) {
        auto* source = at(rva, size);
        if (!source) return false;
        std::memcpy(out, source, size);
        return true;
    }

    bool write(uint32_t rva, const void* in, size_t size) {
        auto* destination = at(rva, size);
        if (!destination) return false;
        std::memcpy(destination, in, size);
        return true;
    }
};

// Reserves an 84 MiB virtual image span and commits only the 4 KiB page
// containing gScrVarGlob[0..1] (0x5124000..0x5124fff), allowing live-process
// server & client pointer reads/writes and ReadProcessMemory in quiescent() to
// execute against real virtual addresses at negligible physical memory cost.
struct SimulatedImage {
    static constexpr size_t reserve_bytes = 0x5200000;
    static constexpr size_t glob_page_rva = 0x5124000;
    unsigned char* base{};

    SimulatedImage() {
        base = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, reserve_bytes, MEM_RESERVE, PAGE_NOACCESS));
        check(base != nullptr, "Reserve simulated image span");
        void* committed = VirtualAlloc(
            base + glob_page_rva, 4096, MEM_COMMIT, PAGE_READWRITE);
        check(committed == base + glob_page_rva, "Commit gScrVarGlob page");
    }

    SimulatedImage(const SimulatedImage&) = delete;
    SimulatedImage& operator=(const SimulatedImage&) = delete;

    ~SimulatedImage() {
        if (base) VirtualFree(base, 0, MEM_RELEASE);
    }

    uintptr_t address() const noexcept { return reinterpret_cast<uintptr_t>(base); }

    scrvar_expansion::ScrVar*& variables_ptr(bool legacy) const noexcept {
        return *reinterpret_cast<scrvar_expansion::ScrVar**>(
            base + scrvar_expansion::variables_ptr_rva(legacy));
    }

    uint32_t*& hash_list_ptr(bool legacy) const noexcept {
        return *reinterpret_cast<uint32_t**>(
            base + scrvar_expansion::hash_list_rva(legacy));
    }

    scrvar_expansion::ScrVar*& client_variables_ptr(bool legacy) const noexcept {
        return *reinterpret_cast<scrvar_expansion::ScrVar**>(
            base + scrvar_expansion::client_variables_ptr_rva(legacy));
    }

    uint32_t*& client_hash_list_ptr(bool legacy) const noexcept {
        return *reinterpret_cast<uint32_t**>(
            base + scrvar_expansion::client_hash_list_rva(legacy));
    }
};

void native_hash_insert(std::vector<scrvar_expansion::ScrVar>& pool,
                        std::vector<uint32_t>& hash_list,
                        uint32_t index) {
    const auto& var = pool[index];
    check(var.parent_id != 0, "Hashed variable requires non-zero parent_id");
    const uint16_t bucket = scrvar_expansion::hash_bucket(var.parent_id, var.name_index);
    pool[index].hash_next = hash_list[bucket];
    hash_list[bucket] = index;
}

struct ActiveSpec {
    uint32_t slot;
    uint32_t parent_id;
    uint64_t name_index;
    uint32_t type;
    uint32_t flags;
    uint64_t value;
    uint32_t next_sibling;
    uint32_t prev_sibling;
    bool hashed;
};

struct PopulatedNativeFixture {
    std::vector<scrvar_expansion::ScrVar> native_pool;
    std::vector<uint32_t> hash_list;
    std::vector<ActiveSpec> active_specs;
    std::vector<uint32_t> free_order;
    size_t expected_remapped{};
};

// Constructs a populated native ScrVar pool (server 130,000-slot or client
// 65,000-slot) and 65,536-entry retail hash table exercising:
//  - Canonical SL_GetString child variables ([1 .. 0x1ffff]) & "origin" (0x722885f3).
//  - Sequential integer array element keys (0, 1, 2, ...).
//  - Object varId reference variables (0x20000 + varId).
//  - Live VM thread/notify sentinels (orig_slots + 0x20000/+1) at bucket head,
//    middle of collision chain, tail of collision chain, colliding destination
//    buckets, both sentinels on the same parent, and an unhashed sentinel.
//  - Boundary slot orig_slots - 1 active and slot 1 active, plus a non-sequential
//    acyclic free list across all remaining slots in [1 .. orig_slots - 1].
PopulatedNativeFixture make_populated_fixture(uint32_t orig_slots = scrvar_expansion::original_slots,
                                              uint32_t exp_slots = scrvar_expansion::expanded_slots) {
    using namespace scrvar_expansion;
    const uint64_t old_s0 = uint64_t{orig_slots} + key_var_base;
    const uint64_t old_s1 = old_s0 + 1;
    const uint64_t new_s0 = uint64_t{exp_slots} + key_var_base;

    PopulatedNativeFixture fx;
    fx.native_pool.assign(orig_slots, ScrVar{});
    fx.hash_list.assign(original_hash_buckets, 0u);

    std::vector<uint8_t> occupied(orig_slots, 0);
    occupied[0] = 1;

    auto add_var = [&](uint32_t slot, uint32_t parent_id, uint64_t name_index,
                       uint32_t type, bool hashed = true) {
        check(slot >= 1 && slot < orig_slots && !occupied[slot], "Duplicate fixture slot");
        occupied[slot] = 1;
        ActiveSpec spec{};
        spec.slot = slot;
        spec.parent_id = parent_id;
        spec.name_index = name_index;
        spec.type = type;
        spec.flags = 0x000301u + (slot & 0xffu);
        spec.value = 0xfeedface00000000ull ^ (uint64_t{slot} * 0x9e3779b1u);
        spec.next_sibling = (slot + 7) % orig_slots;
        spec.prev_sibling = (slot + 13) % orig_slots;
        spec.hashed = hashed && (parent_id != 0);

        ScrVar& v = fx.native_pool[slot];
        v.value = spec.value;
        v.type = spec.type;
        v.flags = spec.flags;
        v.free = 0;
        v.name_index = spec.name_index;
        v.next_sibling = spec.next_sibling;
        v.prev_sibling = spec.prev_sibling;
        v.parent_id = spec.parent_id;
        v.hash_next = 0;

        if (spec.hashed) {
            native_hash_insert(fx.native_pool, fx.hash_list, slot);
        }
        if (name_index == old_s0 || name_index == old_s1) {
            ++fx.expected_remapped;
        }
        fx.active_specs.push_back(spec);
    };

    constexpr uint32_t p_chain = 0x111u;
    const uint16_t old_b0 = hash_bucket(p_chain, old_s0);
    const uint16_t new_b0 = hash_bucket(p_chain, new_s0);
    check(hash_bucket(p_chain + 1, old_s0 - 0x65) == old_b0, "Old bucket collision math");
    check(hash_bucket(p_chain + 2, old_s0 - 0xca) == old_b0, "Old bucket collision math 2");
    check(hash_bucket(p_chain + 1, 0x10000ull - 0x65ull) == new_b0, "New bucket collision math");

    add_var(1, p_chain + 1, 0x10000ull - 0x65ull, 2);
    add_var(10, p_chain + 1, old_s0 - 0x65, 3);
    add_var(20, p_chain, old_s0, 1);
    add_var(30, p_chain + 2, old_s0 - 0xca, 4);

    constexpr uint32_t p_tail = 0x222u;
    add_var(40, p_tail, old_s1, 1);
    add_var(41, p_tail + 1, old_s1 - 0x65, 5);

    constexpr uint32_t p_both = 0x333u;
    add_var(50, p_both + 1, old_s0 - 0x65, 6);
    add_var(51, p_both, old_s0, 1);
    add_var(52, p_both, old_s1, 1);

    // Unhashed root/orphan variable holding old_s0 (parent_id == 0) + unhashed container (type 0x15).
    add_var(60, 0, old_s0, 1, /*hashed=*/false);
    add_var(61, 0x444u, 0x1234ull, 0x15, /*hashed=*/false);

    // "origin" canonical string hash (0x722885f3) exercised by Scr_GetClosestOrFarthest / Scr_ArrayGetClosest.
    add_var(62, 0x555u, 0x722885f3ull, 4);

    add_var(orig_slots - 1, 0x444u, key_var_base + (orig_slots - 2), 7);

    const uint32_t spread_count = (orig_slots == client_original_slots) ? 1024u : 2048u;
    for (uint32_t n = 0; n < spread_count; ++n) {
        const uint32_t slot = 100u + n * 61u;
        check(slot < orig_slots - 1, "Spread slot in range");
        const uint32_t parent = 0x500u + (n * 17u);
        uint64_t key = 0;
        if (n % 64 == 0) {
            key = old_s0;
        } else if (n % 64 == 32) {
            key = old_s1;
        } else if (n % 4 == 0) {
            key = uint64_t{n}; // sequential integer array index
        } else if (n % 2 == 0) {
            key = 1ull + ((uint64_t{n} * 257ull) % 0x1ffffull);
        } else {
            key = key_var_base + 1ull + (uint64_t{n} % (orig_slots - 1));
        }
        add_var(slot, parent, key, 1u + (n % 10u));
    }

    for (uint32_t i = orig_slots - 1; i >= 1; --i) {
        if (!occupied[i] && (i % 2 == 0)) fx.free_order.push_back(i);
    }
    for (uint32_t i = 1; i < orig_slots; ++i) {
        if (!occupied[i] && (i % 2 == 1)) fx.free_order.push_back(i);
    }
    check(1 + fx.active_specs.size() + fx.free_order.size() == orig_slots,
          "Native fixture slot accounting mismatch");

    fx.native_pool[0].type = 0;
    fx.native_pool[0].free = fx.free_order.empty() ? 0u : fx.free_order.front();
    for (size_t idx = 0; idx < fx.free_order.size(); ++idx) {
        const uint32_t slot = fx.free_order[idx];
        fx.native_pool[slot].type = var_free;
        fx.native_pool[slot].free = (idx + 1 < fx.free_order.size()) ? fx.free_order[idx + 1] : 0u;
    }
    return fx;
}

void verify_migrated_pool(const scrvar_expansion::ScrVar* pool,
                          const uint32_t* expanded_hash_list,
                          const PopulatedNativeFixture& fx,
                          bool extended_first,
                          uint32_t orig_slots = scrvar_expansion::original_slots,
                          uint32_t exp_slots = scrvar_expansion::expanded_slots) {
    using namespace scrvar_expansion;
    const uint64_t old_s0 = uint64_t{orig_slots} + key_var_base;
    const uint64_t old_s1 = old_s0 + 1;
    const uint64_t new_s0 = uint64_t{exp_slots} + key_var_base;
    const uint64_t new_s1 = new_s0 + 1;

    check(pool[0].type == 0, "Slot 0 head type changed");

    size_t expected_hashed_count = 0;
    std::vector<uint8_t> is_active(exp_slots, 0);
    for (const auto& spec : fx.active_specs) {
        is_active[spec.slot] = 1;
        const ScrVar& actual = pool[spec.slot];
        check(actual.value == spec.value &&
              actual.type == spec.type &&
              actual.flags == spec.flags &&
              actual.next_sibling == spec.next_sibling &&
              actual.prev_sibling == spec.prev_sibling &&
              actual.parent_id == spec.parent_id,
              "Migrated active variable payload changed");

        const bool was_s0 = (spec.name_index == old_s0);
        const bool was_s1 = (spec.name_index == old_s1);
        const uint64_t expected_key = was_s0 ? new_s0
                                    : (was_s1 ? new_s1 : spec.name_index);
        check(actual.name_index == expected_key, "Migrated variable nameIndex mismatch");

        if (spec.hashed) {
            ++expected_hashed_count;
            check(find_variable_index(pool, expanded_hash_list, spec.parent_id, expected_key,
                                      exp_slots, expanded_hash_buckets) == spec.slot,
                  "4M-bucket FindVariableIndexInternal failed to locate migrated variable");
            if (was_s0 || was_s1) {
                check(find_variable_index(pool, expanded_hash_list, spec.parent_id, spec.name_index,
                                          exp_slots, expanded_hash_buckets) == 0,
                      "Stale old sentinel remained reachable in 4M-bucket hash table");
            }
        } else {
            check(actual.hash_next == 0u, "Unhashed migrated variable retained non-zero hash_next");
        }
    }

    // Verify exact total node count across all 4,194,304 buckets (no lost or duplicate entries).
    size_t total_hashed_in_table = 0;
    for (size_t b = 0; b < expanded_hash_buckets; ++b) {
        uint32_t cur = expanded_hash_list[b];
        for (uint32_t steps = 0; cur != 0; ++steps) {
            check(cur >= 1 && cur < exp_slots && steps < orig_slots && is_active[cur],
                  "Invalid or inactive variable linked in expanded 4M-bucket hash table");
            check(expanded_hash_bucket(pool[cur].parent_id, pool[cur].name_index) == b,
                  "Variable placed in wrong 22-bit expanded hash bucket");
            ++total_hashed_in_table;
            cur = pool[cur].hash_next;
        }
    }
    check(total_hashed_in_table == expected_hashed_count,
          "Expanded 4M-bucket hash table node count mismatch");

    // Walk the entire free list and confirm exact acyclic accounting.
    std::vector<uint8_t> seen_free(exp_slots, 0);
    uint32_t cur = pool[0].free;
    const size_t expected_extended = exp_slots - orig_slots;
    const size_t expected_total_free = fx.free_order.size() + expected_extended;

    if (extended_first) {
        check(cur == orig_slots, "extended_first did not place orig_slots at pool[0].free");
        check(pool[exp_slots - 1].free == fx.free_order.front(),
              "extended_first tail did not splice to native free head");
    } else {
        check(cur == fx.free_order.front(), "Tail splice altered native free head");
        check(pool[fx.free_order.back()].free == orig_slots,
              "Tail splice did not append orig_slots after native free tail");
        check(pool[exp_slots - 1].free == 0u,
              "Tail splice did not terminate at exp_slots - 1");
    }

    size_t free_count = 0;
    size_t step = 0;
    while (cur != 0) {
        check(cur >= 1 && cur < exp_slots, "Free list index out of bounds");
        check(!seen_free[cur], "Cycle detected in migrated free list");
        check(!is_active[cur], "Free list overlaps an active variable");
        check(pool[cur].type == var_free, "Free list slot lacks VAR_FREE (0x1b) type");
        if (extended_first) {
            if (step < expected_extended) {
                check(cur == orig_slots + step, "Extended prefix not sequential");
            } else {
                check(cur == fx.free_order[step - expected_extended],
                      "Native suffix order changed after extended prefix");
            }
        } else {
            if (step < fx.free_order.size()) {
                check(cur == fx.free_order[step], "Native prefix order changed");
            } else {
                check(cur == orig_slots + (step - fx.free_order.size()),
                      "Extended suffix not sequential");
            }
        }
        seen_free[cur] = 1;
        cur = pool[cur].free;
        ++free_count;
        ++step;
    }

    check(free_count == expected_total_free, "Migrated free slot count mismatch");
    check(1 + fx.active_specs.size() + free_count == exp_slots,
          "Total expanded slot accounting mismatch");
    for (uint32_t i = 1; i < exp_slots; ++i) {
        check((is_active[i] ^ seen_free[i]) == 1,
              "Every non-zero slot must be either active or free");
    }
}

void simulate_scr_init_variables(scrvar_expansion::ScrVar* pool,
                                 uint32_t exp_slots = scrvar_expansion::expanded_slots) {
    scrvar_expansion::init_fresh_free_list(pool, exp_slots);
}

void verify_fresh_free_list(const scrvar_expansion::ScrVar* pool, uint32_t exp_slots) {
    using namespace scrvar_expansion;
    check(pool[0].type == 0 && pool[0].free == 1u, "Fresh free list head mismatch");
    for (uint32_t i = 1; i < exp_slots; ++i) {
        check(pool[i].type == var_free, "Fresh free list slot missing VAR_FREE");
        const uint32_t expected_next = (i + 1 < exp_slots) ? (i + 1) : 0u;
        check(pool[i].free == expected_next, "Fresh free list link mismatch");
    }
}

// Tests near-bitmap AND near-thunks two-window fallback (Wine/Proton fallback
// when the Windows preferred above-image window [image + 0x20000000, image + 0x70000000) is full).
void test_near_alloc_fallbacks() {
    using namespace scrvar_expansion;
    struct MockWineOs {
        uintptr_t image_base;
        size_t expected_size;
        mutable size_t window1_probes{};
        mutable uintptr_t chosen{};

        bool query(uintptr_t address, MEMORY_BASIC_INFORMATION& info) const noexcept {
            info = {};
            info.BaseAddress = reinterpret_cast<void*>(address & ~uintptr_t{0xfff});
            if (address < image_base && address >= image_base - 0x20000000ull) {
                info.RegionSize = 0x100000;
                info.State = MEM_FREE;
                return true;
            }
            if (address >= image_base + 0x20000000ull && address < image_base + 0x70000000ull) {
                ++window1_probes;
            }
            info.RegionSize = 0x10000000;
            info.State = MEM_COMMIT;
            return true;
        }

        void* fixed(uintptr_t address, size_t size, DWORD) const noexcept {
            if (address >= image_base || size != expected_size) return nullptr;
            chosen = address;
            return reinterpret_cast<void*>(address);
        }

        void* bounded(uintptr_t, uintptr_t, size_t, DWORD) const noexcept {
            return nullptr;
        }

        void release(void*) const noexcept {}
    };

    constexpr uintptr_t fake_image = 0x140000000ull;
    {
        MockWineOs os{fake_image, bitmap_bytes};
        auto* ptr = allocate_near_bitmap_with(os, fake_image);
        check(ptr != nullptr && os.window1_probes > 0 && os.chosen < fake_image,
              "Wine/Proton below-image near-bitmap fallback failed");
        for (const auto& site : bitmap_lea_sites) {
            const auto origin = static_cast<intptr_t>(fake_image + site.rva + 7);
            const auto delta = static_cast<intptr_t>(os.chosen) - origin;
            check(delta >= INT32_MIN && delta <= INT32_MAX,
                  "Fallback near-bitmap exceeded signed 32-bit RIP displacement");
        }
        check(allocate_near_bitmap_with(os, 0) == nullptr, "Null image base accepted for bitmap");
    }
    {
        MockWineOs os{fake_image, thunk_page_bytes};
        auto* ptr = allocate_near_thunks_with(os, fake_image);
        check(ptr != nullptr && os.window1_probes > 0 && os.chosen < fake_image,
              "Wine/Proton below-image near-thunks fallback failed");
        for (const auto& site : hash_thunk_sites) {
            const auto fwd_origin = static_cast<intptr_t>(fake_image + site.rva + 5);
            const auto fwd_delta = static_cast<intptr_t>(os.chosen) - fwd_origin;
            const auto back_origin = static_cast<intptr_t>(os.chosen + thunk_page_bytes);
            const auto back_delta = static_cast<intptr_t>(fake_image + site.resume_rva) - back_origin;
            check(fwd_delta >= INT32_MIN && fwd_delta <= INT32_MAX &&
                  back_delta >= INT32_MIN && back_delta <= INT32_MAX,
                  "Fallback near-thunks exceeded signed 32-bit jmp rel32 displacement");
        }
        check(allocate_near_thunks_with(os, 0) == nullptr, "Null image base accepted for thunks");
    }
}

// Simulates Issue #56 high-load server VM (3,000,000 live hashed variables mixing
// 17-bot PositionQuery sequential array keys 0..2047, "origin" 0x722885f3 fields,
// canonical SL_GetString fields, and varId keys) and verifies load factor < 1.0
// and O(1) probe distribution across the 4,194,304-bucket hash table.
void test_high_load_4m_hash_distribution() {
    using namespace scrvar_expansion;
    constexpr uint32_t total_vars = 3000000u;
    std::vector<uint32_t> bucket_counts(expanded_hash_buckets, 0u);

    for (uint32_t i = 0; i < total_vars; ++i) {
        uint32_t parent_id = 0;
        uint64_t name_index = 0;
        const uint32_t kind = i & 3u;
        if (kind == 0u) {
            // PositionQuery points[] sequential integer indices 0..255 on sequential array parents
            parent_id = 0x10000u + (i >> 8);
            name_index = i & 0xffu;
        } else if (kind == 1u) {
            // Point struct fields ("origin" = 0x722885f3, "score", etc.) on sequential point objects
            parent_id = 0x100000u + i;
            name_index = (i & 4u) ? 0x722885f3ull : (1ull + ((uint64_t{i} * 131ull) & 0xffffull));
        } else if (kind == 2u) {
            // Object varId references (0x20000 + varId) across expanded 4M range
            parent_id = 0x500u + (i % 4096u);
            name_index = key_var_base + 1ull + i;
        } else {
            // Wait/notify sentinel keys & thread locals
            parent_id = 0x200000u + (i >> 2);
            name_index = (i & 8u) ? new_sentinel_0 : (0x1000ull + (i & 0x3fffull));
        }
        const uint32_t b = expanded_hash_bucket(parent_id, name_index);
        check(b < expanded_hash_buckets, "expanded_hash_bucket out of 4M range");
        ++bucket_counts[b];
    }

    uint32_t max_chain = 0;
    uint64_t total_probes = 0;
    size_t non_empty = 0;
    for (const uint32_t c : bucket_counts) {
        if (c > 0) {
            ++non_empty;
            if (c > max_chain) max_chain = c;
            // Successful lookup visits 1 + 2 + ... + c probes across the c items in bucket
            total_probes += (uint64_t{c} * (uint64_t{c} + 1ull)) / 2ull;
        }
    }
    const double avg_probes = static_cast<double>(total_probes) / static_cast<double>(total_vars);
    // Expected Poisson(lambda = 3.0M / 4.194M = 0.715): non_empty ~2.14M, avg_probes ~1.36, max_chain <= 12
    // (versus retail 65,536-bucket avg_probes >= 23.9 and max_chain >= 80+!).
    check(non_empty > 2000000u && avg_probes < 1.50 && max_chain <= 16u,
          "4,194,304-bucket hash distribution degraded under 3,000,000-variable load");
}

size_t check_quiescence(const scrvar_expansion::State& state,
                        uintptr_t native_pool_addr,
                        uintptr_t client_native_pool_addr,
                        uintptr_t native_hash_addr,
                        uintptr_t client_native_hash_addr) {
    using namespace scrvar_expansion;
    struct Probe {
        uintptr_t pointer;
        std::atomic<DWORD> stop{}, ready{};
        uintptr_t continuation{};
    };
    static_assert(offsetof(Probe, stop) == 8 && offsetof(Probe, ready) == 12);

    const unsigned char bytes[]{
        0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x01, 0x48, 0x89, 0x44, 0x24, 0x08,
        0x48, 0x8b, 0x41, 0x10, 0x48, 0x89, 0x44, 0x24, 0x10, 0x31, 0xc0,
        0xc7, 0x41, 0x0c, 0x01, 0x00, 0x00, 0x00, 0xf3, 0x90, 0x83, 0x79, 0x08,
        0x00, 0x74, 0xf8, 0x48, 0x83, 0xc4, 0x28, 0xc3
    };
    struct Code {
        unsigned char* memory = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        ~Code() {
            if (memory) VirtualFree(memory, 0, MEM_RELEASE);
        }
    } code;
    check(code.memory != nullptr, "Reserve quiescence fixture code");
    std::memcpy(code.memory, bytes, sizeof(bytes));
    DWORD previous{};
    check(VirtualProtect(code.memory, 4096, PAGE_EXECUTE_READ, &previous) != FALSE,
          "Seal quiescence fixture code");
    FlushInstructionCache(GetCurrentProcess(), code.memory, sizeof(bytes));

    struct Case {
        uintptr_t pointer;
        bool allowed;
    };
    const std::array<Case, 26> cases{{
        {state.image + vm_code_begin_rva, false},
        {state.image + vm_code_end_rva - 1, false},
        {state.image + 0x12dba3au, false}, // Scr_DumpScriptThreads stack bitmap LEA
        {state.image + 0x12dbecdu, false}, // Scr_DumpScriptThreads chained out-of-line tail
        {state.image + 0x12d3c50u, false}, // Chained .pdata tail of 0x12d36c0..0x12d3c56
        {state.image + 0x12ec600u, false}, // Chained .pdata tail of 0x12ec4c0..0x12ec69a
        {state.image + 0x12e04ffu, false}, // Leaf UnlinkVariableFromHash hash site #23
        {state.image + 0x12e5415u, false}, // Scr_ArrayGetClosest hash site #28
        {state.image + 0x12d7b40u, true},  // SL_GetStringOfSize (unrelated string-table neighbour)
        {state.image + hash_list_rva(state.legacy), false},
        {state.image + variables_ptr_rva(state.legacy), false},
        {state.image + client_hash_list_rva(state.legacy), false},
        {state.image + client_variables_ptr_rva(state.legacy), false},
        {native_pool_addr, false},
        {native_pool_addr + original_pool_bytes, false},
        {client_native_pool_addr, false},
        {client_native_pool_addr + client_original_pool_bytes, false},
        {native_hash_addr, false},
        {native_hash_addr + original_hash_bytes, false},
        {client_native_hash_addr, false},
        {client_native_hash_addr + original_hash_bytes, false},
        {reinterpret_cast<uintptr_t>(state.pool), true},
        {reinterpret_cast<uintptr_t>(state.client_pool), true},
        {reinterpret_cast<uintptr_t>(state.hash_pool), true},
        {reinterpret_cast<uintptr_t>(state.client_hash_pool), true},
        {reinterpret_cast<uintptr_t>(state.near_bitmap), true},
    }};

    for (const auto& test_case : cases) {
        Probe probe{test_case.pointer};
        struct Worker {
            HANDLE handle{};
            Probe& probe;
            ~Worker() {
                probe.stop.store(1);
                if (handle) {
                    WaitForSingleObject(handle, 5000);
                    CloseHandle(handle);
                }
            }
        } worker{
            CreateThread(nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(code.memory),
                         &probe, 0, nullptr),
            probe
        };
        check(worker.handle != nullptr, "Start ScrVar quiescence worker");
        const auto deadline = GetTickCount64() + 5000;
        while (!probe.ready.load() && GetTickCount64() < deadline) SwitchToThread();
        check(probe.ready.load() != 0, "ScrVar quiescence worker failed to enter loop");
        {
            native_compat::PausedThreads paused;
            check(paused.pause(true), "Suspend threads with full contexts");
            check(state.quiescent(paused) == test_case.allowed,
                  "ScrVar quiescence decision mismatch");
            if (!test_case.allowed) {
                check(paused.rejected_address == test_case.pointer,
                      "ScrVar quiescence reported unexpected retained pointer");
            }
        }
    }

    native_compat::PausedThreads no_contexts;
    check(!state.quiescent(no_contexts),
          "ScrVar quiescence accepted missing register/stack inspection");
    return cases.size() + 1;
}

// Verify quiescent() while state.active == true (pre-restore posture): threads
// executing in near_thunks or retaining pointers into owned expanded pools,
// 4M-bucket hash tables, or near_bitmap must be rejected.
size_t check_active_quiescence(const scrvar_expansion::State& state) {
    using namespace scrvar_expansion;
    check(state.active.load(), "check_active_quiescence requires active state");
    struct Probe {
        uintptr_t pointer;
        std::atomic<DWORD> stop{}, ready{};
        uintptr_t continuation{};
    };
    const unsigned char bytes[]{
        0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x01, 0x48, 0x89, 0x44, 0x24, 0x08,
        0x48, 0x8b, 0x41, 0x10, 0x48, 0x89, 0x44, 0x24, 0x10, 0x31, 0xc0,
        0xc7, 0x41, 0x0c, 0x01, 0x00, 0x00, 0x00, 0xf3, 0x90, 0x83, 0x79, 0x08,
        0x00, 0x74, 0xf8, 0x48, 0x83, 0xc4, 0x28, 0xc3
    };
    struct Code {
        unsigned char* memory = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        ~Code() { if (memory) VirtualFree(memory, 0, MEM_RELEASE); }
    } code;
    check(code.memory != nullptr, "Reserve active-quiescence fixture code");
    std::memcpy(code.memory, bytes, sizeof(bytes));
    DWORD previous{};
    check(VirtualProtect(code.memory, 4096, PAGE_EXECUTE_READ, &previous) != FALSE,
          "Seal active-quiescence fixture code");
    FlushInstructionCache(GetCurrentProcess(), code.memory, sizeof(bytes));

    struct Case { uintptr_t pointer; bool allowed; };
    const auto thunk_base = reinterpret_cast<uintptr_t>(state.near_thunks);
    const std::array<Case, 9> cases{{
        {state.thunk_addresses[0], false},
        {thunk_base + thunk_page_bytes - 1, false},
        {reinterpret_cast<uintptr_t>(state.pool), false},
        {reinterpret_cast<uintptr_t>(state.pool) + pool_bytes, false},
        {reinterpret_cast<uintptr_t>(state.client_pool), false},
        {reinterpret_cast<uintptr_t>(state.hash_pool) + expanded_hash_bytes, false},
        {reinterpret_cast<uintptr_t>(state.client_hash_pool), false},
        {reinterpret_cast<uintptr_t>(state.near_bitmap), false},
        {state.image + 0x12d7b40u, true}, // SL_GetStringOfSize remains allowed
    }};

    for (const auto& test_case : cases) {
        Probe probe{test_case.pointer};
        struct Worker {
            HANDLE handle{};
            Probe& probe;
            ~Worker() {
                probe.stop.store(1);
                if (handle) { WaitForSingleObject(handle, 5000); CloseHandle(handle); }
            }
        } worker{
            CreateThread(nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(code.memory),
                         &probe, 0, nullptr),
            probe
        };
        check(worker.handle != nullptr, "Start active ScrVar quiescence worker");
        const auto deadline = GetTickCount64() + 5000;
        while (!probe.ready.load() && GetTickCount64() < deadline) SwitchToThread();
        check(probe.ready.load() != 0, "Active ScrVar quiescence worker failed to enter loop");
        {
            native_compat::PausedThreads paused;
            check(paused.pause(true), "Suspend threads for active quiescence");
            check(state.quiescent(paused) == test_case.allowed,
                  "Active ScrVar quiescence decision mismatch");
            if (!test_case.allowed) {
                check(paused.rejected_address == test_case.pointer,
                      "Active ScrVar quiescence reported unexpected retained pointer");
            }
        }
    }
    return cases.size();
}

// End-to-end hardware execution of all 28 sealed PAGE_EXECUTE_READ near_thunks:
// commits the simulated image page at each site, writes the patched jmp rel32
// (plus real middle bytes and patched 3-byte NOP on split sites #11 and #23),
// executes real x86-64 control transfer site -> near_thunks[idx] -> resume_rva,
// and verifies 64-bit zero-extended buckets, auxiliary shifts, and 0 register clobbers.
size_t verify_hardware_thunks(SimulatedImage& sim,
                              const scrvar_expansion::State& state,
                              const std::array<scrvar_expansion::profile::Guard, 50>& guards,
                              const std::array<unsigned char, 2559>& guard_bytes) {
    using namespace scrvar_expansion;
    struct RegFile {
        // 0=rax,1=rcx,2=rdx,3=rbx,4=rsp_unused,5=rbp,6=rsi,7=rdi,8..15=r8..r15
        std::array<uint64_t, 16> r{};
    };
    static constexpr unsigned char harness_bytes[]{
        0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x83, 0xec, 0x28,
        0x48, 0x89, 0x0c, 0x24,
        0x48, 0x89, 0x54, 0x24, 0x08,
        0x48, 0x8b, 0x41, 0x00,
        0x48, 0x8b, 0x51, 0x10,
        0x48, 0x8b, 0x59, 0x18,
        0x48, 0x8b, 0x69, 0x28,
        0x48, 0x8b, 0x71, 0x30,
        0x48, 0x8b, 0x79, 0x38,
        0x4c, 0x8b, 0x41, 0x40,
        0x4c, 0x8b, 0x49, 0x48,
        0x4c, 0x8b, 0x51, 0x50,
        0x4c, 0x8b, 0x59, 0x58,
        0x4c, 0x8b, 0x61, 0x60,
        0x4c, 0x8b, 0x69, 0x68,
        0x4c, 0x8b, 0x71, 0x70,
        0x4c, 0x8b, 0x79, 0x78,
        0x48, 0x8b, 0x49, 0x08,
        0xff, 0x64, 0x24, 0x08,
        // epilogue at offset 89:
        0x48, 0x89, 0x4c, 0x24, 0x10,
        0x48, 0x8b, 0x0c, 0x24,
        0x48, 0x89, 0x41, 0x00,
        0x48, 0x8b, 0x44, 0x24, 0x10,
        0x48, 0x89, 0x41, 0x08,
        0x48, 0x89, 0x51, 0x10,
        0x48, 0x89, 0x59, 0x18,
        0x48, 0x89, 0x69, 0x28,
        0x48, 0x89, 0x71, 0x30,
        0x48, 0x89, 0x79, 0x38,
        0x4c, 0x89, 0x41, 0x40,
        0x4c, 0x89, 0x49, 0x48,
        0x4c, 0x89, 0x51, 0x50,
        0x4c, 0x89, 0x59, 0x58,
        0x4c, 0x89, 0x61, 0x60,
        0x4c, 0x89, 0x69, 0x68,
        0x4c, 0x89, 0x71, 0x70,
        0x4c, 0x89, 0x79, 0x78,
        0x48, 0x83, 0xc4, 0x28,
        0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c,
        0x5f, 0x5e, 0x5d, 0x5b, 0xc3
    };
    struct ExecPage {
        unsigned char* mem = static_cast<unsigned char*>(
            VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        ~ExecPage() { if (mem) VirtualFree(mem, 0, MEM_RELEASE); }
    } harness;
    check(harness.mem != nullptr, "Allocate hardware thunk harness page");
    std::memcpy(harness.mem, harness_bytes, sizeof(harness_bytes));
    DWORD old_prot{};
    check(VirtualProtect(harness.mem, 4096, PAGE_EXECUTE_READ, &old_prot) != FALSE,
          "Seal hardware thunk harness page");
    FlushInstructionCache(GetCurrentProcess(), harness.mem, sizeof(harness_bytes));
    using RunFn = void(*)(RegFile*, uintptr_t);
    const auto run = reinterpret_cast<RunFn>(harness.mem);
    const uint64_t epilogue_addr = reinterpret_cast<uint64_t>(harness.mem + 89);

    enum class NameSrc : int8_t {
        gpr_rbx = 3, gpr_rdx = 2, gpr_r8 = 8, gpr_r9 = 9, gpr_r10 = 10, gpr_r11 = 11, gpr_r14 = 14,
        mem_r8_rsi = -1, mem_r8_rbx = -2, const_origin = -3
    };
    struct SiteSpec {
        uint8_t parent_reg;
        NameSrc name_src;
        uint8_t bucket_reg;
        int8_t aux_shl8_reg;
    };
    static constexpr std::array<SiteSpec, 28> specs{{
        {0, NameSrc::gpr_rbx,      0, -1}, // #01
        {3, NameSrc::mem_r8_rsi,   0, -1}, // #02
        {0, NameSrc::mem_r8_rbx,   0, -1}, // #03
        {0, NameSrc::gpr_r10,      1, -1}, // #04
        {0, NameSrc::gpr_r10,      8, 15}, // #05 (shl r15, 8)
        {0, NameSrc::gpr_r8,       1, -1}, // #06
        {0, NameSrc::gpr_r14,      1, -1}, // #07
        {0, NameSrc::gpr_rdx,      1, -1}, // #08
        {0, NameSrc::gpr_r10,      1, -1}, // #09
        {0, NameSrc::gpr_r9,       1, -1}, // #10
        {0, NameSrc::gpr_r9,       1, -1}, // #11 (split)
        {0, NameSrc::gpr_r9,       1, -1}, // #12
        {0, NameSrc::gpr_r10,      1, -1}, // #13
        {0, NameSrc::gpr_r8,       1, -1}, // #14
        {0, NameSrc::gpr_r9,       1, -1}, // #15
        {0, NameSrc::gpr_r9,       1, -1}, // #16
        {0, NameSrc::gpr_r9,       8,  1}, // #17 (shl rcx, 8)
        {0, NameSrc::gpr_r11,      9,  1}, // #18 (shl rcx, 8)
        {0, NameSrc::gpr_r8,       9,  1}, // #19 (shl rcx, 8)
        {0, NameSrc::gpr_r11,      9,  1}, // #20 (shl rcx, 8)
        {0, NameSrc::gpr_r8,       9,  1}, // #21 (shl rcx, 8)
        {3, NameSrc::mem_r8_rsi,   0, -1}, // #22
        {0, NameSrc::gpr_r8,       1, -1}, // #23 (split)
        {0, NameSrc::gpr_r8,       9,  1}, // #24 (shl rcx, 8)
        {0, NameSrc::gpr_rbx,      1, -1}, // #25
        {0, NameSrc::gpr_r14,      0, -1}, // #26
        {0, NameSrc::const_origin, 1, -1}, // #27 ("origin")
        {0, NameSrc::const_origin, 1, -1}, // #28 ("origin")
    }};

    const uintptr_t base = sim.address();
    constexpr size_t code_commit_rva = 0x12d9000u;
    constexpr size_t code_commit_bytes = 0x10000u; // covers 0x12d9000..0x12e8fff
    check(VirtualAlloc(sim.base + code_commit_rva, code_commit_bytes,
                       MEM_COMMIT, PAGE_READWRITE) == sim.base + code_commit_rva,
          "Commit simulated .text window for hardware thunk test");

    struct CommitGuard {
        unsigned char* ptr;
        size_t bytes;
        ~CommitGuard() { VirtualFree(ptr, bytes, MEM_DECOMMIT); }
    } decommit_guard{sim.base + code_commit_rva, code_commit_bytes};

    static constexpr std::array<std::pair<uint32_t, uint64_t>, 4> test_vectors{{
        {0x00000001u, 0x0000000000020001ull},
        {0x0001fbd0u, 0x00000000722885f3ull},
        {0x003fffffu, 0x00000005deadbeefull},
        {0x00254321u, 0xffffffff80001234ull},
    }};

    alignas(64) std::array<ScrVar, 4> dummy_vars{};
    alignas(64) std::array<uint8_t, 512> dummy_glob{};
    constexpr uint64_t expected_glob_qword = 0xfeedfacecafebeefull;
    std::memcpy(dummy_glob.data() + 0x180, &expected_glob_qword, sizeof(expected_glob_qword));

    size_t executed = 0;
    for (size_t idx = 0; idx < hash_thunk_sites.size(); ++idx) {
        const auto& site = hash_thunk_sites[idx];
        const auto& spec = specs[idx];
        const auto edit_it = std::find_if(state.edits.begin(), state.edits.end(),
                                          [&](const auto& e) { return e.rva == site.rva; });
        check(edit_it != state.edits.end(), "Locate hash thunk edit for hardware execution");

        const uint32_t exit_rva = site.nop_movzx_rva != 0 ? (site.nop_movzx_rva + 3u) : site.resume_rva;
        check(VirtualProtect(sim.base + code_commit_rva, code_commit_bytes,
                             PAGE_READWRITE, &old_prot) != FALSE,
              "Unseal simulated .text window for site setup");
        std::memset(sim.base + site.rva, 0xcc, (exit_rva - site.rva) + 16u);
        std::memcpy(sim.base + site.rva, edit_it->replacement.data(), edit_it->size);

        if (site.nop_movzx_rva != 0) {
            // Copy real middle instructions from guard_bytes and apply the 3-byte NOP edit.
            bool copied_mid = false;
            for (const auto& g : guards) {
                if (site.resume_rva >= g.rva && exit_rva <= g.rva + g.size) {
                    std::memcpy(sim.base + site.resume_rva,
                                guard_bytes.data() + g.offset + (site.resume_rva - g.rva),
                                site.nop_movzx_rva - site.resume_rva);
                    copied_mid = true;
                    break;
                }
            }
            check(copied_mid, "Copy real middle bytes for split hash site");
            std::memcpy(sim.base + site.nop_movzx_rva, nop3_replacement.data(), 3);
        }

        // 14-byte indirect absolute jump at exit_rva back to harness epilogue:
        unsigned char exit_jmp[14]{0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
        std::memcpy(exit_jmp + 6, &epilogue_addr, sizeof(epilogue_addr));
        std::memcpy(sim.base + exit_rva, exit_jmp, sizeof(exit_jmp));

        check(VirtualProtect(sim.base + code_commit_rva, code_commit_bytes,
                             PAGE_EXECUTE_READ, &old_prot) != FALSE,
              "Seal simulated .text window PAGE_EXECUTE_READ");
        FlushInstructionCache(GetCurrentProcess(), sim.base + site.rva, (exit_rva - site.rva) + 16u);

        for (const auto& [parent_id, raw_name] : test_vectors) {
            const uint64_t eff_name = (spec.name_src == NameSrc::const_origin) ? 0x722885f3ull : raw_name;
            const uint32_t expected_bucket = expanded_hash_bucket(parent_id, eff_name);

            RegFile init{};
            for (size_t k = 0; k < 16; ++k) {
                init.r[k] = 0xa5a5000000000000ull | (uint64_t{k + 1} * 0x0101010101ull);
            }
            // Populate dirty upper 32 bits on parent & name registers to verify 32-bit framing & 64-bit zero-extension:
            init.r[spec.parent_reg] = 0xdeadbeef00000000ull | parent_id;
            if (spec.name_src == NameSrc::mem_r8_rsi) {
                dummy_vars[2].name_index = eff_name;
                init.r[8] = reinterpret_cast<uint64_t>(dummy_vars.data());
                init.r[6] = 2 * sizeof(ScrVar);
            } else if (spec.name_src == NameSrc::mem_r8_rbx) {
                dummy_vars[1].name_index = eff_name;
                init.r[8] = reinterpret_cast<uint64_t>(dummy_vars.data());
                init.r[3] = 1 * sizeof(ScrVar);
            } else if (spec.name_src != NameSrc::const_origin) {
                init.r[static_cast<size_t>(spec.name_src)] = eff_name;
            }
            if (spec.aux_shl8_reg >= 0) {
                init.r[static_cast<size_t>(spec.aux_shl8_reg)] = 0x0011223344556677ull;
            }
            if (site.rva == 0x12de015u) { // #11 middle block inputs
                init.r[10] = 1ull;
                init.r[3] = 7ull;
                init.r[2] = reinterpret_cast<uint64_t>(dummy_glob.data());
            } else if (site.rva == 0x12e04ffu) { // #23 middle block inputs
                init.r[10] = 1ull;
            }

            RegFile out = init;
            run(&out, base + site.rva);

            check(out.r[0] == expected_bucket,
                  "Hardware thunk execution returned wrong bucket in rax");
            check(out.r[spec.bucket_reg] == expected_bucket,
                  "Hardware thunk execution returned wrong or non-zero-extended bucket in destination GPR");

            RegFile expected = init;
            expected.r[0] = expected_bucket;
            if (spec.aux_shl8_reg >= 0) {
                expected.r[static_cast<size_t>(spec.aux_shl8_reg)] =
                    init.r[static_cast<size_t>(spec.aux_shl8_reg)] << 8;
            }
            expected.r[spec.bucket_reg] = expected_bucket;
            if (site.rva == 0x12de015u) {
                expected.r[10] = 1ull << 8;
                expected.r[3] = 7ull << 6;
                expected.r[11] = expected_glob_qword;
            } else if (site.rva == 0x12e04ffu) {
                expected.r[8] = 1ull;
                expected.r[10] = base + hash_list_rva(false);
            }

            for (size_t k = 0; k < 16; ++k) {
                if (k == 4) continue; // rsp unused slot
                check(out.r[k] == expected.r[k],
                      "Hardware thunk execution clobbered an unexpected GPR");
            }
            ++executed;
        }
    }
    return executed;
}

// Verification directly against unpacked .text section dumps on disk
// (loaded at RVA 0x1000) when present in the research workspace.
size_t verify_disk_text_dumps() {
    using namespace scrvar_expansion;
    struct DumpSpec {
        std::filesystem::path path;
        bool legacy;
    };
    const auto research_dir = std::filesystem::path(__FILE__).parent_path() / "../../research";
    const std::array<DumpSpec, 2> specs{{
        {research_dir / "game-update/runtime/0-text.bin", false},
        {research_dir / "runtime/text.bin", true},
    }};

    size_t verified_dumps = 0;
    for (const auto& spec : specs) {
        std::error_code ec;
        if (!std::filesystem::exists(spec.path, ec)) continue;
        std::ifstream file(spec.path, std::ios::binary | std::ios::ate);
        if (!file) continue;
        const auto file_size = static_cast<size_t>(file.tellg());
        file.seekg(0, std::ios::beg);
        std::vector<unsigned char> text(file_size);
        check(static_cast<bool>(file.read(reinterpret_cast<char*>(text.data()),
                                          static_cast<std::streamsize>(file_size))),
              "Read unpacked .text dump");

        SimulatedImage sim;
        State state;
        check(state.prepare(sim.address(), spec.legacy), "Prepare state for .text dump check");

        auto read_dump_rva = [&](uint32_t rva, void* out, size_t size) -> bool {
            if (rva < 0x1000u) return false;
            const size_t offset = static_cast<size_t>(rva - 0x1000u);
            if (offset + size > text.size()) return false;
            std::memcpy(out, text.data() + offset, size);
            return true;
        };
        auto read_dump_abs = [&](uintptr_t at, void* out, size_t size) -> bool {
            if (at < sim.address() || at - sim.address() > UINT32_MAX) return false;
            return read_dump_rva(static_cast<uint32_t>(at - sim.address()), out, size);
        };

        check(state.validate_guards(read_dump_abs),
              "Embedded 50-window guard profile did not match on-disk unpacked .text dump");

        for (const auto& e : state.edits) {
            std::array<unsigned char, 15> raw{};
            check(read_dump_rva(e.rva, raw.data(), e.size) &&
                  std::memcmp(raw.data(), e.original.data(), e.size) == 0,
                  "Edit original bytes did not match on-disk unpacked .text dump");
        }

        std::array<char, 15> entry{};
        check(read_dump_rva(init_variables_rva, entry.data(), entry.size()) &&
              std::memcmp(entry.data(), init_variables_entry, init_variables_entry_size) == 0,
              "Scr_InitVariables 15-byte prologue mismatch in .text dump");
        check(read_dump_rva(terminal_error_rva, entry.data(), entry.size()) &&
              std::memcmp(entry.data(), terminal_error_entry, terminal_error_entry_size) == 0,
              "Scr_TerminalError 15-byte prologue mismatch in .text dump");

        // Confirm startup Scr_AllocVariables (0x12df251 server / 0x12df256 client / 0x12df294 0x40000 hashList)
        // stays untouched so zero additional PMem is consumed.
        uint32_t pmem_srv_imm = 0, pmem_cli_imm = 0;
        check(read_dump_rva(0x12df251u, &pmem_srv_imm, sizeof(pmem_srv_imm)) &&
              pmem_srv_imm == original_slots,
              "Unexpected Scr_AllocVariables server immediate in .text dump");
        check(read_dump_rva(0x12df256u, &pmem_cli_imm, sizeof(pmem_cli_imm)) &&
              pmem_cli_imm == client_original_slots,
              "Unexpected Scr_AllocVariables client immediate in .text dump");
        check(std::none_of(state.edits.begin(), state.edits.end(),
                           [](const auto& e) {
                               return (e.rva < 0x12df2d0u && e.rva + e.size > 0x12df230u);
                           }),
              "Manifest must not patch startup Scr_AllocVariables (0x12df230..0x12df2d0)");

        ++verified_dumps;
    }
    return verified_dumps;
}

} // namespace

int main() try {
    using namespace scrvar_expansion;

    static_assert(expanded_slots == 0x400000u && pool_bytes == 256ull * 1024 * 1024);
    static_assert(client_original_slots == 0xfde8u && client_slots == 0xfde8u);
    static_assert(client_expanded_slots == 0x40000u && client_pool_bytes == 16ull * 1024 * 1024);
    static_assert(original_hash_buckets == 0x10000u && expanded_hash_buckets == 0x400000u);
    static_assert(original_hash_bytes == 256ull * 1024 && expanded_hash_bytes == 16ull * 1024 * 1024);
    static_assert(bitmap_loop_iters == 0x2000u && bitmap_bytes == 0x80040u);
    static_assert(edit_count == 71);

    test_near_alloc_fallbacks();
    test_high_load_4m_hash_distribution();

    // Standalone negative & corruption tests for valid_native_pool / migrate_pool
    // (including corrupt native_hash_list rejection with zero source mutations).
    {
        std::vector<ScrVar> dst(expanded_slots);
        std::vector<ScrVar> bad(original_slots);
        std::vector<uint32_t> exp_hashes(expanded_hash_buckets, 0u);
        std::vector<uint32_t> nat_hashes(original_hash_buckets, 0u);

        check(!valid_native_pool(nullptr), "Null native pool accepted");
        check(!valid_native_pool(bad.data(), nullptr, nullptr, 1), "orig_slots < 2 accepted");
        check(!migrate_pool(nullptr, bad.data(), exp_hashes.data(), nat_hashes.data()), "Null destination pool accepted");
        check(!migrate_pool(dst.data(), nullptr, exp_hashes.data(), nat_hashes.data()), "Null source pool accepted");
        check(!migrate_pool(dst.data(), dst.data(), exp_hashes.data(), nat_hashes.data()), "Aliased pool accepted");
        check(!migrate_pool(dst.data(), bad.data(), nat_hashes.data(), nat_hashes.data()), "Aliased hash_list accepted");
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data(), false, nullptr,
                            original_slots, original_slots),
              "exp_slots <= orig_slots accepted");

        bad[0].type = 5;
        check(!valid_native_pool(bad.data()), "Corrupt slot 0 type accepted");

        bad[0].type = 0;
        bad[0].free = original_slots;
        check(!valid_native_pool(bad.data()), "Out-of-range free head accepted");

        bad[0].free = client_original_slots;
        check(!valid_native_pool(bad.data(), nullptr, nullptr, client_original_slots),
              "Out-of-range client free head accepted");

        bad[0].free = 1;
        bad[1].type = 1;
        bad[1].free = 0;
        check(!valid_native_pool(bad.data()), "Non-VAR_FREE node in free list accepted");

        bad[1].type = var_free;
        bad[1].free = 2;
        bad[2].type = var_free;
        bad[2].free = 1;
        check(!valid_native_pool(bad.data()), "Cyclic native free list accepted");
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data()),
              "migrate_pool accepted cyclic native pool");

        // Valid free list, corrupt native_hash_list cases:
        init_fresh_free_list(bad.data(), 16);
        bad[0].free = 3; // slots 1 and 2 active, 3..15 free
        bad[1].type = 1; bad[1].parent_id = 10; bad[1].name_index = 20; bad[1].free = 0;
        bad[2].type = 1; bad[2].parent_id = 10; bad[2].name_index = 21; bad[2].free = 0;

        nat_hashes[0] = 16; // out-of-range >= orig_slots (16)
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data(), false, nullptr, 16, 32),
              "Out-of-range native_hash_list bucket head accepted");

        nat_hashes[0] = 3; // points to VAR_FREE slot 3
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data(), false, nullptr, 16, 32),
              "VAR_FREE slot in native_hash_list accepted");

        nat_hashes[0] = 1;
        bad[1].hash_next = 2;
        bad[2].hash_next = 1; // cycle 1 <-> 2 in hash chain!
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data(), false, nullptr, 16, 32),
              "Cyclic native_hash_list chain accepted");

        // Cross-bucket duplicate slot (same active slot linked from two distinct buckets):
        bad[1].hash_next = 0;
        bad[2].hash_next = 0;
        nat_hashes[0] = 1;
        nat_hashes[5] = 1;
        check(!migrate_pool(dst.data(), bad.data(), exp_hashes.data(), nat_hashes.data(), false, nullptr, 16, 32),
              "Cross-bucket duplicate slot in native_hash_list accepted");
        nat_hashes[5] = 0;
    }

    // Standalone migrate_pool validation for BOTH 4,194,304-slot server pool and
    // 262,144-slot client pool into 4,194,304-bucket hash tables.
    size_t standalone_migrations = 0;
    for (bool ext_first : {false, true}) {
        {
            const PopulatedNativeFixture fx = make_populated_fixture(original_slots, expanded_slots);
            const auto orig_pool_copy = fx.native_pool;
            const auto orig_hash_copy = fx.hash_list;
            std::vector<ScrVar> expanded(expanded_slots);
            std::vector<uint32_t> exp_hashes(expanded_hash_buckets, 0xffffffffu);
            size_t remapped = 0;
            check(migrate_pool(expanded.data(), fx.native_pool.data(),
                               exp_hashes.data(), fx.hash_list.data(),
                               ext_first, &remapped),
                  "Server migrate_pool failed on populated 130,000-slot fixture");
            check(remapped == fx.expected_remapped && remapped > 60,
                  "Server migrate_pool remapped sentinel count mismatch");
            check(std::memcmp(fx.native_pool.data(), orig_pool_copy.data(), original_pool_bytes) == 0 &&
                  fx.hash_list == orig_hash_copy,
                  "migrate_pool mutated source native_pool or native_hash_list");
            verify_migrated_pool(expanded.data(), exp_hashes.data(), fx, ext_first,
                                 original_slots, expanded_slots);
            ++standalone_migrations;
        }
        {
            const PopulatedNativeFixture cfx = make_populated_fixture(client_original_slots, client_expanded_slots);
            std::vector<ScrVar> cexpanded(client_expanded_slots);
            std::vector<uint32_t> cexp_hashes(expanded_hash_buckets, 0xffffffffu);
            size_t cremapped = 0;
            check(migrate_pool(cexpanded.data(), cfx.native_pool.data(),
                               cexp_hashes.data(), cfx.hash_list.data(),
                               ext_first, &cremapped, client_original_slots, client_expanded_slots),
                  "Client migrate_pool failed on populated 65,000-slot fixture");
            check(cremapped == cfx.expected_remapped && cremapped > 30,
                  "Client migrate_pool remapped sentinel count mismatch");
            verify_migrated_pool(cexpanded.data(), cexp_hashes.data(), cfx, ext_first,
                                 client_original_slots, client_expanded_slots);
            ++standalone_migrations;
        }
    }
    {
        for (const auto [orig_s, exp_s] : {
                 std::pair{original_slots, expanded_slots},
                 std::pair{client_original_slots, client_expanded_slots}}) {
            std::vector<ScrVar> full_native(orig_s);
            full_native[0].type = 0;
            full_native[0].free = 0;
            for (uint32_t i = 1; i < orig_s; ++i) {
                full_native[i].type = 1;
                full_native[i].parent_id = 1;
                full_native[i].name_index = key_var_base + i;
            }
            std::vector<ScrVar> expanded(exp_s);
            check(migrate_pool(expanded.data(), full_native.data(), nullptr, nullptr,
                               false, nullptr, orig_s, exp_s) &&
                  expanded[0].free == orig_s &&
                  expanded[exp_s - 1].free == 0u,
                  "Exhausted native pool migration failed");
            ++standalone_migrations;
        }
    }

    size_t guards_checked = 0;
    size_t refusals = 0;
    size_t rollbacks = 0;
    size_t foreign = 0;
    size_t quiescence_cases = 0;
    size_t rotation_checks = 0;

    for (bool legacy : {false, true}) {
        SimulatedImage sim;
        const uintptr_t base = sim.address();

        State empty_state;
        check(!empty_state.prepare(0, legacy), "Zero base accepted");

        State state;
        check(state.prepare(base, legacy), "State::prepare failed");
        check(!state.prepare(base, legacy), "Second State::prepare accepted");
        check(state.pool != nullptr && state.client_pool != nullptr &&
              state.hash_pool != nullptr && state.client_hash_pool != nullptr &&
              state.near_bitmap != nullptr && state.near_thunks != nullptr,
              "State::prepare failed to allocate pools, 4M hash tables, near bitmap, or near thunks");
        check(state.edits.size() == edit_count, "Unexpected edit count (expected 71)");
        check(std::is_sorted(state.edits.begin(), state.edits.end(),
                             [](const auto& a, const auto& b) { return a.rva < b.rva; }),
              "Edits must be sorted by ascending RVA");
        check(weapon_patch::Transaction::valid(state.edits),
              "ScrVar edit manifest failed Transaction::valid");

        // Verify near_thunks page is sealed PAGE_EXECUTE_READ (W^X enforced).
        {
            MEMORY_BASIC_INFORMATION mbi{};
            check(VirtualQuery(state.near_thunks, &mbi, sizeof(mbi)) == sizeof(mbi) &&
                  mbi.Protect == PAGE_EXECUTE_READ,
                  "near_thunks page was not sealed PAGE_EXECUTE_READ");
        }

        const std::array<capacity_guard_read::Manifest, 1> manifests{{
            {state.edits, &state.transaction},
        }};
        check(capacity_guard_read::disjoint(manifests),
              "ScrVar manifest rejected by capacity_guard_read::disjoint");

        // Verify all 18 server immediates, 18 client immediates, bitmap count & 3 LEAs,
        // savegame hashList memset (0x40000 -> 0x1000000), and all 28 hash thunk jmps + 2 split NOPs.
        for (const uint32_t imm_rva : immediate_sites) {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [&](const auto& e) { return e.rva == imm_rva; });
            check(it != state.edits.end() && it->size == 4, "Missing server 0x1fbd0 immediate edit");
        }
        for (const uint32_t cli_rva : client_immediate_sites) {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [&](const auto& e) { return e.rva == cli_rva; });
            check(it != state.edits.end() && it->size == 4, "Missing client 0xfde8 immediate edit");
        }
        {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [](const auto& e) { return e.rva == savegame_hash_memset_rva; });
            check(it != state.edits.end() && it->size == 4, "Missing savegame hashList memset edit");
            uint32_t orig_v = 0, repl_v = 0;
            std::memcpy(&orig_v, it->original.data(), 4);
            std::memcpy(&repl_v, it->replacement.data(), 4);
            check(orig_v == original_hash_bytes && repl_v == expanded_hash_bytes,
                  "Savegame hashList memset edit does not map 0x40000 -> 0x1000000");
        }
        for (size_t idx = 0; idx < hash_thunk_sites.size(); ++idx) {
            const auto& site = hash_thunk_sites[idx];
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [&](const auto& e) { return e.rva == site.rva; });
            check(it != state.edits.end() && it->size == site.size && it->replacement[0] == 0xe9,
                  "Missing or malformed hash thunk jmp edit");
            int32_t fwd_disp = 0;
            std::memcpy(&fwd_disp, it->replacement.data() + 1, 4);
            const uintptr_t fwd_target = static_cast<uintptr_t>(
                static_cast<intptr_t>(base + site.rva + 5) + static_cast<intptr_t>(fwd_disp));
            check(fwd_target == state.thunk_addresses[idx],
                  "Hash site jmp rel32 does not land on its near thunk");
            for (uint8_t pad = 5; pad < site.size; ++pad) {
                check(it->replacement[pad] == 0x90, "Hash site trailing padding is not NOP");
            }
            const auto* thunk_bytes = reinterpret_cast<const unsigned char*>(state.thunk_addresses[idx]);
            check(std::memcmp(thunk_bytes, site.thunk_body.data(), site.thunk_body_size) == 0 &&
                  thunk_bytes[site.thunk_body_size] == 0xe9,
                  "Near thunk body or return jmp opcode mismatch");
            int32_t back_disp = 0;
            std::memcpy(&back_disp, thunk_bytes + site.thunk_body_size + 1, 4);
            const uintptr_t back_target = static_cast<uintptr_t>(
                static_cast<intptr_t>(state.thunk_addresses[idx] + site.thunk_body_size + 5) +
                static_cast<intptr_t>(back_disp));
            check(back_target == base + site.resume_rva,
                  "Near thunk return jmp rel32 does not land on resume_rva");

            if (site.nop_movzx_rva != 0) {
                const auto nit = std::find_if(state.edits.begin(), state.edits.end(),
                                              [&](const auto& e) { return e.rva == site.nop_movzx_rva; });
                check(nit != state.edits.end() && nit->size == 3 &&
                      std::memcmp(nit->original.data(), movzx_ecx_ax_original.data(), 3) == 0 &&
                      std::memcmp(nit->replacement.data(), nop3_replacement.data(), 3) == 0,
                      "Split hash window trailing movzx NOP edit mismatch");
            }
        }

        Memory memory;
        const auto& guards = legacy ? profile::guards_21201493 : profile::guards_24784313;
        const auto& guard_bytes = legacy ? profile::guard_bytes_21201493 : profile::guard_bytes_24784313;
        check(verify_hardware_thunks(sim, state, guards, guard_bytes) == hash_thunk_sites.size() * 4,
              "Hardware near_thunks execution count mismatch");
        for (const auto& guard : guards) {
            memory.rows[guard.rva] = {
                guard_bytes.begin() + guard.offset,
                guard_bytes.begin() + guard.offset + guard.size
            };
        }

        for (const auto& edit : state.edits) {
            const auto* guarded = memory.at(edit.rva, edit.size);
            check(guarded != nullptr &&
                  std::memcmp(guarded, edit.original.data(), edit.size) == 0,
                  "Patched instruction is not fully enclosed by its context guard window");
        }

        const auto baseline = memory.rows;
        auto read = [&](uint32_t rva, void* out, size_t size) { return memory.read(rva, out, size); };
        auto write = [&](uint32_t rva, const void* in, size_t size) { return memory.write(rva, in, size); };
        auto absolute = [&](uintptr_t at, void* out, size_t size) {
            return at >= base && at - base <= UINT32_MAX &&
                   read(static_cast<uint32_t>(at - base), out, size);
        };

        check(state.validate_guards(absolute), "Baseline guard profile rejected");

        // Cross-build check on Scr_InitVariables body (0x12df3ef).
        {
            Memory wrong_build;
            const auto& other_guards = legacy ? profile::guards_24784313 : profile::guards_21201493;
            const auto& other_bytes = legacy ? profile::guard_bytes_24784313 : profile::guard_bytes_21201493;
            for (const auto& guard : other_guards) {
                wrong_build.rows[guard.rva] = {
                    other_bytes.begin() + guard.offset,
                    other_bytes.begin() + guard.offset + guard.size
                };
            }
            auto wrong_abs = [&](uintptr_t at, void* out, size_t size) {
                return at >= base && at - base <= UINT32_MAX &&
                       wrong_build.read(static_cast<uint32_t>(at - base), out, size);
            };
            check(!state.validate_guards(wrong_abs) && state.failed_guard == 0x12df3efu,
                  "Cross-build Scr_InitVariables bytes were not rejected");
        }

        PopulatedNativeFixture fx = make_populated_fixture(original_slots, expanded_slots);
        PopulatedNativeFixture cfx = make_populated_fixture(client_original_slots, client_expanded_slots);
        std::vector<ScrVar> live_native_pool = fx.native_pool;
        std::vector<uint32_t> live_hash_list = fx.hash_list;
        std::vector<ScrVar> live_client_native_pool = cfx.native_pool;
        std::vector<uint32_t> live_client_hash_list = cfx.hash_list;
        sim.variables_ptr(legacy) = live_native_pool.data();
        sim.hash_list_ptr(legacy) = live_hash_list.data();
        sim.client_variables_ptr(legacy) = live_client_native_pool.data();
        sim.client_hash_list_ptr(legacy) = live_client_hash_list.data();

        quiescence_cases += check_quiescence(
            state,
            reinterpret_cast<uintptr_t>(live_native_pool.data()),
            reinterpret_cast<uintptr_t>(live_client_native_pool.data()),
            reinterpret_cast<uintptr_t>(live_hash_list.data()),
            reinterpret_cast<uintptr_t>(live_client_hash_list.data()));

        // Every single byte in all 50 guard windows must refuse activation with 0 writes.
        for (const auto& guard : guards) {
            for (uint32_t offset = 0; offset < guard.size; ++offset) {
                auto* byte = memory.at(guard.rva + offset, 1);
                *byte ^= 0x80;
                size_t writes = 0;
                auto count_write = [&](uint32_t at, const void* in, size_t size) {
                    ++writes;
                    return write(at, in, size);
                };
                check(!state.apply(absolute, read, count_write) &&
                      state.stage == Stage::guards &&
                      state.failed_guard == guard.rva &&
                      writes == 0 &&
                      sim.variables_ptr(legacy) == live_native_pool.data() &&
                      sim.hash_list_ptr(legacy) == live_hash_list.data() &&
                      sim.client_variables_ptr(legacy) == live_client_native_pool.data() &&
                      sim.client_hash_list_ptr(legacy) == live_client_hash_list.data(),
                      "Mutated context guard byte did not refuse activation cleanly");
                *byte ^= 0x80;
                ++guards_checked;
            }
        }

        // Null server pool or null server hashList pauses transiently with 0 writes.
        sim.variables_ptr(legacy) = nullptr;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_uninitialized && writes == 0,
                  "Null server variables_ptr should pause transiently");
        }
        sim.variables_ptr(legacy) = live_native_pool.data();

        sim.hash_list_ptr(legacy) = nullptr;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_uninitialized && writes == 0,
                  "Null server hash_list_ptr should pause transiently");
        }
        sim.hash_list_ptr(legacy) = live_hash_list.data();

        // Corrupt server pool, corrupt client pool, or corrupt hashList refuses BEFORE writing code!
        live_native_pool[0].free = original_slots;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_invalid && writes == 0,
                  "Invalid server native pool should refuse without code writes");
        }
        live_native_pool[0].free = fx.native_pool[0].free;

        const uint32_t saved_hash0 = live_hash_list[0];
        live_hash_list[0] = original_slots; // corrupt hash bucket index
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_invalid && writes == 0,
                  "Corrupt server native hashList did not refuse before code writes");
        }
        live_hash_list[0] = saved_hash0;

        live_client_native_pool[0].free = client_original_slots;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_invalid && writes == 0,
                  "Invalid client native pool did not refuse before code patch");
        }
        live_client_native_pool[0].free = cfx.native_pool[0].free;

        // Corrupt client hashList AFTER valid server pool & server hashList pre-migration:
        // must abort cleanly with 0 code writes and 0 mutations to live server/client buffers.
        {
            const auto srv_pool_before = live_native_pool;
            const auto srv_hash_before = live_hash_list;
            const auto cli_pool_before = live_client_native_pool;
            const uint32_t saved_chash0 = live_client_hash_list[0];
            live_client_hash_list[0] = client_original_slots;
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) { ++writes; return write(at, in, size); };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_invalid &&
                  writes == 0 &&
                  sim.variables_ptr(legacy) == live_native_pool.data() &&
                  sim.hash_list_ptr(legacy) == live_hash_list.data() &&
                  sim.client_variables_ptr(legacy) == live_client_native_pool.data() &&
                  sim.client_hash_list_ptr(legacy) == live_client_hash_list.data() &&
                  std::memcmp(live_native_pool.data(), srv_pool_before.data(), original_pool_bytes) == 0 &&
                  live_hash_list == srv_hash_before &&
                  std::memcmp(live_client_native_pool.data(), cli_pool_before.data(), client_original_pool_bytes) == 0,
                  "Corrupt client native hashList after server pre-migration did not abort cleanly");
            live_client_hash_list[0] = saved_chash0;
        }

        // Transaction refusal, mid-transaction before/after-write atomic rollback,
        // and foreign-owner rollback refusal across all 71 edits.
        for (size_t failure = 0; failure < state.edits.size(); ++failure) {
            const uint32_t rva = state.edits[failure].rva;

            *memory.at(rva, 1) ^= 1;
            size_t writes = 0;
            weapon_patch::Transaction refused;
            auto count_write = [&](uint32_t at, const void* in, size_t size) {
                ++writes;
                return write(at, in, size);
            };
            check(!refused.apply(state.edits, read, count_write) && writes == 0,
                  "Mutated edit site partially wrote code");
            memory.rows = baseline;
            ++refusals;

            for (bool after : {false, true}) {
                size_t index = 0;
                bool injected = false;
                auto fail_write = [&](uint32_t at, const void* in, size_t size) {
                    if (!injected && index++ == failure) {
                        injected = true;
                        if (after) write(at, in, size);
                        return false;
                    }
                    return write(at, in, size);
                };
                check(!state.apply(absolute, read, fail_write) &&
                      !state.active.load() &&
                      state.stage == Stage::patch &&
                      state.transaction.rollback_ok &&
                      memory.rows == baseline &&
                      sim.variables_ptr(legacy) == live_native_pool.data() &&
                      sim.hash_list_ptr(legacy) == live_hash_list.data() &&
                      sim.client_variables_ptr(legacy) == live_client_native_pool.data() &&
                      sim.client_hash_list_ptr(legacy) == live_client_hash_list.data() &&
                      live_hash_list == fx.hash_list &&
                      live_client_hash_list == cfx.hash_list,
                      "Mid-transaction write failure did not atomically roll back");
                ++rollbacks;
            }

            weapon_patch::Transaction tx;
            check(tx.apply(state.edits, read, write), "Apply standalone transaction");
            *memory.at(rva, 1) ^= 0x80;
            const unsigned char foreign_byte = *memory.at(rva, 1);
            check(!tx.restore(state.edits, read, write) &&
                  *memory.at(rva, 1) == foreign_byte &&
                  tx.owned[failure],
                  "Rollback overwrote a foreign code owner");
            memory.rows = baseline;
            ++foreign;
        }

        // Case A: Full live-wrapper activation when BOTH server and client pools
        // and hash tables are already allocated & populated.
        check(state.apply(absolute, read, write, /*extended_first=*/false) &&
              state.active.load() &&
              state.stage == Stage::ready &&
              state.remapped_sentinels == fx.expected_remapped &&
              state.client_remapped_sentinels == cfx.expected_remapped &&
              sim.variables_ptr(legacy) == state.pool &&
              sim.hash_list_ptr(legacy) == state.hash_pool &&
              sim.client_variables_ptr(legacy) == state.client_pool &&
              sim.client_hash_list_ptr(legacy) == state.client_hash_pool,
              "State::apply failed to activate and swap server & client scriptVariables and hashList");
        check(!state.apply(absolute, read, write), "Second State::apply accepted while active");
        verify_migrated_pool(state.pool, state.hash_pool, fx, /*extended_first=*/false,
                             original_slots, expanded_slots);
        verify_migrated_pool(state.client_pool, state.client_hash_pool, cfx, /*extended_first=*/false,
                             client_original_slots, client_expanded_slots);

        auto original_abs = [&](uintptr_t at, void* out, size_t size) {
            if (at < base || at - base > UINT32_MAX) return false;
            return capacity_guard_read::original(
                static_cast<uint32_t>(at - base), out, size, manifests, read);
        };
        check(state.validate_guards(original_abs),
              "capacity_guard_read::original failed to reconstruct unpatched bytes");

        // Verify pre-restore quiescence while state.active == true:
        quiescence_cases += check_active_quiescence(state);

        // Give an unhashed active base variable a non-zero stale hash_next to verify
        // restore_pool_records clears hash_next on unhashed active variables too.
        uint32_t unhashed_test_slot = 0;
        for (const auto& spec : fx.active_specs) {
            if (!spec.hashed) {
                unhashed_test_slot = spec.slot;
                state.pool[unhashed_test_slot].hash_next = 7u;
                break;
            }
        }
        check(unhashed_test_slot != 0, "Locate unhashed active variable in fixture");

        // Allocate extended server slot (0x1fbd0 -> key 0x3fbd0) and extended client slot
        // (0xfde8 -> key 0x2fde8) inside the 4,194,304-bucket hash tables, verifying lookups
        // and restore refusal while extended slots are live.
        {
            constexpr uint32_t srv_ext = original_slots;
            const uint32_t saved_srv_free = state.pool[srv_ext].free;
            state.pool[srv_ext].type = 2;
            state.pool[srv_ext].parent_id = 0x111u;
            state.pool[srv_ext].name_index = key_var_base + srv_ext; // 0x3fbd0
            const uint32_t sb = expanded_hash_bucket(0x111u, state.pool[srv_ext].name_index);
            const uint32_t prev_shead = state.hash_pool[sb];
            state.pool[srv_ext].hash_next = prev_shead;
            state.hash_pool[sb] = srv_ext;

            check(find_variable_index(state.pool, state.hash_pool, 0x111u, 0x3fbd0ull, expanded_slots) == srv_ext &&
                  find_variable_index(state.pool, state.hash_pool, 0x111u, new_sentinel_0, expanded_slots) == 20u,
                  "Extended server varId 0x1fbd0 (key 0x3fbd0) collided with shifted sentinel 0x420000");
            check(!state.can_restore() && !state.restore(read, write),
                  "Restore must refuse while an extended server variable (>= 0x1fbd0) is live");

            state.hash_pool[sb] = prev_shead;
            state.pool[srv_ext] = ScrVar{};
            state.pool[srv_ext].type = var_free;
            state.pool[srv_ext].free = saved_srv_free;
        }
        {
            constexpr uint32_t cli_ext = client_original_slots;
            const uint32_t saved_cli_free = state.client_pool[cli_ext].free;
            state.client_pool[cli_ext].type = 2;
            state.client_pool[cli_ext].parent_id = 0x111u;
            state.client_pool[cli_ext].name_index = key_var_base + cli_ext; // 0x2fde8
            const uint32_t cb = expanded_hash_bucket(0x111u, state.client_pool[cli_ext].name_index);
            const uint32_t prev_chead = state.client_hash_pool[cb];
            state.client_pool[cli_ext].hash_next = prev_chead;
            state.client_hash_pool[cb] = cli_ext;

            check(find_variable_index(state.client_pool, state.client_hash_pool,
                                      0x111u, 0x2fde8ull, client_expanded_slots) == cli_ext &&
                  find_variable_index(state.client_pool, state.client_hash_pool,
                                      0x111u, client_new_sentinel_0, client_expanded_slots) == 20u,
                  "Extended client varId 0xfde8 (key 0x2fde8) collided with shifted sentinel 0x60000");
            check(!state.can_restore() && !state.restore(read, write),
                  "Restore must refuse while an extended client variable (>= 0xfde8) is live");

            state.client_hash_pool[cb] = prev_chead;
            state.client_pool[cli_ext] = ScrVar{};
            state.client_pool[cli_ext].type = var_free;
            state.client_pool[cli_ext].free = saved_cli_free;
        }

        check(state.can_restore() &&
              state.restore(read, write) &&
              !state.active.load() &&
              state.stage == Stage::none &&
              memory.rows == baseline &&
              sim.variables_ptr(legacy) == live_native_pool.data() &&
              sim.hash_list_ptr(legacy) == live_hash_list.data() &&
              sim.client_variables_ptr(legacy) == live_client_native_pool.data() &&
              sim.client_hash_list_ptr(legacy) == live_client_hash_list.data(),
              "State::restore failed to roll back code, sentinels, pools, and hashList pointers");

        // Confirm BOTH restored server and client 65,536-bucket native hash tables
        // locate every active variable under retail 16-bit hash_bucket()!
        check(valid_native_pool(live_native_pool.data(), nullptr, nullptr, original_slots),
              "Restored server native pool failed valid_native_pool");
        check(live_native_pool[unhashed_test_slot].hash_next == 0u,
              "restore_pool_records did not clear stale hash_next on unhashed active variable");
        for (const auto& spec : fx.active_specs) {
            check(live_native_pool[spec.slot].name_index == spec.name_index,
                  "Restored server variable nameIndex mismatch");
            if (spec.hashed) {
                check(find_variable_index(live_native_pool.data(), live_hash_list.data(),
                                          spec.parent_id, spec.name_index,
                                          original_slots, original_hash_buckets) == spec.slot,
                      "Restored server 65,536-bucket native hash table lost a variable");
            }
        }
        check(valid_native_pool(live_client_native_pool.data(), nullptr, nullptr, client_original_slots),
              "Restored client native pool failed valid_native_pool");
        for (const auto& spec : cfx.active_specs) {
            check(live_client_native_pool[spec.slot].name_index == spec.name_index,
                  "Restored client variable nameIndex mismatch");
            if (spec.hashed) {
                check(find_variable_index(live_client_native_pool.data(), live_client_hash_list.data(),
                                          spec.parent_id, spec.name_index,
                                          client_original_slots, original_hash_buckets) == spec.slot,
                      "Restored client 65,536-bucket native hash table lost a variable");
            }
        }

        // Case B: Activation when client_variables_ptr == nullptr & client_hash_list_ptr == nullptr.
        sim.client_variables_ptr(legacy) = nullptr;
        sim.client_hash_list_ptr(legacy) = nullptr;
        check(state.apply(absolute, read, write, /*extended_first=*/true) &&
              state.active.load() &&
              state.client_remapped_sentinels == 0 &&
              sim.variables_ptr(legacy) == state.pool &&
              sim.hash_list_ptr(legacy) == state.hash_pool &&
              sim.client_variables_ptr(legacy) == state.client_pool &&
              sim.client_hash_list_ptr(legacy) == state.client_hash_pool,
              "Activation with null client_variables_ptr/client_hash_list_ptr failed");
        verify_fresh_free_list(state.client_pool, client_expanded_slots);
        check(std::all_of(state.client_hash_pool, state.client_hash_pool + expanded_hash_buckets,
                          [](uint32_t v) { return v == 0u; }),
              "Fresh client_hash_pool was not zero-initialized");

        check(state.can_restore() &&
              state.restore(read, write) &&
              sim.client_variables_ptr(legacy) == nullptr &&
              sim.client_hash_list_ptr(legacy) == nullptr,
              "Restore from null-client activation did not restore null client pointers");

        // Case B2: Activation with null client pointers followed by late Scr_AllocVariables(1)
        // writing native client PMem pointers right before on_before_init_variables(1);
        // restore() must preserve and migrate back into those captured native client buffers!
        {
            std::vector<ScrVar> late_cli_pool(client_original_slots);
            std::vector<uint32_t> late_cli_hash(original_hash_buckets, 0u);
            sim.client_variables_ptr(legacy) = nullptr;
            sim.client_hash_list_ptr(legacy) = nullptr;
            check(state.apply(absolute, read, write, false) && state.active.load(),
                  "Activation for late client PMem capture test failed");
            // Simulate Scr_AllocVariables(1) publishing fresh native PMem buffers:
            sim.client_variables_ptr(legacy) = late_cli_pool.data();
            sim.client_hash_list_ptr(legacy) = late_cli_hash.data();
            state.on_before_init_variables(/*instance=*/1);
            check(sim.client_variables_ptr(legacy) == state.client_pool &&
                  sim.client_hash_list_ptr(legacy) == state.client_hash_pool,
                  "on_before_init_variables(1) did not re-point late client PMem buffers");
            simulate_scr_init_variables(state.client_pool, client_expanded_slots);
            // Insert one active base-range client variable into client_pool + client_hash_pool:
            state.client_pool[0].free = 2u;
            state.client_pool[1].type = 2u;
            state.client_pool[1].parent_id = 0x55u;
            state.client_pool[1].name_index = 0x20123ull;
            state.client_pool[1].free = 0u;
            state.client_pool[1].hash_next = 0u;
            state.client_hash_pool[expanded_hash_bucket(0x55u, 0x20123ull)] = 1u;

            check(state.can_restore() &&
                  state.restore(read, write) &&
                  sim.client_variables_ptr(legacy) == late_cli_pool.data() &&
                  sim.client_hash_list_ptr(legacy) == late_cli_hash.data() &&
                  find_variable_index(late_cli_pool.data(), late_cli_hash.data(),
                                      0x55u, 0x20123ull, client_original_slots,
                                      original_hash_buckets) == 1u,
                  "Restore lost late Scr_AllocVariables(1) native client PMem buffers or variables");
            sim.client_variables_ptr(legacy) = live_client_native_pool.data();
            sim.client_hash_list_ptr(legacy) = live_client_hash_list.data();
        }
        {
            ScrVar* explicit_ptr = live_native_pool.data();
            uint32_t* explicit_hash = live_hash_list.data();
            check(state.apply(explicit_ptr, explicit_hash, absolute, read, write, false) &&
                  explicit_ptr == state.pool &&
                  explicit_hash == state.hash_pool &&
                  state.restore(explicit_ptr, explicit_hash, read, write) &&
                  explicit_ptr == live_native_pool.data() &&
                  explicit_hash == live_hash_list.data(),
                  "Explicit-pointer apply/restore overload failed");
        }

        // Re-activate and test Scr_InitVariables(0) & Scr_InitVariables(1) hooks:
        // on_before_init_variables must both re-point scriptVariables + hashList AND
        // zero the 16 MiB 4,194,304-bucket hash table for that instance!
        check(state.apply(absolute, read, write, /*extended_first=*/true) && state.active.load(),
              "Reactivation with extended_first failed");

        sim.variables_ptr(legacy) = live_native_pool.data();
        sim.hash_list_ptr(legacy) = live_hash_list.data();
        sim.client_variables_ptr(legacy) = live_client_native_pool.data();
        sim.client_hash_list_ptr(legacy) = live_client_hash_list.data();
        state.hash_pool[12345] = 99u;
        state.client_hash_pool[54321] = 77u;

        state.on_before_init_variables(/*instance=*/2);
        check(sim.variables_ptr(legacy) == live_native_pool.data() &&
              sim.hash_list_ptr(legacy) == live_hash_list.data() &&
              sim.client_variables_ptr(legacy) == live_client_native_pool.data() &&
              sim.client_hash_list_ptr(legacy) == live_client_hash_list.data() &&
              state.hash_pool[12345] == 99u &&
              state.client_hash_pool[54321] == 77u,
              "Out-of-range instance 2 mutated pointers or hash tables");

        state.on_before_init_variables(/*instance=*/1);
        check(sim.variables_ptr(legacy) == live_native_pool.data() &&
              sim.hash_list_ptr(legacy) == live_hash_list.data() &&
              sim.client_variables_ptr(legacy) == state.client_pool &&
              sim.client_hash_list_ptr(legacy) == state.client_hash_pool &&
              state.hash_pool[12345] == 99u &&
              state.client_hash_pool[54321] == 0u,
              "on_before_init_variables(1) must re-point and zero only client hash_pool");

        state.on_before_init_variables(/*instance=*/0);
        check(sim.variables_ptr(legacy) == state.pool &&
              sim.hash_list_ptr(legacy) == state.hash_pool &&
              state.hash_pool[12345] == 0u,
              "on_before_init_variables(0) did not restore and zero server hash_pool");

        simulate_scr_init_variables(state.pool, expanded_slots);
        simulate_scr_init_variables(state.client_pool, client_expanded_slots);

        state.on_after_init_variables(/*instance=*/0, /*extended_first=*/false);
        state.on_after_init_variables(/*instance=*/1, /*extended_first=*/false);
        check(state.pool[0].free == 1u && state.client_pool[0].free == 1u,
              "extended_first == false rotated free list");

        state.on_after_init_variables(/*instance=*/1, /*extended_first=*/true);
        check(state.pool[0].free == 1u, "on_after_init_variables(1, true) touched server pool");
        check(state.client_pool[0].free == client_original_slots &&
              state.client_pool[client_expanded_slots - 1].free == 1u &&
              state.client_pool[client_original_slots - 1].free == 0u,
              "on_after_init_variables(1, true) client free-list splice boundaries wrong");
        check(!rotate_free_list_extended_first(state.client_pool, client_original_slots, client_expanded_slots),
              "Second rotation on already-rotated client free list should return false");

        state.on_after_init_variables(/*instance=*/0, /*extended_first=*/true);
        check(state.pool[0].free == original_slots &&
              state.pool[expanded_slots - 1].free == 1u &&
              state.pool[original_slots - 1].free == 0u,
              "on_after_init_variables(0, true) server free-list splice boundaries wrong");
        check(!rotate_free_list_extended_first(state.pool),
              "Second rotation on already-rotated server free list should return false");

        for (const auto [target_pool, orig_s, exp_s] : {
                 std::tuple{state.pool, original_slots, expanded_slots},
                 std::tuple{state.client_pool, client_original_slots, client_expanded_slots}}) {
            std::vector<uint8_t> visited(exp_s, 0);
            uint32_t cur = target_pool[0].free;
            size_t count = 0;
            const size_t ext_span = exp_s - orig_s;
            while (cur != 0) {
                check(cur >= 1 && cur < exp_s && !visited[cur],
                      "Rotated free list out-of-bounds or cyclic");
                check(target_pool[cur].type == var_free,
                      "Rotated free list slot missing VAR_FREE type");
                const uint32_t expected_slot = (count < ext_span)
                    ? static_cast<uint32_t>(orig_s + count)
                    : static_cast<uint32_t>(1 + (count - ext_span));
                check(cur == expected_slot,
                      "Rotated free list did not visit [orig_s..exp_s-1] then [1..orig_s-1]");
                visited[cur] = 1;
                cur = target_pool[cur].free;
                ++count;
            }
            check(count == exp_s - 1,
                  "Rotated free list did not contain exact exp_s - 1 free slots");
            ++rotation_checks;
        }
        check(state.can_restore() && state.restore(read, write) && !state.active.load(),
              "Final State::restore after extended-first free-list rotation failed");
    }

    const size_t verified_dumps = verify_disk_text_dumps();

    std::cout << standalone_migrations << " standalone (4M-bucket hash / 4M server / 262K client) migrations, "
              << guards_checked << " context-guard byte mutations, "
              << refusals << " edit-site refusals, "
              << rollbacks << " mid-transaction rollbacks, "
              << foreign << " foreign-owner refusals, "
              << quiescence_cases << " quiescence cases, "
              << rotation_checks << " extended-first free-list rotations, "
              << "3,000,000-variable load-factor check and "
              << verified_dumps << " unpacked .text binary dumps passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    return 1;
}
