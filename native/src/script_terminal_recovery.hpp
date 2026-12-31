#pragma once
#include <windows.h>
#include "scrvar_expansion.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Server-thread Scr_TerminalError recovery & zero-allocation pool diagnostics
// (GitHub #55).
//
// Why calling Com_Error(ERR_DROP) directly inside Scr_TerminalError (0x12ed3a0)
// on SV_ServerThread crashes BlackOps3.exe when developer == 0:
//  1. SV_ServerThread (0x21f84c0) catches _longjmp(TLS_Get()->jmp_buf, -1) at
//     0x21f84fc..0x21f8503 without checking com_errorEntered, re-entering
//     SV_Frame(-1) (0x21f85df) with 0 free ScrVars -> immediate second
//     Com_Error -> "[double com_error] -> Sys_Error" hard crash, plus a
//     cross-thread LobbyVM_OnComError race with the Main Thread.
//  2. Scr_TerminalError CANNOT simply return either, because Scr_AllocArray /
//     AllocVariable (0x12d94a0..0x12d9a80) fall straight through with index 0
//     and corrupt scriptVariables[0] (the free-list sentinel head).
//
// Safe cross-thread recovery sequence:
//  1. When Scr_TerminalError fires with developer == 0 on a non-main thread
//     (!Sys_IsMainThread()):
//     - Compute a zero-allocation PoolSummary via summarize_pool(...) for logs.
//     - Atomically record the formatted drop message in DeferredDrop (lock-free
//       3-state CAS 0=idle -> 1=writing -> 2=ready in a fixed 512-byte buffer,
//       leaving zero C++ destructors or heap allocations on the unwound stack).
//     - Unwind SV_ServerThread directly to its top-level _setjmp (0x21f84fc)
//       via native_longjmp(active_tls_jmp_buf(tls_get), -1), which runs BO3's
//       own Sys_LeaveCriticalSections cleanup (0x212ae80).
//  2. In sv_frame_hook(int msec): while DeferredDrop::is_pending() is true,
//     Sleep(1) and return immediately so SV_ServerThread never touches the
//     exhausted ScrVar pool while remaining responsive to SV_Shutdown.
//  3. In com_frame_try_block_hook() on the Main Thread: before running the
//     frame body, DeferredDrop::consume(...) atomically claims the pending
//     message (2 -> 0) and raises Com_Error(ERR_DROP, "%s", msg) safely inside
//     Com_Frame's main-thread _setjmp (0x20ec564).
//  4. In init_variables_hook(0): DeferredDrop::reset() clears any stale state.
namespace script_terminal_recovery {

// Verified C function signatures from unpacked 24784313 and 21201493 disassembly:
//  - SV_Frame (0x21f7790 / 0x21f7e50): `mov ebx, ecx` at +0x19; sole parameter
//    is `int msec` (SV_ServerThread passes -1 at 0x21f85dc), returns void.
//  - Com_Frame_Try_Block (0x20ec680 / 0x20ecd40): called at 0x20ec572 inside
//    Com_Frame with 0 arguments, returns void (tail-jumps to `ret 0`).
//  - Sys_IsMainThread (0x212aff0 / 0x212b6b0): 0 arguments, returns bool (`sete al`).
//  - TLS_Get (0x212ad10 / 0x212b3d0): 0 arguments, returns thread TLS block
//    pointer where offset +0x08 holds the active `jmp_buf*` (`mov rcx, [rax+8]`).
//  - unwind_scoped_cs (0x20e9b60 / 0x20ea220): 0 arguments, returns void;
//    unwinds the calling thread's TLS[0x78] scoped critical-section chain
//    (including SYS_CRITICAL_SERVER 0x2d) before native_longjmp skips stack
//    epilogues, matching Com_Error (0x20ebf17) so the Main Thread never
//    deadlocks on SYS_CRITICAL_SERVER.
//  - native_longjmp (0x2bca230 / 0x2bca8f0): `(void* jmp_buf, int status)`
//    (Com_Error passes status = -1 at 0x20ebf26).
//    IMPORTANT (MSVC x64 /EHsc): Because SV_ServerThread (0x21f84f9) and
//    Com_Frame (0x20ec561) arm _setjmp with a non-null Frame pointer (rdx=rsp),
//    native_longjmp unwinds via RtlUnwindEx(STATUS_LONGJUMP = 0x80000026).
//    Therefore, C++ hook frames on the unwound call stack (sv_frame_hook,
//    terminal_error_hook, com_frame_try_block_hook, and any wrapper invoking
//    NativeLongjmpFn) MUST NOT be marked `noexcept`, or __CxxFrameHandler4 will
//    call std::terminate() (__fastfail 0xC0000409) during RtlUnwindEx!
using SvFrameFn = void(*)(int msec);
using ComFrameTryBlockFn = void(*)();
using SysIsMainThreadFn = bool(*)();
using TlsGetFn = void*(*)();
using UnwindScopedCsFn = void(*)();
using NativeLongjmpFn = void(*)(void* jmp_buf_ptr, int status);

inline constexpr size_t tls_jmp_buf_offset = 0x08;
inline constexpr int longjmp_error_status = -1;

// Identical 15-byte MinHook entry prologues on both 24784313 and 21201493.
inline constexpr char sv_frame_entry[] =
    "\x40\x57\x48\x83\xec\x40\x48\xc7\x44\x24\x20\xfe\xff\xff\xff";
inline constexpr size_t sv_frame_entry_size = sizeof(sv_frame_entry) - 1;
inline constexpr std::array<unsigned char, 15> sv_frame_entry_bytes{{
    0x40, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7, 0x44, 0x24, 0x20, 0xfe, 0xff, 0xff, 0xff
}};

inline constexpr char com_frame_try_block_entry[] =
    "\x40\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec";
inline constexpr size_t com_frame_try_block_entry_size = sizeof(com_frame_try_block_entry) - 1;
inline constexpr std::array<unsigned char, 15> com_frame_try_block_entry_bytes{{
    0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8b, 0xec
}};

// Identical 30-byte instruction-aligned entry sequence for native_longjmp on
// both 24784313 (0x2bca230) and 21201493 (0x2bca8f0).
inline constexpr std::array<unsigned char, 30> native_longjmp_entry_bytes{{
    0x48, 0x81, 0xec, 0x38, 0x05, 0x00, 0x00, // sub rsp, 0x538
    0x48, 0x85, 0xd2,                         // test rdx, rdx
    0x75, 0x03,                               // jne +3
    0x48, 0xff, 0xc2,                         // inc rdx
    0x4d, 0x33, 0xd2,                         // xor r10, r10
    0x4c, 0x39, 0x11,                         // cmp qword ptr [rcx], r10
    0x0f, 0x85, 0x88, 0x00, 0x00, 0x00,       // jne +0x88
    0x48, 0x8b, 0xc2                          // mov rax, rdx
}};

static_assert(sv_frame_entry_size == 15 && com_frame_try_block_entry_size == 15);

struct BuildProfile {
    const char* steam_build;
    bool legacy;
    uint32_t sv_frame_rva;
    uint32_t com_frame_try_block_rva;
    uint32_t sys_is_main_thread_rva;
    uint32_t tls_get_rva;
    uint32_t unwind_scoped_cs_rva;
    uint32_t native_longjmp_rva;
    std::array<unsigned char, 69> sys_is_main_thread_bytes;
    std::array<unsigned char, 29> tls_get_bytes;
    std::array<unsigned char, 45> unwind_scoped_cs_bytes;
};

// Modern Steam executable (24784313).
inline constexpr BuildProfile profile_24784313{
    "24784313",
    false,
    0x21f7790u,
    0x20ec680u,
    0x212aff0u,
    0x212ad10u,
    0x20e9b60u,
    0x2bca230u,
    {{
        0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x0d, 0xe4, 0xa8, 0x6f, 0x18,
        0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00, 0xba, 0x88, 0x00,
        0x00, 0x00, 0x48, 0x8b, 0x1c, 0xc8, 0x48, 0x03, 0xda, 0x48, 0x83, 0x3b,
        0x00, 0x75, 0x0b, 0xff, 0x15, 0x47, 0xed, 0x93, 0x18, 0x8b, 0xc0, 0x48,
        0x89, 0x03, 0x48, 0x8b, 0x0d, 0x37, 0x46, 0x41, 0x15, 0x48, 0x39, 0x0b,
        0x0f, 0x94, 0xc0, 0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3
    }},
    {{
        0x8b, 0x0d, 0xca, 0xab, 0x6f, 0x18, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58,
        0x00, 0x00, 0x00, 0xba, 0x90, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x04, 0xc8,
        0x48, 0x8b, 0x04, 0x02, 0xc3
    }},
    {{
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x0d,
        0x70, 0xbd, 0x73, 0x18, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00,
        0x00, 0xbf, 0x78, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x1c, 0xc8, 0x48, 0x83,
        0x3c, 0x1f, 0x00, 0x0f, 0x84, 0x97, 0x00, 0x00, 0x00
    }}
};

// Legacy Steam executable (21201493).
inline constexpr BuildProfile profile_21201493{
    "21201493",
    true,
    0x21f7e50u,
    0x20ecd40u,
    0x212b6b0u,
    0x212b3d0u,
    0x20ea220u,
    0x2bca8f0u,
    {{
        0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x0d, 0x24, 0xa2, 0x6f, 0x18,
        0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00, 0xba, 0x88, 0x00,
        0x00, 0x00, 0x48, 0x8b, 0x1c, 0xc8, 0x48, 0x03, 0xda, 0x48, 0x83, 0x3b,
        0x00, 0x75, 0x0b, 0xff, 0x15, 0x9f, 0xe6, 0x93, 0x18, 0x8b, 0xc0, 0x48,
        0x89, 0x03, 0x48, 0x8b, 0x0d, 0x77, 0x3f, 0x41, 0x15, 0x48, 0x39, 0x0b,
        0x0f, 0x94, 0xc0, 0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3
    }},
    {{
        0x8b, 0x0d, 0x0a, 0xa5, 0x6f, 0x18, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58,
        0x00, 0x00, 0x00, 0xba, 0x90, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x04, 0xc8,
        0x48, 0x8b, 0x04, 0x02, 0xc3
    }},
    {{
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x0d,
        0xb0, 0xb6, 0x73, 0x18, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x58, 0x00, 0x00,
        0x00, 0xbf, 0x78, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x1c, 0xc8, 0x48, 0x83,
        0x3c, 0x1f, 0x00, 0x0f, 0x84, 0x97, 0x00, 0x00, 0x00
    }}
};

inline constexpr const BuildProfile& profile_for(bool legacy) noexcept {
    return legacy ? profile_21201493 : profile_24784313;
}

// Verifies the three direct call targets (Sys_IsMainThread, TLS_Get,
// native_longjmp) against `read_rva(uint32_t rva, void* out, size_t size)`.
template<class ReadRva>
bool verify_call_targets(bool legacy, ReadRva&& read_rva, uint32_t* out_failed_rva = nullptr) {
    const auto& p = profile_for(legacy);
    std::array<unsigned char, 69> scratch{};
    if (!read_rva(p.sys_is_main_thread_rva, scratch.data(), p.sys_is_main_thread_bytes.size()) ||
        std::memcmp(scratch.data(), p.sys_is_main_thread_bytes.data(),
                    p.sys_is_main_thread_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.sys_is_main_thread_rva;
        return false;
    }
    if (!read_rva(p.tls_get_rva, scratch.data(), p.tls_get_bytes.size()) ||
        std::memcmp(scratch.data(), p.tls_get_bytes.data(), p.tls_get_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.tls_get_rva;
        return false;
    }
    if (!read_rva(p.unwind_scoped_cs_rva, scratch.data(), p.unwind_scoped_cs_bytes.size()) ||
        std::memcmp(scratch.data(), p.unwind_scoped_cs_bytes.data(),
                    p.unwind_scoped_cs_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.unwind_scoped_cs_rva;
        return false;
    }
    if (!read_rva(p.native_longjmp_rva, scratch.data(), native_longjmp_entry_bytes.size()) ||
        std::memcmp(scratch.data(), native_longjmp_entry_bytes.data(),
                    native_longjmp_entry_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.native_longjmp_rva;
        return false;
    }
    if (out_failed_rva) *out_failed_rva = 0;
    return true;
}

// Verifies the 15-byte MinHook entry prologues for SV_Frame and Com_Frame_Try_Block.
template<class ReadRva>
bool verify_hook_entries(bool legacy, ReadRva&& read_rva, uint32_t* out_failed_rva = nullptr) {
    const auto& p = profile_for(legacy);
    std::array<unsigned char, 15> scratch{};
    if (!read_rva(p.sv_frame_rva, scratch.data(), sv_frame_entry_bytes.size()) ||
        std::memcmp(scratch.data(), sv_frame_entry_bytes.data(), sv_frame_entry_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.sv_frame_rva;
        return false;
    }
    if (!read_rva(p.com_frame_try_block_rva, scratch.data(), com_frame_try_block_entry_bytes.size()) ||
        std::memcmp(scratch.data(), com_frame_try_block_entry_bytes.data(),
                    com_frame_try_block_entry_bytes.size()) != 0) {
        if (out_failed_rva) *out_failed_rva = p.com_frame_try_block_rva;
        return false;
    }
    if (out_failed_rva) *out_failed_rva = 0;
    return true;
}

// Verifies both MinHook entry prologues and all three direct call targets.
template<class ReadRva>
bool verify_profile(bool legacy, ReadRva&& read_rva, uint32_t* out_failed_rva = nullptr) {
    return verify_hook_entries(legacy, read_rva, out_failed_rva) &&
           verify_call_targets(legacy, read_rva, out_failed_rva);
}

// Reads the active error jmp_buf* from a BO3 TLS block (`*(void**)((char*)tls + 0x08)`).
inline void* extract_tls_jmp_buf(const void* tls_block) noexcept {
    if (!tls_block) return nullptr;
    void* jb = nullptr;
    std::memcpy(&jb, static_cast<const unsigned char*>(tls_block) + tls_jmp_buf_offset, sizeof(jb));
    return jb;
}

inline void* active_tls_jmp_buf(TlsGetFn tls_get) noexcept {
    if (!tls_get) return nullptr;
    return extract_tls_jmp_buf(tls_get());
}

// Lock-free, signal/longjmp-safe cross-thread drop coordinator.
// Holds zero heap allocations and requires no std::mutex, so a frame calling
// record() followed immediately by native_longjmp() leaks zero locks or memory.
class DeferredDrop {
public:
    static constexpr size_t message_capacity = 512;

    enum State : uint32_t {
        idle = 0,
        writing = 1,
        ready = 2,
        consuming = 3, // transient claim during consume() copy before storing idle (0)
    };

    DeferredDrop() = default;
    DeferredDrop(const DeferredDrop&) = delete;
    DeferredDrop& operator=(const DeferredDrop&) = delete;

    // Atomically records the first deferred server-thread drop message
    // ("Script terminal error (instance %d): %s"). Subsequent errors while a
    // drop is already writing/ready are counted and ignored.
    bool record(int instance, const char* raw_message) noexcept {
        uint32_t expected = idle;
        if (!state_.compare_exchange_strong(expected, writing,
                                            std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
            suppressed_count_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        const char* safe_msg = raw_message ? raw_message : "<null>";
        std::snprintf(message_.data(), message_.size(),
                      "Script terminal error (instance %d): %s",
                      instance, safe_msg);
        message_.back() = '\0';
        state_.store(ready, std::memory_order_release);
        return true;
    }

    // Checked by sv_frame_hook: returns true when a drop is ready (state == 2)
    // (or mid-copy on the Main Thread), instructing SV_ServerThread to Sleep(1)
    // and return instead of entering SV_Frame.
    bool is_pending() const noexcept {
        const uint32_t s = state_.load(std::memory_order_acquire);
        return s == ready || s == consuming;
    }

    // Atomically consumes a ready drop message on the Main Thread inside
    // com_frame_try_block_hook, transitioning 2 -> 0 after copying into `out`.
    bool consume(char* out, size_t out_size) noexcept {
        if (!out || out_size == 0) return false;
        uint32_t expected = ready;
        if (!state_.compare_exchange_strong(expected, consuming,
                                            std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
            return false;
        }
        const size_t len = strnlen(message_.data(), message_.size() - 1);
        const size_t copy_len = (len < out_size - 1) ? len : (out_size - 1);
        std::memcpy(out, message_.data(), copy_len);
        out[copy_len] = '\0';
        message_[0] = '\0';
        suppressed_count_.store(0u, std::memory_order_relaxed);
        state_.store(idle, std::memory_order_release);
        return true;
    }

    // Clean-slate safety reset invoked on Scr_InitVariables(0).
    void reset() noexcept {
        for (;;) {
            uint32_t s = state_.load(std::memory_order_acquire);
            if (s == writing || s == consuming) {
                SwitchToThread();
                continue;
            }
            if (state_.compare_exchange_weak(s, writing,
                                             std::memory_order_acq_rel,
                                             std::memory_order_acquire)) {
                message_[0] = '\0';
                suppressed_count_.store(0u, std::memory_order_relaxed);
                state_.store(idle, std::memory_order_release);
                return;
            }
        }
    }

    uint32_t state() const noexcept {
        return state_.load(std::memory_order_acquire);
    }

    uint32_t suppressed_count() const noexcept {
        return suppressed_count_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<uint32_t> state_{idle};
    std::atomic<uint32_t> suppressed_count_{0};
    std::array<char, message_capacity> message_{};
};

struct ParentChildCount {
    uint32_t parent_id{};
    uint32_t parent_type{};
    uint32_t child_count{};
};

struct PoolSummary {
    uint32_t slot_limit{};
    uint32_t free_slots{};          // type == 0x1b (slots 1 .. slot_limit - 1)
    uint32_t active_slots{};        // slots 1 .. slot_limit - 1 with type != 0x1b
    uint32_t threads{};             // 0x11 <= type && type <= 0x14
    uint32_t objects{};             // type == 0x16
    uint32_t dead_entities{};       // type == 0x17
    uint32_t entities{};            // type == 0x18
    uint32_t arrays{};              // type == 0x19
    uint32_t strings_and_vectors{}; // type == 0x02 || type == 0x03 || type == 0x04
    uint32_t primitives_and_ptrs{}; // other active types (0x00, 0x01, 0x05..0x10, 0x15, 0x1a, ...)
    size_t top_parent_count{};
    std::array<ParentChildCount, 5> top_parents{};
};

inline constexpr const char* var_type_name(uint32_t type) noexcept {
    switch (type) {
        case 0x00: return "undefined";
        case 0x01: return "pointer";
        case 0x02: return "string";
        case 0x03: return "istring";
        case 0x04: return "vector";
        case 0x05: return "hash";
        case 0x06: return "float";
        case 0x07: return "int";
        case 0x11: return "thread";
        case 0x12: return "notify_thread";
        case 0x13: return "time_thread";
        case 0x14: return "child_thread";
        case 0x15: return "dead_thread";
        case 0x16: return "object";
        case 0x17: return "dead_entity";
        case 0x18: return "entity";
        case 0x19: return "array";
        case 0x1a: return "dead_object";
        case 0x1b: return "free";
        default:   return "other";
    }
}

namespace detail {

inline constexpr bool better_parent(const ParentChildCount& a, const ParentChildCount& b) noexcept {
    if (a.child_count != b.child_count) return a.child_count > b.child_count;
    return a.parent_id < b.parent_id;
}

inline void upsert_top_parent(std::array<ParentChildCount, 5>& top, size_t& count,
                              uint32_t parent_id, uint32_t parent_type,
                              uint32_t child_count) noexcept {
    if (parent_id == 0 || child_count == 0) return;
    const ParentChildCount candidate{parent_id, parent_type, child_count};

    // Update in place if parent_id is already present.
    for (size_t i = 0; i < count; ++i) {
        if (top[i].parent_id == parent_id) {
            if (child_count > top[i].child_count) top[i] = candidate;
            for (size_t j = i; j > 0 && better_parent(top[j], top[j - 1]); --j) {
                std::swap(top[j], top[j - 1]);
            }
            return;
        }
    }

    if (count < top.size()) {
        top[count++] = candidate;
        for (size_t j = count - 1; j > 0 && better_parent(top[j], top[j - 1]); --j) {
            std::swap(top[j], top[j - 1]);
        }
        return;
    }

    if (!better_parent(candidate, top.back())) return;
    top.back() = candidate;
    for (size_t j = top.size() - 1; j > 0 && better_parent(top[j], top[j - 1]); --j) {
        std::swap(top[j], top[j - 1]);
    }
}

// Walks a container's (type in 0x11..0x1a) direct child list starting at
// `firstChild = uint32_t(pool[container_id].value)` via `next_sibling` (+0x30)
// using Floyd's tortoise-and-hare cycle detector (0 bytes of scratch memory,
// safe on corrupt cyclic memory, and uncapped for multi-hundred-thousand arrays).
inline uint32_t count_container_children(const scrvar_expansion::ScrVar* pool,
                                         uint32_t slot_limit,
                                         uint32_t container_id) noexcept {
    const auto valid_child = [&](uint32_t idx) noexcept -> bool {
        return idx != 0 && idx < slot_limit &&
               pool[idx].type != scrvar_expansion::var_free &&
               pool[idx].parent_id == container_id;
    };

    const uint32_t first = static_cast<uint32_t>(pool[container_id].value);
    if (!valid_child(first)) return 0;

    uint32_t slow = first;
    uint32_t fast = first;
    uint32_t count = 0;
    while (slow != 0 && count < slot_limit) {
        if (!valid_child(slow)) break;
        ++count;
        slow = pool[slow].next_sibling;

        if (fast != 0 && valid_child(fast)) {
            const uint32_t next1 = pool[fast].next_sibling;
            if (next1 != 0 && valid_child(next1)) {
                fast = pool[next1].next_sibling;
                if (slow != 0 && slow == fast) {
                    // Corrupt cycle detected in next_sibling chain; use Floyd
                    // phase 2 (mu prefix + lambda cycle length) for exact unique count.
                    uint32_t p1 = first;
                    uint32_t p2 = slow;
                    uint32_t mu = 0;
                    while (p1 != p2 && mu < slot_limit) {
                        p1 = pool[p1].next_sibling;
                        p2 = pool[p2].next_sibling;
                        ++mu;
                    }
                    uint32_t lambda = 1;
                    for (uint32_t cur = pool[p1].next_sibling;
                         cur != p1 && lambda < slot_limit;
                         cur = pool[cur].next_sibling) {
                        ++lambda;
                    }
                    return mu + lambda;
                }
            } else {
                fast = 0;
            }
        } else {
            fast = 0;
        }
    }
    return count;
}

} // namespace detail

// Fast read-only O(N) diagnostic summary of a ScrVar pool using fixed stack
// arrays only (zero heap allocations, ~1.5 KiB stack total -> safe before
// native_longjmp on SV_ServerThread).
inline PoolSummary summarize_pool(const scrvar_expansion::ScrVar* pool,
                                  uint32_t slot_limit) noexcept {
    PoolSummary summary{};
    if (!pool || slot_limit == 0) return summary;
    summary.slot_limit = slot_limit;

    // 32-slot Misra-Gries heavy-hitter sketch on the stack (256 bytes) to
    // capture top parent_id values even if some children are unlinked from
    // firstChild..next_sibling (e.g. VM thread/notify sentinels or synthetic tests).
    struct MgSlot {
        uint32_t key{};
        uint32_t est{};
    };
    std::array<MgSlot, 32> mg{};

    uint64_t total_parented_children = 0;
    uint64_t total_linked_children = 0;

    for (uint32_t i = 1; i < slot_limit; ++i) {
        const auto& v = pool[i];
        const uint32_t type = v.type;
        if (type == scrvar_expansion::var_free) {
            ++summary.free_slots;
            continue;
        }

        ++summary.active_slots;
        if (type >= 0x11u && type <= 0x14u) {
            ++summary.threads;
        } else if (type == 0x16u) {
            ++summary.objects;
        } else if (type == 0x17u) {
            ++summary.dead_entities;
        } else if (type == 0x18u) {
            ++summary.entities;
        } else if (type == 0x19u) {
            ++summary.arrays;
        } else if (type == 0x02u || type == 0x03u || type == 0x04u) {
            ++summary.strings_and_vectors;
        } else {
            ++summary.primitives_and_ptrs;
        }

        // Direct container inspection (`0x11 <= type && type <= 0x1a`: threads,
        // objects, dead_entities, entities, arrays, dead_objects).
        if (type >= 0x11u && type <= 0x1au) {
            uint32_t children = detail::count_container_children(pool, slot_limit, i);
            total_linked_children += children;
            if (children == 0 && type == 0x19u && v.free > 0 && v.free < slot_limit) {
                // Metadata-only arraySize fallback when no sibling chain is present.
                children = v.free;
            }
            if (children > 0) {
                detail::upsert_top_parent(summary.top_parents, summary.top_parent_count,
                                          i, type, children);
            }
        }

        const uint32_t pid = v.parent_id;
        if (pid != 0 && pid < slot_limit) {
            ++total_parented_children;
            bool placed = false;
            size_t empty_idx = mg.size();
            for (size_t k = 0; k < mg.size(); ++k) {
                if (mg[k].est > 0 && mg[k].key == pid) {
                    ++mg[k].est;
                    placed = true;
                    break;
                }
                if (mg[k].est == 0 && empty_idx == mg.size()) {
                    empty_idx = k;
                }
            }
            if (!placed) {
                if (empty_idx < mg.size()) {
                    mg[empty_idx] = {pid, 1u};
                } else {
                    for (auto& slot : mg) --slot.est;
                }
            }
        }
    }

    // If any active slots had unlinked `parent_id` references (so direct
    // `parent_id` count differs from `firstChild..next_sibling` chain counts),
    // perform one exact O(1)-lookup recount over our top container + Misra-Gries
    // candidates using a fixed 128-entry open-addressed table on the stack (1 KiB).
    if (total_parented_children != total_linked_children && total_parented_children > 0) {
        struct CandEntry {
            uint32_t key{};
            uint32_t count{};
        };
        std::array<CandEntry, 128> table{};
        auto insert_candidate = [&](uint32_t pid) noexcept {
            if (pid == 0 || pid >= slot_limit) return;
            uint32_t idx = (pid * 0x9e3779b1u) >> 25;
            for (size_t step = 0; step < table.size(); ++step) {
                auto& e = table[(idx + step) & (table.size() - 1)];
                if (e.key == pid) return;
                if (e.key == 0) {
                    e.key = pid;
                    e.count = 0;
                    return;
                }
            }
        };

        for (size_t k = 0; k < summary.top_parent_count; ++k) {
            insert_candidate(summary.top_parents[k].parent_id);
        }
        for (const auto& slot : mg) {
            if (slot.est > 0) insert_candidate(slot.key);
        }

        for (uint32_t i = 1; i < slot_limit; ++i) {
            if (pool[i].type == scrvar_expansion::var_free) continue;
            const uint32_t pid = pool[i].parent_id;
            if (pid == 0 || pid >= slot_limit) continue;
            uint32_t idx = (pid * 0x9e3779b1u) >> 25;
            for (size_t step = 0; step < table.size(); ++step) {
                auto& e = table[(idx + step) & (table.size() - 1)];
                if (e.key == 0) break;
                if (e.key == pid) {
                    ++e.count;
                    break;
                }
            }
        }

        for (const auto& e : table) {
            if (e.key != 0 && e.count > 0) {
                detail::upsert_top_parent(summary.top_parents, summary.top_parent_count,
                                          e.key, pool[e.key].type, e.count);
            }
        }
    }

    return summary;
}

// Formats a PoolSummary into a caller-supplied stack buffer with zero heap allocations.
inline size_t format_pool_summary(const PoolSummary& s, char* out, size_t out_size) noexcept {
    if (!out || out_size == 0) return 0;
    int written = std::snprintf(
        out, out_size,
        "limit=%u active=%u free=%u arrays=%u objects=%u entities=%u dead_entities=%u "
        "threads=%u str_vec=%u prim_ptr=%u top_parents=[",
        s.slot_limit, s.active_slots, s.free_slots, s.arrays, s.objects,
        s.entities, s.dead_entities, s.threads, s.strings_and_vectors,
        s.primitives_and_ptrs);
    if (written < 0) {
        out[0] = '\0';
        return 0;
    }
    size_t pos = (static_cast<size_t>(written) < out_size) ? static_cast<size_t>(written) : (out_size - 1);
    for (size_t i = 0; i < s.top_parent_count && pos + 1 < out_size; ++i) {
        const auto& p = s.top_parents[i];
        const int n = std::snprintf(
            out + pos, out_size - pos,
            "%s%u(%s):%u",
            (i == 0) ? "" : ", ",
            p.parent_id, var_type_name(p.parent_type), p.child_count);
        if (n <= 0) break;
        pos = (pos + static_cast<size_t>(n) < out_size) ? (pos + static_cast<size_t>(n)) : (out_size - 1);
    }
    if (pos + 1 < out_size) {
        out[pos++] = ']';
        out[pos] = '\0';
    } else {
        out[out_size - 1] = '\0';
    }
    return pos;
}

} // namespace script_terminal_recovery
