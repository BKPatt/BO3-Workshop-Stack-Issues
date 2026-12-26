#pragma once
#include "paused_threads.hpp"

namespace sound_bank_quiescence {
// Complete native functions containing the sound edits, including chained
// unwind fragments, guarded callees, and callers retaining bank-list state.
// The request-completion callback at 0x2516f60 is deliberately outside these
// ranges: its retained function pointer is unrelated to bank table expansion.
// Corresponding functions in the retained build are shifted by 0x6c0.
struct Range {uint32_t begin,end;};
inline constexpr std::array routines{
    Range{0x20eb9f0,0x20ebf56},
    Range{0x2213560,0x22137bb},
    Range{0x22137c0,0x2213a8c},
    Range{0x250c400,0x250ca7d},
    Range{0x2510950,0x2510cb7},
    Range{0x2510cf0,0x2510ea8},
    Range{0x2510eb0,0x2511578},
    Range{0x2511580,0x2511746},
    Range{0x2511750,0x25118e5},
    Range{0x2511900,0x2511a8d},
    Range{0x2511b40,0x2511c70},
    Range{0x2511c70,0x2511d92},
    Range{0x25123a0,0x2512629},
    Range{0x2512630,0x2512662},
    Range{0x2512700,0x2512856},
    Range{0x2512860,0x25129aa},
    Range{0x25129c0,0x2512b5a},
    Range{0x2512c60,0x2512dab},
    Range{0x25185c0,0x2518706},
    Range{0x2518810,0x2518955},
    Range{0x2518d40,0x2518faa},
    Range{0x2bca230,0x2bca31d},
};
inline auto ranges(uintptr_t image,bool legacy) {
    std::array<native_compat::AddressRange,routines.size()> result{};
    const auto shift=legacy?0x6c0u:0u;
    for(size_t i=0;i<routines.size();++i)
        result[i]={image+routines[i].begin+shift,image+routines[i].end+shift};
    return result;
}
}
