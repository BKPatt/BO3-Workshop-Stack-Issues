#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace zone_index_migration {
inline constexpr size_t entry_size=32,original_slots=0x26400;
inline constexpr uint32_t pool_rva=0x9448b80,free_head_rva=0x9448b70,allocated_rva=0x939194c;
struct Entry {uint32_t index,padding,zone;};

// Padding at +4 belongs to the free-list pointer until the native entry is
// allocated. Capture the complete list before selecting live records. All
// allocation happens in prepare(), before the caller pauses engine threads.
class Migration {
    std::vector<unsigned char> snapshot_,free_;
    std::vector<Entry> entries_;
    size_t count_{};
    uintptr_t address_{};
    bool captured_{},active_{};
public:
    bool prepare(size_t slots=original_slots) {
        if(slots<2 || slots>UINT32_MAX || slots>SIZE_MAX/entry_size)return false;
        snapshot_.resize(slots*entry_size);free_.resize(slots);entries_.resize(slots-1);
        return true;
    }
    bool capture(std::span<const unsigned char> pool,uintptr_t address,uintptr_t head,uint32_t allocated) {
        if(active_)return false;
        captured_=false;count_=0;
        const auto slots=free_.size();
        if(pool.size()!=snapshot_.size() || slots<2 || allocated>=slots ||
            !address || address>UINTPTR_MAX-pool.size())return false;
        memcpy(snapshot_.data(),pool.data(),pool.size());
        std::fill(free_.begin(),free_.end(),static_cast<unsigned char>(0));
        size_t free_count=0;
        while(head) {
            if(head<address+entry_size || head>=address+pool.size() || (head-address)%entry_size)return false;
            const auto index=(head-address)/entry_size;
            if(free_[index])return false;
            free_[index]=1;++free_count;
            memcpy(&head,snapshot_.data()+index*entry_size,sizeof(head));
        }
        if(free_count+allocated!=slots-1)return false;
        for(size_t index=1;index<slots;++index)if(!free_[index]) {
            const auto* record=snapshot_.data()+index*entry_size;
            uint32_t type{},padding{};uintptr_t header{};
            memcpy(&type,record,4);memcpy(&padding,record+4,4);memcpy(&header,record+8,8);
            if(type>=103 || !header || record[16]>64)return false;
            entries_[count_++]={static_cast<uint32_t>(index),padding,record[16]};
        }
        if(count_!=allocated)return false;
        address_=address;captured_=true;return true;
    }
    // Activation and rollback are startup transactions under the same pause.
    // Do not roll back this layout after native code has resumed using it.
    bool activate(std::span<unsigned char> pool) {
        if(!captured_ || active_ || pool.size()!=snapshot_.size() ||
            memcmp(pool.data(),snapshot_.data(),pool.size()))return false;
        for(const auto& entry:entries())memcpy(pool.data()+entry.index*entry_size+4,&entry.zone,4);
        active_=true;return true;
    }
    bool restore(std::span<unsigned char> pool) {
        if(!active_ || pool.size()!=snapshot_.size())return false;
        // Check ownership of every affected record before restoring any byte.
        for(const auto& entry:entries()) {
            const auto offset=entry.index*entry_size;
            uint32_t zone{};memcpy(&zone,pool.data()+offset+4,4);
            if(zone!=entry.zone || memcmp(pool.data()+offset,snapshot_.data()+offset,4) ||
                memcmp(pool.data()+offset+8,snapshot_.data()+offset+8,24))return false;
        }
        for(const auto& entry:entries())memcpy(pool.data()+entry.index*entry_size+4,&entry.padding,4);
        active_=false;return true;
    }
    std::span<const Entry> entries() const{return {entries_.data(),count_};}
    uintptr_t address() const{return address_;}
    bool active() const{return active_;}
};
}
