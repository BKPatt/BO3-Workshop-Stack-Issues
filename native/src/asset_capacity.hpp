#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <vector>

namespace asset_capacity {
struct Pool {
    void* original;
    uint32_t item_size;
    int32_t capacity;
    uint32_t singleton;
    int32_t allocated;
    void* free_head;
};
static_assert(sizeof(Pool)==32);
static_assert(offsetof(Pool,free_head)==24);
// Pointer-addressed headers with identical native initializers on both builds.
// Retain every original address and extend only their native free list. Pools
// with direct indexed consumers stay separate; this
// does not alter independent precache, wire-format or script VM bounds.
struct Layout {int type;uint32_t size;};
inline constexpr std::array layouts{
    Layout{0,120}, // physpreset
    Layout{1,1680}, // physconstraints
    Layout{2,48}, // destructibledef
    Layout{3,248}, // xanimparts
    Layout{7,24}, // compute_shader_set
    Layout{8,112}, // technique_set
    Layout{10,139440}, // sound; growth gated on the coordinated bank table
    Layout{11,24}, // sound_patch
    Layout{12,720}, // clipmap
    Layout{13,136}, // comworld
    Layout{14,80}, // gameworld
    Layout{15,72}, // map_ents
    Layout{17,40}, // light_def
    Layout{18,536}, // lensflare_def
    Layout{20,56}, // font
    Layout{21,32}, // fonticon
    Layout{22,16}, // localize_entry
    Layout{23,768}, // weapon
    Layout{27,1056}, // cgmedia
    Layout{28,1096}, // playersounds
    Layout{29,152}, // playerfx
    Layout{30,240}, // sharedweaponsounds
    Layout{31,544}, // attachment
    Layout{32,2112}, // attachment_unique
    Layout{33,24}, // weapon_camo
    Layout{34,40}, // customization_table
    Layout{35,24}, // customization_table_fe_images
    Layout{36,48}, // customization_table_color
    Layout{37,120}, // snddriver_globals
    Layout{38,144}, // fx
    Layout{39,24}, // tagfx
    Layout{40,168}, // new_lensflare_def
    Layout{41,24}, // impact_fx
    Layout{42,32}, // impact_sound
    Layout{43,144}, // player_character
    Layout{44,2352}, // aitype
    Layout{45,624}, // character
    Layout{46,408}, // xmodelalias
    Layout{47,24}, // rawfile
    Layout{48,32}, // stringtable
    Layout{49,56}, // structured_table
    Layout{50,48}, // leaderboard
    Layout{51,96}, // ddl
    Layout{52,88}, // glasses
    Layout{53,72}, // texturelist
    Layout{54,24}, // scriptparsetree
    Layout{55,24}, // keyvaluepairs
    Layout{56,2728}, // vehicledef
    Layout{57,104}, // addon_map_ents
    Layout{58,152}, // tracer
    Layout{59,24}, // slug
    Layout{60,328}, // surfacefx_table
    Layout{61,168}, // surfacesounddef
    Layout{62,64}, // footstep_table
    Layout{63,536}, // entityfximpacts
    Layout{64,272}, // entitysoundimpacts
    Layout{65,768}, // zbarrier
    Layout{66,984}, // vehiclefxdef
    Layout{67,4096}, // vehiclesounddef
    Layout{69,48}, // scriptbundle
    Layout{70,32}, // scriptbundlelist
    Layout{71,64}, // rumble
    Layout{72,488}, // bulletpenetration
    Layout{73,96}, // locdmgtable
    Layout{74,816}, // aimtable
    Layout{75,24}, // animselectortableset
    Layout{76,24}, // animmappingtable
    Layout{77,56}, // animstatemachine
    Layout{78,40}, // behaviortree
    Layout{79,32}, // behaviorstatemachine
    Layout{80,131104}, // ttf; native loader addresses the complete header by pointer
    Layout{82,576}, // light_description
    Layout{83,176}, // shellshock
    Layout{84,168}, // xcam
    Layout{85,24}, // bg_cache
    Layout{86,128}, // texture_combo
    Layout{87,536}, // flametable
    Layout{88,32}, // bitfield
    Layout{89,24}, // attachment_cosmetic_variant
    Layout{90,40}, // maptable
    Layout{91,24}, // maptable_loading_images
    Layout{92,48}, // medal
    Layout{93,24}, // medaltable
    Layout{94,112}, // objective
    Layout{95,24}, // objective_list
    Layout{97,104}, // navmesh
    Layout{98,72}, // navvolume
    Layout{99,24}, // binaryhtml
    Layout{100,112}, // laser
    Layout{101,688}, // beam
    Layout{102,40}, // streamer_hint
};
inline uint32_t header_size(int type) {
    for(const auto layout:layouts)if(layout.type==type)return layout.size;
    return 0;
}
inline bool supported(int type,uint32_t size) {return size && header_size(type)==size;}
inline bool supported_size(uint32_t size) {
    for(const auto layout:layouts)if(layout.size==size)return true;
    return false;
}
inline void* allocate_headers(int type,size_t bytes) noexcept {
    const auto size=header_size(type);
    if(!size || !bytes || bytes%size)return nullptr;
    auto block=static_cast<unsigned char*>(std::calloc(1,bytes));
    if(!block)return nullptr;
    // The native new-lensflare static constructor starts with zeroed storage,
    // then sets its final enum to 2. Other currently enabled layouts have no
    // nonzero defaults. Select by type: xcam also has 168-byte headers.
    if(type==40)for(size_t offset=0;offset<bytes;offset+=size)
        *reinterpret_cast<uint32_t*>(block+offset+160)=2;
    return block;
}
inline size_t growth_bytes(const Pool& pool,uint64_t available_physical,uint64_t available_commit,uint64_t total_physical) {
    (void)available_physical;
    if(pool.singleton || !pool.original || pool.free_head || pool.capacity<=0 ||
       pool.allocated!=pool.capacity || !supported_size(pool.item_size))return 0;
    // MEMORYSTATUSEX::ullAvailPhys excludes reclaimable Windows Standby file
    // cache and routinely drops below 1 GiB during .ff/.xpak streaming even
    // when several GiB of Standby RAM and commit charge remain available.
    const uint64_t reserve=std::min<uint64_t>(1024ull*1024*1024,total_physical/8);
    if(available_commit<=reserve)return 0;
    // Grow only the exhausted pool, by 50% (at least 128 headers). Leave system
    // headroom and consume at most one eighth of the currently available budget.
    const auto room=(available_commit-reserve)/8;
    const auto wanted=std::max<int64_t>(128,pool.capacity/2);
    const auto count=std::min<uint64_t>({static_cast<uint64_t>(wanted),room/pool.item_size,
        static_cast<uint64_t>(std::numeric_limits<int32_t>::max()-pool.capacity)});
    return static_cast<size_t>(count*pool.item_size);
}
struct Free {void operator()(void* p) const noexcept {std::free(p);}};
class Storage {
    std::vector<std::unique_ptr<void,Free>> blocks;
public:
    size_t committed{};
    template<class Allocate>
    bool grow(Pool& pool,size_t bytes,Allocate allocate) noexcept {
        if(!bytes || !supported_size(pool.item_size) || bytes%pool.item_size || pool.singleton || pool.free_head ||
           !pool.original || pool.capacity<=0 || pool.allocated!=pool.capacity ||
           bytes/pool.item_size>static_cast<size_t>(std::numeric_limits<int32_t>::max()-pool.capacity) ||
           bytes>std::numeric_limits<size_t>::max()-committed)return false;
        std::unique_ptr<void,Free> block(allocate(bytes));
        if(!block)return false;
        auto start=static_cast<unsigned char*>(block.get());
        for(size_t offset=0;offset<bytes;offset+=pool.item_size)
            *reinterpret_cast<void**>(start+offset)=offset+pool.item_size<bytes?start+offset+pool.item_size:nullptr;
        try {blocks.push_back(std::move(block));}catch(...){return false;}
        // Keep every original/live address intact. Only add a new free-list
        // segment; the game's allocator/free path continues owning each item.
        pool.capacity+=static_cast<int32_t>(bytes/pool.item_size);
        pool.free_head=start;
        committed+=bytes;
        return true;
    }
    bool grow(Pool& pool,size_t bytes) noexcept {
        return grow(pool,bytes,[](size_t n){return std::calloc(1,n);});
    }
    template<class Allocate>
    bool grow_with_fallback(Pool& pool,size_t bytes,Allocate allocate) noexcept {
        if(!supported_size(pool.item_size) || bytes%pool.item_size)return false;
        for(size_t count=bytes/pool.item_size;count;count=count==1?0:std::max<size_t>(1,count/2)) {
            if(grow(pool,count*pool.item_size,allocate))return true;
        }
        return false;
    }
    bool grow_with_fallback(Pool& pool,size_t bytes) noexcept {
        return grow_with_fallback(pool,bytes,[](size_t n){return std::calloc(1,n);});
    }
    bool grow_with_fallback(Pool& pool,size_t bytes,int type) noexcept {
        if(!supported(type,pool.item_size))return false;
        return grow_with_fallback(pool,bytes,[type](size_t n){return allocate_headers(type,n);});
    }
};
}
