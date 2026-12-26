#include "lua_bindings.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

// HKS layouts as read by lua_bindings: a table keeps its node mask at +0x18
// and its node array at +0x20; a string keeps its text at +0x14.
struct FakeTable {
    explicit FakeTable(size_t slots) : header(0x28), nodes(slots) {
        const auto mask = static_cast<uint32_t>(slots - 1);
        const auto array = reinterpret_cast<uintptr_t>(nodes.data());
        memcpy(header.data() + 0x18, &mask, sizeof mask);
        memcpy(header.data() + 0x20, &array, sizeof array);
    }
    void set(size_t slot, uintptr_t key, uint64_t value) {
        nodes[slot].key = {4, 0, key};
        nodes[slot].value = {3, 0, value};
    }
    uintptr_t address() const { return reinterpret_cast<uintptr_t>(header.data()); }
    std::vector<char> header;
    std::vector<lua_bindings::Node> nodes;
};

// A string keeps its length at +8 (with flag bits) and its text at +0x14.
std::vector<char> lua_string(const std::string& text) {
    std::vector<char> bytes(0x14 + text.size() + 1, '\0');
    const uint64_t length = text.size() | 0x8000000000000000ull;
    memcpy(bytes.data() + 8, &length, sizeof length);
    memcpy(bytes.data() + 0x14, text.data(), text.size());
    return bytes;
}

int main() {
    try {
        constexpr size_t slots = 4096;
        FakeTable table(slots);
        std::vector<std::vector<char>> keys;
        for (size_t i = 0; i < slots; i += 2) keys.push_back(lua_string("ui/module_" + std::to_string(i)));
        for (size_t i = 0; i < keys.size(); ++i) table.set(i * 2, reinterpret_cast<uintptr_t>(keys[i].data()), i + 1);
        check((lua_bindings::lookup(table.address(), "ui/module_0").value) == 1, "First key not found");
        check((lua_bindings::lookup(table.address(), "ui/module_4094").value) == keys.size(), "Last key not found");
        check((lua_bindings::lookup(table.address(), "ui/module_missing").type & 15) == 0, "Missing key found");
        check((lua_bindings::lookup(0, "ui/module_0").type & 15) == 0, "Null table read");

        // Unreadable memory fails a read instead of faulting.
        auto* page = static_cast<char*>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        check(page != nullptr, "Test pages unavailable");
        DWORD old{};
        check(VirtualProtect(page + 0x1000, 0x1000, PAGE_NOACCESS, &old), "Guard page unavailable");
        const auto blocked = reinterpret_cast<uintptr_t>(page + 0x1000);
        FakeTable unreadable(4);
        memcpy(unreadable.header.data() + 0x20, &blocked, sizeof blocked);
        check((lua_bindings::lookup(unreadable.address(), "ui/module_0").type & 15) == 0, "Unreadable node array accepted");
        check((lua_bindings::lookup(blocked, "ui/module_0").type & 15) == 0, "Unreadable table accepted");
        check(!lua_bindings::guarded_read, "Fault logger left suppressed after a caught fault");
        // A short key ending a readable page is found without reading past
        // its text; a key pointing at unreadable memory is skipped.
        const auto edge_key = lua_string("edge");
        char* edge_string = page + 0x1000 - edge_key.size();
        memcpy(edge_string, edge_key.data(), edge_key.size());
        FakeTable edge(4);
        edge.set(0, blocked, 5);
        edge.set(1, reinterpret_cast<uintptr_t>(edge_string), 7);
        edge.set(2, reinterpret_cast<uintptr_t>(keys[1].data()), 9);
        check(lua_bindings::lookup(edge.address(), "edge").value == 7, "Key ending a readable page not found");
        check(lua_bindings::lookup(edge.address(), "ui/module_2").value == 9, "Key after an unreadable one not found");
        check((lua_bindings::lookup(edge.address(), "edg").type & 15) == 0, "Key prefix matched");
        check((lua_bindings::lookup(edge.address(), std::string(96, 'x').c_str()).type & 15) == 0, "Overlong name accepted");
        VirtualFree(page, 0, MEM_RELEASE);

        // One system call per slot made a frontend require cost milliseconds.
        const auto start = std::chrono::steady_clock::now();
        uint64_t found = 0;
        for (int i = 0; i < 2000; ++i) found += lua_bindings::lookup(table.address(), "ui/module_4094").value;
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        check(found == 2000 * keys.size(), "Repeated lookups disagreed");
        check(elapsed < 2.0, "Table lookups are still slow");
        std::cout << "Lua table lookup: keys, misses, unreadable memory and 2000 scans of 4096 slots (" << elapsed << " s) passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
