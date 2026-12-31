#include "xpak_slots.hpp"
#include "xpak_candidate_profile.hpp"
#include "model_mesh_mesh_profile.hpp"
#include "image_capacity_profile.hpp"
#include "weapon_expansion_sites.hpp"
#include "capacity_guard_read.hpp"

#include <iostream>
#include <random>
#include <stdexcept>

struct Registers {
    uint64_t rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t flags, frame_c8, bridge;
};
static_assert(offsetof(Registers, flags) == 0x80 && offsetof(Registers, bridge) == 0x90);
extern "C" void xpak_slots_thunk(Registers*);

void check(bool value, const char* message) {
    if(!value)throw std::runtime_error(message);
}

using xpak_slots::Kind;
constexpr uint64_t carry = 1, zero = 0x40;

uintptr_t bridge_of(const xpak_slots::State& state, uint32_t rva) {
    for(const auto& edit : state.edits)if(edit.rva == rva) {
        check(edit.replacement[0] == 0xe8, "Widened site calls its bridge");
        int32_t displacement{};memcpy(&displacement, edit.replacement.data() + 1, 4);
        return state.image + rva + 5 + intptr_t(displacement);
    }
    throw std::runtime_error("Missing bridge edit");
}

void run(bool legacy) {
    constexpr size_t reserve = 0x1a000000;
    const auto image = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, reserve, MEM_RESERVE, PAGE_READWRITE));
    check(image != 0, "Reserve modeled image");
    const auto commit = [&](uintptr_t rva, size_t size, DWORD protection = PAGE_READWRITE) {
        check(VirtualAlloc(reinterpret_cast<void*>(image + rva), size, MEM_COMMIT, protection) != nullptr, "Commit modeled pages");
    };
    for(const auto& site : xpak_slots::sites) {
        const auto rva = xpak_slots::rva_of(site, legacy);
        commit(rva, site.size);
        const auto bytes = xpak_slots::original_of(site, legacy);
        memcpy(reinterpret_cast<void*>(image + rva), bytes.data(), site.size);
    }
    // The getter the reader bridge jumps to: return the slot it was given.
    const uintptr_t getter_rva = legacy ? 0x25d5e00 : 0x25d5740;
    commit(getter_rva, 16, PAGE_EXECUTE_READWRITE);
    const unsigned char getter_code[]{0x89, 0xc8, 0xc3};  // mov eax,ecx; ret
    memcpy(reinterpret_cast<void*>(image + getter_rva), getter_code, sizeof(getter_code));
    commit(xpak_slots::table_rva, xpak_slots::original_slots * xpak_slots::row_size);
    commit(xpak_slots::depth_rva, 4);
    auto* native = reinterpret_cast<unsigned char*>(image + xpak_slots::table_rva);
    for(unsigned i = 0; i < xpak_slots::original_slots; ++i) {
        snprintf(reinterpret_cast<char*>(native + i * xpak_slots::row_size), 0x40, "pak%u", i);
        const int32_t refcount = i < 38 ? 1 : 0;
        memcpy(native + i * xpak_slots::row_size + 0x74, &refcount, 4);
    }

    auto read = [&](uintptr_t rva, void* out, size_t size) {
        memcpy(out, reinterpret_cast<void*>(image + rva), size);
        return true;
    };
    auto write = [&](uintptr_t rva, const unsigned char* bytes, size_t size) {
        memcpy(reinterpret_cast<void*>(image + rva), bytes, size);
        return true;
    };

    xpak_slots::State state;
    check(state.prepare(image, legacy), "Prepare XPAK slot manifest");
    check(state.getter() == image + getter_rva, "Reader bridge targets the native getter");
    check(state.supported(read), "Original module supports the expansion");
    for(const auto rva : {0x25d5e0au, 0x1cfe2e6u}) {
        const auto at = rva >= xpak_slots::module_begin && !legacy ? rva - xpak_slots::module_shift : rva;
        *reinterpret_cast<unsigned char*>(image + at) ^= 1;
        check(!state.supported(read) && state.failed_rva == at, "A changed context instruction refuses");
        *reinterpret_cast<unsigned char*>(image + at) ^= 1;
    }
    *reinterpret_cast<uint32_t*>(image + xpak_slots::depth_rva) = 1;
    check(!state.apply(read, write) && !state.transaction.applied, "A running reindex defers the switch");
    *reinterpret_cast<uint32_t*>(image + xpak_slots::depth_rva) = 0;
    check(state.apply(read, write), "Apply the XPAK slot expansion");
    check(!memcmp(state.table, native, xpak_slots::original_slots * xpak_slots::row_size), "Live rows keep their slots");
    check(state.high_rows_free(), "New rows start free");

    // Every table LEA resolves to the owned rows at its field.
    for(const auto& site : xpak_slots::sites)if(site.kind == Kind::table) {
        const auto rva = xpak_slots::rva_of(site, legacy);
        int32_t displacement{};memcpy(&displacement, reinterpret_cast<void*>(image + rva + 3), 4);
        check(image + rva + 7 + displacement == reinterpret_cast<uintptr_t>(state.table) + site.table_offset,
            "Table reference resolves to owned storage");
    }
    for(const auto& site : xpak_slots::sites)if(site.kind == Kind::bytes && !xpak_slots::check_only(site))
        check(!memcmp(reinterpret_cast<void*>(image + xpak_slots::rva_of(site, legacy)), site.replacement.data(), site.size),
            "Every loop bound covers 128 slots");

    std::mt19937_64 random(legacy ? 7 : 11);
    const auto location = [&](unsigned slot) {
        uint64_t value = random() & ~((uint64_t{1} << 50) | 0x3f);
        value |= slot & 0x3f;
        if(slot & 0x40)value |= uint64_t{1} << 50;
        return value;
    };
    const auto& at = [&](Kind kind) { return xpak_slots::rva_of(xpak_slots::State::site_of(kind), legacy); };
    alignas(16) unsigned char item[0x40]{};
    for(int round = 0; round < 512; ++round) {
        const unsigned slot = static_cast<unsigned>(random() % xpak_slots::slots);
        const unsigned other = static_cast<unsigned>(random() % xpak_slots::slots);
        Registers base_regs{};
        for(auto* value : {&base_regs.rax, &base_regs.rcx, &base_regs.rdx, &base_regs.rbx, &base_regs.rbp, &base_regs.rsi,
                           &base_regs.rdi, &base_regs.r8, &base_regs.r9, &base_regs.r10, &base_regs.r12, &base_regs.r13,
                           &base_regs.r14, &base_regs.r15})*value = random();
        // Registers a bridge may change; every other one must keep its input.
        const auto same_except = [](const Registers& input, const Registers& after, std::initializer_list<uint64_t Registers::*> changed) {
            for(auto member : {&Registers::rax, &Registers::rcx, &Registers::rdx, &Registers::rbx, &Registers::rbp, &Registers::rsi,
                               &Registers::rdi, &Registers::r8, &Registers::r9, &Registers::r10, &Registers::r12, &Registers::r13,
                               &Registers::r14, &Registers::r15}) {
                if(std::find(changed.begin(), changed.end(), member) != changed.end())continue;
                if(after.*member != input.*member)return false;
            }
            return true;
        };
        const auto run_bridge = [&](Registers regs, Kind kind) {
            regs.bridge = bridge_of(state, at(kind));
            xpak_slots_thunk(&regs);
            return regs;
        };
        {
            // Encode: the reindex's slot counter (qword at [rsp+0xc8]) into
            // bits 0-5 and 50; every other bit kept.
            const uint64_t before = random();
            memcpy(item + 0x18, &before, 8);
            auto input = base_regs;input.rsi = reinterpret_cast<uint64_t>(item);input.frame_c8 = slot;
            const auto regs = run_bridge(input, Kind::encode);
            uint64_t after{};memcpy(&after, item + 0x18, 8);
            const auto expected = (before & ~((uint64_t{1} << 50) | 0x3f)) | (slot & 0x3f) | (uint64_t(slot & 0x40) << 44);
            check(after == expected && xpak_slots::slot(after) == slot, "Encode stores the full slot");
            check(same_except(input, regs, {&Registers::rax, &Registers::rcx, &Registers::rdx}), "Encode clobbers only dead registers");
        }
        {
            auto input = base_regs;input.r8 = location(slot) | 0x80;input.r12 = other;
            const auto regs = run_bridge(input, Kind::link_test);
            check(regs.rax == slot && ((regs.flags & zero) != 0) == (slot == other) &&
                ((regs.flags & carry) != 0) == (other < slot), "Link test compares full slots");
            check(same_except(input, regs, {&Registers::rax}), "Link test changes only EAX");
        }
        {
            auto input = base_regs;input.rdx = location(slot);input.rcx = location(other);
            const auto regs = run_bridge(input, Kind::comparator);
            check(regs.rdx == slot && regs.rcx == other, "Comparator orders by full slot");
            check(same_except(input, regs, {&Registers::rcx, &Registers::rdx}), "Comparator keeps RAX/RDI");
        }
        for(const auto kind : {Kind::invalidate_rdx, Kind::invalidate_rax}) {
            auto input = base_regs;
            (kind == Kind::invalidate_rdx ? input.rdx : input.rax) = location(slot) | 0x80;
            input.rdi = other;
            const auto regs = run_bridge(input, kind);
            check(regs.rcx == slot && ((regs.flags & zero) != 0) == (slot == other), "Invalidation matches full slots");
            check(same_except(input, regs, {&Registers::rcx}), "Invalidation changes only RCX");
        }
        {
            const auto value = location(slot) | 0x80;
            memcpy(item + 0x18, &value, 8);
            auto input = base_regs;input.r13 = reinterpret_cast<uint64_t>(item);
            const auto regs = run_bridge(input, Kind::reader);
            check(uint32_t(regs.rax) == slot && uint32_t(regs.rcx) == slot, "Stream reader opens the full slot's file");
            check(same_except(input, regs, {&Registers::rax, &Registers::rcx}), "Reader bridge changes only RCX (and the getter's RAX)");
        }
    }
    // The encode site keeps the RCX reload right after its call.
    {
        const auto rva = at(Kind::encode);
        const unsigned char reload[]{0x48, 0xb9, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};
        check(!memcmp(reinterpret_cast<void*>(image + rva + 5), reload, sizeof(reload)), "Encode site reloads RCX");
    }
    check(state.transaction.restore(state.edits, read, write), "Rollback restores the module");
    for(const auto& site : xpak_slots::sites) {
        const auto bytes = xpak_slots::original_of(site, legacy);
        check(!memcmp(reinterpret_cast<void*>(image + xpak_slots::rva_of(site, legacy)), bytes.data(), site.size), "Original bytes restored");
    }
    native_compat::PausedThreads missing;
    check(!state.quiescent(missing), "Activation fails closed without a paused-thread proof");

    // No other capacity component edits a byte this one does.
    struct Range {uint32_t start, end;};
    std::vector<Range> others;
    for(const auto& site : xpak_candidate_profile::sites)others.push_back({legacy ? site.old_rva : site.rva, (legacy ? site.old_rva : site.rva) + site.size});
    for(const auto& edit : model_mesh_mesh_profile::edits)others.push_back({legacy ? edit.old_rva : edit.rva, (legacy ? edit.old_rva : edit.rva) + edit.size});
    for(const auto& site : image_capacity::profile::conversions)others.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size});
    for(const auto& site : weapon_expansion::fixed_sites)others.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size});
    for(const auto& site : weapon_expansion::relocation_sites)others.push_back({legacy ? site.legacy : site.current, (legacy ? site.legacy : site.current) + site.size});
    for(const auto& edit : state.edits)
        for(const auto& other : others)
            check(!(edit.rva < other.end && other.start < edit.rva + edit.size), "XPAK slot edits share no byte with other components");
    VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE);
}

