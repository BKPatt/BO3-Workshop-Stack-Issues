#pragma once
#include "native_info.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace client_systems {
inline constexpr int native_count = 8, capacity = 32, config_base = 0xcaa;
inline constexpr size_t config_bytes = 1024;

// Keep the original eight configstring indexes. Extra logical systems share
// their info dictionaries, so native replication, late join and map teardown
// own all names. Never interpret config_base + an overflow ID as a real index.
inline std::string key(int id) {
    if (id < 0 || id >= capacity) throw std::runtime_error("Invalid client-system ID");
    return id < native_count ? "n" : "bo3stack_cs_" + std::to_string(id);
}
inline std::string_view find(std::string_view info, std::string_view wanted) {
    size_t cursor = 0;
    while (const auto pair = native_info::next(info, cursor))
        if (pair->key == wanted) return pair->value;
    return {};
}
inline std::string name_info(std::string_view info, int id) {
    const auto name = find(info, key(id));
    return name.empty() ? std::string{} : "\\n\\" + std::string(name);
}

template<class Read, class Write>
int register_overflow(std::string_view name, Read read, Write write) {
    // Match native Info_SetValueForKey's value sanitation before comparing
    // names. Empty/oversized values remain a real registration failure.
    native_info::Builder clean;
    clean.set("n", name);
    const auto normalized = find(clean.value(), "n");
    if (normalized.empty() || clean.value().size() >= config_bytes) return -1;
    std::array<std::string, native_count> fields;
    for (int i = 0; i < native_count; ++i) fields[i] = read(config_base + i);
    // Complete the duplicate search before choosing an empty slot. Names
    // registered in another order or after all slots fill must keep their ID.
    for (int id = 0; id < capacity; ++id)
        if (find(fields[id % native_count], key(id)) == normalized) return id;
    for (int id = native_count; id < capacity; ++id) {
        auto& field = fields[id % native_count];
        const auto slot = key(id);
        if (!find(field, slot).empty() || find(field, "n").empty()) continue;
        std::string replacement = field + "\\" + slot + "\\" + std::string(normalized);
        if (replacement.size() >= config_bytes) continue;
        write(config_base + id % native_count, replacement.c_str());
        return id;
    }
    return -1;
}

struct Runtime {
    void (*server_get)(int, char*, int){};
    void (*server_set)(int, const char*){};
    const char* (*client_get)(int){};
    void (*add_int)(int, int){};
    void (*report)(int, const char*){};

    std::string read(int index) const {
        std::array<char, config_bytes> value{};
        server_get(index, value.data(), static_cast<int>(value.size()));
        if (value.back()) throw std::runtime_error("Unterminated client-system configuration");
        return value.data();
    }
    void finish_registration(int instance, int id, const char* name) const {
        if (instance != 0) throw std::runtime_error("Unexpected client-system registration VM");
        if (id == -1) {
            id = register_overflow(name ? name : "", [this](int index) {return read(index);}, server_set);
            if (report) report(id, name ? name : "");
        }
        add_int(instance, id);
    }
    void server_name(int logical_index, char* out, int bytes) const {
        const auto id = logical_index - config_base;
        if (id < 0 || id >= capacity || !out || bytes < 1)
            throw std::runtime_error("Invalid client-system name request");
        if (id < native_count) {server_get(logical_index, out, bytes); return;}
        const auto value = name_info(read(config_base + id % native_count), id);
        if (value.size() >= static_cast<size_t>(bytes))
            throw std::runtime_error("Client-system name exceeds native buffer");
        std::memcpy(out, value.c_str(), value.size() + 1);
    }
    const char* client_name(int logical_index) const {
        const auto id = logical_index - config_base;
        if (id < 0 || id >= capacity) throw std::runtime_error("Invalid network client-system ID");
        if (id < native_count) return client_get(logical_index);
        const auto* field = client_get(config_base + id % native_count);
        // Native Info_ValueForKey immediately consumes this result. Independent
        // thread storage also prevents the server's registration from retiring it.
        thread_local std::string result;
        result = name_info(field ? field : "", id);
        return result.c_str();
    }
};
}
