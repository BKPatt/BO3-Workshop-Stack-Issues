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
// containing gScrVarGlob[0] (0x5124000..0x5124fff), allowing live-process
// gScrVarGlob[0] pointer reads/writes and ReadProcessMemory in quiescent() to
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
};

void hash_insert(std::vector<scrvar_expansion::ScrVar>& pool,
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

// Constructs a populated 130,000-slot native server ScrVar pool and 65,536-entry
// hash table exercising:
//  - Canonical SL_GetString child variables ([1 .. 0x1ffff]).
//  - Object varId reference variables (0x20000 + varId in [0x20001 .. 0x3fbcf]).
//  - Live 0x3fbd0 and 0x3fbd1 VM thread/notify sentinels at bucket head, middle
//    of collision chain, tail of collision chain, colliding destination buckets,
//    both sentinels on the same parent, and an unhashed sentinel (parent_id == 0).
//  - Boundary slot 0x1fbcf active and slot 1 active, plus a non-sequential
//    acyclic free list across all remaining slots in [1 .. 0x1fbcf].
PopulatedNativeFixture make_populated_fixture() {
    using namespace scrvar_expansion;
    PopulatedNativeFixture fx;
    fx.native_pool.assign(original_slots, ScrVar{});
    fx.hash_list.assign(hash_buckets, 0u);

    std::vector<uint8_t> occupied(original_slots, 0);
    occupied[0] = 1;

    auto add_var = [&](uint32_t slot, uint32_t parent_id, uint64_t name_index,
                       uint32_t type, bool hashed = true) {
        check(slot >= 1 && slot < original_slots && !occupied[slot], "Duplicate fixture slot");
        occupied[slot] = 1;
        ActiveSpec spec{};
        spec.slot = slot;
        spec.parent_id = parent_id;
        spec.name_index = name_index;
        spec.type = type;
        spec.flags = 0x000301u + (slot & 0xffu);
        spec.value = 0xfeedface00000000ull ^ (uint64_t{slot} * 0x9e3779b1u);
        spec.next_sibling = (slot + 7) % original_slots;
        spec.prev_sibling = (slot + 13) % original_slots;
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
            hash_insert(fx.native_pool, fx.hash_list, slot);
        }
        if (name_index == old_sentinel_0 || name_index == old_sentinel_1) {
            ++fx.expected_remapped;
        }
        fx.active_specs.push_back(spec);
    };

    // Craft deliberate hash collisions in both the old sentinel bucket and new
    // sentinel bucket for parent 0x111:
    //   hash_bucket(p, k) == uint16_t(p * 0x65 + uint32_t(k)).
    // Choosing peer_parent = p + 1 shifts p*0x65 by +0x65, so peer_name = k - 0x65
    // lands in the exact same 16-bit bucket!
    constexpr uint32_t p_chain = 0x111u;
    const uint16_t old_b0 = hash_bucket(p_chain, old_sentinel_0);
    const uint16_t new_b0 = hash_bucket(p_chain, new_sentinel_0);
    check(hash_bucket(p_chain + 1, old_sentinel_0 - 0x65) == old_b0, "Old bucket collision math");
    check(hash_bucket(p_chain + 2, old_sentinel_0 - 0xca) == old_b0, "Old bucket collision math 2");
    check(hash_bucket(p_chain + 1, 0x10000ull - 0x65ull) == new_b0, "New bucket collision math");

    // 1. Pre-populate destination bucket new_b0 so remapping inserts cleanly ahead
    //    of an existing peer without losing it.
    add_var(1, p_chain + 1, 0x10000ull - 0x65ull, 2);

    // 2. Build a 3-node collision chain in old_b0 where the sentinel is in the
    //    MIDDLE of the chain (inserted second of three; head is third, tail is first).
    add_var(10, p_chain + 1, old_sentinel_0 - 0x65, 3); // tail of old_b0
    add_var(20, p_chain, old_sentinel_0, 1);            // middle of old_b0 (sentinel 0)
    add_var(30, p_chain + 2, old_sentinel_0 - 0xca, 4); // head of old_b0

    // 3. Build a chain where old_sentinel_1 is at the TAIL of its bucket.
    constexpr uint32_t p_tail = 0x222u;
    add_var(40, p_tail, old_sentinel_1, 1);                    // tail (inserted first)
    add_var(41, p_tail + 1, old_sentinel_1 - 0x65, 5);         // head (inserted second)

    // 4. Build a chain where old_sentinel_0 is at the HEAD of its bucket, and
    //    the same parent also owns old_sentinel_1.
    constexpr uint32_t p_both = 0x333u;
    add_var(50, p_both + 1, old_sentinel_0 - 0x65, 6);
    add_var(51, p_both, old_sentinel_0, 1);                    // head
    add_var(52, p_both, old_sentinel_1, 1);                    // solo bucket

    // 5. Unhashed root/orphan variable holding old_sentinel_0 (parent_id == 0).
    add_var(60, 0, old_sentinel_0, 1, /*hashed=*/false);

    // 6. Boundary slot 0x1fbcf active as a varId reference key (0x20000 + 0x1fbce).
    add_var(original_slots - 1, 0x444u, key_var_base + (original_slots - 2), 7);

    // 7. Spread 2,048 active variables (canonical strings, varId references, and
    //    additional 0x3fbd0 / 0x3fbd1 sentinels) across [100 .. 0x1fbce].
    for (uint32_t n = 0; n < 2048; ++n) {
        const uint32_t slot = 100u + n * 61u;
        check(slot < original_slots - 1, "Spread slot in range");
        const uint32_t parent = 0x500u + (n * 17u);
        uint64_t key = 0;
        if (n % 64 == 0) {
            key = old_sentinel_0;
        } else if (n % 64 == 32) {
            key = old_sentinel_1;
        } else if (n % 2 == 0) {
            key = 1ull + ((uint64_t{n} * 257ull) % 0x1ffffull); // SL_GetString key
        } else {
            key = key_var_base + 1ull + (uint64_t{n} % (original_slots - 1)); // varId ref
        }
        add_var(slot, parent, key, 1u + (n % 10u));
    }

    // Collect all remaining free slots in [1 .. original_slots - 1] in a
    // deterministic interleaved order (evens descending, odds ascending) so the
    // free list is non-monotonic and tests general pointer splicing.
    for (uint32_t i = original_slots - 1; i >= 1; --i) {
        if (!occupied[i] && (i % 2 == 0)) fx.free_order.push_back(i);
    }
    for (uint32_t i = 1; i < original_slots; ++i) {
        if (!occupied[i] && (i % 2 == 1)) fx.free_order.push_back(i);
    }
    check(1 + fx.active_specs.size() + fx.free_order.size() == original_slots,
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
                          const uint32_t* hash_list,
                          const PopulatedNativeFixture& fx,
                          bool extended_first) {
    using namespace scrvar_expansion;
    check(pool[0].type == 0, "Slot 0 head type changed");

    // 1. Verify every active variable and its hash table lookup.
    std::vector<uint8_t> is_active(expanded_slots, 0);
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

        const bool was_s0 = (spec.name_index == old_sentinel_0);
        const bool was_s1 = (spec.name_index == old_sentinel_1);
        const uint64_t expected_key = was_s0 ? new_sentinel_0
                                    : (was_s1 ? new_sentinel_1 : spec.name_index);
        check(actual.name_index == expected_key, "Migrated variable nameIndex mismatch");

        if (spec.hashed) {
            check(find_variable_index(pool, hash_list, spec.parent_id, expected_key) == spec.slot,
                  "FindVariableIndexInternal failed to locate migrated variable");
            if (was_s0 || was_s1) {
                check(find_variable_index(pool, hash_list, spec.parent_id, spec.name_index) == 0,
                      "Stale 0x3fbd0/0x3fbd1 sentinel remained reachable in hash table");
            }
        }
    }

    // 2. Walk the entire free list and confirm exact acyclic accounting of all
    //    524,288 slots plus exact head/tail ordering.
    std::vector<uint8_t> seen_free(expanded_slots, 0);
    uint32_t cur = pool[0].free;
    const size_t expected_extended = expanded_slots - original_slots;
    const size_t expected_total_free = fx.free_order.size() + expected_extended;

    if (extended_first) {
        check(cur == original_slots, "extended_first did not place 0x1fbd0 at pool[0].free");
        check(pool[expanded_slots - 1].free == fx.free_order.front(),
              "extended_first tail did not splice to native free head");
    } else {
        check(cur == fx.free_order.front(), "Tail splice altered native free head");
        check(pool[fx.free_order.back()].free == original_slots,
              "Tail splice did not append 0x1fbd0 after native free tail");
        check(pool[expanded_slots - 1].free == 0u,
              "Tail splice did not terminate at 0x7ffff");
    }

    size_t free_count = 0;
    size_t step = 0;
    while (cur != 0) {
        check(cur >= 1 && cur < expanded_slots, "Free list index out of bounds");
        check(!seen_free[cur], "Cycle detected in migrated free list");
        check(!is_active[cur], "Free list overlaps an active variable");
        check(pool[cur].type == var_free, "Free list slot lacks VAR_FREE (0x1b) type");
        if (extended_first) {
            if (step < expected_extended) {
                check(cur == original_slots + step, "Extended prefix not sequential");
            } else {
                check(cur == fx.free_order[step - expected_extended],
                      "Native suffix order changed after extended prefix");
            }
        } else {
            if (step < fx.free_order.size()) {
                check(cur == fx.free_order[step], "Native prefix order changed");
            } else {
                check(cur == original_slots + (step - fx.free_order.size()),
                      "Extended suffix not sequential");
            }
        }
        seen_free[cur] = 1;
        cur = pool[cur].free;
        ++free_count;
        ++step;
    }

    check(free_count == expected_total_free, "Migrated free slot count mismatch");
    check(1 + fx.active_specs.size() + free_count == expanded_slots,
          "Total 524,288 slot accounting mismatch");
    for (uint32_t i = 1; i < expanded_slots; ++i) {
        check((is_active[i] ^ seen_free[i]) == 1,
              "Every non-zero slot must be either active or free");
    }
}

