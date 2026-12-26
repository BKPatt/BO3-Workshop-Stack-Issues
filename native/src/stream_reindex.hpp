#pragma once
#include <array>
#include <cstdint>
#include <cstring>

// BO3 resolves each streamed image/mesh part's XPAK location only in its
// stream reindex, which runs after each zone load or unload. DB's promotion
// pass (which re-sorts every same-named stash chain and swaps the winning
// revision's header contents into the active header) can run after the last
// reindex of a load batch: with many providers, a mod's core_mod image is
// active while its zm_mod copy loads, and the zm_mod copy is promoted only
// when the batch finishes. The promoted header has unresolved part locations,
// the next request finds no XPAK data, and the native missing-data path
// removes the image's parts for good: the texture stays blank and a later
// level load never reaches full streaming progress.
//
// Wherever the engine itself promotes outside a load (0x21f6450), it calls
// the reindex helper right after. Here a promotion only marks a reindex as
// pending, and Stack runs the helper's sequence at the next settled frontend
// frame: enter the stream section, take the stream lock, wait for streaming
// to idle, reindex, release. Its call targets are read from the helper's
// complete verified bytes.
//
// The DB thread's zone load (0x13ef6f0) holds the same lock while loading but
// reindexes after releasing it, still inside its stream section. The engine's
// own helper calls never coincide with a zone load; Stack's frame can (a
// level's zones are queued in the same frame the frontend settles), and two
// concurrent reindexes corrupt the index. So the reindex runs only while
// holding the lock with no zone queued and no other thread in a stream
// section; otherwise it stays pending for a later frame. A load that starts
// meanwhile blocks on the lock before touching the index.
namespace stream_reindex {
inline constexpr uint32_t promote_rva=0x1423dc0,reindex_sync_rva=0x14245f0;
inline constexpr std::array<unsigned char,82> reindex_sync_21201493{
    0x48,0x83,0xec,0x28,0xe8,0x17,0xf4,0x8d,0x00,0x48,0x8b,0x0d,0x60,0xd3,0xf6,0x07,0xe8,0x9b,0x94,0x8d,0x00,0xe8,0xa6,0xe2,
    0xcf,0x00,0x84,0xc0,0x74,0x15,0x66,0x90,0xb9,0x01,0x00,0x00,0x00,0xe8,0xf6,0x73,0xd0,0x00,0xe8,0x91,0xe2,0xcf,0x00,0x84,
    0xc0,0x75,0xed,0xe8,0xe8,0x0b,0x1b,0x01,0x48,0x8b,0x0d,0x31,0xd3,0xf6,0x07,0xe8,0xfc,0x96,0x8d,0x00,0xe8,0x47,0xb2,0x84,
    0x00,0x48,0x83,0xc4,0x28,0xe9,0xae,0xf3,0x8d,0x00};
inline constexpr std::array<unsigned char,82> reindex_sync_24784313{
    0x48,0x83,0xec,0x28,0xe8,0x17,0xf4,0x8d,0x00,0x48,0x8b,0x0d,0x60,0xd3,0xf6,0x07,0xe8,0x9b,0x94,0x8d,0x00,0xe8,0xe6,0xdb,
    0xcf,0x00,0x84,0xc0,0x74,0x15,0x66,0x90,0xb9,0x01,0x00,0x00,0x00,0xe8,0x36,0x6d,0xd0,0x00,0xe8,0xd1,0xdb,0xcf,0x00,0x84,
    0xc0,0x75,0xed,0xe8,0x28,0x05,0x1b,0x01,0x48,0x8b,0x0d,0x31,0xd3,0xf6,0x07,0xe8,0xfc,0x96,0x8d,0x00,0xe8,0x47,0xb2,0x84,
    0x00,0x48,0x83,0xc4,0x28,0xe9,0xae,0xf3,0x8d,0x00};
inline const std::array<unsigned char,82>& reindex_sync_bytes(bool legacy) {
    return legacy?reindex_sync_21201493:reindex_sync_24784313;
}
// Positions inside the helper: rel32 calls/jump and the stream lock load.
inline constexpr size_t begin_call=4,lock_load=9,lock_call=16,busy_call=21,sleep_call=37,reindex_call=51,unlock_call=63,
    after_call=68,end_jump=77;
inline constexpr uint32_t branch_target(const std::array<unsigned char,82>& b,size_t at) {
    const uint32_t rel=b[at+1]|b[at+2]<<8|b[at+3]<<16|uint32_t(b[at+4])<<24;
    return reindex_sync_rva+uint32_t(at)+5+rel;
}
inline constexpr uint32_t lock_global(const std::array<unsigned char,82>& b) {
    const uint32_t disp=b[lock_load+3]|b[lock_load+4]<<8|b[lock_load+5]<<16|uint32_t(b[lock_load+6])<<24;
    return reindex_sync_rva+uint32_t(lock_load)+7+disp;
}
// The stream section's end (lock dec of the active-section count) and the
// zone-queue test (pending zone count == 0), identical on both builds.
inline constexpr std::array<unsigned char,8> section_end{0xf0,0xff,0x0d,0xfd,0x46,0x99,0x0e,0xc3};
inline constexpr uint32_t section_count_rva=0x1d039f0+7+0x0e9946fd;
inline constexpr uint32_t zones_idle_rva=0x13ef430;
inline constexpr std::array<unsigned char,14> zones_idle{0x8b,0x0d,0x02,0xdf,0xf9,0x07,0x33,0xc0,0x85,0xc9,0x0f,0x94,0xc0,0xc3};
inline constexpr uint32_t pending_zones_rva=zones_idle_rva+6+0x07f9df02;
static_assert(branch_target(reindex_sync_21201493,end_jump)==0x1d039f0 && branch_target(reindex_sync_24784313,end_jump)==0x1d039f0);
static_assert(branch_target(reindex_sync_21201493,reindex_call)==0x25d5210 && branch_target(reindex_sync_24784313,reindex_call)==0x25d4b50);
static_assert(lock_global(reindex_sync_21201493)==0x9391960 && lock_global(reindex_sync_24784313)==0x9391960);
static_assert(section_count_rva==0x106980f4 && pending_zones_rva==0x938d338);
// The promotion pass's prologue, identical on both builds (hook signature).
inline constexpr char promote_signature[]="\x48\x8b\xc4\x41\x54\x41\x56\x41\x57\x48\x83\xec\x50";
inline constexpr size_t promote_signature_size=sizeof(promote_signature)-1;
// Promotion also swaps stashed material revisions into active headers, with
// the draw-surface key of the revision's last sort. The sorted material index
// in it then names another material, and its surfaces draw with that one's
// technique ("Vertex type ... doesn't have the information used by shader").
// DB marks the renderer's material sort dirty after loading materials, not
// after promotion. This leaf (identical on both builds) sets that flag, which
// the renderer checks at its next safe point before re-sorting.
inline constexpr uint32_t dirty_sort_rva=0x1cc85d0;
inline constexpr std::array<unsigned char,8> dirty_sort{0xc6,0x05,0xa9,0xb3,0x79,0x0d,0x01,0xc3};
static_assert(dirty_sort_rva+7+0x0d79b3a9==0xf463980);
}
