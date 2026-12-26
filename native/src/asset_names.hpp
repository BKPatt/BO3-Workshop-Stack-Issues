#pragma once
#include <span>
#include <optional>
#include <cstddef>
#include <cstring>

namespace asset_names {
// Decode only the three native leaf accessors observed on the pinned builds.
// The accessor receives &header, loads it, then returns the name field.
// Unknown functions (including third-party detours) are not called or guessed.
inline std::optional<size_t> offset(std::span<const unsigned char> code) {
    constexpr unsigned char direct[]{0x48,0x8b,0x01,0x48,0x8b,0x00,0xc3};
    constexpr unsigned char localized[]{0x48,0x8b,0x01,0x48,0x8b,0x40,0x08,0xc3};
    constexpr unsigned char wide[]{0x48,0x8b,0x01,0x48,0x8b,0x80};
    if(code.size()>=sizeof(direct) && !memcmp(code.data(),direct,sizeof(direct)))return 0;
    if(code.size()>=sizeof(localized) && !memcmp(code.data(),localized,sizeof(localized)))return 8;
    if(code.size()>=11 && !memcmp(code.data(),wide,sizeof(wide)) && code[10]==0xc3) {
        unsigned displacement{};memcpy(&displacement,code.data()+6,4);
        if(displacement==248 || displacement==432)return displacement;
    }
    return std::nullopt;
}
}