void simulate_scr_init_variables(scrvar_expansion::ScrVar* pool) {
    using namespace scrvar_expansion;
    std::memset(pool, 0, pool_bytes);
    pool[0].type = 0;
    pool[0].free = 1u;
    for (uint32_t i = 1; i < expanded_slots; ++i) {
        pool[i].type = var_free;
        pool[i].free = (i + 1 < expanded_slots) ? (i + 1) : 0u;
    }
}

// Tests near-bitmap two-window fallback (Wine/Proton fallback when the Windows
// preferred above-image window [image + 0x20000000, image + 0x70000000) is full).
void test_near_bitmap_fallback() {
    using namespace scrvar_expansion;
    struct MockWineOs {
        uintptr_t image_base;
        mutable size_t window1_probes{};
        mutable uintptr_t chosen{};

        bool query(uintptr_t address, MEMORY_BASIC_INFORMATION& info) const noexcept {
            info = {};
            info.BaseAddress = reinterpret_cast<void*>(address & ~uintptr_t{0xfff});
            // Mark everything at or above image_base as occupied so Window 1 fails,
            // and expose a free region 256 MiB below image_base in Window 2.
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
            if (address >= image_base || size != bitmap_bytes) return nullptr;
            chosen = address;
            return reinterpret_cast<void*>(address);
        }

        void* bounded(uintptr_t, uintptr_t, size_t, DWORD) const noexcept {
            return nullptr;
        }

        void release(void*) const noexcept {}
    };

    constexpr uintptr_t fake_image = 0x140000000ull;
    MockWineOs os{fake_image};
    auto* ptr = allocate_near_bitmap_with(os, fake_image);
    check(ptr != nullptr && os.window1_probes > 0 && os.chosen < fake_image,
          "Wine/Proton below-image near-bitmap fallback failed");
    for (const auto& site : bitmap_lea_sites) {
        const auto origin = static_cast<intptr_t>(fake_image + site.rva + 7);
        const auto delta = static_cast<intptr_t>(os.chosen) - origin;
        check(delta >= INT32_MIN && delta <= INT32_MAX,
              "Fallback near-bitmap exceeded signed 32-bit RIP displacement");
    }
    check(allocate_near_bitmap_with(os, 0) == nullptr, "Null image base accepted");
}

