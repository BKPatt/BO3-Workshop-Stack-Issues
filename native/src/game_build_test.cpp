#include "game_build.hpp"
#include "compat_transaction.hpp"
#include "pre2023_compat.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}

namespace {

// Reserve a contiguous 506.7 MiB virtual address range matching pre2023's
// SizeOfImage while committing only the ~4 KiB pages touched by test sites.
struct SparseImage {
    void* region{};
    size_t size{};

    explicit SparseImage(size_t image_size) : size(image_size) {
        region = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
        check(region != nullptr, "VirtualAlloc MEM_RESERVE for synthetic pre2023 image failed");
    }
    SparseImage(const SparseImage&) = delete;
    SparseImage& operator=(const SparseImage&) = delete;
    ~SparseImage() {
        if (region) VirtualFree(region, 0, MEM_RELEASE);
    }

    uintptr_t base() const noexcept { return reinterpret_cast<uintptr_t>(region); }

    void commit(size_t offset, size_t len, DWORD protect = PAGE_EXECUTE_READWRITE) {
        check(offset <= size && len <= size - offset, "SparseImage commit out of range");
        const uintptr_t start = (base() + offset) & ~uintptr_t{0xfff};
        const uintptr_t end = (base() + offset + len + 0xfff) & ~uintptr_t{0xfff};
        void* committed = VirtualAlloc(reinterpret_cast<void*>(start), end - start, MEM_COMMIT, protect);
        check(committed != nullptr, "VirtualAlloc MEM_COMMIT for SparseImage page failed");
    }

