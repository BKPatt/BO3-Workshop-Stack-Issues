#include "script_terminal_recovery.hpp"
#include <array>
#include <atomic>
#include <csetjmp>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct FakeImage {
    std::map<uint32_t, std::vector<unsigned char>> rows;

    static FakeImage from_profile(bool legacy) {
        using namespace script_terminal_recovery;
        const auto& p = profile_for(legacy);
        FakeImage img;
        img.rows[p.sv_frame_rva] = {
            sv_frame_entry_bytes.begin(), sv_frame_entry_bytes.end()
        };
        img.rows[p.com_frame_try_block_rva] = {
            com_frame_try_block_entry_bytes.begin(), com_frame_try_block_entry_bytes.end()
        };
        img.rows[p.sys_is_main_thread_rva] = {
            p.sys_is_main_thread_bytes.begin(), p.sys_is_main_thread_bytes.end()
        };
        img.rows[p.tls_get_rva] = {
            p.tls_get_bytes.begin(), p.tls_get_bytes.end()
        };
        img.rows[p.unwind_scoped_cs_rva] = {
            p.unwind_scoped_cs_bytes.begin(), p.unwind_scoped_cs_bytes.end()
        };
        img.rows[p.native_longjmp_rva] = {
            native_longjmp_entry_bytes.begin(), native_longjmp_entry_bytes.end()
        };
        return img;
    }

    bool read_rva(uint32_t rva, void* out, size_t size) const {
        auto it = rows.upper_bound(rva);
        if (it == rows.begin()) return false;
        --it;
        const uint64_t off = uint64_t{rva} - it->first;
        if (off + size > it->second.size()) return false;
        std::memcpy(out, it->second.data() + off, size);
        return true;
    }
};

size_t test_dual_build_profiles() {
    using namespace script_terminal_recovery;
    size_t byte_mutations = 0;

    for (bool legacy : {false, true}) {
        const auto& p = profile_for(legacy);
        FakeImage img = FakeImage::from_profile(legacy);
        auto read = [&](uint32_t rva, void* out, size_t size) {
            return img.read_rva(rva, out, size);
        };

        uint32_t failed = 0xdeadbeefu;
        check(verify_hook_entries(legacy, read, &failed) && failed == 0,
              "Baseline hook entries rejected");
        check(verify_call_targets(legacy, read, &failed) && failed == 0,
              "Baseline call targets rejected");
        check(verify_profile(legacy, read, &failed) && failed == 0,
              "Baseline profile rejected");

        // Cross-build rejection: verifying against the opposite build's image must fail.
        FakeImage other_img = FakeImage::from_profile(!legacy);
        auto other_read = [&](uint32_t rva, void* out, size_t size) {
            return other_img.read_rva(rva, out, size);
        };
        check(!verify_profile(legacy, other_read, &failed) && failed == p.sv_frame_rva,
              "Opposite build profile was not rejected at SV_Frame RVA");

        // Even if the opposite build's Sys_IsMainThread / TLS_Get bytes are copied to
        // THIS build's RVAs, RIP-relative displacement differences must reject them!
        {
            const auto& other_p = profile_for(!legacy);
            FakeImage mixed = img;
            mixed.rows[p.sys_is_main_thread_rva] = {
                other_p.sys_is_main_thread_bytes.begin(), other_p.sys_is_main_thread_bytes.end()
            };
            check(!verify_call_targets(legacy, [&](uint32_t r, void* o, size_t s) {
                return mixed.read_rva(r, o, s);
            }, &failed) && failed == p.sys_is_main_thread_rva,
                  "Cross-build Sys_IsMainThread bytes were not rejected");

            mixed = img;
            mixed.rows[p.tls_get_rva] = {
                other_p.tls_get_bytes.begin(), other_p.tls_get_bytes.end()
            };
            check(!verify_call_targets(legacy, [&](uint32_t r, void* o, size_t s) {
                return mixed.read_rva(r, o, s);
            }, &failed) && failed == p.tls_get_rva,
                  "Cross-build TLS_Get bytes were not rejected");

            mixed = img;
            mixed.rows[p.unwind_scoped_cs_rva] = {
                other_p.unwind_scoped_cs_bytes.begin(), other_p.unwind_scoped_cs_bytes.end()
            };
            check(!verify_call_targets(legacy, [&](uint32_t r, void* o, size_t s) {
                return mixed.read_rva(r, o, s);
            }, &failed) && failed == p.unwind_scoped_cs_rva,
                  "Cross-build unwind_scoped_cs bytes were not rejected");
        }

        // Every single byte of all 5 verified sequences must refuse when mutated.
        for (auto& [rva, bytes] : img.rows) {
            for (size_t i = 0; i < bytes.size(); ++i) {
                bytes[i] ^= 0x80u;
                uint32_t bad_rva = 0;
                check(!verify_profile(legacy, read, &bad_rva) && bad_rva == rva,
                      "Mutated byte in recovery profile was not caught");
                bytes[i] ^= 0x80u;
                ++byte_mutations;
            }
        }
    }
    return byte_mutations;
}