size_t check_quiescence(const scrvar_expansion::State& state,
                        uintptr_t native_pool_addr) {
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
    const std::array<Case, 10> cases{{
        {state.image + vm_code_begin_rva, false},
        {state.image + vm_code_end_rva - 1, false},
        {state.image + 0x12dba3au, false}, // Scr_DumpScriptThreads stack bitmap LEA
        {state.image + 0x12d7b40u, true},  // SL_GetStringOfSize (unrelated string-table neighbour)
        {state.image + hash_list_rva(state.legacy), false},
        {state.image + variables_ptr_rva(state.legacy), false},
        {native_pool_addr, false},
        {native_pool_addr + original_pool_bytes, false},
        {reinterpret_cast<uintptr_t>(state.pool), true},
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

// Optional verification directly against unpacked .text section dumps on disk
// (loaded at RVA 0x1000) when present in the research workspace.
size_t verify_disk_text_dumps() {
    using namespace scrvar_expansion;
    struct DumpSpec {
        std::filesystem::path path;
        bool legacy;
    };
    const auto research_dir = std::filesystem::path(__FILE__).parent_path() / "../../../BO3/research";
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
              "Embedded guard profile did not match on-disk unpacked .text dump");

        std::array<char, 15> entry{};
        check(read_dump_rva(init_variables_rva, entry.data(), entry.size()) &&
              std::memcmp(entry.data(), init_variables_entry, init_variables_entry_size) == 0,
              "Scr_InitVariables 15-byte prologue mismatch in .text dump");
        check(read_dump_rva(terminal_error_rva, entry.data(), entry.size()) &&
              std::memcmp(entry.data(), terminal_error_entry, terminal_error_entry_size) == 0,
              "Scr_TerminalError 15-byte prologue mismatch in .text dump");

        // Confirm startup Scr_AllocVariables (0x12df251) still holds 0x1fbd0 and
        // is absent from the patch manifest so zero PMem is consumed.
        uint32_t pmem_alloc_imm = 0;
        check(read_dump_rva(0x12df251u, &pmem_alloc_imm, sizeof(pmem_alloc_imm)) &&
              pmem_alloc_imm == original_slots,
              "Unexpected Scr_AllocVariables immediate in .text dump");
        check(std::none_of(state.edits.begin(), state.edits.end(),
                           [](const auto& e) { return e.rva <= 0x12df254u && e.rva + e.size > 0x12df251u; }),
              "Manifest must not patch startup Scr_AllocVariables (0x12df251)");

        ++verified_dumps;
    }
    return verified_dumps;
}

} // namespace

