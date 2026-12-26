#include "client_system_expansion.hpp"
#include <iostream>
#include <numeric>
#include <random>

namespace {
using namespace client_systems;
void check(bool value, const char* why) {if (!value) throw std::runtime_error(why);}
std::array<std::string, native_count> configs;
std::string argument, sent;
int result{}, state_id{}, recipient{}, errors{};
bool setting{};
client_system_expansion::State* active{};
void get(int index, char* out, int size) {
    check(index >= config_base && index < config_base + native_count, "Escaped the eight native configstrings");
    strcpy_s(out, static_cast<size_t>(size), configs[index - config_base].c_str());
}
const char* client_get(int index) {
    check(index >= config_base && index < config_base + native_count, "Client read neighboring network data");
    return configs[index - config_base].c_str();
}
void set(int index, const char* text) {
    check(index >= config_base && index < config_base + native_count, "Server overwrote neighboring network data");
    configs[index - config_base] = text;
}
void add_int(int instance, int id) {check(instance == 0, "Wrong VM"); result = id;}
void finish(int instance, int id, const char* name) {active->runtime.finish_registration(instance, id, name);}
void server_name(int index, char* out, int size) {active->runtime.server_name(index, out, size);}
const char* client_name(int index) {return active->runtime.client_name(index);}
const char* get_string(int instance, int index) {check(instance == 0, "Wrong argument VM"); setting = index == 1; return argument.c_str();}
int get_int(int instance, int index) {check(instance == 0 && index == 0, "Wrong state argument"); return state_id;}
const char* info_value(const char* info, const char*) {
    static std::string value; value = find(info, "n"); return value.c_str();
}
void info_set(char* info, const char*, const char* value) {
    native_info::Builder builder;
    size_t cursor = 0;
    while (const auto pair = native_info::next(info, cursor)) builder.set(pair->key, pair->value);
    builder.set(setting ? "s" : "n", value);
    check(builder.value().size() < config_bytes, "Native info overflow");
    strcpy_s(info, config_bytes, builder.value().c_str());
}
void copy(char* out, int size, const char* text) {strncpy_s(out, static_cast<size_t>(size), text, _TRUNCATE);}
const char* format(const char*, int command, int id, const char* info) {
    static std::string text;
    if (command != '0') return "native error";
    text = "0 " + std::to_string(id) + " " + info; return text.c_str();
}
void send(int client, int reliable, const char* text) {check(reliable == 1, "Lost reliable delivery"); recipient = client; sent = text;}
void error(int instance, const char*, bool terminal) {check(instance == 0 && terminal, "Lost native error behavior"); ++errors;}
void cookie(uintptr_t) {}

struct Image {
    unsigned char* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x1e000000, MEM_RESERVE, PAGE_READWRITE));
    ~Image() {if (memory) VirtualFree(memory, 0, MEM_RELEASE);}
    uintptr_t base() const {return reinterpret_cast<uintptr_t>(memory);}
    void write(uint32_t at, const void* bytes, size_t size) {
        check(VirtualAlloc(memory + at, size, MEM_COMMIT, PAGE_EXECUTE_READWRITE) != nullptr, "Fixture commit");
        memcpy(memory + at, bytes, size); FlushInstructionCache(GetCurrentProcess(), memory + at, size);
    }
    void stub(uint32_t at, uintptr_t callback) {
        native_bridge::Bytes code; code.absolute(0, callback); code.add({0xff, 0xe0}); write(at, code.data(), code.size());
    }
};

