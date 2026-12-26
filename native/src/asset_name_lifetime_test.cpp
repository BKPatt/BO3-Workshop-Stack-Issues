#include "asset_name_lifetime.hpp"
#include "asset_name_storage.hpp"
#include "stash_marks.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Image {
    unsigned char* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x20000000, MEM_RESERVE, PAGE_READWRITE));
    ~Image() { if (memory) VirtualFree(memory, 0, MEM_RELEASE); }
    uintptr_t base() const { return reinterpret_cast<uintptr_t>(memory); }
    void write(uint32_t at, const void* source, size_t bytes) {
        check(VirtualAlloc(memory + at, bytes, MEM_COMMIT, PAGE_EXECUTE_READWRITE) != nullptr, "Commit fixture");
        memcpy(memory + at, source, bytes);
        FlushInstructionCache(GetCurrentProcess(), memory + at, bytes);
    }
};
const char* seen_name{};
const void* seen_entry{};
unsigned intern_calls{}, shutdown_calls{}, collect_calls{};
const char retained[] = "owned-name";
const char* intern(const char* name, const void* entry) {
    seen_name = name; seen_entry = entry; ++intern_calls;
    return retained;
}
unsigned native_intern(const char* name, unsigned user, int type) {
    check(user == 4 && type == 8, "Original DB string contract");
    seen_name = name; return 321;
}
const char* native_convert(unsigned id) { check(id == 321, "Original conversion ID"); return retained; }
void shutdown(unsigned user) { check(user == 8, "Original shutdown user"); ++shutdown_calls; }
void collect() { check(shutdown_calls == collect_calls + 1, "Collection preceded native shutdown"); ++collect_calls; }
void jump(Image& image, uint32_t at, uintptr_t target) {
    native_bridge::Bytes out; out.absolute(0, target); out.add({0xff,0xe0});
    image.write(at, out.data(), out.size());
}
void storage_tests() {
    asset_name_storage::Store store;
    std::vector<const char*> names;
    for (size_t i = 0; i < 70000; ++i) {
        const auto text = "fallback_asset_" + std::to_string(i);
        const auto pointer = store.intern(text);
        check(pointer && pointer == store.intern(text), "Name interning or duplicate stability");
        names.push_back(pointer);
    }
    check(std::string_view(names.front()) == "fallback_asset_0", "Rehash moved a published pointer");
    size_t released{}, remaining{};
    check(!store.collect([&](auto mark) { mark(names.front()); return false; }, released, remaining), "Partial sweep accepted");
    check(remaining == 70000 && !released, "Partial sweep freed live names");
    check(store.collect([&](auto mark) { mark(names.front()); mark(names.back()); return true; }, released, remaining), "Complete sweep failed");
    check(released == 69998 && remaining == 2 && store.intern("fallback_asset_0") == names.front(), "Complete sweep lost shared/live names");
    check(store.collect([](auto) { return true; }, released, remaining) && released == 2 && !remaining, "Empty DB retained names");
    asset_name_storage::Store bounded(2, 12);
    check(bounded.intern("first") && bounded.intern("other"), "Bounded names");
    check(!bounded.intern("third") && bounded.intern("first"), "Capacity fallback or duplicate failed");
}
}