int main() try {
    using namespace scrvar_expansion;

    test_near_bitmap_fallback();

    // Standalone negative & corruption tests for valid_native_pool / migrate_pool.
    {
        std::vector<ScrVar> dst(expanded_slots);
        std::vector<ScrVar> bad(original_slots);
        std::vector<uint32_t> hashes(hash_buckets, 0u);

        check(!valid_native_pool(nullptr), "Null native pool accepted");
        check(!migrate_pool(nullptr, bad.data(), hashes.data()), "Null destination pool accepted");
        check(!migrate_pool(dst.data(), nullptr, hashes.data()), "Null source pool accepted");
        check(!migrate_pool(dst.data(), dst.data(), hashes.data()), "Aliased pool accepted");

        bad[0].type = 5; // invalid sentinel head type
        check(!valid_native_pool(bad.data()), "Corrupt slot 0 type accepted");

        bad[0].type = 0;
        bad[0].free = original_slots; // out-of-range head
        check(!valid_native_pool(bad.data()), "Out-of-range free head accepted");

        bad[0].free = 1;
        bad[1].type = 1; // active variable linked into free list
        bad[1].free = 0;
        check(!valid_native_pool(bad.data()), "Non-VAR_FREE node in free list accepted");

        bad[1].type = var_free;
        bad[1].free = 2;
        bad[2].type = var_free;
        bad[2].free = 1; // 1 <-> 2 cycle
        check(!valid_native_pool(bad.data()), "Cyclic native free list accepted");
        check(!migrate_pool(dst.data(), bad.data(), hashes.data()),
              "migrate_pool accepted cyclic native pool");
    }

    // Standalone migrate_pool validation in both extended_first = false and true modes,
    // plus fully exhausted native free list (free_tail == 0).
    size_t standalone_migrations = 0;
    for (bool ext_first : {false, true}) {
        const PopulatedNativeFixture fx = make_populated_fixture();
        std::vector<ScrVar> expanded(expanded_slots);
        std::vector<uint32_t> hashes = fx.hash_list;
        size_t remapped = 0;
        check(migrate_pool(expanded.data(), fx.native_pool.data(), hashes.data(),
                           ext_first, &remapped),
              "migrate_pool failed on populated 130,000-slot fixture");
        check(remapped == fx.expected_remapped && remapped > 30,
              "migrate_pool remapped sentinel count mismatch");
        verify_migrated_pool(expanded.data(), hashes.data(), fx, ext_first);
        ++standalone_migrations;
    }
    {
        // Exhausted 130,000-slot pool (0 free base slots remaining): migration
        // must expose all 394,288 new slots cleanly starting at 0x1fbd0.
        std::vector<ScrVar> full_native(original_slots);
        full_native[0].type = 0;
        full_native[0].free = 0;
        for (uint32_t i = 1; i < original_slots; ++i) {
            full_native[i].type = 1;
            full_native[i].parent_id = 1;
            full_native[i].name_index = key_var_base + i;
        }
        std::vector<ScrVar> expanded(expanded_slots);
        check(migrate_pool(expanded.data(), full_native.data(), nullptr, false) &&
              expanded[0].free == original_slots &&
              expanded[expanded_slots - 1].free == 0u,
              "Exhausted native pool migration failed");
        ++standalone_migrations;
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
        check(state.pool != nullptr && state.near_bitmap != nullptr,
              "State::prepare failed to allocate 32 MiB pool or near bitmap");
        check(state.edits.size() == edit_count, "Unexpected edit count");
        check(std::is_sorted(state.edits.begin(), state.edits.end(),
                             [](const auto& a, const auto& b) { return a.rva < b.rva; }),
              "Edits must be sorted by ascending RVA");
        check(weapon_patch::Transaction::valid(state.edits),
              "ScrVar edit manifest failed Transaction::valid");

        const std::array<capacity_guard_read::Manifest, 1> manifests{{
            {state.edits, &state.transaction},
        }};
        check(capacity_guard_read::disjoint(manifests),
              "ScrVar manifest rejected by capacity_guard_read::disjoint");

        // Verify all 18 immediate edits, the loop-count edit, and all 3 RIP-relative
        // bitmap LEA displacements.
        for (const uint32_t imm_rva : immediate_sites) {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [&](const auto& e) { return e.rva == imm_rva; });
            check(it != state.edits.end() && it->size == 4, "Missing 0x1fbd0 immediate edit");
            uint32_t orig_val = 0, repl_val = 0;
            std::memcpy(&orig_val, it->original.data(), 4);
            std::memcpy(&repl_val, it->replacement.data(), 4);
            check(orig_val == original_slots && repl_val == expanded_slots,
                  "Immediate edit bytes do not map 0x1fbd0 -> 0x80000");
        }
        {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [](const auto& e) { return e.rva == bitmap_count_rva; });
            check(it != state.edits.end() && it->size == 5 &&
                  std::memcmp(it->original.data(), bitmap_count_original.data(), 5) == 0 &&
                  std::memcmp(it->replacement.data(), bitmap_count_replacement.data(), 5) == 0,
                  "Scr_DumpScriptThreads loop count edit mismatch");
        }
        for (const auto& site : bitmap_lea_sites) {
            const auto it = std::find_if(state.edits.begin(), state.edits.end(),
                                         [&](const auto& e) { return e.rva == site.rva; });
            check(it != state.edits.end() && it->size == 8 &&
                  std::memcmp(it->original.data(), site.original.data(), 8) == 0,
                  "Scr_DumpScriptThreads bitmap LEA original bytes mismatch");
            check(it->replacement[0] == 0x48 &&
                  it->replacement[1] == 0x8d &&
                  it->replacement[2] == site.rip_modrm &&
                  it->replacement[7] == 0x90,
                  "Scr_DumpScriptThreads bitmap LEA opcode/NOP encoding mismatch");
            int32_t disp32 = 0;
            std::memcpy(&disp32, it->replacement.data() + 3, 4);
            const auto target = static_cast<uintptr_t>(
                static_cast<intptr_t>(base + site.rva + 7) + static_cast<intptr_t>(disp32));
            check(target == reinterpret_cast<uintptr_t>(state.near_bitmap),
                  "Scr_DumpScriptThreads RIP displacement does not target near_bitmap");
        }

        // Populate simulated code memory from the build's verified guard profile.
        Memory memory;
        const auto& guards = legacy ? profile::guards_21201493 : profile::guards_24784313;
        const auto& guard_bytes = legacy ? profile::guard_bytes_21201493 : profile::guard_bytes_24784313;
        for (const auto& guard : guards) {
            memory.rows[guard.rva] = {
                guard_bytes.begin() + guard.offset,
                guard_bytes.begin() + guard.offset + guard.size
            };
        }

        // Confirm every single edit is enclosed by a guard window and matches its bytes.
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

        // Cross-build check: opposite build's Scr_InitVariables body (0x12df3ef)
        // must be rejected due to memset call displacement difference.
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

        // Prepare live fixture pointers in SimulatedImage for quiescence, refusal,
        // rollback, activation, and restoration checks.
        PopulatedNativeFixture fx = make_populated_fixture();
        std::vector<ScrVar> live_native_pool = fx.native_pool;
        std::vector<uint32_t> live_hash_list = fx.hash_list;
        sim.variables_ptr(legacy) = live_native_pool.data();
        sim.hash_list_ptr(legacy) = live_hash_list.data();

        quiescence_cases += check_quiescence(
            state, reinterpret_cast<uintptr_t>(live_native_pool.data()));

        // Every single byte in every guard window must refuse activation with 0 writes.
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
                      sim.variables_ptr(legacy) == live_native_pool.data(),
                      "Mutated context guard byte did not refuse activation cleanly");
                *byte ^= 0x80;
                ++guards_checked;
            }
        }

        // Null native pool sets Stage::pool_uninitialized without writing code.
        sim.variables_ptr(legacy) = nullptr;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) {
                ++writes;
                return write(at, in, size);
            };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_uninitialized &&
                  writes == 0,
                  "Uninitialized native pool should pause transiently without code writes");
        }
        sim.variables_ptr(legacy) = live_native_pool.data();

        // Corrupt native pool sets Stage::pool_invalid without writing code.
        live_native_pool[0].free = original_slots;
        {
            size_t writes = 0;
            auto count_write = [&](uint32_t at, const void* in, size_t size) {
                ++writes;
                return write(at, in, size);
            };
            check(!state.apply(absolute, read, count_write) &&
                  state.stage == Stage::pool_invalid &&
                  writes == 0,
                  "Invalid native pool should refuse without code writes");
        }
        live_native_pool[0].free = fx.native_pool[0].free;

        // Transaction refusal, mid-transaction before/after-write atomic rollback,
        // and foreign-owner rollback refusal across all 22 edits.
        for (size_t failure = 0; failure < state.edits.size(); ++failure) {
            const uint32_t rva = state.edits[failure].rva;

            // Direct Transaction refusal when an edit byte changes after guard check.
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

            // Simulated mid-transaction write failure inside State::apply (before and
            // after writing edit[failure]): code must roll back completely, and
            // variables_ptr + hash_list must remain untouched.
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
                      live_hash_list == fx.hash_list,
                      "Mid-transaction write failure did not atomically roll back");
                ++rollbacks;
            }

            // Foreign-owner refusal on restore if another hook overwrote one of our edits.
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

        // Full live-wrapper activation, pool/hash migration verification,
        // capacity_guard_read::original coexistence, extended slot allocation,
        // and clean restoration back to the native pool.
        check(state.apply(absolute, read, write, /*extended_first=*/false) &&
              state.active.load() &&
              state.stage == Stage::ready &&
              state.remapped_sentinels == fx.expected_remapped &&
              sim.variables_ptr(legacy) == state.pool,
              "State::apply failed to activate and swap gScrVarGlob[0].scriptVariables");
        check(!state.apply(absolute, read, write), "Second State::apply accepted while active");
        verify_migrated_pool(state.pool, live_hash_list.data(), fx, /*extended_first=*/false);

        // Verify sibling components reading overlapping guarded routines through
        // capacity_guard_read::original still see exact unpatched retail bytes.
        auto original_abs = [&](uintptr_t at, void* out, size_t size) {
            if (at < base || at - base > UINT32_MAX) return false;
            return capacity_guard_read::original(
                static_cast<uint32_t>(at - base), out, size, manifests, read);
        };
        check(state.validate_guards(original_abs),
              "capacity_guard_read::original failed to reconstruct unpatched bytes");

        // Allocate an extended slot (>= 0x1fbd0) using key 0x3fbd0 (which used to be
        // old_sentinel_0 and is now a valid varId reference key 0x20000 + 0x1fbd0!):
        // verify hash lookup succeeds without colliding with 0xa0000, and verify
        // can_restore() refuses while the extended slot is live.
        {
            constexpr uint32_t ext_slot = original_slots; // 0x1fbd0
            const uint32_t saved_free = state.pool[ext_slot].free;
            state.pool[ext_slot].type = 2;
            state.pool[ext_slot].parent_id = 0x111u;
            state.pool[ext_slot].name_index = key_var_base + ext_slot; // 0x3fbd0!
            const uint16_t b = hash_bucket(0x111u, state.pool[ext_slot].name_index);
            const uint32_t prev_head = live_hash_list[b];
            state.pool[ext_slot].hash_next = prev_head;
            live_hash_list[b] = ext_slot;

            check(find_variable_index(state.pool, live_hash_list.data(), 0x111u, 0x3fbd0ull) == ext_slot &&
                  find_variable_index(state.pool, live_hash_list.data(), 0x111u, new_sentinel_0) == 20u,
                  "Extended varId 0x1fbd0 (key 0x3fbd0) collided with shifted sentinel 0xa0000");
            check(!state.can_restore() && !state.restore(read, write),
                  "Restore must refuse while an extended variable (>= 0x1fbd0) is live");

            // Free the extended slot back to VAR_FREE and unlink from hash bucket.
            live_hash_list[b] = prev_head;
            state.pool[ext_slot] = ScrVar{};
            state.pool[ext_slot].type = var_free;
            state.pool[ext_slot].free = saved_free;
        }

        check(state.can_restore() &&
              state.restore(read, write) &&
              !state.active.load() &&
              state.stage == Stage::none &&
              memory.rows == baseline &&
              sim.variables_ptr(legacy) == live_native_pool.data(),
              "State::restore failed to roll back code, sentinels, and pool pointer");

        // Confirm restored native pool is valid and 0x3fbd0/0x3fbd1 lookups work again.
        check(valid_native_pool(live_native_pool.data()),
              "Restored native pool failed valid_native_pool");
        for (const auto& spec : fx.active_specs) {
            check(live_native_pool[spec.slot].name_index == spec.name_index,
                  "Restored variable nameIndex mismatch");
            if (spec.hashed) {
                check(find_variable_index(live_native_pool.data(), live_hash_list.data(),
                                          spec.parent_id, spec.name_index, original_slots) == spec.slot,
                      "Restored native hash table lost a variable");
            }
        }

        // Re-activate and test Scr_InitVariables hooks + on_after_init_variables
        // free-list rotation (0 -> 0x1fbd0 -> ... -> 0x7ffff -> 1 -> ... -> 0x1fbcf -> 0).
        check(state.apply(absolute, read, write, /*extended_first=*/true) && state.active.load(),
              "Reactivation with extended_first failed");

        sim.variables_ptr(legacy) = live_native_pool.data(); // simulate stale pointer before reset
        state.on_before_init_variables(/*instance=*/1);      // client instance 1 must be ignored
        check(sim.variables_ptr(legacy) == live_native_pool.data(),
              "Client instance 1 mutated server scriptVariables pointer");
        state.on_before_init_variables(/*instance=*/0);
        check(sim.variables_ptr(legacy) == state.pool,
              "on_before_init_variables(0) did not restore expanded pool pointer");

        simulate_scr_init_variables(state.pool);
        state.on_after_init_variables(/*instance=*/1, /*extended_first=*/true);
        check(state.pool[0].free == 1u, "Client instance 1 rotated server free list");
        state.on_after_init_variables(/*instance=*/0, /*extended_first=*/false);
        check(state.pool[0].free == 1u, "extended_first == false rotated server free list");

        state.on_after_init_variables(/*instance=*/0, /*extended_first=*/true);
        check(state.pool[0].free == original_slots &&
              state.pool[expanded_slots - 1].free == 1u &&
              state.pool[original_slots - 1].free == 0u,
              "on_after_init_variables(0, true) free-list splice boundaries wrong");
        check(!rotate_free_list_extended_first(state.pool),
              "Second rotation on already-rotated free list should return false");

        // Walk all 524,287 free slots in the rotated list and verify exact order.
        {
            std::vector<uint8_t> visited(expanded_slots, 0);
            uint32_t cur = state.pool[0].free;
            size_t count = 0;
            const size_t ext_span = expanded_slots - original_slots;
            while (cur != 0) {
                check(cur >= 1 && cur < expanded_slots && !visited[cur],
                      "Rotated free list out-of-bounds or cyclic");
                check(state.pool[cur].type == var_free,
                      "Rotated free list slot missing VAR_FREE type");
                const uint32_t expected_slot = (count < ext_span)
                    ? static_cast<uint32_t>(original_slots + count)
                    : static_cast<uint32_t>(1 + (count - ext_span));
                check(cur == expected_slot,
                      "Rotated free list did not visit [0x1fbd0..0x7ffff] then [1..0x1fbcf]");
                visited[cur] = 1;
                cur = state.pool[cur].free;
                ++count;
            }
            check(count == expanded_slots - 1,
                  "Rotated free list did not contain exact 524,287 free slots");
            ++rotation_checks;
        }
    }

    const size_t verified_dumps = verify_disk_text_dumps();

    std::cout << standalone_migrations << " standalone 524,288-slot migrations, "
              << guards_checked << " context-guard byte mutations, "
              << refusals << " edit-site refusals, "
              << rollbacks << " mid-transaction rollbacks, "
              << foreign << " foreign-owner refusals, "
              << quiescence_cases << " quiescence cases, "
              << rotation_checks << " extended-first free-list rotations and "
              << verified_dumps << " unpacked .text binary dumps passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    return 1;
}