void run_profile(bool old) {
    Image image; client_system_expansion::State state; active = &state;
    check(image.memory && state.prepare(image.base(), old, {reinterpret_cast<uintptr_t>(&finish),
        reinterpret_cast<uintptr_t>(&server_name), reinterpret_cast<uintptr_t>(&client_name)}), "Prepare profile");
    const auto& profile = client_system_profile::profiles[old ? 1 : 0];
    for (const auto& range : profile.ranges) image.write(range.rva, profile.bytes.data() + range.offset, range.size);
    auto read = [&](uint32_t at, void* out, size_t size) {memcpy(out, image.memory + at, size); return true;};
    auto write = [&](uint32_t at, const unsigned char* data, size_t size) {image.write(at, data, size); return true;};
    check(state.capture(read), "Exact profile capture");
    for (const auto& range : profile.ranges) {
        image.memory[range.rva + range.size - 1] ^= 1;
        check(!state.capture(read), "Changed consumer/reset body accepted");
        image.memory[range.rva + range.size - 1] ^= 1;
    }
    check(state.capture(read), "Restored capture");
    for (size_t fail = 0; fail < state.edits.size(); ++fail) {
        size_t writes = 0;
        auto fail_write = [&](uint32_t at, const unsigned char* data, size_t size) {
            image.write(at, data, size); return writes++ != fail;
        };
        check(!state.transaction.apply(state.edits, read, fail_write) && state.transaction.rollback_ok, "Partial application rollback");
        check(state.capture(read), "Rollback did not restore all consumers");
    }
    check(state.transaction.apply(state.edits, read, write), "Apply all consumers");
    state.runtime.server_get = get; state.runtime.server_set = set;
    state.runtime.client_get = client_get; state.runtime.add_int = add_int;
    const auto shift = old ? 0x6c0u : 0u;
    image.stub(0x12ebac0, reinterpret_cast<uintptr_t>(&get_string));
    image.stub(0x12eb810, reinterpret_cast<uintptr_t>(&get_int));
    image.stub(0x21f4930 + shift, reinterpret_cast<uintptr_t>(&get));
    image.stub(0x21f5870 + shift, reinterpret_cast<uintptr_t>(&set));
    image.stub(0x227b6e0 + shift, reinterpret_cast<uintptr_t>(&info_value));
    image.stub(0x227b340 + shift, reinterpret_cast<uintptr_t>(&info_set));
    image.stub(0x227c460 + shift, reinterpret_cast<uintptr_t>(&strcmp));
    image.stub(0x227c340 + shift, reinterpret_cast<uintptr_t>(&copy));
    image.stub(0x227caa0 + shift, reinterpret_cast<uintptr_t>(&format));
    image.stub(0x21f2a50 + shift, reinterpret_cast<uintptr_t>(&send));
    image.stub(0x12ea450, reinterpret_cast<uintptr_t>(&error));
    image.stub(0x2bc33e0 + shift, reinterpret_cast<uintptr_t>(&cookie));
    uint64_t zero = 0; image.write(0x35eea10, &zero, 8);
    // Both prologues access this fixed cookie cell; the body remains captured.
    const auto register_fn = reinterpret_cast<void(*)()>(image.base() + 0x1a79830);
    const auto global_fn = reinterpret_cast<void(*)()>(image.base() + 0x1a79900);
    // Exercise the captured player sender after the independently guarded native
    // entity resolver. Supply its original frame/nonvolatile register layout.
    native_bridge::Code harness; check(harness.prepare(image.base()), "Player harness");
    native_bridge::Bytes entry;
    entry.add({0x4c,0x8b,0xdc,0x55,0x49,0x8d,0xab,0xb8,0xf8,0xff,0xff,0x48,0x81,0xec,0x40,0x08,0x00,0x00,
        0x49,0x89,0x5b,0x08,0x49,0x89,0x7b,0x18,0x48,0x8b,0xf9});
    entry.absolute(0, image.base() + 0x16df7b0); entry.add({0xff,0xe0});
    const auto player_fn = reinterpret_cast<void(*)(const void*)>(harness.function(entry));
    check(harness.seal(), "Seal player harness");
    std::array<unsigned char, 0x260> entity{}; entity[0x1e8] = 3;
    std::array<int, capacity> order; std::iota(order.begin(), order.end(), 0);
    std::mt19937 random(431);
    for (int cycle = 0; cycle < 3; ++cycle) {
        configs = {}; // Native map reset/late-join snapshot, no extension state.
        std::shuffle(order.begin(), order.end(), random);
        std::array<int, capacity> ids{};
        for (int n : order) {
            argument = "system_" + std::to_string(n); register_fn();
            check(result >= 0 && result < capacity, "Registration failed before 32"); ids[n] = result;
        }
        auto sorted = ids; std::sort(sorted.begin(), sorted.end());
        for (int i = 0; i < capacity; ++i) check(sorted[i] == i, "Duplicate logical ID");
        for (int n : order) {
            argument = "system_" + std::to_string(n); register_fn();
            check(result == ids[n], "Full registry changed duplicate ID");
            const auto client = state.runtime.client_name(config_base + ids[n]);
            check(find(client, "n") == argument, "Remote/late-join name mapping differs");
            state_id = ids[n]; argument = "hello 123"; sent.clear(); global_fn();
            check(sent == "0 " + std::to_string(state_id) + " \\s\\hello!123" && recipient == -1, "Global state wire changed");
            sent.clear(); player_fn(entity.data());
            check(sent == "0 " + std::to_string(state_id) + " \\s\\hello!123" && recipient == 3, "Player state wire changed");
        }
        argument = "one_too_many"; register_fn(); check(result == -1, "Exhaustion returned a live ID");
        for (int id : {-1, capacity}) {
            state_id = id; const auto before = errors; global_fn(); player_fn(entity.data());
            check(errors == before + 2, "Native invalid-ID errors were suppressed");
        }
    }
    configs = {}; state_id = 9; const auto before = errors; global_fn(); player_fn(entity.data());
    check(errors == before + 2, "Reset retained old overflow names");
    // Refuse an oversized name without truncating a native dictionary. A full
    // bucket can spill to another logical slot while preserving every old name.
    configs.fill("\\n\\native");
    configs[0].append("\\other\\" + std::string(950, 'x'));
    const auto saved = configs[0];
    argument = std::string(80, 'a'); register_fn(); check(result == 9 && configs[0] == saved, "Full bucket overwritten");
    argument = std::string(1024, 'b'); register_fn(); check(result == -1, "Oversized name truncated");
    check(state.transaction.restore(state.edits, read, write), "Owned rollback");
    // A foreign edit at an owned site must never be clobbered during rollback.
    check(state.transaction.apply(state.edits, read, write), "Reapply consumers");
    const auto& site = state.edits[0]; image.memory[site.rva] ^= 1;
    check(!state.transaction.restore(state.edits, read, write), "Foreign mutation was overwritten");
}
}
int main() {
    try {run_profile(false); run_profile(true); std::cout << "Both Steam profiles: 32 systems, reset, wire, setters, guards and rollback passed\n"; return 0;}
    catch (const std::exception& e) {std::cerr << e.what() << '\n'; return 1;}
}
