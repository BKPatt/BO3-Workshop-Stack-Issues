#pragma once
#include <array>
#include <cstdint>
#include <cstring>

// BO3 packs the masks of some effect materials into a per-map BC4 atlas
// image (zm_prototype_BC4_combo, zm_zod_BC4_combo, ...). The packer (0x1d0ef60,
// once per frame from 0x1d0eac2) calls 0x1cab100 for each new source image,
// which jumps to 0x1cab1f0. That function reads the atlas's texture
// ([atlas+0xa8]) and the source image's texture ([source+0xa8]) and calls
// through each texture's vtable with no null check.
//
// Stock effect masks (fxt_gel_splat_*_mask) are resident images, so their
// texture always exists. Spiritual Invasion ships its own fxt_gel_splat_mask
// and fxt_gel_splat_full_mask as streamed images (three XPAK parts). A
// streamed image gets its texture only when its data has streamed in, so a
// gel effect drawn before that crashed the packer at +1cab32f (seen with All-
// around Enhancement + Spiritual Invasion on Nacht and Shadows of Evil, on
// published 1.2.5 too; the source image was Spiritual's, active over the
// stashed stock copy).
//
// Stack runs the copy only while both images have a texture. A skipped copy
// leaves that atlas region as it was, so the effect shows without its mask
// detail instead of crashing. The function is byte-identical on both Steam
// builds; the entry, the tail jump and both texture reads are verified before
// it is hooked, otherwise it is left alone.
namespace atlas_copy_guard {
inline constexpr uint32_t function_rva=0x1cab100;
inline constexpr uint32_t copy_rva=0x1cab1f0;
inline constexpr size_t texture_offset=0xa8;
// mov [rsp+8],rbx / mov [rsp+10h],rbp / mov [rsp+18h],rsi / push rdi / sub rsp,70h
inline constexpr char entry_signature[]="\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x70";
inline constexpr size_t entry_size=sizeof(entry_signature)-1;
// ... mov rsp,r11 / pop rdi / jmp copy_rva
inline constexpr uint32_t tail_rva=0x1cab1d9;
inline constexpr std::array<unsigned char,10> tail{0x20,0x49,0x8b,0xe3,0x5f,0xe9,0x0d,0x00,0x00,0x00};
// In the copy: mov rcx,[rbx+0A8h] (atlas, rdx at entry) / mov rax,[rcx] /
// lea rdx,[rbp-51h] / call [rax+38h] / mov rax,[rbp-49h] (source, sixth
// argument) / mov rcx,[rax+0A8h] / mov rax,[rcx]
inline constexpr uint32_t reads_rva=0x1cab313;
inline constexpr std::array<unsigned char,31> reads{
    0x48,0x8b,0x8b,0xa8,0x00,0x00,0x00,0x48,0x8b,0x01,0x48,0x8d,0x55,0xaf,0xff,0x50,0x38,
    0x48,0x8b,0x45,0xb7,0x48,0x8b,0x88,0xa8,0x00,0x00,0x00,0x48,0x8b,0x01};
// The tail jump reaches the copy function.
inline bool tail_verified(const unsigned char* site) {
    if(std::memcmp(site,tail.data(),tail.size()))return false;
    int32_t displacement{};
    std::memcpy(&displacement,site+6,sizeof(displacement));
    return tail_rva+uint32_t(tail.size())+uint32_t(displacement)==copy_rva;
}
inline bool reads_verified(const unsigned char* site) {return !std::memcmp(site,reads.data(),reads.size());}
}