size_t verify_disk_text_dumps() {
    using namespace script_terminal_recovery;
    struct DumpSpec {
        std::filesystem::path path;
        bool legacy;
    };
    const auto research_dir = std::filesystem::path(__FILE__).parent_path() / "../../../BO3/research";
    const std::array<DumpSpec, 2> specs{{
        {research_dir / "game-update/runtime/0-text.bin", false},
        {research_dir / "runtime/text.bin", true},
    }};

    size_t verified = 0;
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

        auto read_dump_rva = [&](uint32_t rva, void* out, size_t size) -> bool {
            if (rva < 0x1000u) return false;
            const size_t offset = static_cast<size_t>(rva - 0x1000u);
            if (offset + size > text.size()) return false;
            std::memcpy(out, text.data() + offset, size);
            return true;
        };

        uint32_t failed_rva = 0;
        check(verify_profile(spec.legacy, read_dump_rva, &failed_rva),
              "script_terminal_recovery profile mismatch against on-disk unpacked .text dump");
        ++verified;
    }
    return verified;
}

void test_deferred_drop_state_machine_and_concurrency() {
    using namespace script_terminal_recovery;

    DeferredDrop drop;
    std::array<char, DeferredDrop::message_capacity> buf{};

    check(!drop.is_pending() && drop.state() == DeferredDrop::idle, "Initial state not idle");
    check(!drop.consume(buf.data(), buf.size()), "Idle DeferredDrop consumed message");

    // First record wins; subsequent records while pending are suppressed.
    check(drop.record(0, "exceeded maximum number of script variables"),
          "First DeferredDrop::record failed");
    check(drop.is_pending() && drop.state() == DeferredDrop::ready,
          "DeferredDrop not ready after record");
    check(!drop.record(0, "secondary cascading failure"),
          "Second DeferredDrop::record succeeded while ready");
    check(!drop.record(1, "tertiary failure"),
          "Third DeferredDrop::record succeeded while ready");
    check(drop.suppressed_count() == 2u, "Unexpected suppressed_count");

    // Null/zero output buffer does not lose the pending drop.
    check(!drop.consume(nullptr, 64) && !drop.consume(buf.data(), 0) && drop.is_pending(),
          "Invalid consume buffer dropped pending message");

    check(drop.consume(buf.data(), buf.size()), "DeferredDrop::consume failed");
    check(!drop.is_pending() && drop.state() == DeferredDrop::idle && drop.suppressed_count() == 0u,
          "DeferredDrop did not return to idle after consume");
    check(std::string(buf.data()) ==
              "Script terminal error (instance 0): exceeded maximum number of script variables",
          "Consumed DeferredDrop message mismatch");
    check(!drop.consume(buf.data(), buf.size()), "Double consume succeeded");

    // Null raw_message formatting and format-specifier literal preservation.
    check(drop.record(1, nullptr), "Record with nullptr message failed");
    check(drop.consume(buf.data(), buf.size()) &&
          std::string(buf.data()) == "Script terminal error (instance 1): <null>",
          "Null raw_message formatting mismatch");

    check(drop.record(0, "bad %s %n %x token"), "Record with percent tokens failed");
    std::array<char, 24> tiny{};
    check(drop.consume(tiny.data(), tiny.size()) &&
          std::strlen(tiny.data()) == tiny.size() - 1 &&
          std::string(tiny.data()).starts_with("Script terminal error ("),
          "Small output buffer truncation failed");

    // Overlong raw message (> 700 bytes) truncates cleanly at message_capacity - 1.
    const std::string huge(700, 'Z');
    check(drop.record(0, huge.c_str()), "Record overlong message failed");
    check(drop.consume(buf.data(), buf.size()) &&
          std::strlen(buf.data()) == DeferredDrop::message_capacity - 1,
          "Overlong raw message did not saturate 512-byte buffer cleanly");

    // reset() clears pending drop cleanly (as on Scr_InitVariables(0)).
    check(drop.record(0, "stale error before map reset") && drop.is_pending(), "Record before reset");
    drop.reset();
    check(!drop.is_pending() && drop.state() == DeferredDrop::idle &&
          !drop.consume(buf.data(), buf.size()),
          "DeferredDrop::reset did not clear pending drop");

    // Phase 1: 750 rounds of synchronized 6-producer CAS race before consume
    // (verifies single-winner guarantee + exact suppressed_count == 5 per round).
    {
        constexpr int rounds = 750;
        constexpr int num_producers = 6;
        std::atomic<int> current_round{-1};
        std::atomic<int> attempts_this_round{0};
        std::atomic<int> winners_this_round{0};
        std::atomic<bool> stop{false};

        std::vector<std::thread> producers;
        struct JoinAll {
            std::atomic<bool>& stop_flag;
            std::vector<std::thread>& threads;
            ~JoinAll() {
                stop_flag.store(true, std::memory_order_release);
                for (auto& t : threads) {
                    if (t.joinable()) t.join();
                }
            }
        } join_guard{stop, producers};

        producers.reserve(num_producers);
        for (int tid = 0; tid < num_producers; ++tid) {
            producers.emplace_back([&, tid] {
                int last_seen = -1;
                char raw[64]{};
                while (!stop.load(std::memory_order_acquire)) {
                    const int r = current_round.load(std::memory_order_acquire);
                    if (r <= last_seen || r >= rounds) {
                        std::this_thread::yield();
                        continue;
                    }
                    last_seen = r;
                    std::snprintf(raw, sizeof(raw), "round=%d producer=%d", r, tid);
                    if (drop.record(0, raw)) {
                        winners_this_round.fetch_add(1, std::memory_order_acq_rel);
                    }
                    attempts_this_round.fetch_add(1, std::memory_order_acq_rel);
                }
            });
        }

        for (int r = 0; r < rounds; ++r) {
            attempts_this_round.store(0, std::memory_order_release);
            winners_this_round.store(0, std::memory_order_release);
            current_round.store(r, std::memory_order_release);

            while (attempts_this_round.load(std::memory_order_acquire) < num_producers) {
                std::this_thread::yield();
            }
            check(winners_this_round.load(std::memory_order_acquire) == 1 &&
                  drop.suppressed_count() == static_cast<uint32_t>(num_producers - 1),
                  "Exactly one producer must win DeferredDrop::record per synchronized round");
            check(drop.consume(buf.data(), buf.size()),
                  "Consume failed after synchronized producer race");
            const std::string expected_prefix =
                "Script terminal error (instance 0): round=" + std::to_string(r) + " producer=";
            check(std::string(buf.data()).starts_with(expected_prefix),
                  "Mismatched message after synchronized producer race");
        }
    }

    // Phase 2: Free-running concurrent producer/consumer stress (750 consumptions
    // while 6 producers continuously race against live consume() transitions 2->3->0).
    {
        constexpr int target_consumes = 750;
        constexpr int num_producers = 6;
        std::atomic<uint32_t> total_winners{0};
        std::atomic<uint32_t> total_consumed{0};
        std::atomic<bool> stop_producers{false};

        std::vector<std::thread> producers;
        struct JoinAll {
            std::atomic<bool>& stop_flag;
            std::vector<std::thread>& threads;
            ~JoinAll() {
                stop_flag.store(true, std::memory_order_release);
                for (auto& t : threads) {
                    if (t.joinable()) t.join();
                }
            }
        } join_guard{stop_producers, producers};

        producers.reserve(num_producers);
        for (int tid = 0; tid < num_producers; ++tid) {
            producers.emplace_back([&, tid] {
                uint32_t seq = 0;
                char raw[64]{};
                while (!stop_producers.load(std::memory_order_acquire)) {
                    std::snprintf(raw, sizeof(raw), "stream_tid=%d_seq=%u_end", tid, seq++);
                    if (drop.record(0, raw)) {
                        total_winners.fetch_add(1u, std::memory_order_acq_rel);
                    }
                    std::this_thread::yield();
                }
            });
        }

        while (total_consumed.load(std::memory_order_relaxed) < static_cast<uint32_t>(target_consumes)) {
            if (drop.consume(buf.data(), buf.size())) {
                const std::string s(buf.data());
                check(s.starts_with("Script terminal error (instance 0): stream_tid=") &&
                      s.ends_with("_end"),
                      "Torn message observed under concurrent producer/consumer race");
                total_consumed.fetch_add(1u, std::memory_order_relaxed);
            } else {
                std::this_thread::yield();
            }
        }

        stop_producers.store(true, std::memory_order_release);
        for (auto& t : producers) {
            if (t.joinable()) t.join();
        }
        // Drain at most one final pending message recorded right as producers stopped.
        if (drop.consume(buf.data(), buf.size())) {
            const std::string s(buf.data());
            check(s.starts_with("Script terminal error (instance 0): stream_tid=") &&
                  s.ends_with("_end"),
                  "Torn trailing message in DeferredDrop");
            total_consumed.fetch_add(1u, std::memory_order_relaxed);
        }
        check(total_winners.load(std::memory_order_acquire) == total_consumed.load(),
              "Concurrent producer/consumer stream lost or duplicated a winner");
    }
}