int main() {
    using namespace asset_name_lifetime;
    try {
        storage_tests();
        size_t guard_cases = 0;
        for (bool legacy : {false, true}) {
            Image image; check(image.memory, "Reserve image fixture");
            State state;
            const auto& profile = asset_entry_profile::profiles[legacy ? 1 : 0];
            for (const auto& range : profile.ranges) image.write(range.rva, profile.bytes.data() + range.offset, range.size);
            const unsigned char get_dispatch[]{0x48,0x63,0x01,0x48,0x8d,0x15,0x56,0xf9,0xeb,0x01,0x48,0x83,0xc1,0x08,0x48,0xff,0x24,0xc2};
            const unsigned char set_dispatch[]{0x48,0x63,0x01,0x4c,0x8d,0x05,0x36,0xef,0xeb,0x01,0x48,0x83,0xc1,0x08,0x49,0xff,0x24,0xc0};
            image.write(0x13e9dc0,get_dispatch,sizeof(get_dispatch)); image.write(0x13e9e00,set_dispatch,sizeof(set_dispatch));
            auto read = [&](uint32_t at, void* data, size_t bytes) { memcpy(data, image.memory + at, bytes); return true; };
            auto write = [&](uint32_t at, const unsigned char* data, size_t bytes) { image.write(at, data, bytes); return true; };
            check(state.prepare(image.base(), legacy, reinterpret_cast<uintptr_t>(&intern), reinterpret_cast<uintptr_t>(&collect)), "Prepare coordinated bridges");
            // The collector also carries the stash-mark edit; the two must stay disjoint.
            for (const auto& edit : state.edits)
                check(edit.rva + edit.size <= stash_marks::edit_rva || edit.rva >= stash_marks::edit_rva + 13, "Overlaps the stash-mark edit");
            check(state.supported(read), "Exact native profile rejected");
            for (const auto& range : profile.ranges) if (range.rva == 0x141fd70 || range.rva == 0x1421590)
                for (uint32_t i = 0; i < range.size; ++i) {
                    image.memory[range.rva+i] ^= 1;
                    check(!state.supported(read), "Changed full-function guard accepted");
                    image.memory[range.rva+i] ^= 1; ++guard_cases;
                }
            for (size_t fail_at = 0; fail_at < state.edits.size(); ++fail_at) {
                size_t writes = 0;
                auto fail = [&](uint32_t at, const unsigned char* data, size_t bytes) {
                    if (writes++ == fail_at) return false;
                    return write(at, data, bytes);
                };
                check(!state.transaction.apply(state.edits, read, fail) && state.transaction.rollback_ok, "Partial activation did not roll back");
                check(state.supported(read), "Rollback changed native bytes");
            }
            // Execute the original captured call pairs and both patched pairs.
            // External SL entry points are fixtures; real displaced native
            // instructions and production bridges run on the CPU.
            jump(image, 0x12d7b40, reinterpret_cast<uintptr_t>(&native_intern));
            jump(image, 0x12d7180, reinterpret_cast<uintptr_t>(&native_convert));
            jump(image, 0x12d7f30, reinterpret_cast<uintptr_t>(&shutdown));
            native_bridge::Code harness; check(harness.prepare(image.base()), "Prepare harness");
            std::array<uintptr_t, 2> callers{};
            for (size_t i = 0; i < 2; ++i) {
                const auto site = state.edits[i].rva;
                const unsigned char ret = 0xc3; image.write(site + 15, &ret, 1);
                native_bridge::Bytes out;
                out.add({0x55,0x53,0x41,0x56,0x48,0x83,0xec,0x28,
                    0x48,0x8b,0xe9,0x48,0x8b,0xda,0x4c,0x8b,0xf2,
                    0xba,4,0,0,0,0x41,0xb8,8,0,0,0});
                // CALL through R11 preserves RAX as the GC site's name input.
                out.add({0x48,0x8b,0xc1,0x49,0xbb}); out.number(image.base()+site);
                out.add({0x41,0xff,0xd3,0x48,0x83,0xc4,0x28,0x41,0x5e,0x5b,0x5d,0xc3});
                callers[i] = harness.function(out);
            }
            native_bridge::Bytes end;
            end.add({0x48,0x83,0xec,0x20});
            end.absolute(0,image.base()+0x1421869);
            end.add({0xff,0xd0,0x48,0x83,0xc4,0x20,0xc3});
            const auto finish=harness.function(end);
            check(harness.seal(), "Seal harness");
            const char input[] = "input-asset-name";
            const auto entry = reinterpret_cast<void*>(0x12345000);
            using Call = const char*(*)(const char*, const void*);
            for (auto caller : callers) check(reinterpret_cast<Call>(caller)(input, entry) == retained && seen_name == input, "Original call pair changed");
            check(state.transaction.apply(state.edits, read, write), "Activate name bridges");
            for (auto caller : callers) {
                check(reinterpret_cast<Call>(caller)(input, entry) == retained && seen_name == input && seen_entry == entry, "Patched call ABI changed");
            }
            const unsigned char ret = 0xc3; image.write(0x142186e, &ret, 1);
            reinterpret_cast<void(*)(unsigned)>(finish)(8);
            for (const auto& edit : state.edits) {
                int32_t delta{}; memcpy(&delta, edit.replacement.data()+1, 4);
                DWORD64 base{};
                check(RtlLookupFunctionEntry(image.base()+edit.rva+5+delta, &base, nullptr) != nullptr, "Missing bridge unwind information");
            }
            check(state.transaction.restore(state.edits, read, write), "Restore owned edits");

            // Full database root walk: collisions, stashes, promoted headers,
            // unknown accessors, incomplete allocation accounting and cycles.
            std::array<uintptr_t, type_count> accessors{};
            accessors.fill(image.base()+0x1000);
            const unsigned char getter[]{0x48,0x8b,0x01,0x48,0x8b,0x00,0xc3,0xcc,0xcc,0xcc,0xcc};
            image.write(0x1000, getter, sizeof(getter));
            image.write(getters_rva, accessors.data(), sizeof(accessors));
            accessors.fill(image.base()+0x1020);
            const unsigned char setter[]{0x48,0x8b,0x01,0x48,0x89,0x10,0xc3,0xcc,0xcc,0xcc,0xcc};
            image.write(0x1020,setter,sizeof(setter));
            image.write(setters_rva,accessors.data(),sizeof(accessors));
            auto absolute_read = [&](uintptr_t at, void* out, size_t bytes) {
                SIZE_T got{}; return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(at), out, bytes, &got) && got == bytes;
            };
            check(state.accessors.capture(image.base(), absolute_read), "Capture name accessors");
            std::vector<uint32_t> buckets(bucket_count); buckets[0]=1;
            image.write(buckets_rva, buckets.data(), buckets.size()*4);
            const char* headers[]{input, retained, input};
            Entry entries[4]{};
            entries[1].header=reinterpret_cast<uintptr_t>(&headers[0]); entries[1].next=2; entries[1].stash=3;
            entries[2].header=reinterpret_cast<uintptr_t>(&headers[1]);
            entries[3].header=reinterpret_cast<uintptr_t>(&headers[2]);
            const auto address=[&](uint32_t index){return index && index<4?reinterpret_cast<uintptr_t>(&entries[index]):0;};
            std::vector<const char*> roots;
            auto mark=[&](const char* name){roots.push_back(name);};
            check(enumerate(image.base(),3,state.accessors,address,absolute_read,mark) && roots.size()==3, "Active/stash enumeration");
            check(!enumerate(image.base(),4,state.accessors,address,absolute_read,mark), "Unlinked allocation accepted");
            entries[3].stash=1;
            check(!enumerate(image.base(),3,state.accessors,address,absolute_read,mark), "Cycle accepted");
            entries[3].stash=0;
            std::swap(entries[1].header,entries[2].header); roots.clear();
            check(enumerate(image.base(),3,state.accessors,address,absolute_read,mark) && roots[0]==retained, "Header promotion lost roots");
            image.memory[0x1000]^=1;
            check(!enumerate(image.base(),3,state.accessors,address,absolute_read,mark), "Changed name accessor accepted");
        }
        check(intern_calls == 4 && shutdown_calls == 2 && collect_calls == 2, "Native callback counts");
        std::cout << "PASS asset name lifetime: 70000 names, complete/failed sweeps, both Steam native call pairs, " << guard_cases << " guard mutations and coordinated rollback\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
