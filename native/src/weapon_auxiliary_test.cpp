#include "weapon_auxiliary.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
// Stands in for PausedThreads: one parked thread holds `value` on its stack.
struct Threads {
    uintptr_t value{};
    bool outside(std::span<const native_compat::AddressRange> ranges, bool) const {
        for (const auto& range : ranges)
            if (value >= range.begin && value < range.end) return false;
        return true;
    }
};
bool quiet(const weapon_auxiliary::State& state, uintptr_t value) {
    Threads threads{value};
    return state.quiescent(threads);
}
}

int main() {
    try {
        constexpr uintptr_t image = 0x7ff69bb40000;
        // The GitHub #28 session: owned storage placed so that two packed ints
        // on a parked thread's stack (-4, 488) read as an address inside it.
        constexpr uintptr_t storage = 0x1e8fc000000;
        constexpr uintptr_t coincidence = 0x1e8fffffffc;
        weapon_auxiliary::State state;
        state.prepare(image, false, storage);
        check(coincidence >= state.ranges[4].begin && coincidence < state.ranges[4].end, "fixture value is not in the storage range");

        check(quiet(state, coincidence), "an unpublished storage address blocked the weapon expansion");
        for (unsigned i = 0; i < 4; ++i) {
            check(!quiet(state, state.ranges[i].begin), "a native table or the guarded code was not protected");
            check(!quiet(state, state.ranges[i].end - 1), "the end of a native range was not protected");
        }
        check(quiet(state, state.ranges[0].begin - 1), "an address before the guard was refused");

        // After the transaction ran, game code may hold pointers into it,
        // including after a rollback.
        state.storage_published = true;
        check(!quiet(state, coincidence), "published storage was not protected");
        check(!quiet(state, state.ranges[4].begin), "the start of published storage was not protected");

        // Near primary weapon tables (GitHub #53): ignored before publication
        // (preserving GitHub #28), protected once published.
        constexpr uintptr_t near_tables = 0x7ff6cbb40000;
        constexpr size_t near_tables_size = 0x200000;
        weapon_auxiliary::State with_near;
        with_near.prepare(image, false, storage, near_tables, near_tables_size);
        check(with_near.published_range_count == 6, "near primary tables range was not recorded");
        check(with_near.ranges[5].begin == near_tables &&
            with_near.ranges[5].end == near_tables + near_tables_size, "near primary tables range bounds wrong");

        check(quiet(with_near, coincidence), "unpublished far storage blocked quiescence with near tables");
        check(quiet(with_near, near_tables), "unpublished near tables start blocked quiescence");
        check(quiet(with_near, near_tables + near_tables_size / 2), "unpublished near tables interior blocked quiescence");
        check(quiet(with_near, near_tables + near_tables_size - 1), "unpublished near tables end blocked quiescence");
        for (unsigned i = 0; i < 4; ++i) {
            check(!quiet(with_near, with_near.ranges[i].begin), "native range start not protected with near tables");
            check(!quiet(with_near, with_near.ranges[i].end - 1), "native range end not protected with near tables");
        }

        with_near.storage_published = true;
        check(!quiet(with_near, coincidence), "published far storage was not protected with near tables");
        check(!quiet(with_near, near_tables), "published near tables start was not protected");
        check(!quiet(with_near, near_tables + near_tables_size / 2), "published near tables interior was not protected");
        check(!quiet(with_near, near_tables + near_tables_size - 1), "published near tables end was not protected");
        check(quiet(with_near, near_tables - 1), "address before near tables was refused");
        check(quiet(with_near, near_tables + near_tables_size), "address past near tables was refused");

        std::cout << "Weapon auxiliary quiescence passed: native ranges always protected, owned far and near storage only once published.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