void run_wine_below_image() {
    struct WineOs {
        struct Region {uintptr_t begin, end; DWORD state;};
        std::vector<Region> regions;
        bool query(uintptr_t address, MEMORY_BASIC_INFORMATION& info) const noexcept {
            for(const auto& r : regions)if(address >= r.begin && address < r.end) {
                const auto page = address & ~uintptr_t{0xfff};
                info = {};info.BaseAddress = reinterpret_cast<void*>(page);
                info.RegionSize = r.end - page;info.State = r.state;return true;
            }
            return false;
        }
        bool available(uintptr_t at, size_t bytes) const noexcept {
            const auto end = at + ((bytes + 0xfff) & ~size_t{0xfff});
            for(const auto& r : regions)if(at >= r.begin && end <= r.end && r.state == MEM_FREE)return true;
            return false;
        }
        void* fixed(uintptr_t at, size_t bytes, DWORD) const noexcept {
            return (at % near_memory::granularity) == 0 && available(at, bytes) ? reinterpret_cast<void*>(at) : nullptr;
        }
        void* bounded(uintptr_t lowest, uintptr_t highest_end, size_t bytes, DWORD) const noexcept {
            const auto span = (bytes + 0xfff) & ~size_t{0xfff};
            for(auto at = lowest; at + span - 1 <= highest_end; at += near_memory::granularity)
                if(available(at, bytes))return reinterpret_cast<void*>(at);
            return nullptr;
        }
        void release(void*) const noexcept {}
    };
    constexpr uintptr_t wine_base = 0x140000000ull;
    WineOs os;
    os.regions = {
        {0x00010000ull, 0x100000000ull, MEM_COMMIT},
        {0x100000000ull, wine_base, MEM_FREE},
        {wine_base, wine_base + 0x80000000ull, MEM_COMMIT},
    };
    for(const bool legacy : {false, true}) {
        const auto* table = xpak_slots::allocate_table_with(os, wine_base, legacy);
        const auto owned = reinterpret_cast<uintptr_t>(table);
        check(table != nullptr && owned >= 0x100000000ull && owned + xpak_slots::slots * xpak_slots::row_size <= wine_base,
            "Wine below-image XPAK slot table placement failed");
        for(const auto& site : xpak_slots::sites)if(site.kind == Kind::table) {
            const auto rva = xpak_slots::rva_of(site, legacy);
            unsigned char disp_bytes[4]{};
            xpak_slots::relative(disp_bytes, owned + site.table_offset, wine_base + rva + 7);
            int32_t disp{};memcpy(&disp, disp_bytes, 4);
            check(disp < 0 && static_cast<int64_t>(wine_base + rva + 7) + disp == static_cast<int64_t>(owned + site.table_offset),
                "Wine below-image XPAK table RIP displacement failed");
        }
    }
}

int main() {
    try {
        run(true);
        run(false);
        run_wine_below_image();
        std::cout << "XPAK slots grow to 128 on both Steam profiles; every slot reader and writer uses the full slot.\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
