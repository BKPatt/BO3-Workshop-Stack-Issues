#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace lua_errors {
enum class Kind { none, string, nonstring, unreadable };
inline constexpr size_t message_capacity = 4096;
struct Capture {
    int result{};
    Kind kind{Kind::none};
    uint32_t object_type{};
    size_t length{};
    bool truncated{};
    std::array<char, message_capacity> message{};
};
struct Object { uint32_t type, padding; uintptr_t value; };
static_assert(sizeof(Object) == 16);

// Diagnostic only: call immediately after the original, profile-guarded
// hksi_lua_pcall returns. On failure it leaves its error object at API top-1.
// The legacy return path (1d420dd..1d42197) restores frame/top and copies that
// object before returning the status unchanged. Do not invoke Lua, tostring,
// callbacks or error handlers here: they can allocate or mutate the VM.
// read(address, destination, size) must perform a bounded, failure-safe read.
template<class Read>
Capture capture(int result, uintptr_t vm, const Read& read) {
    Capture output;
    output.result = result;
    if (!result) return output;
    output.kind = Kind::unreadable;
    if (!vm || vm > std::numeric_limits<uintptr_t>::max() - 0x60) return output;
    uintptr_t top{}, begin{};
    if (!read(vm + 0x48, &top, sizeof(top)) || !read(vm + 0x60, &begin, sizeof(begin)) ||
        !begin || top < begin || top - begin < sizeof(Object) || (top - begin) % sizeof(Object)) return output;
    Object error{};
    if (!read(top - sizeof(Object), &error, sizeof(error))) return output;
    output.object_type = error.type & 15;
    if (output.object_type != 4) { output.kind = Kind::nonstring; return output; }
    if (!error.value || error.value > std::numeric_limits<uintptr_t>::max() - 0x14) return output;
    uint64_t size{};
    if (!read(error.value + 8, &size, sizeof(size))) return output;
    // The two high bits contain string flags, not the string length. This
    // layout is also used by the verified native lua_to_string string branch.
    size &= 0x3fffffffffffffffull;
    const auto count = static_cast<size_t>(std::min<uint64_t>(size, message_capacity - 1));
    if (error.value + 0x14 > std::numeric_limits<uintptr_t>::max() - count) return output;
    if (count && !read(error.value + 0x14, output.message.data(), count)) {
        output.message.fill(0);
        return output;
    }
    // Preserve traceback newlines/tabs. Make embedded NUL visible to printf
    // callers without accessing any bytes beyond the captured string.
    for (size_t i = 0; i < count; ++i) if (!output.message[i]) output.message[i] = '?';
    output.length = count;
    output.truncated = size > count;
    output.kind = Kind::string;
    return output;
}
}