    void protect_site_pages(DWORD new_protect) {
        for (const auto& site : pre2023_compat::sites) {
            DWORD old_protect{};
            check(VirtualProtect(reinterpret_cast<void*>(base() + site.rva), site.length(), new_protect, &old_protect) != FALSE,
                "VirtualProtect on SparseImage site failed");
        }
    }
};

struct ExecutablePage {
    unsigned char* memory{};
    ExecutablePage() {
        memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        check(memory != nullptr, "ExecutablePage allocation failed");
        std::memset(memory, 0xcc, 0x1000);
    }
    ExecutablePage(const ExecutablePage&) = delete;
    ExecutablePage& operator=(const ExecutablePage&) = delete;
    ~ExecutablePage() {
        if (memory) VirtualFree(memory, 0, MEM_RELEASE);
    }
    void seal() {
        DWORD old_protect{};
        check(VirtualProtect(memory, 0x1000, PAGE_EXECUTE_READ, &old_protect) != FALSE, "ExecutablePage seal failed");
        FlushInstructionCache(GetCurrentProcess(), memory, 0x1000);
    }
};

// Exact layout consumed by Capstone-verified Invoker and Landing machine code.
struct CpuHarnessState {
    uint64_t target_va{};          // 0x000
    uint64_t in_rflags{};          // 0x008
    uint64_t out_rflags{};         // 0x010
    uint64_t landing_hit{};        // 0x018
    uint64_t misalign_stack{};     // 0x020
    uint64_t saved_harness_rsp{};  // 0x028
    uint64_t in_gpr[15]{};         // 0x030..0x0A8: rax,rcx,rdx,rbx,rbp,rsi,rdi,r8..r15
    uint64_t out_gpr[15]{};        // 0x0A8..0x120
    uint8_t in_xmm[6][16]{};       // 0x120..0x180: xmm0..xmm5
    uint8_t out_xmm[6][16]{};      // 0x180..0x1E0
    uint64_t pre_target_rsp{};     // 0x1E0
    uint64_t post_target_rsp{};    // 0x1E8
};
static_assert(offsetof(CpuHarnessState, target_va) == 0x000);
static_assert(offsetof(CpuHarnessState, in_rflags) == 0x008);
static_assert(offsetof(CpuHarnessState, out_rflags) == 0x010);
static_assert(offsetof(CpuHarnessState, landing_hit) == 0x018);
static_assert(offsetof(CpuHarnessState, misalign_stack) == 0x020);
static_assert(offsetof(CpuHarnessState, saved_harness_rsp) == 0x028);
static_assert(offsetof(CpuHarnessState, in_gpr) == 0x030);
static_assert(offsetof(CpuHarnessState, out_gpr) == 0x0a8);
static_assert(offsetof(CpuHarnessState, in_xmm) == 0x120);
static_assert(offsetof(CpuHarnessState, out_xmm) == 0x180);
static_assert(offsetof(CpuHarnessState, pre_target_rsp) == 0x1e0);
static_assert(offsetof(CpuHarnessState, post_target_rsp) == 0x1e8);

void write_abs_jmp14(void* destination, uintptr_t target) {
    unsigned char jmp[14]{0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(jmp + 6, &target, sizeof(target));
    std::memcpy(destination, jmp, sizeof(jmp));
    FlushInstructionCache(GetCurrentProcess(), destination, sizeof(jmp));
}

void populate_stock_sites(SparseImage& image, std::vector<std::array<unsigned char, 8>>& snapshot) {
    snapshot.resize(pre2023_compat::site_count);
    for (size_t i = 0; i < pre2023_compat::site_count; ++i) {
        const auto& site = pre2023_compat::sites[i];
        image.commit(site.rva, site.length());
        unsigned char stock[8]{};
        pre2023_compat::stock_bytes(site, stock);
        std::memcpy(reinterpret_cast<void*>(image.base() + site.rva), stock, site.length());
        std::memcpy(snapshot[i].data(), stock, 8);
    }
}

void verify_matches_snapshot(const SparseImage& image, const std::vector<std::array<unsigned char, 8>>& snapshot, const char* msg) {
    for (size_t i = 0; i < pre2023_compat::site_count; ++i) {
        const auto& site = pre2023_compat::sites[i];
        check(std::memcmp(reinterpret_cast<const void*>(image.base() + site.rva), snapshot[i].data(), site.length()) == 0, msg);
    }
}

void test_pre2023_stock_apply_execute_and_restore() {
    SparseImage image(pre2023_compat::default_image_size);
    std::vector<std::array<unsigned char, 8>> stock_snapshot;
    populate_stock_sites(image, stock_snapshot);

    // Commit a page inside the synthetic image to hold expected .text checksums,
    // plus headroom after sites[0] (intact) and at sites[1]'s split target.
    image.commit(0x1000, 0x1000);
    const auto& intact_site = pre2023_compat::sites[0];
    check(intact_site.kind == pre2023_compat::SiteKind::intact, "Expected sites[0] to be intact");
    image.commit(intact_site.rva, intact_site.length() + 32);

    size_t split_index = 0;
    while (split_index < pre2023_compat::site_count &&
           pre2023_compat::sites[split_index].kind != pre2023_compat::SiteKind::split) {
        ++split_index;
    }
    check(split_index < pre2023_compat::site_count, "No split site found");
    const auto& split_site = pre2023_compat::sites[split_index];
    const uintptr_t split_target_rva = static_cast<uintptr_t>(
        static_cast<intptr_t>(split_site.rva + 8) + static_cast<intptr_t>(split_site.rel32));
    check(split_target_rva + 32 <= image.size, "Split target RVA outside image");
    image.commit(split_site.rva, split_site.length() + 16);
    image.commit(split_target_rva, 32);

    // Seal site pages as PAGE_EXECUTE_READ (like unpacked .text) before apply().
    image.protect_site_pages(PAGE_EXECUTE_READ);

    check(pre2023_compat::apply(image.base(), image.size), "pre2023_compat::apply rejected valid stock 1,219-site image");
    check(pre2023_compat::transaction.applied == 1219 && pre2023_compat::transaction.reused == 0,
        "Stock 1,219-site apply counts mismatch");
    check(pre2023_compat::transaction.owns_any() && pre2023_compat::transaction.owns_all(),
        "Stock 1,219-site ownership flags mismatch");
    check(pre2023_compat::thunks.allocated(), "NearCode thunks not allocated for owned sites");
    // Double-apply while active must fail closed without losing ownership.
    check(!pre2023_compat::apply(image.base(), image.size) &&
          pre2023_compat::transaction.error == pre2023_compat::PatchError::active_transaction &&
          pre2023_compat::transaction.owns_all(),
        "Re-apply while active did not fail closed with active_transaction");

    // Build Capstone-verified CPU execution harness page:
    //   0x000: Invoker (void(*)(CpuHarnessState*))
    //   0x100: Landing pad (captures RFLAGS, all 15 GPRs, RSP, and XMM0..XMM5)
    //   0x200: Hardware reference for `add dword ptr [rcx], -1` flags
    CpuHarnessState state{};
    ExecutablePage harness_page;
    static constexpr unsigned char invoker_code[] = {
        0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x89,0x61,0x28,
        0x48,0x2b,0x61,0x20,0x48,0x81,0xec,0x80,0x00,0x00,0x00,0x48,0x89,0xa1,0xe0,0x01,
        0x00,0x00,0xf3,0x0f,0x6f,0x81,0x20,0x01,0x00,0x00,0xf3,0x0f,0x6f,0x89,0x30,0x01,
        0x00,0x00,0xf3,0x0f,0x6f,0x91,0x40,0x01,0x00,0x00,0xf3,0x0f,0x6f,0x99,0x50,0x01,
        0x00,0x00,0xf3,0x0f,0x6f,0xa1,0x60,0x01,0x00,0x00,0xf3,0x0f,0x6f,0xa9,0x70,0x01,
        0x00,0x00,0xff,0x31,0xff,0x71,0x30,0xff,0x71,0x38,0xff,0x71,0x08,0x48,0x8b,0x51,
        0x40,0x48,0x8b,0x59,0x48,0x48,0x8b,0x69,0x50,0x48,0x8b,0x71,0x58,0x48,0x8b,0x79,
        0x60,0x4c,0x8b,0x41,0x68,0x4c,0x8b,0x49,0x70,0x4c,0x8b,0x51,0x78,0x4c,0x8b,0x99,
        0x80,0x00,0x00,0x00,0x4c,0x8b,0xa1,0x88,0x00,0x00,0x00,0x4c,0x8b,0xa9,0x90,0x00,
        0x00,0x00,0x4c,0x8b,0xb1,0x98,0x00,0x00,0x00,0x4c,0x8b,0xb9,0xa0,0x00,0x00,0x00,
        0x9d,0x59,0x58,0xc3
    };
    unsigned char landing_code[] = {
        0x9c,0x50,0x48,0xb8,0x88,0x77,0x66,0x55,0x44,0x33,0x22,0x11,0x48,0x89,0x88,0xb0,
        0x00,0x00,0x00,0x48,0x89,0x90,0xb8,0x00,0x00,0x00,0x48,0x89,0x98,0xc0,0x00,0x00,
        0x00,0x48,0x89,0xa8,0xc8,0x00,0x00,0x00,0x48,0x89,0xb0,0xd0,0x00,0x00,0x00,0x48,
        0x89,0xb8,0xd8,0x00,0x00,0x00,0x4c,0x89,0x80,0xe0,0x00,0x00,0x00,0x4c,0x89,0x88,
        0xe8,0x00,0x00,0x00,0x4c,0x89,0x90,0xf0,0x00,0x00,0x00,0x4c,0x89,0x98,0xf8,0x00,
        0x00,0x00,0x4c,0x89,0xa0,0x00,0x01,0x00,0x00,0x4c,0x89,0xa8,0x08,0x01,0x00,0x00,
        0x4c,0x89,0xb0,0x10,0x01,0x00,0x00,0x4c,0x89,0xb8,0x18,0x01,0x00,0x00,0x59,0x48,
        0x89,0x88,0xa8,0x00,0x00,0x00,0x59,0x48,0x89,0x48,0x10,0x48,0x89,0xa0,0xe8,0x01,
        0x00,0x00,0xf3,0x0f,0x7f,0x80,0x80,0x01,0x00,0x00,0xf3,0x0f,0x7f,0x88,0x90,0x01,
        0x00,0x00,0xf3,0x0f,0x7f,0x90,0xa0,0x01,0x00,0x00,0xf3,0x0f,0x7f,0x98,0xb0,0x01,
        0x00,0x00,0xf3,0x0f,0x7f,0xa0,0xc0,0x01,0x00,0x00,0xf3,0x0f,0x7f,0xa8,0xd0,0x01,
        0x00,0x00,0x48,0xc7,0x40,0x18,0x01,0x00,0x00,0x00,0x48,0x8b,0x60,0x28,0x41,0x5f,
        0x41,0x5e,0x41,0x5d,0x41,0x5c,0x5f,0x5e,0x5d,0x5b,0xc3
    };
    const uintptr_t state_addr = reinterpret_cast<uintptr_t>(&state);
    std::memcpy(landing_code + 4, &state_addr, sizeof(state_addr));

    static constexpr unsigned char ref_flags_code[] = {
        0x52,             // push rdx
        0x9d,             // popfq
        0x83, 0x01, 0xff, // add dword ptr [rcx], -1
        0x9c,             // pushfq
        0x58,             // pop rax
        0xc3              // ret
    };

    std::memcpy(harness_page.memory + 0x000, invoker_code, sizeof(invoker_code));
    std::memcpy(harness_page.memory + 0x100, landing_code, sizeof(landing_code));
    std::memcpy(harness_page.memory + 0x200, ref_flags_code, sizeof(ref_flags_code));
    harness_page.seal();

    const auto run_invoker = reinterpret_cast<void (*)(CpuHarnessState*)>(harness_page.memory + 0x000);
    const uintptr_t landing_va = reinterpret_cast<uintptr_t>(harness_page.memory + 0x100);
    const auto ref_add_flags = reinterpret_cast<uint64_t (*)(uint32_t*, uint64_t)>(harness_page.memory + 0x200);

    // Install landing jumps right after intact_site (+7) and at split_target_rva,
    // saving prior bytes so we restore them cleanly before full-image byte check.
    unsigned char saved_after_intact[14]{};
    unsigned char saved_split_landing[14]{};
    DWORD old_prot{};
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), 14, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect after intact site failed");
    std::memcpy(saved_after_intact, reinterpret_cast<const void*>(image.base() + intact_site.rva + 7), 14);
    write_abs_jmp14(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), landing_va);
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), 14, old_prot, &old_prot) != FALSE,
        "Reprotect after intact site failed");

    // Place 0xCC immediately after split_site (+8) to prove split thunk never falls through,
    // and place landing jump at the exact split target RVA.
    unsigned char saved_after_split = *reinterpret_cast<const unsigned char*>(image.base() + split_site.rva + 8);
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_site.rva + 8), 1, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect after split site failed");
    *reinterpret_cast<unsigned char*>(image.base() + split_site.rva + 8) = 0xcc;
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_site.rva + 8), 1, old_prot, &old_prot) != FALSE,
        "Reprotect after split site failed");

    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_target_rva), 14, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect split target failed");
    std::memcpy(saved_split_landing, reinterpret_cast<const void*>(image.base() + split_target_rva), 14);
    write_abs_jmp14(reinterpret_cast<void*>(image.base() + split_target_rva), landing_va);
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_target_rva), 14, PAGE_EXECUTE_READ, &old_prot) != FALSE,
        "Reprotect split target failed");

    auto* expected_in_image = reinterpret_cast<uint32_t*>(image.base() + 0x1800);
    *expected_in_image = 0xcafebabeu;

    constexpr uint64_t status_flags_mask = 0x0cd5ull; // CF|PF|AF|ZF|SF|DF|OF

    // Execute emitted INTACT thunk across edge-case counters (2, 1->ZF, 0->borrow, INT32_MIN->OF)
    // and both 16-byte aligned and 8-byte misaligned RSP values.
    const std::array<uint32_t, 4> test_counters{2u, 1u, 0u, 0x80000000u};
    for (size_t case_idx = 0; case_idx < test_counters.size(); ++case_idx) {
        alignas(16) std::array<uint8_t, 0x120> synthetic_frame{};
        uint32_t computed_on_stack = 0x13579bdfu;
        std::array<uint32_t, 8> checksum_store_array{};
        const size_t store_index = 5;

        // Place HandlerContext {&computed_on_stack, expected_in_image} at [rbp + 0x28].
        pre2023_compat::HandlerContext ctx{&computed_on_stack, expected_in_image};
        std::memcpy(synthetic_frame.data() + 0x28, &ctx, sizeof(ctx));

        // Place initial loop counter at [rbp + intact_site.off].
        const uint32_t initial_counter = test_counters[case_idx];
        std::memcpy(synthetic_frame.data() + intact_site.off, &initial_counter, sizeof(initial_counter));

        std::memset(&state, 0, sizeof(state));
        state.target_va = image.base() + intact_site.rva;
        state.in_rflags = (case_idx % 2 == 0) ? 0x202ull : (0x202ull | 0x8d5ull);
        state.misalign_stack = (case_idx % 2 == 0) ? 0ull : 8ull;

        state.in_gpr[0] = (0xfeedfaceull << 32) | computed_on_stack; // rax (high bits must survive!)
        state.in_gpr[1] = store_index;                               // rcx
        state.in_gpr[2] = reinterpret_cast<uint64_t>(checksum_store_array.data()); // rdx
        state.in_gpr[3] = 0x1111222233334444ull;                     // rbx
        state.in_gpr[4] = reinterpret_cast<uint64_t>(synthetic_frame.data()); // rbp
        state.in_gpr[5] = 0x5555666677778888ull;                     // rsi
        state.in_gpr[6] = 0x9999aaaabbbbccccull;                     // rdi
        for (size_t r = 7; r < 15; ++r) {
            state.in_gpr[r] = 0xa0a0000000000000ull ^ (static_cast<uint64_t>(r) * 0x0101010101010101ull);
        }
        for (size_t x = 0; x < 6; ++x) {
            for (size_t b = 0; b < 16; ++b) {
                state.in_xmm[x][b] = static_cast<uint8_t>((x + 1) * 17 + b);
            }
        }

        run_invoker(&state);

        check(state.landing_hit == 1, "Intact thunk did not return to site + 7");
        check(state.post_target_rsp == state.pre_target_rsp, "Intact thunk leaked RSP");
        check(computed_on_stack == 0xcafebabeu, "Intact thunk did not sync *computed to *expected");
        check(checksum_store_array[store_index] == 0xcafebabeu, "Intact thunk did not write synced checksum to [rdx+rcx*4]");

        uint32_t observed_counter{};
        std::memcpy(&observed_counter, synthetic_frame.data() + intact_site.off, sizeof(observed_counter));
        uint32_t ref_counter = initial_counter;
        const uint64_t expected_rflags = ref_add_flags(&ref_counter, state.in_rflags);
        check(observed_counter == ref_counter && observed_counter == initial_counter - 1u,
            "Intact thunk did not decrement [rbp + counter_off] by 1");
        check((state.out_rflags & status_flags_mask) == (expected_rflags & status_flags_mask),
            "Intact thunk CPU status flags differed from hardware add dword ptr [rbp + off], -1");

        check(state.out_gpr[0] == ((0xfeedfaceull << 32) | 0xcafebabeull),
            "Intact thunk did not update EAX or clobbered high 32 bits of RAX");
        for (size_t r = 1; r < 15; ++r) {
            check(state.out_gpr[r] == state.in_gpr[r], "Intact thunk clobbered GPR");
        }
        check(std::memcmp(state.out_xmm, state.in_xmm, sizeof(state.in_xmm)) == 0,
            "Intact thunk clobbered volatile XMM0..XMM5");
    }

    // Execute emitted SPLIT thunk across both flag polarities & stack alignments.
    for (size_t polarity = 0; polarity < 2; ++polarity) {
        alignas(16) std::array<uint8_t, 0x120> synthetic_frame{};
        uint32_t computed_on_stack = 0xdead1234u;
        std::array<uint32_t, 8> checksum_store_array{};
        const size_t store_index = 2;

        // Place HandlerContext at last scanned slot [rbp + 0x88] to verify full [0..0x88] frame walk.
        pre2023_compat::HandlerContext ctx{&computed_on_stack, expected_in_image};
        std::memcpy(synthetic_frame.data() + 0x88, &ctx, sizeof(ctx));

        std::memset(&state, 0, sizeof(state));
        state.target_va = image.base() + split_site.rva;
        state.in_rflags = (polarity == 0) ? 0x202ull : (0x202ull | 0x8d5ull);
        state.misalign_stack = (polarity == 0) ? 8ull : 0ull;

        state.in_gpr[0] = (0x12345678ull << 32) | computed_on_stack;
        state.in_gpr[1] = store_index;
        state.in_gpr[2] = reinterpret_cast<uint64_t>(checksum_store_array.data());
        state.in_gpr[3] = 0x0f1e2d3c4b5a6978ull;
        state.in_gpr[4] = reinterpret_cast<uint64_t>(synthetic_frame.data());
        state.in_gpr[5] = 0x8796a5b4c3d2e1f0ull;
        state.in_gpr[6] = 0x3141592653589793ull;
        for (size_t r = 7; r < 15; ++r) {
            state.in_gpr[r] = 0x5a5a000000000000ull ^ (static_cast<uint64_t>(r) * 0x0202020202020202ull);
        }
        for (size_t x = 0; x < 6; ++x) {
            for (size_t b = 0; b < 16; ++b) {
                state.in_xmm[x][b] = static_cast<uint8_t>(0xf0u - static_cast<uint8_t>(x * 13 + b));
            }
        }

        run_invoker(&state);

        check(state.landing_hit == 1, "Split thunk did not jump to exact split target");
        check(state.post_target_rsp == state.pre_target_rsp, "Split thunk leaked RSP");
        check(computed_on_stack == 0xcafebabeu, "Split thunk did not sync *computed to *expected");
        check(checksum_store_array[store_index] == 0xcafebabeu, "Split thunk did not write synced checksum to [rdx+rcx*4]");
        check((state.out_rflags & status_flags_mask) == (state.in_rflags & status_flags_mask),
            "Split thunk modified RFLAGS across mov + jmp");
        check(state.out_gpr[0] == ((0x12345678ull << 32) | 0xcafebabeull),
            "Split thunk did not update EAX or clobbered high 32 bits of RAX");
        for (size_t r = 1; r < 15; ++r) {
            check(state.out_gpr[r] == state.in_gpr[r], "Split thunk clobbered GPR");
        }
        check(std::memcmp(state.out_xmm, state.in_xmm, sizeof(state.in_xmm)) == 0,
            "Split thunk clobbered volatile XMM0..XMM5");
    }

    // Restore test landing bytes outside the site ranges, then restore() all 1,219 sites.
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), 14, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect after intact site for cleanup failed");
    std::memcpy(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), saved_after_intact, 14);
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + intact_site.rva + 7), 14, old_prot, &old_prot) != FALSE,
        "Reprotect after intact site for cleanup failed");

    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_site.rva + 8), 1, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect after split site for cleanup failed");
    *reinterpret_cast<unsigned char*>(image.base() + split_site.rva + 8) = saved_after_split;
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_site.rva + 8), 1, old_prot, &old_prot) != FALSE,
        "Reprotect after split site for cleanup failed");

    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_target_rva), 14, PAGE_EXECUTE_READWRITE, &old_prot) != FALSE,
        "Unprotect split target for cleanup failed");
    std::memcpy(reinterpret_cast<void*>(image.base() + split_target_rva), saved_split_landing, 14);
    check(VirtualProtect(reinterpret_cast<void*>(image.base() + split_target_rva), 14, old_prot, &old_prot) != FALSE,
        "Reprotect split target for cleanup failed");

    check(pre2023_compat::restore(image.base()), "pre2023_compat::restore failed");
    check(!pre2023_compat::transaction.owns_any() && !pre2023_compat::thunks.allocated(),
        "pre2023_compat::restore retained ownership or NearCode allocation");
    verify_matches_snapshot(image, stock_snapshot, "Restored buffer differed from original stock bytes");
}

