#pragma once
#include <cstdint>
#include <cstring>

// Community clients (BOIII family) replace BO3's 128-record installed-mods
// pool with their own larger pool and redirect the engine's lookup functions
// to it. The pool layout stays the engine's: a 32-bit count, 4 padding bytes,
// then contiguous records. Locate a client-owned pool from one record that the
// engine lookup returned, and accept it only when every record in it is found
// again by the same lookup. No client binary or version is named.
namespace mod_catalog {
inline constexpr uintptr_t header_size=8;
inline constexpr uint32_t max_records=65536;

// by_id(publisher id) returns the record the engine lookup resolves, or null.
template<class Record,class ById> bool verify(uintptr_t header,uint32_t count,ById&& by_id) {
    const auto records=reinterpret_cast<const Record*>(header+header_size);
    for(uint32_t i=0;i<count;++i) {
        const auto& record=records[i];
        if(!record.publisher_id[0] || strnlen(record.publisher_id,sizeof(record.publisher_id))==sizeof(record.publisher_id))return false;
        // A client may list the same id twice (Workshop and mods folder); the
        // lookup then returns the first, which must be in this pool too.
        const Record* found=by_id(record.publisher_id);
        if(!found || found<records || found>=records+count ||
           strncmp(found->publisher_id,record.publisher_id,sizeof(record.publisher_id)))return false;
    }
    return true;
}
// Returns the address of the pool's count field, or 0. readable(address, size)
// must confirm committed, readable memory before any byte is read.
template<class Record,class ById,class Readable>
uintptr_t locate(const Record* known,uint32_t count,ById&& by_id,Readable&& readable) {
    if(!known || !count || count>max_records)return 0;
    const auto address=reinterpret_cast<uintptr_t>(known);
    for(uint32_t index=0;index<count;++index) {
        const auto offset=header_size+uintptr_t(index)*sizeof(Record);
        if(address<offset)break;
        const auto header=address-offset;
        if(!readable(header,header_size+uintptr_t(count)*sizeof(Record)))continue;
        uint32_t stored{};memcpy(&stored,reinterpret_cast<const void*>(header),sizeof(stored));
        if(stored==count && verify<Record>(header,count,by_id))return header;
    }
    return 0;
}
}
