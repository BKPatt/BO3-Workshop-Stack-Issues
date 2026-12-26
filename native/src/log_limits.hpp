#pragma once
// Bounds for bo3_stack.log. A mod that repeats one script error 20 times a
// second for a whole session (and the log carried every session forever) grew
// the file past 76 GB. Repeats of one diagnostic are counted instead of
// written, each process writes a bounded amount, and an oversized log from an
// earlier session is set aside once at startup.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace log_limits {

// Diagnostics with a stable identity (one script error at one script position)
// are logged in full `full_reports` times, then counted. Counts at 100, 1,000,
// 10,000 ... produce one summary line each. Once `max_keys` identities are
// tracked, unseen identities share one overflow counter with the same rule.
class RepeatThrottle {
public:
    enum class Decision { log, summarize, skip };
    // shared: counted in the overflow counter (identity table full).
    struct Result { Decision decision; uint64_t count; bool shared=false; };
    explicit RepeatThrottle(uint64_t full_reports=10,size_t max_keys=4096):full(full_reports),limit(max_keys) {}
    Result record(uint64_t key) {
        auto found=counts.find(key);
        if(found==counts.end()) {
            if(counts.size()>=limit)return classify(++overflow,true);
            found=counts.emplace(key,0).first;
        }
        return classify(++found->second,false);
    }
    uint64_t overflow_count() const { return overflow; }
private:
    Result classify(uint64_t count,bool shared) const {
        if(!shared && count<=full)return {Decision::log,count,shared};
        if(count>=100 && is_power_of_ten(count))return {Decision::summarize,count,shared};
        return {Decision::skip,count,shared};
    }
    static bool is_power_of_ten(uint64_t value) {
        while(value>=10 && value%10==0)value/=10;
        return value==1;
    }
    uint64_t full,overflow{};
    size_t limit;
    std::unordered_map<uint64_t,uint64_t> counts;
};

// FNV-1a over the parts that identify one repeated diagnostic.
inline uint64_t key(std::string_view text,uint64_t value=0) {
    uint64_t hash=0xcbf29ce484222325ull;
    const auto mix=[&](unsigned char byte){hash^=byte;hash*=0x100000001b3ull;};
    for(const unsigned char c:text)mix(c);
    for(int i=0;i<8;++i)mix(static_cast<unsigned char>(value>>(i*8)));
    return hash;
}

// As key(), with the values in a message read as placeholders: each
// single-quoted text, and each run of digits (with decimal points between
// them and a minus sign before them). Script errors often quote the failing
// value ("pair 'undefined' and '(2531.5, 21, 377.046)'", "pair 'tesla_gun'
// and 'entity'"); one position repeating with a new value each time must
// still share one budget. The key also holds the script position.
inline uint64_t value_free_key(std::string_view text,uint64_t value=0) noexcept {
    uint64_t hash=0xcbf29ce484222325ull;
    const auto mix=[&](unsigned char byte) noexcept {hash^=byte;hash*=0x100000001b3ull;};
    for(size_t i=0;i<text.size();) {
        const auto digit=[&](size_t at) noexcept {return at<text.size() && text[at]>='0' && text[at]<='9';};
        if(text[i]=='\'') {
            const auto close=text.find('\'',i+1);
            if(close!=std::string_view::npos){mix('\'');mix('#');mix('\'');i=close+1;continue;}
        }
        if(text[i]=='-' && digit(i+1))++i;
        else if(!digit(i)){mix(static_cast<unsigned char>(text[i++]));continue;}
        while(digit(i) || (text[i]=='.' && digit(i+1)))++i;
        mix('#');
    }
    for(int i=0;i<8;++i)mix(static_cast<unsigned char>(value>>(i*8)));
    return hash;
}

// Bytes one process may write. Ordinary lines stop at `limit`; a small
// reserve after it still admits exit, fault and refusal diagnostics.
class SessionBudget {
public:
    // `notice`: write the one-time "limit reached" line before (or instead of) this line.
    struct Result { bool line; bool notice; };
    explicit SessionBudget(uint64_t limit_bytes=64ull<<20,uint64_t reserve_bytes=1ull<<20):limit(limit_bytes),reserve(reserve_bytes) {}
    Result admit(size_t bytes,bool important) {
        if(written+bytes<=limit){written+=bytes;return {true,false};}
        const bool notice=!noticed;noticed=true;
        if(important && written+bytes<=limit+reserve){written+=bytes;return {true,notice};}
        ++dropped;
        return {false,notice};
    }
    uint64_t dropped_lines() const { return dropped; }
    uint64_t limit_bytes() const { return limit; }
private:
    uint64_t limit,reserve,written{},dropped{};
    bool noticed{};
};

// Startup: a log from earlier sessions larger than this is moved aside.
constexpr uint64_t rotate_threshold=16ull<<20;
inline bool should_rotate(uint64_t existing_bytes) { return existing_bytes>rotate_threshold; }

}