void test_pre2023_boiii_reused_zero_writes() {
    SparseImage image(pre2023_compat::default_image_size);

    // Allocate an external executable page within signed 32-bit reach of image
    // to simulate BOIII / CB Servers' external integrity trampolines.
    pre2023_compat::NearCode external_client_page;
    check(external_client_page.prepare(image.base(), image.size), "External client stub allocation failed");
    const uintptr_t client_stub_va = external_client_page.code_begin() + 0x100;
    check(pre2023_compat::external_executable(client_stub_va, image.base(), image.size),
        "Simulated BOIII stub not recognized as external executable");

    std::vector<std::array<unsigned char, 8>> boiii_snapshot(pre2023_compat::site_count);
    for (size_t i = 0; i < pre2023_compat::site_count; ++i) {
        const auto& site = pre2023_compat::sites[i];
        image.commit(site.rva, site.length());
        unsigned char patched[8]{};
        if (site.kind == pre2023_compat::SiteKind::intact) {
            const auto delta = static_cast<intptr_t>(client_stub_va) - static_cast<intptr_t>(image.base() + site.rva + 7);
            check(delta >= INT32_MIN && delta <= INT32_MAX, "Simulated BOIII intact rel32 out of range");
            const auto rel = static_cast<int32_t>(delta);
            patched[0] = 0x6a;
            patched[1] = site.off;
            patched[2] = 0xe8;
            std::memcpy(patched + 3, &rel, sizeof(rel));
        } else {
            unsigned char stock[8]{};
            pre2023_compat::stock_bytes(site, stock);
            const auto delta = static_cast<intptr_t>(client_stub_va) - static_cast<intptr_t>(image.base() + site.rva + 5);
            check(delta >= INT32_MIN && delta <= INT32_MAX, "Simulated BOIII split rel32 out of range");
            const auto rel = static_cast<int32_t>(delta);
            patched[0] = 0xe8;
            std::memcpy(patched + 1, &rel, sizeof(rel));
            std::memcpy(patched + 5, stock + 5, 3);
        }
        std::memcpy(reinterpret_cast<void*>(image.base() + site.rva), patched, site.length());
        std::memcpy(boiii_snapshot[i].data(), patched, 8);
    }

    image.protect_site_pages(PAGE_EXECUTE_READ);

    // 1. Verify Transaction::apply records 0 writes via callback counter.
    {
        size_t writes = 0;
        auto read = [&](unsigned rva, void* out, size_t len) {
            std::memcpy(out, reinterpret_cast<const void*>(image.base() + rva), len);
            return true;
        };
        auto write = [&](unsigned, const unsigned char*, size_t) {
            ++writes;
            return false;
        };
        auto exec_check = [](uintptr_t target, uintptr_t base, size_t img_size) {
            return pre2023_compat::external_executable(target, base, img_size);
        };
        pre2023_compat::Transaction local_tx;
        check(local_tx.apply(image.base(), image.size, nullptr, read, write, exec_check),
            "Transaction::apply rejected BOIII-patched 1,219-site buffer");
        check(local_tx.applied == 0 && local_tx.reused == 1219 && writes == 0 && !local_tx.owns_any(),
            "BOIII-patched Transaction::apply wrote or claimed ownership");
        check(local_tx.rollback(read, write) && writes == 0,
            "BOIII-patched Transaction::rollback touched foreign bytes");
    }

    // 2. Verify production pre2023_compat::apply / restore with 0 NearCode allocations and 0 writes.
    check(pre2023_compat::apply(image.base(), image.size),
        "pre2023_compat::apply rejected BOIII-patched 1,219-site image");
    check(pre2023_compat::transaction.applied == 0 && pre2023_compat::transaction.reused == 1219,
        "pre2023_compat::apply BOIII counts mismatch");
    check(!pre2023_compat::transaction.owns_any() && !pre2023_compat::thunks.allocated(),
        "pre2023_compat::apply allocated NearCode or claimed ownership when all 1,219 sites were reused");
    verify_matches_snapshot(image, boiii_snapshot, "apply() modified foreign BOIII bytes");

    check(pre2023_compat::restore(image.base()), "pre2023_compat::restore failed on reused state");
    verify_matches_snapshot(image, boiii_snapshot, "restore() modified foreign BOIII bytes");
}

