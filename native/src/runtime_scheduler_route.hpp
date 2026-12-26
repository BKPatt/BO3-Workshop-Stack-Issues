#pragma once
#include "address_range.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>

namespace runtime_scheduler {
// Exact AAE787 server route. Its callback already stops at pre_destroy. The
// separately hooked renderer callback (1a49f0) has another lifecycle contract.
inline constexpr uintptr_t site_rva=0x21f8de0,callback_rva=0x1a4a38;
inline constexpr unsigned char callback[]{0x48,0x83,0xec,0x28,0x8a,0x05,0x3a,0x19,0x57,0x00,0x84,0xc0,0x75,0x0a,0xb9,0x02,0x00,0x00,0x00,0xe8,0x08,0x00,0x00,0x00,0x48,0x83,0xc4,0x28,0xc3};
inline constexpr unsigned char pre_destroy[]{0x48,0x83,0xec,0x38,0x8b,0x05,0x1e,0xf6,0x5c,0x00,0x85,0xc0,0xc6,0x05,0xe9,0x12,0x57,0x00,0x01,0x0f,0x95,0xc2,0x85,0xc0};
inline constexpr unsigned char pool_destructor[]{0x48,0x8d,0x0d,0x79,0xf3,0x24,0x00,0xe9,0xfc,0xcf,0xd2,0xff};
inline constexpr unsigned char pool_release[]{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30,0x48,0x8b,0xf9,0x48,0x8b,0x19,0x48,0x85,0xdb,0x0f,0x84,0x87,0x00,0x00,0x00,0x48,0x8b,0x71,0x08,0xeb,0x1b,0x48,0x8b,0x0b,0x48,0x85,0xc9,0x74,0x0f,0x33,0xd2,0x41,0xb8,0x00,0x80,0x00,0x00,0xff,0x15,0x46,0x3c,0x2d,0x00,0x90};

using Call=std::array<unsigned char,5>;
using Relay=std::array<unsigned char,14>;
inline Relay relay(uintptr_t destination) {
    Relay result{0xff,0x25,0,0,0,0};memcpy(result.data()+6,&destination,8);return result;
}
inline std::optional<Call> call(uintptr_t site,uintptr_t destination) {
    if(site>INTPTR_MAX-5 || destination>INTPTR_MAX)return {};
    const auto distance=static_cast<intptr_t>(destination)-static_cast<intptr_t>(site+5);
    if(distance<INT32_MIN || distance>INT32_MAX)return {};
    Call result{0xe8};const auto displacement=static_cast<int32_t>(distance);
    memcpy(result.data()+1,&displacement,4);return result;
}
struct Route {
    uintptr_t game{},native{},old_relay{};
    Call original{};
    std::array<native_compat::AddressRange,2> ranges() const {
        return {{{game+site_rva,game+site_rva+5},{old_relay,old_relay+14}}};
    }
    bool quiescent(native_compat::PausedThreads& paused) const;
};
template<class Read>
std::optional<Route> inspect(uintptr_t game,uintptr_t native,Read& read,uintptr_t owned_relay=0) {
    if(!game || !native || game>INTPTR_MAX-0x2200000 || native>INTPTR_MAX-0x780000)return {};
    const auto matches=[&](uintptr_t address,const auto& expected) {
        std::array<unsigned char,sizeof(expected)> bytes{};
        return read(address,bytes.data(),bytes.size()) && !memcmp(bytes.data(),expected,bytes.size());
    };
    if(!matches(native+callback_rva,callback) || !matches(native+0x1a5080,pre_destroy) ||
       !matches(native+0x49b810,pool_destructor) || !matches(native+0x1c8818,pool_release))return {};
    unsigned char exiting{};
    if(!read(native+0x71637c,&exiting,1) || exiting)return {};
    Route route{game,native};
    if(!read(game+site_rva,route.original.data(),5) || route.original[0]!=0xe8)return {};
    int32_t displacement{};memcpy(&displacement,route.original.data()+1,4);
    route.old_relay=static_cast<uintptr_t>(static_cast<intptr_t>(game+site_rva+5)+displacement);
    const auto expected=relay(native+callback_rva);Relay actual{};
    if(!read(route.old_relay,actual.data(),actual.size()) || actual!=expected)return {};
    // An explicitly registered Stack relay has a pinned process lifetime.
    if(owned_relay && route.old_relay==owned_relay)return route;
    // Verify the target is owned by the native allocator that frees it at CRT
    // exit, rather than redirecting another extension's relay to this callback.
    std::array<uintptr_t,3> vector{};
    if(!read(native+0x6eab90,vector.data(),sizeof(vector)) || !vector[0] ||
       vector[0]>vector[1] || vector[1]>vector[2] || (vector[1]-vector[0])%24 ||
       (vector[2]-vector[0])%24 || (vector[2]-vector[0])/24>4096)return {};
    for(auto at=vector[0];at<vector[1];at+=24) {
        std::array<uintptr_t,3> page{};
        if(!read(at,page.data(),sizeof(page)))return {};
        if(page[1]!=65536 || page[2]>page[1] || page[2]%14)return {};
        if(route.old_relay>=page[0] && route.old_relay-page[0]<=page[2] &&
           page[2]-(route.old_relay-page[0])>=14 && (route.old_relay-page[0])%14==0)return route;
    }
    return {};
}
}
