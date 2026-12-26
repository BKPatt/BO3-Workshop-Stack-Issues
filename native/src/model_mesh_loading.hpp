#pragma once
#include "model_mesh_storage.hpp"
#include <bit>

namespace model_mesh_loading {
struct Callbacks {
    int(*setting)(void*);
    void** setting_cell;
    int(*enumerate)(int,void**,int);
    int8_t(*last_lod)(void*);
    bool(*streamed)(void*);
    void(*release)(void*,int);
    const uint32_t* capacity;
};

// Translation of the fully guarded native 0x1d03b40 routine. Its only storage
// change is a pointer scratch array sized for the full encoded model range.
// Keeping it on the native thread's stack avoids heap ownership across ERR_DROP.
inline void refresh_lods(const Callbacks* callbacks) {
    void* headers[model_mesh_storage::model_slots];
    const int setting=callbacks->setting(*callbacks->setting_cell);
    if(!setting)return;
    const auto count=callbacks->enumerate(4,headers,static_cast<int>(*callbacks->capacity));
    for(int n=0;n<count;++n) {
        const auto last=callbacks->last_lod(headers[n]);
        // Reproduce the native DWORD subtraction, byte narrowing and signed
        // byte comparisons without signed C++ integer overflow.
        const auto difference=std::bit_cast<int32_t>(static_cast<uint32_t>(static_cast<int32_t>(last))-
            static_cast<uint32_t>(setting));
        auto lod=static_cast<int8_t>(difference<=1?1:static_cast<uint8_t>(difference));
        while(lod<=last) {
            void* mesh{};
            std::memcpy(&mesh,static_cast<unsigned char*>(headers[n])+0x88+static_cast<ptrdiff_t>(lod)*8,8);
            if(callbacks->streamed(mesh))callbacks->release(mesh,1);
            lod=static_cast<int8_t>(static_cast<uint8_t>(lod)+1);
        }
    }
}
}