void test_pre2023_corruption_and_atomic_rollback() {
    SparseImage image(pre2023_compat::default_image_size);
    std::vector<std::array<unsigned char, 8>> stock_snapshot;
    populate_stock_sites(image, stock_snapshot);

    // Corrupted byte at site 0, site 600, or site 1218 -> apply fails closed with
    // exact failed_rva and 0 surviving writes.
    for (const size_t bad_index : {size_t{0}, size_t{600}, size_t{1218}}) {
        const auto& bad_site = pre2023_compat::sites[bad_index];
        auto* site_ptr = reinterpret_cast<unsigned char*>(image.base() + bad_site.rva);
        const size_t corrupt_offset = bad_site.length() - 1;
        site_ptr[corrupt_offset] ^= 0x5au;

        auto expected_corrupted = stock_snapshot;
        expected_corrupted[bad_index][corrupt_offset] ^= 0x5au;

        check(!pre2023_compat::apply(image.base(), image.size),
            "pre2023_compat::apply accepted corrupted site bytes");
        check(pre2023_compat::transaction.error == pre2023_compat::PatchError::unknown_bytes,
            "Corrupted site did not report PatchError::unknown_bytes");
        check(pre2023_compat::transaction.failed_rva == bad_site.rva,
            "Corrupted site reported wrong failed_rva");
        check(pre2023_compat::transaction.applied == 0 && !pre2023_compat::transaction.owns_any() &&
              !pre2023_compat::thunks.allocated(),
            "Failed apply retained ownership or NearCode allocation");
        verify_matches_snapshot(image, expected_corrupted,
            "Corrupted site refusal wrote to memory");

        // Restore byte for next iteration.
        site_ptr[corrupt_offset] ^= 0x5au;
        verify_matches_snapshot(image, stock_snapshot, "Test cleanup mismatch");
    }

    // Mid-transaction write failure at site 600 -> atomic rollback restores all
    // 600 prior owned edits with 0 surviving writes.
    pre2023_compat::NearCode test_thunks;
    check(test_thunks.prepare(image.base(), image.size), "NearCode prepare for write-failure test failed");
    size_t write_calls = 0;
    auto read = [&](unsigned rva, void* out, size_t len) {
        std::memcpy(out, reinterpret_cast<const void*>(image.base() + rva), len);
        return true;
    };
    auto failing_write = [&](unsigned rva, const unsigned char* bytes, size_t len) {
        if (write_calls++ == 600) return false;
        std::memcpy(reinterpret_cast<void*>(image.base() + rva), bytes, len);
        return true;
    };
    auto exec_check = [](uintptr_t, uintptr_t, size_t) { return false; };

    pre2023_compat::Transaction failing_tx;
    check(!failing_tx.apply(image.base(), image.size, &test_thunks, read, failing_write, exec_check),
        "Injected write failure at site 600 was ignored");
    check(failing_tx.error == pre2023_compat::PatchError::write_failed &&
          failing_tx.failed_rva == pre2023_compat::sites[600].rva &&
          failing_tx.rollback_ok && !failing_tx.owns_any(),
        "Injected write failure did not report clean atomic rollback");
    verify_matches_snapshot(image, stock_snapshot,
        "Atomic rollback after write failure left surviving writes");
}

