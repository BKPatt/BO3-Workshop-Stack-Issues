#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Clientfield set 8 ("scriptmover") gets one 32-bit word per
// lerp.clientFields entry that scriptMoverStateFields, the scriptmover
// entity-state network table, sends: four words, 128 bits. Stacked mods that
// each add scriptmover fields run out ("ClientField set scriptmover ... is out
// of space"). Every entity state already holds a fifth word,
// lerp.clientFields[4], which only actor states send and no other entity
// table uses. Appending the actor table's own entry for it to an owned copy of
// the scriptmover table, and giving set 8 that fifth word in each registry the
// engine initializes, raises the set to 160 bits on both VMs.
//
// Both the snapshot writer and reader take the table and its count from the
// descriptor at run time; the descriptor is swapped in the frontend, before
// any snapshot, and restored on unload. The startup netfield checksum is not
// recomputed: every player in a match needs the same layout, which the Stack
// network layout reports ("s"). Theater playback of older demos uses separate
// descriptors and keeps the native layout.
namespace scriptmover_capacity {
inline constexpr uint32_t bank=8,native_words=4,words=5;
inline constexpr uint32_t descriptors_rva=0x33a2fe0,descriptor_stride=0x38;
inline constexpr uint32_t scriptmover_type=6,actor_type=18;
// Native lerp-relative offsets of clientFields[0..4] (the clientfield set
// words) and their entity-state offsets (the network table entries).
inline constexpr std::array<uint32_t,words> word_offsets{0xbc,0xc0,0xc4,0xc8,0xcc};
inline constexpr std::array<int32_t,words> state_offsets{0xc4,0xc8,0xcc,0xd0,0xd4};

// BG_InitClientFields (same RVA and entry on both Steam profiles) fills the
// calling thread's registry; the bank-8 line sets four words. The word
// lookup table ("clientFields[0..4]", lerp-relative) moved between builds.
inline constexpr uint32_t init_rva=0x1343c0,bank_site_rva=0x1350af;
inline constexpr std::string_view init_entry{"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18",15};
inline constexpr std::string_view bank_site{"\xc7\x85\x60\xff\x00\x00\x08\x00\x00\x00\xc7\x85\x64\xff\x00\x00\x04\x00\x00\x00",20};
struct Profile {std::string_view game;uint32_t lookup_rva,lookup_count_rva;};
inline constexpr std::array profiles{
    Profile{"9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5",0x2fc7c70,0x2fc7c60},
    Profile{"51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323",0x2fc7b80,0x2fc7b70},
};
struct NetField {uint64_t name{};int32_t offset{},size{},bits{},hints{};};
static_assert(sizeof(NetField)==0x18);
struct Word {uint32_t used{},offset{};};
static_assert(sizeof(Word)==8);
// Registry teardown frees each set's word array through the type-2 hunk
// free, which acts only when [[array-8]] is 0xdeadbeef (its block header).
// Owned arrays therefore follow a header that points at a word that never
// holds that marker, so teardown leaves them alone.
inline const uint32_t owned_header_word=0;
template<size_t N> struct OwnedWords {
    uint64_t header{};
    std::array<Word,N> words{};
    void reset(const std::array<Word,N>& value) {header=reinterpret_cast<uint64_t>(&owned_header_word);words=value;}
};
static_assert(offsetof(OwnedWords<5>,words)==8);

inline std::string field_name(int index) {return "lerp.clientFields["+std::to_string(index)+"]";}

// The scriptmover table must send exactly the first four words and nothing
// that overlaps the fifth; the actor table must send the fifth exactly once.
// Returns the scriptmover table with the actor's entry appended.
inline std::optional<std::vector<NetField>> extended(const std::vector<NetField>& scriptmover,const std::vector<NetField>& actor,
    const std::function<std::string(uint64_t)>& name) {
    if(scriptmover.empty() || scriptmover.size()>=127)return std::nullopt;
    std::array<int,native_words> found{};
    for(const auto& field:scriptmover) {
        if(field.offset<state_offsets[4]+4 && field.offset+std::max(field.size,1)>state_offsets[4])return std::nullopt;
        for(uint32_t i=0;i<native_words;++i)if(field.offset==state_offsets[i]) {
            if(field.size!=4 || field.bits!=32 || name(field.name)!=field_name(int(i)))return std::nullopt;
            ++found[i];
        }
    }
    for(const auto count:found)if(count!=1)return std::nullopt;
    std::optional<NetField> fifth;
    for(const auto& field:actor)if(field.offset==state_offsets[4]) {
        if(fifth || field.size!=4 || field.bits!=32 || field.hints!=0 || name(field.name)!=field_name(4))return std::nullopt;
        fifth=field;
    }
    if(!fifth)return std::nullopt;
    auto result=scriptmover;result.push_back(*fifth);
    return result;
}
// The engine's lerp-relative word table must list clientFields[0..4] at the
// expected offsets, so the fifth set word addresses lerp.clientFields[4].
inline bool word_table(const std::vector<std::pair<std::string,int32_t>>& entries) {
    if(entries.size()!=words)return false;
    for(uint32_t i=0;i<words;++i)
        if(entries[i].first!="clientFields["+std::to_string(i)+"]" || entries[i].second!=int32_t(word_offsets[i]))return false;
    return true;
}
// Set 8 of a freshly initialized registry: four unused native words.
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

// Clientfield set 1 ("actor") natively has the five lerp.clientFields words
// (160 bits). Large stacks whose mods and map each add actor fields run out
// ("ClientField set actor ... is out of space"). actorEntityStateFields, the
// table all three actor entity types send, already carries the unnamed tail
// of the lerp union (lerp.u.anonymous.data[18..25]) that no actor field
// names; data[18] becomes the sixth word of the set. The network table and
// its stream are unchanged: only the word list of the registry grows, and the
// change check (see toplayer_capacity.hpp) compares the non-adjacent word.
namespace actor_capacity {
using scriptmover_capacity::NetField;
using scriptmover_capacity::Word;
inline constexpr uint32_t bank=1,native_words=5,words=6;
inline constexpr std::array<uint32_t,3> entity_types{18,19,20};
// Entity-state offset of lerp.u.anonymous.data[18] and its lerp-relative word.
inline constexpr int32_t spare_state_offset=0xa0;
inline constexpr uint32_t spare_offset=0x98;
inline constexpr std::array<uint32_t,words> word_offsets{0xbc,0xc0,0xc4,0xc8,0xcc,spare_offset};
// The actor table must send the five native words and the spare union word
// exactly once each, the latter as the unnamed 32-bit filler entry, with
// nothing else overlapping it.
inline bool sends_spare(const std::vector<NetField>& actor,const std::function<std::string(uint64_t)>& name) {
    std::array<int,native_words> found{};
    int spare{};
    for(const auto& field:actor) {
        if(field.offset==spare_state_offset) {
            if(field.size!=4 || field.bits!=32 || name(field.name)!="lerp.u.anonymous.data[18]")return false;
            ++spare;
        } else if(field.offset<spare_state_offset+4 && field.offset+std::max(field.size,1)>spare_state_offset)return false;
        for(uint32_t i=0;i<native_words;++i)if(field.offset==scriptmover_capacity::state_offsets[i]) {
            if(field.size!=4 || field.bits!=32 || name(field.name)!=scriptmover_capacity::field_name(int(i)))return false;
            ++found[i];
        }
    }
    for(const auto count:found)if(count!=1)return false;
    return spare==1;
}
// Set 1 of a freshly initialized registry: five unused native words.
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
