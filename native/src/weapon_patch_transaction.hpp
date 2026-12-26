#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace weapon_patch {
inline constexpr size_t max_sites=4096;
struct Edit {
    uint32_t rva{};
    uint8_t size{};
    std::array<unsigned char,15> original{},replacement{};
};
enum class Error { none, invalid_manifest, active, unreadable, changed_bytes, write_failed };

// Prepare edits and storage before suspending engine threads. This transaction
// allocates nothing and accepts only the complete original profile. Matching
// instruction masks from another patch do not prove that its relocated tables
// have the same addresses, lifetime, or layout.
struct Transaction {
    std::array<bool,max_sites> owned{};
    Error error{Error::none};
    uint32_t failed_rva{};
    bool rollback_ok{true};
    size_t applied{};

    static bool valid(std::span<const Edit> edits) {
        if(edits.empty() || edits.size()>max_sites)return false;
        uint64_t end=0;
        for(const auto& edit:edits) {
            if(!edit.size || edit.size>edit.original.size() || edit.rva<end ||
               !memcmp(edit.original.data(),edit.replacement.data(),edit.size))return false;
            end=uint64_t{edit.rva}+edit.size;
            if(end>UINT32_MAX)return false;
        }
        return true;
    }
    template<class Read,class Write> bool restore(std::span<const Edit> edits,Read& read,Write& write) {
        if(!valid(edits))return false;
        bool ok=true;
        std::array<unsigned char,15> bytes{};
        for(size_t i=edits.size();i-->0;)if(owned[i]) {
            const auto& edit=edits[i];
            if(!read(edit.rva,bytes.data(),edit.size))ok=false;
            else if(!memcmp(bytes.data(),edit.original.data(),edit.size))owned[i]=false;
            else if(!memcmp(bytes.data(),edit.replacement.data(),edit.size) &&
                    write(edit.rva,edit.original.data(),edit.size))owned[i]=false;
            else ok=false;
        }
        return ok;
    }
    template<class Read,class Write> bool apply(std::span<const Edit> edits,Read& read,Write& write) {
        for(bool value:owned)if(value){error=Error::active;return false;}
        error=Error::none;failed_rva=0;applied=0;rollback_ok=true;
        if(!valid(edits)){error=Error::invalid_manifest;return false;}
        std::array<unsigned char,15> bytes{};
        for(const auto& edit:edits) {
            if(!read(edit.rva,bytes.data(),edit.size)) {
                error=Error::unreadable;failed_rva=edit.rva;return false;
            }
            if(memcmp(bytes.data(),edit.original.data(),edit.size)) {
                error=Error::changed_bytes;failed_rva=edit.rva;return false;
            }
        }
        for(size_t i=0;i<edits.size();++i) {
            const auto& edit=edits[i];
            owned[i]=true;
            if(!write(edit.rva,edit.replacement.data(),edit.size)) {
                error=Error::write_failed;failed_rva=edit.rva;
                rollback_ok=restore(edits,read,write);return false;
            }
            ++applied;
        }
        return true;
    }
};
}
