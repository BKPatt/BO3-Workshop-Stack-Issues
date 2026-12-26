#pragma once
#include <array>
#include <cstdint>
#include <cstring>

// Engine.UpdateModPreviewImage (Lua C function 0x1fc6780 on 24784313) calls
// 0x20cac20 / 0x20cb2e0 (21201493) with a usermap name. It loads that map's
// previewimage.png into the builtin image img_t7_mod_preview; when no file
// exists (stock maps, "" and names such as "MENU_MAP") it gives the image the
// builtin $black's texture instead: [black]+0xa8, AddRef through its vtable,
// with no null check.
//
// $black is a builtin whose header lives in the executable. A mod or map that
// ships its own $black (Girls' Frontline, Reaper Collection, many maps) swaps
// its header contents into that builtin when it links. Unloading the level
// zone after a match releases the texture the builtin then holds, leaving
// [black]+0xa8 null until the next zone that ships $black links. A frontend
// that calls UpdateModPreviewImage in that window (Reaper's lobby does on
// every lobby build) crashed at +20cad57 / +20cb417.
//
// Stack runs the engine function only while $black has a texture. A call in
// the window is kept (latest name only) and replayed at the next settled
// frontend frame once the texture is back, so the preview ends in the same
// state the engine would have produced. The fallback site is verified on both
// builds: it must load the same $black pointer this guard reads.
namespace mod_preview_fallback {
inline constexpr uint32_t function_rva(bool legacy) {return legacy?0x20cb2e0:0x20cac20;}
inline constexpr uint32_t black_image_slot_rva=0xf463990;
inline constexpr size_t texture_offset=0xa8;
// mov [rsp+20h],rsi / push rdi / sub rsp,170h
inline constexpr char entry_signature[]="\x48\x89\x74\x24\x20\x57\x48\x81\xec\x70\x01\x00\x00";
inline constexpr size_t entry_size=sizeof(entry_signature)-1;
// test rbx,rbx / jne +21h / mov rax,[rip+disp32] / xor edx,edx / mov rbx,[rax+0A8h]
inline constexpr size_t fallback_offset=0x11a;
inline constexpr std::array<unsigned char,21> fallback_pattern{
    0x48,0x85,0xdb,0x75,0x21,0x48,0x8b,0x05,0,0,0,0,0x33,0xd2,0x48,0x8b,0x98,0xa8,0x00,0x00,0x00};
inline constexpr size_t displacement_at=8,load_end=12;
// The fallback site matches and loads the slot this guard reads.
inline bool fallback_verified(const unsigned char* site,uint32_t function) {
    for(size_t i=0;i<fallback_pattern.size();++i)
        if((i<displacement_at || i>=load_end) && site[i]!=fallback_pattern[i])return false;
    int32_t displacement{};
    std::memcpy(&displacement,site+displacement_at,sizeof(displacement));
    return function+uint32_t(fallback_offset+load_end)+uint32_t(displacement)==black_image_slot_rva;
}
}