void test_optional_on_disk_capture_verification() {
    const auto cap_dir = std::filesystem::path(__FILE__).parent_path() /
        "../../../BO3/research/boiii-2026-09-14/ezz-baseline-capture";
    const auto text1_path = cap_dir / "1000.bin";
    const auto text2_path = cap_dir / "1aaea000.bin";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(text1_path, ec) || !std::filesystem::is_regular_file(text2_path, ec)) {
        std::cout << "Optional capture files not present on this machine; skipping on-disk capture verification.\n";
        return;
    }

    auto load_file = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        check(static_cast<bool>(in), "Cannot open baseline capture file");
        const auto sz = static_cast<size_t>(in.tellg());
        std::vector<unsigned char> buf(sz);
        in.seekg(0);
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
        check(static_cast<bool>(in), "Incomplete read of baseline capture file");
        return buf;
    };

    const auto t1 = load_file(text1_path);
    const auto t2 = load_file(text2_path);
    constexpr uintptr_t peb_base = 0x7ff608a50000ull;

    auto read_cap = [&](unsigned rva, void* out, size_t len) -> bool {
        if (rva >= 0x1000u && static_cast<size_t>(rva - 0x1000u) + len <= t1.size()) {
            std::memcpy(out, t1.data() + (rva - 0x1000u), len);
            return true;
        }
        if (rva >= 0x1aaea000u && static_cast<size_t>(rva - 0x1aaea000u) + len <= t2.size()) {
            std::memcpy(out, t2.data() + (rva - 0x1aaea000u), len);
            return true;
        }
        return false;
    };

    // 1. Verify all 1,219 sites (including split jump targets!) directly against the capture.
    for (size_t i = 0; i < pre2023_compat::site_count; ++i) {
        const auto& site = pre2023_compat::sites[i];
        unsigned char b[8]{};
        check(read_cap(site.rva, b, site.length()), "Site RVA out of capture bounds");
        if (site.kind == pre2023_compat::SiteKind::intact) {
            check(b[0] == 0x6a && b[1] == site.off && b[2] == 0xe8, "Capture intact site mismatch");
            int32_t rel{};
            std::memcpy(&rel, b + 3, sizeof(rel));
            const uintptr_t target = peb_base + site.rva + 7 + static_cast<intptr_t>(rel);
            check(target < peb_base || target >= peb_base + game_build::pre2023.image_size,
                "Capture intact call target inside game image");
        } else {
            unsigned char stock[8]{};
            pre2023_compat::stock_bytes(site, stock);
            check(b[0] == 0xe8 && std::memcmp(b + 5, stock + 5, 3) == 0,
                "Capture split site call or upper-24-bit rel32 tail mismatch");
            int32_t rel{};
            std::memcpy(&rel, b + 1, sizeof(rel));
            const uintptr_t target = peb_base + site.rva + 5 + static_cast<intptr_t>(rel);
            check(target < peb_base || target >= peb_base + game_build::pre2023.image_size,
                "Capture split call target inside game image");

            const auto split_dest_rva = static_cast<unsigned>(
                static_cast<intptr_t>(site.rva + 8) + static_cast<intptr_t>(site.rel32));
            unsigned char dest[4]{};
            check(read_cap(split_dest_rva, dest, 4) &&
                  dest[0] == 0x83 && dest[1] == 0x45 && dest[2] == site.off && dest[3] == 0xff,
                "Capture split destination does not begin with add dword ptr [rbp + off], -1");
        }
    }

    // Run Transaction::apply directly against the real capture bytes!
    {
        size_t writes = 0;
        auto fail_write = [&](unsigned, const unsigned char*, size_t) { ++writes; return false; };
        auto cap_exec = [](uintptr_t target, uintptr_t base, size_t img_size) {
            return target < base || target >= base + img_size;
        };
        pre2023_compat::Transaction cap_tx;
        check(cap_tx.apply(peb_base, game_build::pre2023.image_size, nullptr, read_cap, fail_write, cap_exec),
            "Transaction::apply rejected real ezz-baseline-capture");
        check(cap_tx.applied == 0 && cap_tx.reused == 1219 && writes == 0,
            "Real ezz-baseline-capture was not adopted with reused == 1219 and 0 writes");
    }

    // 2. Verify key pre2023_addresses prologues directly against 1000.bin.
    struct PrologueSpec {
        uintptr_t rva;
        const char* bytes;
        size_t length;
    };
    const auto& a = game_build::pre2023_addresses;
    const std::array prologues{
        PrologueSpec{a.script_error, "\x48\x89\x5c\x24\x10", 5},
        PrologueSpec{a.allocate_asset, "\x40\x57\x48\x83\xec\x30", 6},
        PrologueSpec{a.asset_zone_name, "\x0f\xb6\x41\x10\x84\xc0", 6},
        PrologueSpec{a.link_asset, "\x48\x89\x5c\x24\x18\x89\x54\x24\x10", 9},
        PrologueSpec{a.load_assets, "\x4c\x8b\xdc\x56\x48\x81\xec\x60\x0d\x00\x00", 11},
        PrologueSpec{a.schedule_zones, "\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20", 10},
        PrologueSpec{a.asset_priority, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10", 10},
        PrologueSpec{a.try_load, "\x48\x89\x5c\x24\x20\x55\x56\x57", 8},
        PrologueSpec{a.prepare_zones, "\x4c\x89\x44\x24\x18\x55\x53\x57", 8},
        PrologueSpec{a.package_require, "\x4c\x8b\xdc\x55\x53\x56\x41\x55\x41\x57", 10},
        PrologueSpec{a.lua_to_string, "\x40\x53\x57\x41\x56\x48\x81\xec\x50\x01\x00\x00", 12},
        PrologueSpec{a.lua_load_buffer, "\x40\x53\x48\x81\xec\x70\x01\x00\x00", 9},
        PrologueSpec{a.lua_pcall, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18", 10},
        PrologueSpec{a.menu_info, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18", 10},
        PrologueSpec{a.menu_set_mod, "\x48\x83\xec\x28\x48\x8b\x51\x50", 8},
        PrologueSpec{a.zone_path, "\x48\x89\x6c\x24\x10\x48\x89\x7c\x24\x18", 10},
        PrologueSpec{a.check_mod_changes, "\x48\x83\xec\x28\x85\xc9\x75\x78", 8},
        PrologueSpec{a.load_mod_by_id, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57", 12},
        PrologueSpec{a.game_error, "\x4c\x89\x4c\x24\x20\x55\x53\x56\x57\x41\x54", 11},
        PrologueSpec{a.print_error, "\x48\x89\x5c\x24\x20\x55\x56\x57\xb8\x30\x10\x00\x00", 13},
        PrologueSpec{a.mod_assets_busy, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20", 10},
        PrologueSpec{a.zone_dependency, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10", 10},
        PrologueSpec{a.draw_mod_label, "\x48\x89\x5c\x24\x20\x56\x48\x81\xec\x90\x00\x00\x00", 13},
        PrologueSpec{a.open_sound_bank, "\x48\x89\x5c\x24\x20\x55\x56\x57", 8},
        PrologueSpec{a.register_weapon, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83\xec\x20\x8b\xda", 28},
        PrologueSpec{a.clear_weapons, "\x40\x56\x48\x8b\x44\x24\x10", 7},
        PrologueSpec{a.free_hunk_allocation, "\x48\x63\x01\x4c\x8d\x04\x80", 7},
        PrologueSpec{a.reset_bg_cache, "\x48\x83\xec\x38\x48\x63\xc9", 7},
        PrologueSpec{a.storage_context, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10", 10},
    };
    for (const auto& p : prologues) {
        unsigned char actual[32]{};
        check(read_cap(static_cast<unsigned>(p.rva), actual, p.length), "Prologue RVA outside 1000.bin");
        const bool exact = (std::memcmp(actual, p.bytes, p.length) == 0);
        bool chained_detour = false;
        if (!exact && actual[0] == 0xe9 && p.length > 5 &&
            std::memcmp(actual + 5, p.bytes + 5, p.length - 5) == 0) {
            int32_t rel{};
            std::memcpy(&rel, actual + 1, sizeof(rel));
            const uintptr_t target = peb_base + p.rva + 5 + static_cast<intptr_t>(rel);
            chained_detour = (target < peb_base || target >= peb_base + game_build::pre2023.image_size);
        }
        check(exact || chained_detour, "pre2023_addresses prologue signature mismatch against 1000.bin");
    }

    // Verify prepare_return and schedule_return call instructions inside load_assets.
    unsigned char call_bytes[5]{};
    int32_t call_rel{};
    check(read_cap(static_cast<unsigned>(a.prepare_return - 5), call_bytes, 5) && call_bytes[0] == 0xe8,
        "prepare_return not preceded by E8 call");
    std::memcpy(&call_rel, call_bytes + 1, sizeof(call_rel));
    check(static_cast<uintptr_t>(static_cast<intptr_t>(a.prepare_return) + call_rel) == a.prepare_zones,
        "prepare_return call does not target prepare_zones");

    check(read_cap(static_cast<unsigned>(a.schedule_return - 5), call_bytes, 5) && call_bytes[0] == 0xe8,
        "schedule_return not preceded by E8 call");
    std::memcpy(&call_rel, call_bytes + 1, sizeof(call_rel));
    check(static_cast<uintptr_t>(static_cast<intptr_t>(a.schedule_return) + call_rel) == a.schedule_zones,
        "schedule_return call does not target schedule_zones");

    std::cout << "Verified all 1,219 pre2023 Arxan sites and 31 pre2023_addresses code prologues against ezz-baseline-capture.\n";
}

} // namespace

int main() {
    using namespace game_build;
    check(profiles.size()==3,"Expected 3 supported Steam profiles");
    check(find("9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5")==&legacy,"Prior Steam build was dropped");
    check(find("51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323")==&updated,"Updated Steam build was not recognized");
    check(find("66b95eb4667bd5b3b3d230e7bed1d29ccd261d48ca2699f01216c863be24ff44")==&pre2023,"Pre-March-2023 Steam build was not recognized");
    check(!find("") && !find("21201493") && !find("24784313") && !find("10631950"),"Build number or failed hash bypassed identity check");

    check(legacy.has_steam_capacity_tables && !legacy.pre2023_arxan,"Legacy profile flags corrupted");
    check(updated.has_steam_capacity_tables && !updated.pre2023_arxan,"Updated profile flags corrupted");
    check(!pre2023.has_steam_capacity_tables && pre2023.pre2023_arxan && pre2023.sites.empty(),"Pre-2023 profile flags corrupted");

    for(size_t p_idx=0;p_idx<profiles.size();++p_idx) {
        const auto profile=profiles[p_idx];
        std::string changed=profile->sha256;changed[0]=changed[0]=='0'?'1':'0';
        check(!find(changed),"Unknown executable hash accepted");
        check(matches_image(*profile,profile->checksum,profile->image_size),"Valid mapped image refused");
        check(!matches_image(*profile,profile->checksum^1,profile->image_size),"Wrong checksum accepted");
        check(!matches_image(*profile,profile->checksum,profile->image_size+0x1000),"Wrong mapped image size accepted");
        for(size_t q_idx=0;q_idx<profiles.size();++q_idx)if(p_idx!=q_idx) {
            const auto other_profile=profiles[q_idx];
            check(std::string_view(profile->steam_build)!=other_profile->steam_build,"Duplicate steam_build label");
            check(std::string_view(profile->sha256)!=other_profile->sha256,"Duplicate profile sha256");
            check(!matches_image(*profile,other_profile->checksum,other_profile->image_size),"Profiles accepted mismatched mapped image");
        }
        if(profile->pre2023_arxan)continue;

        check(profile->sites.size()==std::size(compat_sites),"Post-2023 compatibility site count changed");
        const std::span<const CompatSite,std::size(compat_sites)> fixed_sites(profile->sites);
        std::set<unsigned> rvas;
        std::array<size_t,3> kinds{};
        for(const auto& site:fixed_sites) {
            check(site.kind>=1 && site.kind<=3 && site.rva+8<profile->image_size,"Invalid patch site");
            check(rvas.insert(site.rva).second,"Duplicate patch ownership site");
            ++kinds[site.kind-1];
        }
        check(kinds==std::array<size_t,3>{259,259,847},"Incomplete compatibility table");
        // Exercise the production transaction on each full profile: pristine,
        // T7-first, and mixed ownership. Rollback must restore the exact input.
        for(unsigned mode=0;mode<3;++mode) {
            std::map<unsigned,std::array<unsigned char,8>> memory;
            size_t expected_reused{};
            for(size_t i=0;i<fixed_sites.size();++i) {
                const auto& site=fixed_sites[i];
                const bool prepatched=mode==1 || (mode==2 && i%2==0);
                if(prepatched)++expected_reused;
                const auto source=prepatched?native_compat::replacements[site.kind-1]:native_compat::signatures[site.kind-1];
                std::memcpy(memory[site.rva].data(),source,native_compat::length(site.kind));
            }
            const auto before=memory;
            size_t writes{};
            auto read=[&](unsigned rva,void* out,size_t size){
                const auto found=memory.find(rva);if(found==memory.end())return false;
                std::memcpy(out,found->second.data(),size);return true;
            };
            auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){
                const auto found=memory.find(rva);if(found==memory.end())return false;
                std::memcpy(found->second.data(),bytes,size);++writes;return true;
            };
            native_compat::Transaction<std::size(compat_sites)> tx;
            const auto other=profile==&legacy?&updated:&legacy;
            const std::span<const CompatSite,std::size(compat_sites)> other_sites(other->sites);
            check(!tx.apply(other_sites,read,write) && writes==0,"Wrong-build patches wrote to memory");
            check(tx.apply(fixed_sites,read,write),"Valid native profile refused");
            check(tx.reused==expected_reused && tx.applied+tx.reused==1365,"Build-specific patch ownership lost");
            check(writes==tx.applied,"Preexisting T7 bytes were rewritten");
            check(tx.rollback(fixed_sites,read,write) && memory==before,"Rollback damaged another patch owner's bytes");
        }
    }
    check(!matches_image(legacy,updated.checksum,updated.image_size),"Profiles accepted mismatched mapped image");
    check(legacy.addresses.package_require==0x1d1cb20 && updated.addresses.package_require==0x1d1c6c0 && pre2023.addresses.package_require==0x1d28ef0,"Lua require relocation missing");
    check(legacy.addresses.lua_to_string==0x1d3f2f0 && updated.addresses.lua_to_string==0x1d3ec30 && pre2023.addresses.lua_to_string==0x1d4b6c0,"Lua string relocation missing");
    check(updated.addresses.lua_load_buffer==0x1d3f2f0 && updated.addresses.lua_pcall==0x1d41900,"Lua execution relocation missing");
    check(pre2023.addresses.lua_load_buffer==0x1d4bd80 && pre2023.addresses.lua_pcall==0x1d4e390,"Pre-2023 Lua execution relocation missing");
    check(legacy.addresses.load_mod_by_id==0x20ca870 && updated.addresses.load_mod_by_id==0x20ca1b0 && pre2023.addresses.load_mod_by_id==0x20d6930,"Native reload relocation missing");
    check(updated.addresses.load_assets==legacy.addresses.load_assets && updated.addresses.mods_pool==legacy.addresses.mods_pool,"Unchanged engine addresses shifted");
    check(legacy.addresses.bg_cache_types==0x3256720 && updated.addresses.bg_cache_types==0x3256720 && pre2023.addresses.bg_cache_types==0x32d5720,"BG-cache types address mismatch");
    check(legacy.addresses.bg_cache_checksums==0x3ec4df0 && updated.addresses.bg_cache_checksums==0x3ec4df0 && pre2023.addresses.bg_cache_checksums==0x3f43df0,"BG-cache checksums address mismatch");
    check(pre2023.addresses.ugc_get_count==0x20d6360 && pre2023.addresses.ugc_get_by_id==0x20d6120,"Pre-2023 UGC catalog addresses missing");
    check(pre2023.addresses.server_gametype_setting==0x3346900 && pre2023.addresses.client_gametype_setting==0x32e24d0 && pre2023.addresses.gametype_dvar==0x179dfad0,"Pre-2023 gametype setting addresses mismatch");
    check(pre2023.addresses.storage_context==0x2276ab0 && pre2023.addresses.storage_available==0x2276e30 && pre2023.addresses.storage_slots==0x1790d9c0,"Pre-2023 storage addresses mismatch");

    const auto diagnostic=unsupported_message("test-hash");
    check(diagnostic.find("Unsupported BO3 executable. No game patches were applied.")!=std::string::npos &&
          diagnostic.find("Observed SHA-256: test-hash")!=std::string::npos &&
          diagnostic.find("Supported Windows Steam executables:")!=std::string::npos,"Refusal header format changed");
    check(diagnostic.find(legacy.sha256)!=std::string::npos &&
          diagnostic.find(updated.sha256)!=std::string::npos &&
          diagnostic.find(pre2023.sha256)!=std::string::npos,"Supported identities missing from refusal");
    check(diagnostic.find("21201493")!=std::string::npos &&
          diagnostic.find("24784313")!=std::string::npos &&
          diagnostic.find("10631950")!=std::string::npos,"Supported build numbers missing from refusal");
    check(diagnostic.find("Proton")!=std::string::npos &&
          diagnostic.find("7651791086710252932")!=std::string::npos &&
          diagnostic.find("10650222")!=std::string::npos &&
          diagnostic.find("9084453472036406216")!=std::string::npos,"Linux Proton and downpatch depot guidance missing from refusal");
    check(diagnostic.size()<1600,"Unsupported message exceeds SharedDetails 2048-byte headroom");
    const auto empty_diagnostic=unsupported_message("");
    check(empty_diagnostic.find("Observed SHA-256: <unreadable>")!=std::string::npos,"Empty observed hash did not report <unreadable>");

    // Validate pre2023_compat 1,219-site table invariants.
    {
        std::set<uint32_t> pre_rvas;
        size_t intact_n{}, split_n{};
        for (size_t i = 0; i < pre2023_compat::site_count; ++i) {
            const auto& s = pre2023_compat::sites[i];
            check(s.rva + s.length() <= pre2023.image_size, "pre2023 site exceeds image_size");
            check(pre_rvas.insert(s.rva).second, "Duplicate pre2023 site RVA");
            if (i > 0) {
                const auto& prev = pre2023_compat::sites[i - 1];
                check(prev.rva + prev.length() <= s.rva, "Overlapping or unsorted pre2023 sites");
            }
            if (s.kind == pre2023_compat::SiteKind::intact) ++intact_n;
            else if (s.kind == pre2023_compat::SiteKind::split) {
                ++split_n;
                const auto dest = static_cast<intptr_t>(s.rva + 8) + static_cast<intptr_t>(s.rel32);
                check(dest >= 0x1000 && static_cast<uintptr_t>(dest + 4) <= pre2023.image_size,
                    "pre2023 split jump destination outside image");
            }
        }
        check(intact_n == 967 && split_n == 252, "pre2023 intact/split counts mismatch");
    }

    test_pre2023_stock_apply_execute_and_restore();
    test_pre2023_boiii_reused_zero_writes();
    test_pre2023_corruption_and_atomic_rollback();
    test_optional_on_disk_capture_verification();

    std::cout<<"All 3 exact Steam identities, pre2023 Arxan NearCode thunk execution, BOIII reuse, fail-closed rollback, and full T7 ownership tests passed.\n";
}
