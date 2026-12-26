#pragma once
#include <windows.h>
#include <cstdint>
#include <mutex>
#include <vector>

namespace package_memory {
// Separate CPU package blocks are reclaimed only after their native hunk has
// been popped. Existing arena positions and asset pointers never move.
class Storage {
    struct Block {uint32_t hunk;void* address;size_t bytes;};
    std::mutex mutex;
    std::vector<Block> blocks;
    size_t bytes_{};
public:
    template<class Allocate, class Free>
    void* allocate(uint32_t count,size_t bytes,size_t alignment,Allocate alloc,Free free) {
        if(!count || !bytes || (alignment!=0x8000 && alignment!=0x10000) || bytes>SIZE_MAX-0xffff)return nullptr;
        std::lock_guard lock(mutex);
        if(bytes_>SIZE_MAX-bytes)return nullptr;
        void* address=alloc((bytes+0xffff)&~size_t{0xffff});
        if(!address)return nullptr;
        if(reinterpret_cast<uintptr_t>(address)&(alignment-1)) {free(address);return nullptr;}
        try {blocks.push_back({count-1,address,bytes});}
        catch(...) {free(address);return nullptr;}
        bytes_+=bytes;return address;
    }
    template<class Free> size_t retire(uint32_t count,Free free) {
        std::lock_guard lock(mutex);
        size_t released{};
        for(auto it=blocks.begin();it!=blocks.end();) {
            if(it->hunk>=count) {
                free(it->address);released+=it->bytes;bytes_-=it->bytes;it=blocks.erase(it);
            } else ++it;
        }
        return released;
    }
    size_t bytes() {std::lock_guard lock(mutex);return bytes_;}
};
}
