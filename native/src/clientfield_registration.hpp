#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace clientfield_registration {

// One native server field owns one string reference and one wire-layout slot.
// Compatible declarations from independent providers may share that resource;
// an initializer repeating its own registration is still a native error.
inline constexpr size_t bank_count=14, fields_per_bank=2048;
struct Field {
    uintptr_t callback{}, pending{}, auxiliary{};
    uint32_t name{}, offset{}, mask{};
    uint8_t bit_offset{}, type{}, negative_version{}, bank{};
    uint32_t bits{}, version{};
    uint8_t host{}, zero_on_new{};
    std::array<uint8_t,6> padding{};
    bool operator==(const Field&) const = default;
};
static_assert(sizeof(Field)==56 && offsetof(Field,name)==24 && offsetof(Field,bits)==40);

struct Definition {
    uint32_t bank{}, name{};
    int32_t version{};
    uint32_t bits{};
    uint8_t type{};
    uintptr_t callback{};
    bool host{}, zero_on_new{};
};
inline bool matches(const Field& field,const Definition& incoming) noexcept {
    // These are server registrations. Client callbacks retain the engine's
    // own version/ownership policy and are never replaced by this adapter.
    // The version only says which game revision introduced the field: two
    // mods built against different revisions of the same field (UEM's
    // tesla_death_fx_veh is 10000, T6MOD's is 1) declare the same wire layout.
    // The field keeps the first registration's version; its sign must agree.
    if(incoming.bank>=bank_count || !incoming.name || incoming.bits<1 || incoming.bits>32 ||
       incoming.version==INT32_MIN || incoming.callback || incoming.host || incoming.zero_on_new)return false;
    return field.name==incoming.name && field.bank==incoming.bank && field.bits==incoming.bits &&
        bool(field.negative_version)==(incoming.version<0) && field.type==incoming.type &&
        !field.callback && !field.host && !field.zero_on_new;
}

// Indexed by the native bank and slot, so repeated map loads cannot grow this
// bookkeeping. Every successful native registration replaces the slot's record,
// including registrations for which no Workshop provider could be established.
class Ownership {
public:
    struct Record {uintptr_t address{};uint64_t provider{};Field field{};std::vector<uint64_t> shared;};
    void remember(size_t bank,size_t slot,uintptr_t address,uint64_t provider,const Field& field) noexcept {
        if(bank<bank_count && slot<fields_per_bank)records_[bank][slot]={address,provider,field,{}};
    }
    bool share(size_t bank,size_t slot,uintptr_t address,uint64_t provider,
        const Field& current,const Definition& incoming,bool finalized) noexcept {
        if(finalized || bank>=bank_count || slot>=fields_per_bank || !address || !provider ||
           bank!=incoming.bank || !matches(current,incoming))return false;
        auto& previous=records_[bank][slot];
        if(previous.address!=address || !previous.provider || previous.provider==provider || previous.field!=current ||
           previous.shared.size()>=64)return false;
        for(const auto seen:previous.shared)if(seen==provider)return false;
        try {previous.shared.push_back(provider);}catch(...) {return false;}
        return true;
    }
    uint64_t owner(size_t bank,size_t slot) const noexcept {
        return bank<bank_count && slot<fields_per_bank?records_[bank][slot].provider:0;
    }
    void clear() noexcept {for(auto& bank:records_)for(auto& record:bank)record={};}
private:
    std::array<std::array<Record,fields_per_bank>,bank_count> records_{};
};
}
