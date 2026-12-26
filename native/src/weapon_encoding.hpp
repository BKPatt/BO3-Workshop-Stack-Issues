#pragma once
#include <array>
#include <cstdint>
#include <optional>

namespace weapon_encoding {
inline constexpr unsigned attachment_count=8;
inline constexpr unsigned attachment_bits=6;
inline constexpr unsigned original_index_bits=9;
inline constexpr unsigned expanded_index_bits=16;

// The extended representation keeps the native eight-byte value and every
// attachment field. Runtime readers/writers must migrate together; using this
// codec alone does not make the original executable accept extended indices.
template<unsigned IndexBits> struct Codec {
    static_assert(IndexBits==original_index_bits || IndexBits==expanded_index_bits);
    static constexpr unsigned index_bits=IndexBits;
    static constexpr unsigned slots=1u<<index_bits;
    static constexpr uint64_t index_mask=slots-1;
    static constexpr unsigned used_bits=index_bits+attachment_count*attachment_bits;
    static constexpr uint64_t value_mask=~uint64_t{0}>>(64-used_bits);
    using Attachments=std::array<unsigned,attachment_count>;

    static constexpr unsigned index(uint64_t value) {return static_cast<unsigned>(value&index_mask);}
    static constexpr unsigned attachment(uint64_t value,unsigned slot) {
        return slot<attachment_count?static_cast<unsigned>((value>>(index_bits+slot*attachment_bits))&63):0;
    }
    static constexpr bool canonical(uint64_t value) {return !(value&~value_mask);}
    static constexpr std::optional<uint64_t> pack(unsigned id,const Attachments& attachments={}) {
        if(id>=slots)return std::nullopt;
        uint64_t value=id;
        for(unsigned i=0;i<attachment_count;++i) {
            if(attachments[i]>=64)return std::nullopt;
            value|=uint64_t{attachments[i]}<<(index_bits+i*attachment_bits);
        }
        return value;
    }
    static constexpr std::optional<uint64_t> replace_index(uint64_t value,unsigned id) {
        if(!canonical(value) || id>=slots)return std::nullopt;
        return (value&~index_mask)|id;
    }
};
using Original=Codec<original_index_bits>;
using Expanded=Codec<expanded_index_bits>;

template<class From,class To> constexpr std::optional<uint64_t> convert(uint64_t value) {
    if(!From::canonical(value))return std::nullopt;
    typename To::Attachments attachments{};
    for(unsigned i=0;i<attachment_count;++i)attachments[i]=From::attachment(value,i);
    return To::pack(From::index(value),attachments);
}
static_assert(Expanded::slots==65536 && Expanded::used_bits==64);
}
