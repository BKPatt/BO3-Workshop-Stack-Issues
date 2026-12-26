#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "scriptmover_capacity.hpp"

// Clientfield set 5 ("toplayer") gets one 32-bit word per playerStateFields
// entry privateClientFields[0..4]: 160 bits. Shadows of Evil with a large
// stack runs out ("ClientField overlay_lerp in ClientField set toplayer ... is
// out of space"). The player state also holds clientFields[4] (offset 0x7b8),
// named in BO3's own word table, but the allplayers set uses only
// clientFields[0..3] and no network entry sends it. Appending a
// playerStateFields entry for it to an owned copy of the table, and giving
// set 5 that sixth word in each registry the engine initializes, raises the
// set to 192 bits on both VMs.
//
// The sixth word is not next to the other five, so two native routines that
// treat set 5 as one contiguous run need help:
//  - the client's change check (in the set's callback pass) compares the
//    set's words as one memcmp from the first word's offset; a thunk at that
//    call also compares 0x7b8 for set 5, so callbacks for its fields run;
//  - a full player-state copy used by the client snapshot paths keeps the
//    destination's five toplayer words; the hook keeps the sixth too.
//
// Both the snapshot writer and reader take the table and its count from the
// descriptor at run time (the reader through the descriptor getter); the
// descriptor is swapped in the frontend, before any snapshot. The change
// mask has room for 576 fields and lastChanged is sent in bsr(count+1)+1 bits
// (10 for 513 and 514). The startup netfield checksum reads a static copy and
// is not recomputed: every player in a match needs the same layout, which the
// Stack network layout reports ("t"). Theater demos use their own
// per-version tables and keep the native layout. While 160 bits or fewer are
// used, packing and the network stream are identical to native.
namespace toplayer_capacity {
using scriptmover_capacity::NetField;
using scriptmover_capacity::Word;
inline constexpr uint32_t bank=5,native_words=5,words=6;
inline constexpr uint32_t descriptor_rva=0x33a3640,native_count=513,descriptor_flags=0xc8;
inline constexpr uint32_t spare_offset=0x7b8,spare_name_rva=0x2f1d0e0;
inline constexpr std::array<uint32_t,words> word_offsets{0x794,0x798,0x79c,0x7a0,0x7a4,spare_offset};
// The allplayers set's player-state words; the spare one follows them.
inline constexpr std::array<uint32_t,4> allplayers_offsets{0x7a8,0x7ac,0x7b0,0x7b4};

// BG_InitClientFields' set-5 line: set 5, five words (both builds).
inline constexpr uint32_t bank_site_rva=0x134e66;
inline constexpr std::array<unsigned char,20> bank_site{
    0xc7,0x85,0x48,0x9f,0x00,0x00,0x05,0x00,0x00,0x00,0xc7,0x85,0x4c,0x9f,0x00,0x00,0x05,0x00,0x00,0x00};

// The change check in the clientfield callback pass (same RVA on both
// builds; only memcmp's displacement differs). r14 = set * 0x4018,
// rcx = old state + first word offset, rdx = new state + first word offset.
inline constexpr uint32_t check_rva=0x13551d,call_rva=0x13553e;
inline constexpr std::array<unsigned char,0x2e> check_bytes(bool legacy) {
    std::array<unsigned char,0x2e> bytes{
        0x4b,0x8b,0x84,0x35,0x18,0x40,0x00,0x00, 0x48,0x63,0x48,0x04, 0x43,0x8b,0x84,0x35,0x10,0x40,0x00,0x00,
        0xc1,0xe0,0x02, 0x4a,0x8d,0x14,0x11, 0x49,0x03,0xc9, 0x4c,0x63,0xc0,
        0xe8,0x8d,0x2d,0xa9,0x02, 0x85,0xc0, 0x0f,0x84,0x59,0x03,0x00,0x00};
    if(legacy){bytes[0x22]=0x4d;bytes[0x23]=0x34;}
    return bytes;
}
inline constexpr uint32_t call_offset=call_rva-check_rva;
inline uint32_t memcmp_rva(const std::array<unsigned char,0x2e>& bytes) {
    int32_t relative{};std::memcpy(&relative,bytes.data()+call_offset+1,4);
    return static_cast<uint32_t>(int64_t{call_rva}+5+relative);
}
// Toplayer set: also compare its spare word. Actor set: compare its spare
// word (actor_capacity) and bound memcmp to the five adjacent words, whatever
// word count the registry holds. Any other set: memcmp alone. differ -> 1.
inline std::vector<unsigned char> check_thunk(uint64_t memcmp_address) {
    constexpr int32_t set_stride=int32_t(bank)*0x4018,spare=int32_t(spare_offset-word_offsets[0]);
    constexpr int32_t actor_stride=int32_t(actor_capacity::bank)*0x4018;
    constexpr int32_t actor_spare=int32_t(actor_capacity::spare_offset)-int32_t(actor_capacity::word_offsets[0]);
    static_assert(spare>=-128 && spare<128 && actor_spare>=-128 && actor_spare<128);
    std::vector<unsigned char> bytes{0x49,0x81,0xfe};
    for(int i=0;i<4;++i)bytes.push_back(static_cast<unsigned char>(uint32_t(set_stride)>>(8*i)));
    bytes.insert(bytes.end(),{0x75,0x0a, 0x8b,0x41,static_cast<unsigned char>(spare), 0x3b,0x42,static_cast<unsigned char>(spare),
        0x75,0x27, 0xeb,0x17, 0x49,0x81,0xfe});
    for(int i=0;i<4;++i)bytes.push_back(static_cast<unsigned char>(uint32_t(actor_stride)>>(8*i)));
    bytes.insert(bytes.end(),{0x75,0x0e, 0x8b,0x41,static_cast<unsigned char>(actor_spare), 0x3b,0x42,static_cast<unsigned char>(actor_spare),
        0x75,0x14, 0x41,0xb8,static_cast<unsigned char>(actor_capacity::native_words*4),0x00,0x00,0x00,
        0xff,0x25,0x00,0x00,0x00,0x00});
    for(int i=0;i<8;++i)bytes.push_back(static_cast<unsigned char>(memcmp_address>>(8*i)));
    bytes.insert(bytes.end(),{0xb8,0x01,0x00,0x00,0x00,0xc3});
    return bytes;
}

// Full player-state copy (dst=rcx, src=rdx) that keeps dst's five toplayer
// words: entry and the store-back, identical on both builds.
inline constexpr uint32_t copy_rva=0x10063d0,copy_store_rva=0x10064a8;
inline constexpr std::array<unsigned char,0x32> copy_entry{
    0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x41,0x56,0x41,0x57,
    0x48,0x83,0xec,0x20,0x48,0x8d,0x99,0x94,0x07,0x00,0x00,0x48,0x8b,0xc2,0x8b,0x3b,0x8b,0x73,0x04,0x8b,
    0x6b,0x08,0x44,0x8b,0x73,0x0c,0x44,0x8b,0x7b,0x10};
inline constexpr std::array<unsigned char,0x1e> copy_store{
    0x89,0x3b,0x89,0x73,0x04,0x48,0x8b,0x74,0x24,0x50,0x89,0x6b,0x08,0x48,0x8b,0x6c,0x24,0x48,0x44,0x89,
    0x73,0x0c,0x44,0x89,0x7b,0x10,0x48,0x8b,0x5c,0x24};

// playerStateFields must send privateClientFields[0..4] at the five native
// words and clientFields[0..3] at the allplayers words, each exactly once,
// and nothing that overlaps the spare word. Returns the table with the spare
// word's entry appended (named by BO3's own "clientFields[4]" string).
inline std::optional<std::vector<NetField>> extended(const std::vector<NetField>& table,uint64_t spare_name,
    const std::function<std::string(uint64_t)>& name) {
    if(table.size()!=native_count || !spare_name || name(spare_name)!="clientFields[4]")return std::nullopt;
    std::array<int,native_words> own{};
    std::array<int,allplayers_offsets.size()> shared{};
    for(const auto& field:table) {
        if(int64_t{field.offset}<int64_t{spare_offset}+4 && int64_t{field.offset}+std::max(field.size,1)>int64_t{spare_offset})return std::nullopt;
        for(uint32_t i=0;i<native_words;++i)if(field.offset==int32_t(word_offsets[i])) {
            if(field.size!=4 || field.bits!=32 || name(field.name)!="privateClientFields["+std::to_string(i)+"]")return std::nullopt;
            ++own[i];
        }
        for(size_t i=0;i<allplayers_offsets.size();++i)if(field.offset==int32_t(allplayers_offsets[i])) {
            if(field.size!=4 || field.bits!=32 || name(field.name)!="clientFields["+std::to_string(i)+"]")return std::nullopt;
            ++shared[i];
        }
    }
    for(const auto count:own)if(count!=1)return std::nullopt;
    for(const auto count:shared)if(count!=1)return std::nullopt;
    auto result=table;
    result.push_back({spare_name,int32_t(spare_offset),4,32,0});
    return result;
}
// Set 5 of a freshly initialized registry: five unused native words.
inline bool native_set(int32_t count,const std::array<Word,native_words>& native) {
    if(count!=int32_t(native_words))return false;
    for(uint32_t i=0;i<native_words;++i)if(native[i].used || native[i].offset!=word_offsets[i])return false;
    return true;
}
inline std::array<Word,words> widened() {
    std::array<Word,words> result{};
    for(uint32_t i=0;i<words;++i)result[i]={0,word_offsets[i]};
    return result;
}
}
