#include "log_limits.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
    try {
        using D = log_limits::RepeatThrottle::Decision;
        log_limits::RepeatThrottle throttle(10, 3);
        const auto error = log_limits::key("pair 'undefined' and '120000' has unmatching types", 0x1cc3b5450fa);
        std::vector<uint64_t> summaries;
        unsigned logged = 0;
        for (uint64_t i = 1; i <= 100000; ++i) {
            const auto result = throttle.record(error);
            check(result.count == i, "Repeat counts were not exact");
            if (result.decision == D::log) ++logged;
            if (result.decision == D::summarize) summaries.push_back(result.count);
        }
        check(logged == 10, "A repeated error was not limited to ten full reports");
        check(summaries == std::vector<uint64_t>{100, 1000, 10000, 100000}, "Repeat summaries were not written at powers of ten");

        // The same message at another script position, or another VM, is its own diagnostic.
        check(throttle.record(log_limits::key("pair 'undefined' and '120000' has unmatching types", 0x1cc3b545100)).decision == D::log,
            "A different script position shared the first position's budget");
        check(log_limits::key("a", 1) != log_limits::key("a", 2) && log_limits::key("a", 1) != log_limits::key("b", 1),
            "Diagnostic keys collided for different inputs");

        // A message quoting a changing value keeps one identity per position.
        check(log_limits::value_free_key("pair 'undefined' and '(2531.5, 21, 377.046)' has unmatching types", 7) ==
            log_limits::value_free_key("pair 'undefined' and '(2607.5, -4.90858, 376.212)' has unmatching types", 7),
            "Errors differing only in quoted numbers had different identities");
        check(log_limits::value_free_key("type undefined is not an int, param 1", 7) ==
            log_limits::value_free_key("type undefined is not an int, param 12", 7) &&
            log_limits::value_free_key("undefined is not an object", 7) != log_limits::value_free_key("undefined is not an entity", 7) &&
            log_limits::value_free_key("a1", 7) != log_limits::value_free_key("a1", 8) &&
            log_limits::value_free_key("v.", 7) == log_limits::key("v.", 7) &&
            log_limits::value_free_key("pair 'tesla_gun' and 'entity' has unmatching types 'string' and 'pointer'", 7) ==
            log_limits::value_free_key("pair 'thundergun_upgraded' and 'entity' has unmatching types 'string' and 'pointer'", 7) &&
            log_limits::value_free_key("can't stop", 7) == log_limits::key("can't stop", 7),
            "Value-free keys merged different messages or positions");

        // Distinct identities beyond the table share one bounded overflow counter.
        check(throttle.record(log_limits::key("third")).decision == D::log, "A new identity under the key limit was not logged");
        for (int i = 0; i < 99; ++i) check(throttle.record(log_limits::key("new", i)).decision == D::skip, "Overflow identities were logged in full");
        const auto overflow = throttle.record(log_limits::key("new", 1000));
        check(overflow.decision == D::summarize && overflow.shared && throttle.overflow_count() == 100,
            "The overflow counter did not summarize at 100");
        check(!throttle.record(error).shared, "A tracked identity was reported as overflow");

        // Session budget: ordinary lines stop at the limit with one notice; important lines use the reserve.
        log_limits::SessionBudget budget(100, 50);
        check(budget.admit(60, false).line && budget.admit(40, false).line, "Lines under the session limit were dropped");
        auto over = budget.admit(10, false);
        check(!over.line && over.notice, "The first line over the limit did not produce the notice");
        over = budget.admit(10, false);
        check(!over.line && !over.notice, "The limit notice was repeated");
        auto exit = budget.admit(30, true);
        check(exit.line && !exit.notice, "An exit diagnostic was refused inside the reserve");
        check(!budget.admit(30, true).line, "The reserve was exceeded");
        check(budget.dropped_lines() == 3, "Dropped lines were not counted");

        log_limits::SessionBudget fresh(100, 50);
        fresh.admit(100, false);
        exit = fresh.admit(10, true);
        check(exit.line && exit.notice, "An important first line over the limit lost the notice");

        check(!log_limits::should_rotate(log_limits::rotate_threshold) && log_limits::should_rotate(log_limits::rotate_threshold + 1),
            "Startup rotation threshold was wrong");
        std::cout << "Log limits passed: ten full repeats, power-of-ten summaries, bounded identities, session cap with reserve, startup rotation.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