// End-to-end simulation of BO3's two-thread architecture:
//  - TLS_Get() exposes active jmp_buf* at +0x08 per thread.
//  - SV_ServerThread arms setjmp, enters SV_Frame -> Scr_AllocArray ->
//    Scr_TerminalError with developer == 0 and Sys_IsMainThread() == false.
//  - terminal_error_hook logs summarize_pool, records DeferredDrop, and
//    unwinds via longjmp(active_tls_jmp_buf(tls_get), -1) WITHOUT falling
//    through Scr_AllocArray (leaving pool[0] untouched!).
//  - SV_ServerThread re-enters sv_frame_hook, which sees is_pending() and
//    parks via Sleep(1); return; without running VM frames.
//  - Main Thread's com_frame_try_block_hook consumes the drop and invokes
//    Com_Error(ERR_DROP) cleanly inside Main Thread's own setjmp!
namespace sim_runtime {
struct FakeTlsBlock {
    uint64_t reserved_00{};
    std::jmp_buf* active_jmp_buf{}; // +0x08
};
static_assert(offsetof(FakeTlsBlock, active_jmp_buf) ==
              script_terminal_recovery::tls_jmp_buf_offset);

thread_local FakeTlsBlock tls_block{};
thread_local bool is_main_thread_flag{false};

void* fake_tls_get() noexcept { return &tls_block; }
bool fake_sys_is_main_thread() noexcept { return is_main_thread_flag; }
// Must NOT be marked noexcept: Windows x64 longjmp unwinds via
// RtlUnwindEx(STATUS_LONGJUMP), which triggers __fastfail (0xC0000409) if any
// active C++ frame on the unwound stack carries an /EHsc noexcept handler.
[[noreturn]] void fake_native_longjmp(void* jb, int status) {
    std::longjmp(*static_cast<std::jmp_buf*>(jb), status);
}

struct ServerSimCtx {
    scrvar_expansion::ScrVar* pool;
    uint32_t slots;
    script_terminal_recovery::DeferredDrop* drop;
    std::atomic<bool>* shutdown;
    std::atomic<uint32_t>* vm_execs;
    std::atomic<uint32_t>* parked_frames;
    std::atomic<bool>* fell_through;
    std::atomic<bool>* missing_jb;
    char* summary_buf;
    size_t summary_cap;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4611) // pure POD frames with zero C++ destructors across setjmp
#endif
__declspec(noinline) void run_server_thread(ServerSimCtx* c) {
    using namespace script_terminal_recovery;
    is_main_thread_flag = false;
    std::jmp_buf sv_jmp{};
    tls_block.active_jmp_buf = &sv_jmp;

    if (setjmp(sv_jmp) != 0) {
        // Unwound out of Scr_TerminalError, matching 0x21f84fc..0x21f8503!
    }

    while (!c->shutdown->load(std::memory_order_acquire)) {
        if (c->drop->is_pending()) {
            c->parked_frames->fetch_add(1u, std::memory_order_acq_rel);
            Sleep(1);
            continue;
        }
        c->vm_execs->fetch_add(1u, std::memory_order_acq_rel);
        if (c->pool[0].free == 0) {
            if (!fake_sys_is_main_thread()) {
                const PoolSummary sum = summarize_pool(c->pool, c->slots);
                format_pool_summary(sum, c->summary_buf, c->summary_cap);
                c->drop->record(0, "exceeded maximum number of script variables");
                void* jb = active_tls_jmp_buf(&fake_tls_get);
                if (!jb) {
                    c->missing_jb->store(true, std::memory_order_release);
                    return;
                }
                fake_native_longjmp(jb, longjmp_error_status);
            }
            // Native BO3 falls straight through here if Scr_TerminalError returns!
            c->fell_through->store(true, std::memory_order_release);
            c->pool[0].type = 0x19u;
            c->pool[0].value = 0;
        }
    }
}

__declspec(noinline) void run_main_com_frame(script_terminal_recovery::DeferredDrop* drop_ptr,
                                             std::atomic<bool>* shutdown_ptr,
                                             char* out_drop_msg,
                                             size_t out_drop_cap,
                                             bool* out_body_ran) {
    using namespace script_terminal_recovery;
    is_main_thread_flag = true;
    std::jmp_buf main_jmp{};
    tls_block.active_jmp_buf = &main_jmp;

    if (setjmp(main_jmp) == 0) {
        std::array<char, DeferredDrop::message_capacity> msg{};
        if (drop_ptr->consume(msg.data(), msg.size())) {
            if (!fake_sys_is_main_thread()) std::abort();
            std::memcpy(out_drop_msg, msg.data(), out_drop_cap);
            out_drop_msg[out_drop_cap - 1] = '\0';
            shutdown_ptr->store(true, std::memory_order_release);
            void* jb = active_tls_jmp_buf(&fake_tls_get);
            fake_native_longjmp(jb, longjmp_error_status);
        }
        *out_body_ran = true;
    }
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif
} // namespace sim_runtime

void test_server_thread_setjmp_longjmp_recovery() {
    using namespace script_terminal_recovery;
    using namespace scrvar_expansion;

    check(active_tls_jmp_buf(nullptr) == nullptr, "Null TlsGetFn accepted");
    check(extract_tls_jmp_buf(nullptr) == nullptr, "Null TLS block accepted");

    constexpr uint32_t sim_slots = 64;
    std::vector<ScrVar> sim_pool(sim_slots);
    sim_pool[0].type = 0;
    sim_pool[0].free = 0; // exhausted!
    sim_pool[0].value = 0x1122334455667788ull; // canary to detect slot-0 corruption!
    for (uint32_t i = 1; i < sim_slots; ++i) {
        sim_pool[i].type = (i == 1) ? 0x19u : 0x07u; // 1 array owning 62 int children
        sim_pool[i].parent_id = (i == 1) ? 0u : 1u;
        if (i == 1) sim_pool[i].value = 2u;
        else sim_pool[i].next_sibling = (i + 1 < sim_slots) ? (i + 1) : 0u;
    }

    DeferredDrop deferred_drop;
    std::atomic<bool> server_shutdown{false};
    std::atomic<uint32_t> vm_executions{0};
    std::atomic<uint32_t> parked_sv_frames{0};
    std::atomic<bool> alloc_fell_through{false};
    std::atomic<bool> missing_tls_jmp_buf{false};
    std::array<char, 384> captured_summary{};

    sim_runtime::ServerSimCtx ctx{
        sim_pool.data(), sim_slots, &deferred_drop, &server_shutdown,
        &vm_executions, &parked_sv_frames, &alloc_fell_through,
        &missing_tls_jmp_buf, captured_summary.data(), captured_summary.size()
    };

    std::thread server_thread(&sim_runtime::run_server_thread, &ctx);

    // Wait on Main Thread until SV_ServerThread hits Scr_TerminalError, unwinds,
    // and parks inside sv_frame_hook at least twice.
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (parked_sv_frames.load(std::memory_order_acquire) < 2 && GetTickCount64() < deadline) {
        SwitchToThread();
    }

    check(!missing_tls_jmp_buf.load(std::memory_order_acquire),
          "Server thread failed to resolve TLS jmp_buf");
    check(parked_sv_frames.load(std::memory_order_acquire) >= 2,
          "SV_ServerThread did not unwind and park in sv_frame_hook");
    check(vm_executions.load(std::memory_order_acquire) == 1u,
          "SV_ServerThread re-entered VM execution instead of parking on pending drop");
    check(!alloc_fell_through.load(std::memory_order_acquire) &&
          sim_pool[0].type == 0 &&
          sim_pool[0].value == 0x1122334455667788ull,
          "Scr_AllocArray fell through and corrupted scriptVariables[0]");

    std::array<char, DeferredDrop::message_capacity> main_drop_buf{};
    bool main_frame_body_ran = false;
    sim_runtime::run_main_com_frame(&deferred_drop, &server_shutdown,
                                    main_drop_buf.data(), main_drop_buf.size(),
                                    &main_frame_body_ran);

    server_thread.join();

    const std::string main_thread_drop_msg(main_drop_buf.data());
    check(!main_frame_body_ran, "Com_Frame_Try_Block body ran despite pending ERR_DROP");
    check(!deferred_drop.is_pending(), "DeferredDrop remained pending after Main Thread consume");
    check(main_thread_drop_msg ==
              "Script terminal error (instance 0): exceeded maximum number of script variables",
          "Main Thread ERR_DROP received wrong message");
    check(std::string(captured_summary.data()).find("1(array):62") != std::string::npos,
          "Pre-longjmp PoolSummary failed to identify leaked array at slot 1");
}

void test_summarize_pool() {
    using namespace script_terminal_recovery;
    using namespace scrvar_expansion;

    // 1. Edge cases: null pool, 0 limit, 1 limit, fresh free pool.
    {
        const auto s0 = summarize_pool(nullptr, 100);
        check(s0.slot_limit == 0 && s0.active_slots == 0 && s0.free_slots == 0,
              "Null pool summary non-zero");

        std::vector<ScrVar> fresh(128);
        init_fresh_free_list(fresh.data(), 128);
        check(summarize_pool(fresh.data(), 0).slot_limit == 0, "Zero limit non-zero");
        const auto s1 = summarize_pool(fresh.data(), 1);
        check(s1.slot_limit == 1 && s1.free_slots == 0 && s1.active_slots == 0,
              "Single-slot sentinel summary wrong");

        const auto sf = summarize_pool(fresh.data(), 128);
        check(sf.free_slots == 127 && sf.active_slots == 0 && sf.top_parent_count == 0,
              "Fresh pool summary wrong");
    }

    // 2. Rich mixed pool covering every variable category + 7 containers to test
    //    exact top-5 ranking and tie-breaking by ascending parent_id.
    {
        constexpr uint32_t limit = 500;
        std::vector<ScrVar> pool(limit);
        init_fresh_free_list(pool.data(), limit);

        uint32_t cursor = 1;
        auto alloc = [&](uint32_t type, uint32_t parent = 0) -> uint32_t {
            check(cursor < limit, "Test pool cursor overflow");
            const uint32_t id = cursor++;
            pool[id] = ScrVar{};
            pool[id].type = type;
            pool[id].parent_id = parent;
            return id;
        };

        auto link_children = [&](uint32_t parent, uint32_t count, uint32_t child_type) {
            uint32_t prev = 0;
            uint32_t first = 0;
            for (uint32_t n = 0; n < count; ++n) {
                const uint32_t cid = alloc(child_type, parent);
                if (first == 0) first = cid;
                if (prev != 0) {
                    pool[prev].next_sibling = cid;
                    pool[cid].prev_sibling = prev;
                }
                prev = cid;
            }
            pool[parent].value = uint64_t{first} | (uint64_t{prev} << 32);
            if (pool[parent].type == 0x19u) pool[parent].free = count;
        };

        // Allocate 7 containers with distinct types & sizes (including a tie at 25):
        const uint32_t arr_big   = alloc(0x19); // array:       120 int children
        const uint32_t ent_1     = alloc(0x18); // entity:       60 string/vector children
        const uint32_t obj_tie_a = alloc(0x16); // object:       25 float children (tie winner: smaller ID)
        const uint32_t arr_tie_b = alloc(0x19); // array:        25 pointer children (tie runner-up)
        const uint32_t dead_ent  = alloc(0x17); // dead_entity:  15 hash children (5th place)
        const uint32_t thr_1     = alloc(0x11); // thread:        8 int children (6th - excluded from top 5)
        const uint32_t thr_2     = alloc(0x12); // notify_thread: 3 vec children (7th - excluded from top 5)
        (void)alloc(0x13);                      // time_thread (0 children)
        (void)alloc(0x14);                      // child_thread (0 children)
        (void)alloc(0x15);                      // dead_thread (primitive/other active)
        (void)alloc(0x1a);                      // dead_object (primitive/other active)

        link_children(arr_big, 120, 0x07);      // 120 primitives (int)
        link_children(ent_1, 20, 0x02);         // 20 strings
        // Append 20 istrings + 20 vectors to ent_1 (total 60 children on ent_1!):
        {
            uint32_t tail = static_cast<uint32_t>(pool[ent_1].value >> 32);
            for (uint32_t n = 0; n < 40; ++n) {
                const uint32_t cid = alloc((n < 20) ? 0x03u : 0x04u, ent_1);
                pool[tail].next_sibling = cid;
                pool[cid].prev_sibling = tail;
                tail = cid;
            }
            pool[ent_1].value = (pool[ent_1].value & 0xffffffffull) | (uint64_t{tail} << 32);
        }
        link_children(obj_tie_a, 25, 0x06);     // 25 primitives (float)
        link_children(arr_tie_b, 25, 0x01);     // 25 pointers
        link_children(dead_ent, 15, 0x05);      // 15 primitives (hash)
        link_children(thr_1, 8, 0x07);          // 8 primitives (int)
        link_children(thr_2, 3, 0x04);          // 3 vectors

        const uint32_t used_slots = cursor - 1;
        const PoolSummary s = summarize_pool(pool.data(), limit);

        check(s.slot_limit == limit, "slot_limit mismatch");
        check(s.active_slots == used_slots, "active_slots mismatch");
        check(s.free_slots == (limit - 1) - used_slots, "free_slots mismatch");
        check(s.threads == 4u, "threads count mismatch (0x11..0x14)");
        check(s.objects == 1u, "objects count mismatch (0x16)");
        check(s.dead_entities == 1u, "dead_entities count mismatch (0x17)");
        check(s.entities == 1u, "entities count mismatch (0x18)");
        check(s.arrays == 2u, "arrays count mismatch (0x19)");
        check(s.strings_and_vectors == 63u, "strings_and_vectors count mismatch (20+20+20+3)");
        check(s.primitives_and_ptrs == (120u + 25u + 25u + 15u + 8u + 2u),
              "primitives_and_ptrs count mismatch");
        check(s.threads + s.objects + s.dead_entities + s.entities + s.arrays +
                  s.strings_and_vectors + s.primitives_and_ptrs == s.active_slots,
              "Category breakdown does not sum to active_slots");

        check(s.top_parent_count == 5, "Expected 5 top_parents");
        check(s.top_parents[0].parent_id == arr_big && s.top_parents[0].child_count == 120u &&
              s.top_parents[0].parent_type == 0x19u, "Top parent #1 mismatch");
        check(s.top_parents[1].parent_id == ent_1 && s.top_parents[1].child_count == 60u &&
              s.top_parents[1].parent_type == 0x18u, "Top parent #2 mismatch");
        check(s.top_parents[2].parent_id == obj_tie_a && s.top_parents[2].child_count == 25u &&
              s.top_parents[2].parent_type == 0x16u, "Top parent #3 tie-break mismatch");
        check(s.top_parents[3].parent_id == arr_tie_b && s.top_parents[3].child_count == 25u &&
              s.top_parents[3].parent_type == 0x19u, "Top parent #4 tie-break mismatch");
        check(s.top_parents[4].parent_id == dead_ent && s.top_parents[4].child_count == 15u &&
              s.top_parents[4].parent_type == 0x17u, "Top parent #5 mismatch");

        std::array<char, 512> text{};
        const size_t len = format_pool_summary(s, text.data(), text.size());
        check(len > 0 && std::string(text.data()).find("1(array):120, 2(entity):60") != std::string::npos,
              "format_pool_summary output missing expected top_parents string");
    }

    // 3. Unlinked parent_id children + corrupt cyclic next_sibling resilience.
    {
        constexpr uint32_t limit = 128;
        std::vector<ScrVar> pool(limit);
        init_fresh_free_list(pool.data(), limit);

        // Container 5 has a corrupt 3-node cycle in next_sibling (6 -> 7 -> 8 -> 6)!
        pool[5].type = 0x16;
        pool[5].value = 6u;
        for (uint32_t c : {6u, 7u, 8u}) {
            pool[c].type = 0x07;
            pool[c].parent_id = 5u;
        }
        pool[6].next_sibling = 7u;
        pool[7].next_sibling = 8u;
        pool[8].next_sibling = 6u; // cycle!

        // Container 10 has 40 children with parent_id == 10 but firstChild == 0 (unlinked).
        pool[10].type = 0x19;
        pool[10].value = 0;
        pool[10].free = 0;
        for (uint32_t c = 20; c < 60; ++c) {
            pool[c].type = 0x07;
            pool[c].parent_id = 10u;
        }

        // Container 12 has a rho-shaped lasso cycle (70 -> 71 -> 72 -> 73 -> 71, 4 unique nodes)!
        pool[12].type = 0x18;
        pool[12].value = 70u;
        for (uint32_t c : {70u, 71u, 72u, 73u}) {
            pool[c].type = 0x07;
            pool[c].parent_id = 12u;
        }
        pool[70].next_sibling = 71u;
        pool[71].next_sibling = 72u;
        pool[72].next_sibling = 73u;
        pool[73].next_sibling = 71u; // lasso cycle!

        const PoolSummary s = summarize_pool(pool.data(), limit);
        check(s.top_parent_count == 3, "Expected 3 top parents on cyclic + unlinked pool");
        check(s.top_parents[0].parent_id == 10u && s.top_parents[0].child_count == 40u,
              "Unlinked parent_id heavy hitter count mismatch");
        check(s.top_parents[1].parent_id == 12u && s.top_parents[1].child_count == 4u,
              "Lasso cyclic sibling chain did not terminate with exact unique child count 4");
        check(s.top_parents[2].parent_id == 5u && s.top_parents[2].child_count == 3u,
              "Cyclic sibling chain did not terminate with exact unique child count 3");
    }
}

} // namespace

int main() try {
    const size_t profile_mutations = test_dual_build_profiles();
    const size_t verified_dumps = verify_disk_text_dumps();
    test_deferred_drop_state_machine_and_concurrency();
    test_server_thread_setjmp_longjmp_recovery();
    test_summarize_pool();

    std::cout << profile_mutations << " dual-build profile byte mutations, "
              << verified_dumps << " unpacked .text binary dumps, "
              << "1,500 concurrent DeferredDrop rounds, "
              << "cross-thread setjmp/longjmp recovery simulation and "
              << "zero-allocation PoolSummary checks passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    return 1;
}
