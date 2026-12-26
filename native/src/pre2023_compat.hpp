#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>
#include "near_memory.hpp"
#include "paused_threads.hpp"

// Pre-March-2023 Steam executable (build 10631950, SHA-256 66b95eb4...) runtime
// integrity compatibility. Standalone Steam launches have 1,219 unpatched Arxan
// basic-block checksum-store sites (967 intact + 252 split) that must sync
// computed block checksums to the expected in-image value before .text detours
// become active. Community clients (BOIII / CB Servers) pre-patch those 1,219
// sites during unpack; pre-patched sites are recognized and reused with zero
// writes. Any unrecognized byte fails closed with zero surviving writes.
namespace pre2023_compat {

inline constexpr size_t intact_site_count = 967;
inline constexpr size_t split_site_count = 252;
inline constexpr size_t site_count = intact_site_count + split_site_count;
inline constexpr size_t default_image_size = 0x1fab7000;

enum class SiteKind : uint8_t {
    intact = 1,
    split = 2,
};

struct Site {
    uint32_t rva;
    SiteKind kind;
    uint8_t off;
    int32_t rel32;

    constexpr size_t length() const noexcept {
        return kind == SiteKind::intact ? 7u : 8u;
    }
};

inline constexpr std::array<Site, site_count> sites{{
    {0xa3f04u,SiteKind::intact,0x58u,0},{0x133f48u,SiteKind::split,0x60u,479821160},{0x12cdae8u,SiteKind::split,0x68u,482148008},
    {0x12d7e4cu,SiteKind::intact,0x68u,0},{0x1d0e9b4u,SiteKind::intact,0x60u,0},{0x2189fc6u,SiteKind::split,0x60u,475943342},
    {0x219dbe6u,SiteKind::split,0x60u,464478193},{0x219f758u,SiteKind::split,0x60u,483250379},{0x21a20b0u,SiteKind::intact,0x60u,0},
    {0x21a67c7u,SiteKind::intact,0x68u,0},{0x21a6b2du,SiteKind::split,0x70u,482259973},{0x21a7e26u,SiteKind::intact,0x68u,0},
    {0x21ab4b4u,SiteKind::intact,0x60u,0},{0x21af5a5u,SiteKind::intact,0x58u,0},{0x21b73f0u,SiteKind::split,0x60u,420518191},
    {0x21b7e74u,SiteKind::intact,0x58u,0},{0x21b8146u,SiteKind::intact,0x70u,0},{0x21cf709u,SiteKind::split,0x70u,483791979},
    {0x21d2bf4u,SiteKind::intact,0x68u,0},{0x21d2c4eu,SiteKind::intact,0x70u,0},{0x21d4dc7u,SiteKind::intact,0x60u,0},
    {0x21d5948u,SiteKind::intact,0x58u,0},{0x21d890bu,SiteKind::split,0x60u,492704196},{0x21d9b03u,SiteKind::intact,0x60u,0},
    {0x21da1a8u,SiteKind::intact,0x60u,0},{0x21db5cfu,SiteKind::intact,0x68u,0},{0x21de9c8u,SiteKind::intact,0x68u,0},
    {0x21df2f0u,SiteKind::split,0x68u,434499642},{0x21e0ee5u,SiteKind::intact,0x70u,0},{0x21ebabeu,SiteKind::intact,0x60u,0},
    {0x21fa1acu,SiteKind::split,0x60u,424723862},{0x221217bu,SiteKind::intact,0x68u,0},{0x22d7e87u,SiteKind::split,0x60u,491605659},
    {0x22d8287u,SiteKind::intact,0x60u,0},{0x22dd21bu,SiteKind::split,0x58u,473078609},{0x22fe0b9u,SiteKind::split,0x58u,454309200},
    {0x2307e25u,SiteKind::split,0x60u,417874331},{0x230e97fu,SiteKind::intact,0x60u,0},{0x28795e8u,SiteKind::split,0x70u,441928016},
    {0x28c43b8u,SiteKind::split,0x68u,423810835},{0x291d7cfu,SiteKind::intact,0x60u,0},{0x2927116u,SiteKind::split,0x68u,473839446},
    {0x2a5e092u,SiteKind::intact,0x68u,0},{0x2f27ce8u,SiteKind::intact,0x68u,0},{0x2f292d7u,SiteKind::intact,0x60u,0},
    {0x2f2d2f4u,SiteKind::intact,0x68u,0},{0x1aaf154bu,SiteKind::intact,0x60u,0},{0x1aaf7716u,SiteKind::intact,0x60u,0},
    {0x1ab1f6dfu,SiteKind::intact,0x58u,0},{0x1ab2ddf4u,SiteKind::intact,0x58u,0},{0x1ab4a64eu,SiteKind::intact,0x60u,0},
    {0x1abe5a9au,SiteKind::intact,0x68u,0},{0x1abe8cb3u,SiteKind::intact,0x60u,0},{0x1acd4b9eu,SiteKind::intact,0x78u,0},
    {0x1ace87c6u,SiteKind::intact,0x58u,0},{0x1acf4297u,SiteKind::intact,0x60u,0},{0x1acf4a6du,SiteKind::intact,0x68u,0},
    {0x1ad0ba92u,SiteKind::intact,0x68u,0},{0x1ad0bd1eu,SiteKind::intact,0x60u,0},{0x1ad17918u,SiteKind::intact,0x60u,0},
    {0x1ad2c055u,SiteKind::intact,0x60u,0},{0x1ad2e768u,SiteKind::intact,0x60u,0},{0x1ad4bc10u,SiteKind::intact,0x58u,0},
    {0x1ad554f7u,SiteKind::intact,0x68u,0},{0x1ad70bddu,SiteKind::intact,0x68u,0},{0x1ad72c9au,SiteKind::intact,0x60u,0},
    {0x1ad737c5u,SiteKind::intact,0x58u,0},{0x1ad748afu,SiteKind::intact,0x70u,0},{0x1ad7db41u,SiteKind::intact,0x70u,0},
    {0x1ad7fc32u,SiteKind::intact,0x60u,0},{0x1ad87aacu,SiteKind::intact,0x60u,0},{0x1ad88074u,SiteKind::split,0x58u,36770080},
    {0x1ad8e356u,SiteKind::intact,0x58u,0},{0x1ad8f371u,SiteKind::intact,0x68u,0},{0x1ad98504u,SiteKind::intact,0x58u,0},
    {0x1ade225au,SiteKind::intact,0x58u,0},{0x1ade4331u,SiteKind::intact,0x58u,0},{0x1ade462du,SiteKind::intact,0x70u,0},
    {0x1ae4e2edu,SiteKind::intact,0x58u,0},{0x1ae504e1u,SiteKind::intact,0x60u,0},{0x1ae51a1eu,SiteKind::intact,0x60u,0},
    {0x1ae536dcu,SiteKind::intact,0x68u,0},{0x1af953a5u,SiteKind::split,0x60u,1511581},{0x1af9c497u,SiteKind::intact,0x58u,0},
    {0x1af9c72fu,SiteKind::intact,0x60u,0},{0x1af9d30du,SiteKind::intact,0x58u,0},{0x1afb5dbdu,SiteKind::intact,0x60u,0},
    {0x1afde052u,SiteKind::intact,0x70u,0},{0x1afe217au,SiteKind::intact,0x78u,0},{0x1afe294cu,SiteKind::intact,0x60u,0},
    {0x1afe6f4cu,SiteKind::split,0x60u,69819670},{0x1afec88fu,SiteKind::intact,0x58u,0},{0x1afee5c9u,SiteKind::split,0x68u,65513548},
    {0x1aff8d0eu,SiteKind::intact,0x58u,0},{0x1aff98e0u,SiteKind::intact,0x70u,0},{0x1affaa22u,SiteKind::split,0x68u,75369371},
    {0x1affaebbu,SiteKind::intact,0x68u,0},{0x1b001c7eu,SiteKind::intact,0x60u,0},{0x1b002479u,SiteKind::intact,0x68u,0},
    {0x1b002bb8u,SiteKind::intact,0x60u,0},{0x1b003b5au,SiteKind::intact,0x70u,0},{0x1b00ac73u,SiteKind::intact,0x60u,0},
    {0x1b00af44u,SiteKind::intact,0x60u,0},{0x1b027acau,SiteKind::split,0x60u,50095312},{0x1b0290f2u,SiteKind::split,0x78u,4103669},
    {0x1b02a898u,SiteKind::split,0x60u,16664002},{0x1b083eb1u,SiteKind::intact,0x60u,0},{0x1b0860b4u,SiteKind::split,0x68u,16271457},
    {0x1b08a8b0u,SiteKind::intact,0x60u,0},{0x1b08b6c4u,SiteKind::split,0x68u,35131945},{0x1b08c076u,SiteKind::intact,0x70u,0},
    {0x1b08cbf7u,SiteKind::intact,0x68u,0},{0x1b0e6b63u,SiteKind::intact,0x70u,0},{0x1b0eaec0u,SiteKind::intact,0x68u,0},
    {0x1b0ecb8bu,SiteKind::intact,0x68u,0},{0x1b0ecd78u,SiteKind::intact,0x68u,0},{0x1b0f77d0u,SiteKind::intact,0x70u,0},
    {0x1b107909u,SiteKind::intact,0x70u,0},{0x1b113d5du,SiteKind::intact,0x68u,0},{0x1b119122u,SiteKind::intact,0x68u,0},
    {0x1b119a2eu,SiteKind::intact,0x70u,0},{0x1b122f1cu,SiteKind::intact,0x58u,0},{0x1b128923u,SiteKind::intact,0x60u,0},
    {0x1b1353efu,SiteKind::intact,0x70u,0},{0x1b140053u,SiteKind::intact,0x70u,0},{0x1b14425fu,SiteKind::intact,0x60u,0},
    {0x1b14463eu,SiteKind::intact,0x70u,0},{0x1b144f3fu,SiteKind::intact,0x68u,0},{0x1b14964au,SiteKind::intact,0x68u,0},
    {0x1b14d9dcu,SiteKind::intact,0x68u,0},{0x1b14e91du,SiteKind::split,0x60u,49114351},{0x1b14eec1u,SiteKind::intact,0x60u,0},
    {0x1b153690u,SiteKind::intact,0x68u,0},{0x1b154488u,SiteKind::intact,0x68u,0},{0x1b172bf9u,SiteKind::split,0x78u,-419211041},
    {0x1b176e3cu,SiteKind::intact,0x60u,0},{0x1b177e39u,SiteKind::intact,0x60u,0},{0x1b17eec5u,SiteKind::intact,0x58u,0},
    {0x1b183c1fu,SiteKind::split,0x58u,73740992},{0x1b188eddu,SiteKind::split,0x70u,36036082},{0x1b2bdfa1u,SiteKind::split,0x68u,40541434},
    {0x1b2d1b56u,SiteKind::intact,0x68u,0},{0x1b2d30d1u,SiteKind::intact,0x60u,0},{0x1b2d64fdu,SiteKind::intact,0x68u,0},
    {0x1b2db026u,SiteKind::split,0x58u,44955282},{0x1b2db8ffu,SiteKind::intact,0x60u,0},{0x1b2f4c2eu,SiteKind::intact,0x60u,0},
    {0x1b2f5044u,SiteKind::intact,0x70u,0},{0x1b2ff48bu,SiteKind::intact,0x60u,0},{0x1b3004d3u,SiteKind::split,0x68u,58202982},
    {0x1b30432cu,SiteKind::intact,0x68u,0},{0x1b30b1feu,SiteKind::intact,0x60u,0},{0x1b30b634u,SiteKind::intact,0x70u,0},
    {0x1b310a1fu,SiteKind::intact,0x58u,0},{0x1b310b51u,SiteKind::intact,0x60u,0},{0x1b312144u,SiteKind::intact,0x60u,0},
    {0x1b31267bu,SiteKind::intact,0x70u,0},{0x1b3249c9u,SiteKind::intact,0x68u,0},{0x1b32ee9fu,SiteKind::intact,0x68u,0},
    {0x1b3319b7u,SiteKind::intact,0x60u,0},{0x1b334ff2u,SiteKind::intact,0x58u,0},{0x1b33b195u,SiteKind::intact,0x68u,0},
    {0x1b33c945u,SiteKind::intact,0x68u,0},{0x1b3416ecu,SiteKind::split,0x60u,16437201},{0x1b343341u,SiteKind::intact,0x68u,0},
    {0x1b34a33eu,SiteKind::intact,0x70u,0},{0x1b350618u,SiteKind::intact,0x68u,0},{0x1b3561e5u,SiteKind::split,0x70u,18324672},
    {0x1b35aeaeu,SiteKind::intact,0x70u,0},{0x1b360bb1u,SiteKind::intact,0x58u,0},{0x1b3622deu,SiteKind::split,0x70u,46412779},
    {0x1b365e17u,SiteKind::intact,0x70u,0},{0x1b367b51u,SiteKind::intact,0x60u,0},{0x1b36b6a6u,SiteKind::intact,0x78u,0},
    {0x1b36bcd2u,SiteKind::intact,0x68u,0},{0x1b36c811u,SiteKind::intact,0x68u,0},{0x1b37748eu,SiteKind::intact,0x68u,0},
    {0x1b380696u,SiteKind::intact,0x70u,0},{0x1b3849d8u,SiteKind::intact,0x60u,0},{0x1b38a1e3u,SiteKind::split,0x68u,27401623},
    {0x1b40222fu,SiteKind::intact,0x70u,0},{0x1b403abfu,SiteKind::intact,0x68u,0},{0x1b4072e1u,SiteKind::intact,0x58u,0},
    {0x1b41179cu,SiteKind::intact,0x60u,0},{0x1b418fc4u,SiteKind::intact,0x58u,0},{0x1b41ade9u,SiteKind::intact,0x68u,0},
    {0x1b41b165u,SiteKind::intact,0x68u,0},{0x1b424658u,SiteKind::intact,0x60u,0},{0x1b43295eu,SiteKind::intact,0x78u,0},
    {0x1b4335d2u,SiteKind::intact,0x58u,0},{0x1b43366au,SiteKind::intact,0x68u,0},{0x1b4341e9u,SiteKind::split,0x70u,31571483},
    {0x1b4374cfu,SiteKind::intact,0x60u,0},{0x1b4387ecu,SiteKind::intact,0x68u,0},{0x1b4524d5u,SiteKind::intact,0x68u,0},
    {0x1b459208u,SiteKind::split,0x60u,69057844},{0x1b45cd1au,SiteKind::intact,0x68u,0},{0x1b45e42cu,SiteKind::intact,0x68u,0},
    {0x1b461c1eu,SiteKind::intact,0x68u,0},{0x1b462e01u,SiteKind::intact,0x78u,0},{0x1b463f6bu,SiteKind::split,0x60u,38936885},
    {0x1b466048u,SiteKind::intact,0x68u,0},{0x1b4f4a2du,SiteKind::intact,0x60u,0},{0x1b4f52a1u,SiteKind::intact,0x68u,0},
    {0x1b4fa0d9u,SiteKind::split,0x70u,30985355},{0x1b4fb4dfu,SiteKind::intact,0x60u,0},{0x1b4fcb95u,SiteKind::split,0x68u,59618862},
    {0x1b50089fu,SiteKind::intact,0x60u,0},{0x1b503884u,SiteKind::intact,0x68u,0},{0x1b62c46eu,SiteKind::intact,0x58u,0},
    {0x1b64dd86u,SiteKind::intact,0x68u,0},{0x1b655fdeu,SiteKind::split,0x60u,14749964},{0x1b656527u,SiteKind::intact,0x68u,0},
    {0x1b656926u,SiteKind::intact,0x58u,0},{0x1b66d7fdu,SiteKind::intact,0x70u,0},{0x1b671c65u,SiteKind::intact,0x58u,0},
    {0x1b67293fu,SiteKind::intact,0x68u,0},{0x1b67365du,SiteKind::intact,0x58u,0},{0x1b673f72u,SiteKind::intact,0x68u,0},
    {0x1b67cb22u,SiteKind::intact,0x70u,0},{0x1b67d06fu,SiteKind::intact,0x68u,0},{0x1b6847feu,SiteKind::intact,0x60u,0},
    {0x1b700676u,SiteKind::intact,0x68u,0},{0x1b700b14u,SiteKind::split,0x68u,-4113809},{0x1b701df1u,SiteKind::intact,0x68u,0},
    {0x1b70353du,SiteKind::intact,0x70u,0},{0x1b70c0a2u,SiteKind::intact,0x68u,0},{0x1b8b5c95u,SiteKind::intact,0x60u,0},
    {0x1b8bb80eu,SiteKind::intact,0x68u,0},{0x1b8be653u,SiteKind::intact,0x60u,0},{0x1b8c056du,SiteKind::intact,0x70u,0},
    {0x1b8c4b7cu,SiteKind::intact,0x68u,0},{0x1b8c76acu,SiteKind::intact,0x58u,0},{0x1b8c8895u,SiteKind::intact,0x70u,0},
    {0x1b8e3a1fu,SiteKind::intact,0x70u,0},{0x1b8e5f21u,SiteKind::intact,0x60u,0},{0x1b8ec244u,SiteKind::intact,0x58u,0},
    {0x1b8ed45du,SiteKind::split,0x70u,51465467},{0x1b8ee26cu,SiteKind::intact,0x68u,0},{0x1b8f0315u,SiteKind::intact,0x70u,0},
    {0x1b8f1243u,SiteKind::intact,0x68u,0},{0x1b8fa3cfu,SiteKind::intact,0x60u,0},{0x1b900727u,SiteKind::intact,0x68u,0},
    {0x1b90442bu,SiteKind::intact,0x60u,0},{0x1b907099u,SiteKind::intact,0x70u,0},{0x1b907d8au,SiteKind::intact,0x60u,0},
    {0x1b91fb7fu,SiteKind::intact,0x68u,0},{0x1b9224acu,SiteKind::split,0x68u,-427268564},{0x1b922530u,SiteKind::split,0x60u,35463610},
    {0x1bb83599u,SiteKind::intact,0x60u,0},{0x1bb85cceu,SiteKind::intact,0x58u,0},{0x1bb88a79u,SiteKind::intact,0x70u,0},
    {0x1bb89113u,SiteKind::intact,0x60u,0},{0x1bb8a0b3u,SiteKind::intact,0x68u,0},{0x1bb97db1u,SiteKind::intact,0x70u,0},
    {0x1bb97f41u,SiteKind::intact,0x68u,0},{0x1bc75703u,SiteKind::intact,0x60u,0},{0x1bc7585bu,SiteKind::intact,0x60u,0},
    {0x1bc76386u,SiteKind::intact,0x60u,0},{0x1bc774ebu,SiteKind::intact,0x70u,0},{0x1bc77a9au,SiteKind::intact,0x58u,0},
    {0x1bc7dc80u,SiteKind::intact,0x58u,0},{0x1bc9a325u,SiteKind::intact,0x68u,0},{0x1bcb6eeeu,SiteKind::intact,0x60u,0},
    {0x1bcb70cbu,SiteKind::intact,0x58u,0},{0x1bcb7a18u,SiteKind::intact,0x68u,0},{0x1bcbd36au,SiteKind::split,0x60u,29576098},
    {0x1bcc6d7du,SiteKind::intact,0x70u,0},{0x1bcdd9dfu,SiteKind::intact,0x68u,0},{0x1bcdf797u,SiteKind::intact,0x60u,0},
    {0x1bcdfb78u,SiteKind::intact,0x60u,0},{0x1bce5566u,SiteKind::intact,0x60u,0},{0x1bcf313eu,SiteKind::intact,0x60u,0},
    {0x1bcf316cu,SiteKind::split,0x60u,1027838},{0x1bcf3ba2u,SiteKind::intact,0x58u,0},{0x1bcf8a69u,SiteKind::intact,0x68u,0},
    {0x1bcf9358u,SiteKind::intact,0x68u,0},{0x1bd0832bu,SiteKind::split,0x68u,26090859},{0x1bd0b2a2u,SiteKind::intact,0x70u,0},
    {0x1bd0ba35u,SiteKind::intact,0x68u,0},{0x1bd5a638u,SiteKind::intact,0x60u,0},{0x1bd60feeu,SiteKind::split,0x60u,10057128},
    {0x1bd68000u,SiteKind::split,0x68u,49607899},{0x1bd6f94du,SiteKind::split,0x68u,-10743387},{0x1bd7bb45u,SiteKind::intact,0x60u,0},
    {0x1bd94f28u,SiteKind::intact,0x68u,0},{0x1bd97531u,SiteKind::intact,0x68u,0},{0x1bda4f95u,SiteKind::intact,0x78u,0},
    {0x1bda939au,SiteKind::intact,0x70u,0},{0x1bdaaff6u,SiteKind::intact,0x68u,0},{0x1bdb21ecu,SiteKind::split,0x60u,-11249540},
    {0x1bdb666au,SiteKind::intact,0x70u,0},{0x1bdb812fu,SiteKind::intact,0x68u,0},{0x1bdba421u,SiteKind::intact,0x70u,0},
    {0x1bdba950u,SiteKind::intact,0x60u,0},{0x1bdbb6e3u,SiteKind::intact,0x60u,0},{0x1bdbccc7u,SiteKind::intact,0x58u,0},
    {0x1bdbedfau,SiteKind::intact,0x60u,0},{0x1bdcd777u,SiteKind::intact,0x60u,0},{0x1bdefb8du,SiteKind::intact,0x60u,0},
    {0x1bdf48bdu,SiteKind::intact,0x60u,0},{0x1bdf4dd8u,SiteKind::intact,0x68u,0},{0x1bdf765eu,SiteKind::intact,0x70u,0},
    {0x1be8e51bu,SiteKind::intact,0x70u,0},{0x1be9794eu,SiteKind::intact,0x68u,0},{0x1be97b95u,SiteKind::intact,0x60u,0},
    {0x1be97c28u,SiteKind::intact,0x68u,0},{0x1be9a5f4u,SiteKind::intact,0x68u,0},{0x1bea2a80u,SiteKind::intact,0x68u,0},
    {0x1bfd36a8u,SiteKind::intact,0x68u,0},{0x1bffa032u,SiteKind::intact,0x60u,0},{0x1c002a24u,SiteKind::split,0x60u,48908193},
    {0x1c008b76u,SiteKind::intact,0x68u,0},{0x1c00ab2cu,SiteKind::intact,0x70u,0},{0x1c0166f8u,SiteKind::intact,0x60u,0},
    {0x1c054aeeu,SiteKind::split,0x60u,32641727},{0x1c055107u,SiteKind::split,0x60u,57996078},{0x1c057a96u,SiteKind::intact,0x58u,0},
    {0x1c059c2du,SiteKind::intact,0x68u,0},{0x1c05b008u,SiteKind::intact,0x60u,0},{0x1c06b2a6u,SiteKind::intact,0x68u,0},
    {0x1c06f6f7u,SiteKind::intact,0x68u,0},{0x1c071a00u,SiteKind::split,0x70u,31559782},{0x1c088f58u,SiteKind::intact,0x70u,0},
    {0x1c08f206u,SiteKind::intact,0x68u,0},{0x1c0b26c9u,SiteKind::intact,0x58u,0},{0x1c0b7c2bu,SiteKind::intact,0x68u,0},
    {0x1c0bec5eu,SiteKind::intact,0x68u,0},{0x1c0dab53u,SiteKind::intact,0x68u,0},{0x1c0fe9d8u,SiteKind::intact,0x58u,0},
    {0x1c101e86u,SiteKind::intact,0x68u,0},{0x1c109a0cu,SiteKind::intact,0x68u,0},{0x1c120707u,SiteKind::intact,0x60u,0},
    {0x1c25ced7u,SiteKind::intact,0x60u,0},{0x1c25e10au,SiteKind::intact,0x60u,0},{0x1c27b2ecu,SiteKind::split,0x78u,-435609119},
    {0x1c27dc52u,SiteKind::intact,0x68u,0},{0x1c27e9cfu,SiteKind::intact,0x70u,0},{0x1c281126u,SiteKind::intact,0x68u,0},
    {0x1c2825dau,SiteKind::intact,0x60u,0},{0x1c284731u,SiteKind::intact,0x68u,0},{0x1c284e7au,SiteKind::intact,0x70u,0},
    {0x1c288b97u,SiteKind::intact,0x58u,0},{0x1c290833u,SiteKind::split,0x68u,-19472828},{0x1c29699au,SiteKind::intact,0x68u,0},
    {0x1c2971d3u,SiteKind::intact,0x68u,0},{0x1c2ad8d5u,SiteKind::intact,0x68u,0},{0x1c2ae7cbu,SiteKind::split,0x60u,43800263},
    {0x1c2b3203u,SiteKind::intact,0x58u,0},{0x1c2d38f5u,SiteKind::intact,0x60u,0},{0x1c2d425au,SiteKind::intact,0x68u,0},
    {0x1c2d9ed8u,SiteKind::intact,0x68u,0},{0x1c2dea24u,SiteKind::split,0x68u,29993193},{0x1c2e0941u,SiteKind::intact,0x60u,0},
    {0x1c2e12d1u,SiteKind::intact,0x70u,0},{0x1c2e6539u,SiteKind::intact,0x60u,0},{0x1c2f3784u,SiteKind::intact,0x70u,0},
    {0x1c2f42e6u,SiteKind::intact,0x68u,0},{0x1c308de5u,SiteKind::intact,0x70u,0},{0x1c309259u,SiteKind::intact,0x60u,0},
    {0x1c30a77cu,SiteKind::intact,0x70u,0},{0x1c4473bfu,SiteKind::intact,0x60u,0},{0x1c45e8bdu,SiteKind::intact,0x58u,0},
    {0x1c45ec55u,SiteKind::intact,0x68u,0},{0x1c460bf8u,SiteKind::intact,0x60u,0},{0x1c46722fu,SiteKind::intact,0x68u,0},
    {0x1c46d3d0u,SiteKind::intact,0x60u,0},{0x1c47cc8bu,SiteKind::intact,0x58u,0},{0x1c47dfedu,SiteKind::intact,0x68u,0},
    {0x1c49a744u,SiteKind::split,0x60u,36479820},{0x1c4a0c71u,SiteKind::intact,0x68u,0},{0x1c4a18bau,SiteKind::intact,0x68u,0},
    {0x1c4bc0dau,SiteKind::intact,0x60u,0},{0x1c4cba20u,SiteKind::intact,0x60u,0},{0x1c4ce203u,SiteKind::intact,0x60u,0},
    {0x1c4d2258u,SiteKind::intact,0x60u,0},{0x1c4d3c17u,SiteKind::split,0x60u,-2038774},{0x1c4d9278u,SiteKind::intact,0x78u,0},
    {0x1c4db945u,SiteKind::intact,0x68u,0},{0x1c4dbf0au,SiteKind::split,0x68u,-2917},{0x1c4e0ff2u,SiteKind::split,0x70u,36195178},
    {0x1c4e144du,SiteKind::intact,0x68u,0},{0x1c4e48d2u,SiteKind::intact,0x60u,0},{0x1c4e7647u,SiteKind::intact,0x70u,0},
    {0x1c4e796bu,SiteKind::intact,0x60u,0},{0x1c4e9333u,SiteKind::intact,0x60u,0},{0x1c4ebe58u,SiteKind::intact,0x60u,0},
    {0x1c4efc8du,SiteKind::split,0x58u,25045061},{0x1c4f48feu,SiteKind::intact,0x60u,0},{0x1c56c78fu,SiteKind::intact,0x60u,0},
    {0x1c56d259u,SiteKind::intact,0x68u,0},{0x1c56dbc3u,SiteKind::split,0x58u,28543023},{0x1c585406u,SiteKind::intact,0x78u,0},
    {0x1c585b34u,SiteKind::split,0x70u,49459473},{0x1c5a7670u,SiteKind::intact,0x60u,0},{0x1c5a8806u,SiteKind::intact,0x60u,0},
    {0x1c5aa4c1u,SiteKind::intact,0x60u,0},{0x1c5adae7u,SiteKind::intact,0x68u,0},{0x1c5c2e49u,SiteKind::split,0x68u,20462774},
    {0x1c5d876au,SiteKind::intact,0x68u,0},{0x1c5db869u,SiteKind::intact,0x60u,0},{0x1c5e2745u,SiteKind::intact,0x58u,0},
    {0x1c5ed45du,SiteKind::intact,0x70u,0},{0x1c5f2890u,SiteKind::intact,0x60u,0},{0x1c6106b7u,SiteKind::intact,0x68u,0},
    {0x1c611410u,SiteKind::intact,0x60u,0},{0x1c615a04u,SiteKind::intact,0x60u,0},{0x1c6174e9u,SiteKind::intact,0x68u,0},
    {0x1c61ea1eu,SiteKind::intact,0x68u,0},{0x1c622514u,SiteKind::intact,0x68u,0},{0x1c62277bu,SiteKind::split,0x68u,-11116328},
    {0x1c624422u,SiteKind::intact,0x60u,0},{0x1c6245aau,SiteKind::intact,0x68u,0},{0x1c624b78u,SiteKind::split,0x60u,12270190},
    {0x1c62697bu,SiteKind::intact,0x70u,0},{0x1c628f15u,SiteKind::split,0x68u,19590925},{0x1c62c40cu,SiteKind::intact,0x58u,0},
    {0x1c632461u,SiteKind::intact,0x60u,0},{0x1c6337e1u,SiteKind::intact,0x68u,0},{0x1c638e1bu,SiteKind::intact,0x58u,0},
    {0x1c63ef97u,SiteKind::intact,0x68u,0},{0x1c63f33cu,SiteKind::intact,0x70u,0},{0x1c63fb20u,SiteKind::intact,0x68u,0},
    {0x1c643a32u,SiteKind::split,0x70u,26958765},{0x1c65eca0u,SiteKind::intact,0x68u,0},{0x1c673b65u,SiteKind::intact,0x68u,0},
    {0x1c6a8597u,SiteKind::split,0x60u,15875244},{0x1c6c6518u,SiteKind::intact,0x60u,0},{0x1c6ca469u,SiteKind::intact,0x70u,0},
    {0x1c6cca79u,SiteKind::intact,0x68u,0},{0x1c6cd058u,SiteKind::intact,0x60u,0},{0x1c6d0860u,SiteKind::intact,0x60u,0},
    {0x1c6d6964u,SiteKind::split,0x60u,53071795},{0x1c6f148bu,SiteKind::intact,0x68u,0},{0x1c6f3924u,SiteKind::intact,0x58u,0},
    {0x1c6fbfadu,SiteKind::intact,0x58u,0},{0x1c745457u,SiteKind::split,0x60u,25887742},{0x1c74ae6eu,SiteKind::intact,0x58u,0},
    {0x1c752d4du,SiteKind::intact,0x60u,0},{0x1c793b91u,SiteKind::split,0x70u,52637899},{0x1c7977a4u,SiteKind::intact,0x58u,0},
    {0x1c7a137eu,SiteKind::intact,0x60u,0},{0x1c7a3041u,SiteKind::intact,0x68u,0},{0x1c7a4918u,SiteKind::split,0x68u,-440963642},
    {0x1c7a516au,SiteKind::intact,0x58u,0},{0x1c7a665au,SiteKind::intact,0x60u,0},{0x1c7a7da6u,SiteKind::intact,0x60u,0},
    {0x1c7a8621u,SiteKind::intact,0x60u,0},{0x1c7ae184u,SiteKind::intact,0x58u,0},{0x1c7b1875u,SiteKind::intact,0x70u,0},
    {0x1c7b9c9au,SiteKind::intact,0x60u,0},{0x1c7c757au,SiteKind::intact,0x60u,0},{0x1c7c8124u,SiteKind::intact,0x58u,0},
    {0x1c7e07eau,SiteKind::intact,0x78u,0},{0x1c7e253eu,SiteKind::intact,0x68u,0},{0x1c7e6514u,SiteKind::split,0x68u,39477801},
    {0x1c7e82ddu,SiteKind::intact,0x60u,0},{0x1c7e876au,SiteKind::split,0x70u,29472119},{0x1c7ea384u,SiteKind::intact,0x60u,0},
    {0x1c7ee762u,SiteKind::intact,0x60u,0},{0x1c7fa4f9u,SiteKind::intact,0x68u,0},{0x1c7fb3a0u,SiteKind::intact,0x68u,0},
    {0x1c7fda26u,SiteKind::intact,0x68u,0},{0x1c7fde7bu,SiteKind::split,0x60u,-442671220},{0x1c814e9fu,SiteKind::intact,0x68u,0},
    {0x1c8152c8u,SiteKind::intact,0x68u,0},{0x1c81ba78u,SiteKind::intact,0x68u,0},{0x1c8219e4u,SiteKind::intact,0x60u,0},
    {0x1c824fefu,SiteKind::intact,0x68u,0},{0x1c82516eu,SiteKind::intact,0x70u,0},{0x1c8258b2u,SiteKind::split,0x58u,-428838577},
    {0x1c82806eu,SiteKind::split,0x60u,39439881},{0x1c94e3e7u,SiteKind::intact,0x60u,0},{0x1c96b235u,SiteKind::intact,0x60u,0},
    {0x1c974d10u,SiteKind::intact,0x70u,0},{0x1c97793fu,SiteKind::intact,0x70u,0},{0x1c97b4dcu,SiteKind::intact,0x70u,0},
    {0x1cab9672u,SiteKind::intact,0x68u,0},{0x1cabb5e1u,SiteKind::intact,0x68u,0},{0x1cabea5fu,SiteKind::intact,0x68u,0},
    {0x1cabed47u,SiteKind::intact,0x70u,0},{0x1cac3759u,SiteKind::split,0x70u,9997019},{0x1cac6df8u,SiteKind::intact,0x68u,0},
    {0x1cacb3b2u,SiteKind::intact,0x68u,0},{0x1cacb8fcu,SiteKind::intact,0x68u,0},{0x1cbf2ed6u,SiteKind::intact,0x68u,0},
    {0x1cbf7f31u,SiteKind::split,0x68u,14005058},{0x1cbfc6c5u,SiteKind::intact,0x68u,0},{0x1cc724d1u,SiteKind::intact,0x68u,0},
    {0x1cd9d2bdu,SiteKind::split,0x58u,9760083},{0x1cd9d9bau,SiteKind::intact,0x60u,0},{0x1cda9478u,SiteKind::intact,0x68u,0},
    {0x1cdb27fcu,SiteKind::intact,0x68u,0},{0x1cdb444eu,SiteKind::intact,0x68u,0},{0x1cdb7d89u,SiteKind::intact,0x60u,0},
    {0x1cdb8120u,SiteKind::intact,0x68u,0},{0x1cdd0394u,SiteKind::split,0x60u,4221796},{0x1cdd5975u,SiteKind::split,0x68u,29379176},
    {0x1cdd7eaau,SiteKind::intact,0x60u,0},{0x1cdda723u,SiteKind::split,0x68u,4717298},{0x1cddd999u,SiteKind::intact,0x68u,0},
    {0x1cde5614u,SiteKind::split,0x68u,6564744},{0x1cde98e8u,SiteKind::intact,0x68u,0},{0x1cde9f2cu,SiteKind::intact,0x58u,0},
    {0x1cdec09cu,SiteKind::split,0x68u,-16873595},{0x1cdec316u,SiteKind::intact,0x68u,0},{0x1cdf0bf3u,SiteKind::split,0x58u,18393498},
    {0x1cdf243du,SiteKind::intact,0x70u,0},{0x1cdf5a39u,SiteKind::intact,0x68u,0},{0x1cdf8594u,SiteKind::intact,0x60u,0},
    {0x1cdfd985u,SiteKind::intact,0x68u,0},{0x1ce01428u,SiteKind::intact,0x70u,0},{0x1ce21137u,SiteKind::intact,0x60u,0},
    {0x1ce2188fu,SiteKind::intact,0x60u,0},{0x1cf34470u,SiteKind::intact,0x60u,0},{0x1cf4c7c0u,SiteKind::intact,0x70u,0},
    {0x1d075243u,SiteKind::intact,0x68u,0},{0x1d07bbb5u,SiteKind::intact,0x60u,0},{0x1d0973f3u,SiteKind::intact,0x60u,0},
    {0x1d09bfa9u,SiteKind::intact,0x68u,0},{0x1d116233u,SiteKind::intact,0x60u,0},{0x1d15cecfu,SiteKind::intact,0x60u,0},
    {0x1d160f4fu,SiteKind::intact,0x58u,0},{0x1d1628d7u,SiteKind::intact,0x70u,0},{0x1d166c21u,SiteKind::split,0x70u,-22926436},
    {0x1d1679fcu,SiteKind::intact,0x60u,0},{0x1d16ab44u,SiteKind::intact,0x70u,0},{0x1d16b018u,SiteKind::intact,0x60u,0},
    {0x1d16b300u,SiteKind::intact,0x58u,0},{0x1d173654u,SiteKind::split,0x68u,-17115553},{0x1d173aeau,SiteKind::intact,0x60u,0},
    {0x1d17563bu,SiteKind::intact,0x60u,0},{0x1d175f8eu,SiteKind::intact,0x58u,0},{0x1d1785fbu,SiteKind::split,0x60u,-21911498},
    {0x1d1796bbu,SiteKind::intact,0x68u,0},{0x1d17a6a4u,SiteKind::split,0x68u,2595903},{0x1d17b389u,SiteKind::split,0x60u,15991363},
    {0x1d182006u,SiteKind::intact,0x60u,0},{0x1d185c08u,SiteKind::intact,0x60u,0},{0x1d188874u,SiteKind::intact,0x68u,0},
    {0x1d1938ceu,SiteKind::intact,0x68u,0},{0x1d195d3cu,SiteKind::split,0x60u,3611990},{0x1d1966d0u,SiteKind::intact,0x70u,0},
    {0x1d198841u,SiteKind::intact,0x68u,0},{0x1d19d0ccu,SiteKind::intact,0x60u,0},{0x1d1aaf2au,SiteKind::intact,0x60u,0},
    {0x1d1acf2bu,SiteKind::intact,0x60u,0},{0x1d1ad499u,SiteKind::intact,0x78u,0},{0x1d1adbbdu,SiteKind::intact,0x70u,0},
    {0x1d1b02d3u,SiteKind::split,0x70u,-21765982},{0x1d1b4bcfu,SiteKind::intact,0x68u,0},{0x1d1b8928u,SiteKind::split,0x58u,7655146},
    {0x1d1ba6dau,SiteKind::split,0x68u,25122078},{0x1d1bb249u,SiteKind::intact,0x68u,0},{0x1d1bccfdu,SiteKind::intact,0x70u,0},
    {0x1d1c6b9cu,SiteKind::intact,0x68u,0},{0x1d1dc085u,SiteKind::intact,0x68u,0},{0x1d1dca6cu,SiteKind::split,0x68u,9592429},
    {0x1d1e1a72u,SiteKind::intact,0x68u,0},{0x1d1e419fu,SiteKind::split,0x70u,16067889},{0x1d1fa8bbu,SiteKind::intact,0x60u,0},
    {0x1d1fdb22u,SiteKind::split,0x70u,16146680},{0x1d200793u,SiteKind::intact,0x60u,0},{0x1d202530u,SiteKind::intact,0x58u,0},
    {0x1d20578du,SiteKind::intact,0x78u,0},{0x1d20ec0fu,SiteKind::intact,0x70u,0},{0x1d210ab8u,SiteKind::intact,0x68u,0},
    {0x1d212b91u,SiteKind::intact,0x60u,0},{0x1d2159b6u,SiteKind::split,0x60u,11008074},{0x1d21668du,SiteKind::intact,0x60u,0},
    {0x1d238bd5u,SiteKind::intact,0x68u,0},{0x1d239729u,SiteKind::intact,0x68u,0},{0x1d23bb93u,SiteKind::intact,0x68u,0},
    {0x1d23e09au,SiteKind::intact,0x70u,0},{0x1d240133u,SiteKind::intact,0x58u,0},{0x1d244441u,SiteKind::split,0x70u,11789409},
    {0x1d24eb01u,SiteKind::intact,0x68u,0},{0x1d24ee17u,SiteKind::split,0x60u,-31686949},{0x1d25ab2eu,SiteKind::intact,0x68u,0},
    {0x1d25d965u,SiteKind::intact,0x70u,0},{0x1d2780e0u,SiteKind::intact,0x68u,0},{0x1d27915du,SiteKind::intact,0x68u,0},
    {0x1d27c0b3u,SiteKind::intact,0x60u,0},{0x1d280f64u,SiteKind::intact,0x68u,0},{0x1d289196u,SiteKind::intact,0x70u,0},
    {0x1d28d887u,SiteKind::intact,0x70u,0},{0x1d28dc14u,SiteKind::intact,0x60u,0},{0x1d3b69a0u,SiteKind::intact,0x70u,0},
    {0x1d3c10d5u,SiteKind::split,0x70u,12775507},{0x1d3d7a59u,SiteKind::intact,0x68u,0},{0x1d3d8478u,SiteKind::intact,0x60u,0},
    {0x1d3da755u,SiteKind::intact,0x68u,0},{0x1d3e4df0u,SiteKind::intact,0x60u,0},{0x1d3e5677u,SiteKind::split,0x70u,-12841718},
    {0x1d3ed80cu,SiteKind::split,0x60u,7276368},{0x1d41c2c4u,SiteKind::intact,0x68u,0},{0x1d41c7afu,SiteKind::split,0x68u,23261151},
    {0x1d423283u,SiteKind::intact,0x68u,0},{0x1d42445au,SiteKind::intact,0x58u,0},{0x1d43209bu,SiteKind::intact,0x58u,0},
    {0x1d4395e3u,SiteKind::intact,0x60u,0},{0x1d43d473u,SiteKind::intact,0x68u,0},{0x1d43f580u,SiteKind::intact,0x70u,0},
    {0x1d43fb62u,SiteKind::intact,0x70u,0},{0x1d446e12u,SiteKind::intact,0x68u,0},{0x1d44cf1cu,SiteKind::intact,0x68u,0},
    {0x1d45205eu,SiteKind::intact,0x68u,0},{0x1d455aa5u,SiteKind::intact,0x60u,0},{0x1d458d80u,SiteKind::intact,0x60u,0},
    {0x1d469d59u,SiteKind::split,0x68u,26178933},{0x1d46c871u,SiteKind::intact,0x60u,0},{0x1d4866d5u,SiteKind::intact,0x68u,0},
    {0x1d487ef0u,SiteKind::intact,0x68u,0},{0x1d5001c7u,SiteKind::intact,0x60u,0},{0x1d503811u,SiteKind::intact,0x68u,0},
    {0x1d505d12u,SiteKind::intact,0x70u,0},{0x1d507695u,SiteKind::split,0x68u,36283836},{0x1d50939au,SiteKind::split,0x58u,-15667363},
    {0x1d50b34au,SiteKind::intact,0x70u,0},{0x1d58845fu,SiteKind::split,0x68u,35602775},{0x1d589417u,SiteKind::intact,0x70u,0},
    {0x1d592f5bu,SiteKind::intact,0x60u,0},{0x1d5933a9u,SiteKind::intact,0x78u,0},{0x1d596090u,SiteKind::intact,0x68u,0},
    {0x1d5c14a6u,SiteKind::intact,0x68u,0},{0x1d5c257au,SiteKind::split,0x70u,18425161},{0x1d5c42e8u,SiteKind::intact,0x70u,0},
    {0x1d5d02f2u,SiteKind::intact,0x60u,0},{0x1d5d05e5u,SiteKind::intact,0x60u,0},{0x1d5d517du,SiteKind::split,0x60u,5287765},
    {0x1d5da545u,SiteKind::split,0x68u,5831206},{0x1d5dad0bu,SiteKind::split,0x60u,-11613807},{0x1d5e51a8u,SiteKind::split,0x68u,5390414},
    {0x1d5e5d37u,SiteKind::split,0x68u,-26046563},{0x1d5e7303u,SiteKind::intact,0x68u,0},{0x1d5f3986u,SiteKind::intact,0x70u,0},
    {0x1d5f70a5u,SiteKind::intact,0x68u,0},{0x1d601b06u,SiteKind::intact,0x60u,0},{0x1d60243eu,SiteKind::intact,0x68u,0},
    {0x1d60635fu,SiteKind::intact,0x78u,0},{0x1d60d20fu,SiteKind::intact,0x60u,0},{0x1d60de09u,SiteKind::intact,0x70u,0},
    {0x1d60f1fbu,SiteKind::intact,0x68u,0},{0x1d60f61au,SiteKind::intact,0x68u,0},{0x1d614b48u,SiteKind::intact,0x60u,0},
    {0x1d630579u,SiteKind::intact,0x60u,0},{0x1d6356a0u,SiteKind::intact,0x60u,0},{0x1d63612bu,SiteKind::split,0x58u,-457513345},
    {0x1d6ac6e2u,SiteKind::intact,0x68u,0},{0x1d6ac872u,SiteKind::intact,0x70u,0},{0x1d6b01adu,SiteKind::intact,0x68u,0},
    {0x1d6b020cu,SiteKind::intact,0x58u,0},{0x1d6b1620u,SiteKind::intact,0x68u,0},{0x1d6b9854u,SiteKind::intact,0x70u,0},
    {0x1d6bcad9u,SiteKind::intact,0x70u,0},{0x1d6c568du,SiteKind::split,0x68u,-9545408},{0x1d6d513fu,SiteKind::intact,0x70u,0},
    {0x1d6d73c3u,SiteKind::intact,0x68u,0},{0x1d6dcbd8u,SiteKind::intact,0x68u,0},{0x1d6e49d7u,SiteKind::intact,0x60u,0},
    {0x1d70b32cu,SiteKind::intact,0x68u,0},{0x1d70c897u,SiteKind::intact,0x68u,0},{0x1d70f016u,SiteKind::intact,0x58u,0},
    {0x1d712486u,SiteKind::intact,0x60u,0},{0x1d712e14u,SiteKind::split,0x68u,31520011},{0x1d715711u,SiteKind::intact,0x60u,0},
    {0x1d72b9a5u,SiteKind::intact,0x58u,0},{0x1d73644fu,SiteKind::intact,0x70u,0},{0x1d73843cu,SiteKind::split,0x70u,-458789080},
    {0x1d738f0eu,SiteKind::split,0x70u,-458740449},{0x1d73d855u,SiteKind::intact,0x60u,0},{0x1d74604cu,SiteKind::intact,0x70u,0},
    {0x1d749073u,SiteKind::intact,0x60u,0},{0x1d74b209u,SiteKind::intact,0x68u,0},{0x1d74bf4cu,SiteKind::intact,0x60u,0},
    {0x1d74ff30u,SiteKind::intact,0x58u,0},{0x1d75050eu,SiteKind::intact,0x58u,0},{0x1d75567au,SiteKind::intact,0x60u,0},
    {0x1d7596fcu,SiteKind::intact,0x58u,0},{0x1d773d0fu,SiteKind::intact,0x68u,0},{0x1d7743e6u,SiteKind::split,0x68u,3636482},
    {0x1d77d01bu,SiteKind::intact,0x68u,0},{0x1d780295u,SiteKind::intact,0x68u,0},{0x1d785df6u,SiteKind::intact,0x60u,0},
    {0x1d7884c8u,SiteKind::intact,0x58u,0},{0x1d8b10e0u,SiteKind::intact,0x58u,0},{0x1d8b18b8u,SiteKind::intact,0x60u,0},
    {0x1d8b1e95u,SiteKind::split,0x58u,22200888},{0x1d8cb2ceu,SiteKind::intact,0x60u,0},{0x1d8d4fe7u,SiteKind::intact,0x68u,0},
    {0x1d8fce7cu,SiteKind::intact,0x58u,0},{0x1d8ff824u,SiteKind::intact,0x60u,0},{0x1d8ffc65u,SiteKind::intact,0x68u,0},
    {0x1d9040f0u,SiteKind::intact,0x60u,0},{0x1d904b4du,SiteKind::intact,0x68u,0},{0x1d9206f7u,SiteKind::intact,0x68u,0},
    {0x1d92453cu,SiteKind::intact,0x58u,0},{0x1d924643u,SiteKind::intact,0x70u,0},{0x1d92ec42u,SiteKind::split,0x60u,-29858566},
    {0x1d92ee0fu,SiteKind::intact,0x60u,0},{0x1d936201u,SiteKind::intact,0x60u,0},{0x1d93ef3du,SiteKind::intact,0x68u,0},
    {0x1d93fcf8u,SiteKind::intact,0x60u,0},{0x1d94143bu,SiteKind::intact,0x58u,0},{0x1d946c5fu,SiteKind::split,0x60u,-3569215},
    {0x1d948f56u,SiteKind::intact,0x58u,0},{0x1d950abeu,SiteKind::intact,0x70u,0},{0x1d9565abu,SiteKind::split,0x68u,-40465277},
    {0x1d969444u,SiteKind::split,0x60u,16648046},{0x1d9698b7u,SiteKind::split,0x60u,-36035658},{0x1d96e5a4u,SiteKind::intact,0x58u,0},
    {0x1d96ed07u,SiteKind::split,0x68u,-18170875},{0x1d97c253u,SiteKind::intact,0x68u,0},{0x1d97c2ebu,SiteKind::intact,0x60u,0},
    {0x1d98a21au,SiteKind::split,0x70u,-21593042},{0x1d98a3abu,SiteKind::intact,0x58u,0},{0x1d98bc5eu,SiteKind::intact,0x70u,0},
    {0x1da02da1u,SiteKind::intact,0x68u,0},{0x1da06636u,SiteKind::intact,0x68u,0},{0x1da075fcu,SiteKind::intact,0x60u,0},
    {0x1da0a3d5u,SiteKind::split,0x60u,-8189138},{0x1da0c280u,SiteKind::intact,0x60u,0},{0x1da4470fu,SiteKind::split,0x60u,-22459072},
    {0x1da449e0u,SiteKind::intact,0x70u,0},{0x1da46212u,SiteKind::intact,0x68u,0},{0x1da4aa54u,SiteKind::intact,0x60u,0},
    {0x1da7a1b3u,SiteKind::intact,0x68u,0},{0x1da7dd2fu,SiteKind::intact,0x68u,0},{0x1da9c44bu,SiteKind::intact,0x68u,0},
    {0x1da9d7ddu,SiteKind::split,0x70u,13518818},{0x1da9f390u,SiteKind::intact,0x60u,0},{0x1daa2a9du,SiteKind::intact,0x68u,0},
    {0x1daaf149u,SiteKind::intact,0x68u,0},{0x1dabbde7u,SiteKind::split,0x60u,32067885},{0x1dac1cd8u,SiteKind::intact,0x60u,0},
    {0x1dac5d2au,SiteKind::intact,0x68u,0},{0x1dadfe99u,SiteKind::split,0x70u,-452888478},{0x1daf078au,SiteKind::intact,0x60u,0},
    {0x1daf1f7du,SiteKind::intact,0x68u,0},{0x1daf82f0u,SiteKind::intact,0x70u,0},{0x1dafc520u,SiteKind::split,0x78u,-9423685},
    {0x1dafd58bu,SiteKind::split,0x68u,22481453},{0x1db012d2u,SiteKind::intact,0x68u,0},{0x1db0363eu,SiteKind::intact,0x60u,0},
    {0x1db09770u,SiteKind::intact,0x68u,0},{0x1db25548u,SiteKind::intact,0x58u,0},{0x1db28af4u,SiteKind::intact,0x60u,0},
    {0x1db2d4e1u,SiteKind::intact,0x70u,0},{0x1db300c3u,SiteKind::split,0x60u,-9106986},{0x1db305e9u,SiteKind::intact,0x68u,0},
    {0x1db30697u,SiteKind::split,0x60u,-4199900},{0x1db31c71u,SiteKind::intact,0x68u,0},{0x1db371aeu,SiteKind::intact,0x60u,0},
    {0x1db4597cu,SiteKind::intact,0x70u,0},{0x1db5290fu,SiteKind::split,0x58u,-9472735},{0x1db594d6u,SiteKind::intact,0x68u,0},
    {0x1db59e52u,SiteKind::intact,0x60u,0},{0x1db5c159u,SiteKind::split,0x70u,-422251},{0x1db60363u,SiteKind::split,0x68u,-523137},
    {0x1dc99890u,SiteKind::intact,0x58u,0},{0x1dc999a0u,SiteKind::intact,0x68u,0},{0x1dc9b436u,SiteKind::intact,0x68u,0},
    {0x1dc9f72fu,SiteKind::intact,0x60u,0},{0x1dca042cu,SiteKind::intact,0x68u,0},{0x1dca78cau,SiteKind::intact,0x68u,0},
    {0x1dcaae84u,SiteKind::intact,0x60u,0},{0x1dcae23fu,SiteKind::split,0x70u,-21533255},{0x1dcb338au,SiteKind::intact,0x60u,0},
    {0x1dcc565du,SiteKind::intact,0x68u,0},{0x1dcc6f95u,SiteKind::intact,0x68u,0},{0x1dcc901cu,SiteKind::intact,0x68u,0},
    {0x1dcc9251u,SiteKind::intact,0x70u,0},{0x1dccc8c3u,SiteKind::intact,0x60u,0},{0x1dcd0999u,SiteKind::split,0x60u,-3748544},
    {0x1dce77a1u,SiteKind::split,0x60u,-5998849},{0x1dce9c28u,SiteKind::intact,0x60u,0},{0x1dceb5f8u,SiteKind::intact,0x60u,0},
    {0x1dcec067u,SiteKind::intact,0x60u,0},{0x1dced147u,SiteKind::split,0x60u,-48912062},{0x1dced1e4u,SiteKind::intact,0x70u,0},
    {0x1dcf5cf4u,SiteKind::intact,0x68u,0},{0x1dcf617bu,SiteKind::split,0x60u,3074477},{0x1dcf967eu,SiteKind::intact,0x68u,0},
    {0x1dd10b96u,SiteKind::intact,0x58u,0},{0x1dd9a262u,SiteKind::intact,0x70u,0},{0x1dd9b3ccu,SiteKind::split,0x60u,-464480835},
    {0x1ddac2c0u,SiteKind::intact,0x78u,0},{0x1ddb1d57u,SiteKind::intact,0x68u,0},{0x1ddb3642u,SiteKind::intact,0x70u,0},
    {0x1ddb62a9u,SiteKind::intact,0x68u,0},{0x1ddbb812u,SiteKind::intact,0x60u,0},{0x1ddc6dd1u,SiteKind::intact,0x68u,0},
    {0x1ddc705du,SiteKind::intact,0x58u,0},{0x1ddc978bu,SiteKind::intact,0x68u,0},{0x1ddcadfdu,SiteKind::intact,0x60u,0},
    {0x1de69827u,SiteKind::split,0x68u,6171784},{0x1de817e7u,SiteKind::intact,0x70u,0},{0x1de8817fu,SiteKind::intact,0x68u,0},
    {0x1de8a129u,SiteKind::intact,0x60u,0},{0x1de8c099u,SiteKind::intact,0x60u,0},{0x1de9b583u,SiteKind::split,0x60u,15410269},
    {0x1dea09c5u,SiteKind::intact,0x58u,0},{0x1dea3793u,SiteKind::intact,0x58u,0},{0x1dea746au,SiteKind::intact,0x58u,0},
    {0x1dea88ffu,SiteKind::intact,0x60u,0},{0x1dea98a3u,SiteKind::intact,0x70u,0},{0x1deaa659u,SiteKind::intact,0x60u,0},
    {0x1deb10dcu,SiteKind::intact,0x58u,0},{0x1deb116eu,SiteKind::intact,0x78u,0},{0x1deb413bu,SiteKind::intact,0x68u,0},
    {0x1deb4bd1u,SiteKind::intact,0x60u,0},{0x1debc9fcu,SiteKind::intact,0x68u,0},{0x1ded91acu,SiteKind::intact,0x68u,0},
    {0x1dedc05fu,SiteKind::intact,0x78u,0},{0x1dedca85u,SiteKind::intact,0x78u,0},{0x1deddaaau,SiteKind::intact,0x68u,0},
    {0x1dee0553u,SiteKind::intact,0x70u,0},{0x1df01825u,SiteKind::split,0x70u,-3792656},{0x1df1cb46u,SiteKind::intact,0x68u,0},
    {0x1df3411cu,SiteKind::intact,0x68u,0},{0x1df40df1u,SiteKind::intact,0x60u,0},{0x1df4a16du,SiteKind::intact,0x70u,0},
    {0x1df4a317u,SiteKind::split,0x78u,26030180},{0x1df4a978u,SiteKind::intact,0x60u,0},{0x1df4acb2u,SiteKind::intact,0x70u,0},
    {0x1df4db1au,SiteKind::intact,0x68u,0},{0x1df4dc7du,SiteKind::split,0x78u,-34345282},{0x1df56b77u,SiteKind::intact,0x60u,0},
    {0x1df578deu,SiteKind::intact,0x78u,0},{0x1df5b0e7u,SiteKind::intact,0x68u,0},{0x1df5bd30u,SiteKind::intact,0x60u,0},
    {0x1df5c1acu,SiteKind::split,0x68u,3354848},{0x1df5f83eu,SiteKind::split,0x68u,6929539},{0x1df9b9a2u,SiteKind::intact,0x60u,0},
    {0x1dfa0522u,SiteKind::split,0x68u,-28587117},{0x1dfc62d0u,SiteKind::split,0x58u,2931217},{0x1dffb339u,SiteKind::split,0x60u,-1404992},
    {0x1dffc96cu,SiteKind::intact,0x60u,0},{0x1e000cf5u,SiteKind::intact,0x58u,0},{0x1e002be8u,SiteKind::intact,0x60u,0},
    {0x1e007818u,SiteKind::split,0x78u,-35744233},{0x1e00a41eu,SiteKind::split,0x68u,18831760},{0x1e011359u,SiteKind::intact,0x70u,0},
    {0x1e01444au,SiteKind::intact,0x60u,0},{0x1e0156abu,SiteKind::intact,0x60u,0},{0x1e017cafu,SiteKind::intact,0x60u,0},
    {0x1e01cb66u,SiteKind::intact,0x68u,0},{0x1e01e38bu,SiteKind::intact,0x60u,0},{0x1e0215a6u,SiteKind::split,0x60u,-6969981},
    {0x1e0225d6u,SiteKind::split,0x60u,-46238849},{0x1e025d2au,SiteKind::intact,0x68u,0},{0x1e02ca14u,SiteKind::intact,0x68u,0},
    {0x1e0332c3u,SiteKind::split,0x60u,-26422075},{0x1e034abdu,SiteKind::split,0x68u,-49293686},{0x1e039d75u,SiteKind::intact,0x60u,0},
    {0x1e056edfu,SiteKind::intact,0x58u,0},{0x1e05e02du,SiteKind::intact,0x60u,0},{0x1e0661e4u,SiteKind::intact,0x68u,0},
    {0x1e066bd3u,SiteKind::split,0x60u,-46204504},{0x1e07b66au,SiteKind::intact,0x68u,0},{0x1e07e0eeu,SiteKind::intact,0x70u,0},
    {0x1e0802fcu,SiteKind::intact,0x60u,0},{0x1e09f968u,SiteKind::intact,0x60u,0},{0x1e0a0806u,SiteKind::split,0x68u,-38857622},
    {0x1e0a2557u,SiteKind::split,0x58u,-574109},{0x1e0a45fdu,SiteKind::intact,0x68u,0},{0x1e0a678du,SiteKind::intact,0x68u,0},
    {0x1e0a7647u,SiteKind::intact,0x60u,0},{0x1e0b3f47u,SiteKind::split,0x68u,-47571210},{0x1e0b6e33u,SiteKind::intact,0x68u,0},
    {0x1e0bcb65u,SiteKind::split,0x68u,-5790990},{0x1e133552u,SiteKind::intact,0x60u,0},{0x1e1349e3u,SiteKind::intact,0x68u,0},
    {0x1e154a85u,SiteKind::intact,0x60u,0},{0x1e154b94u,SiteKind::split,0x58u,-467961025},{0x1e1551a7u,SiteKind::intact,0x60u,0},
    {0x1e1598d7u,SiteKind::intact,0x78u,0},{0x1e159f9cu,SiteKind::intact,0x68u,0},{0x1e15a770u,SiteKind::split,0x60u,3035002},
    {0x1e15cc6eu,SiteKind::intact,0x70u,0},{0x1e15e6efu,SiteKind::intact,0x70u,0},{0x1e163e09u,SiteKind::intact,0x70u,0},
    {0x1e164143u,SiteKind::intact,0x68u,0},{0x1e16557au,SiteKind::intact,0x60u,0},{0x1e166adeu,SiteKind::intact,0x60u,0},
    {0x1e16c78eu,SiteKind::intact,0x70u,0},{0x1e16d262u,SiteKind::intact,0x60u,0},{0x1e1845ccu,SiteKind::intact,0x60u,0},
    {0x1e18594fu,SiteKind::intact,0x60u,0},{0x1e188861u,SiteKind::intact,0x58u,0},{0x1e193819u,SiteKind::intact,0x70u,0},
    {0x1e19559fu,SiteKind::intact,0x70u,0},{0x1e1ade1fu,SiteKind::intact,0x60u,0},{0x1e1c4c82u,SiteKind::split,0x60u,-38511649},
    {0x1e1c7b9bu,SiteKind::intact,0x68u,0},{0x1e1c8112u,SiteKind::split,0x68u,-16044321},{0x1e1cc349u,SiteKind::intact,0x68u,0},
    {0x1e1ccd77u,SiteKind::intact,0x60u,0},{0x1e1ceaacu,SiteKind::intact,0x60u,0},{0x1e1d3c82u,SiteKind::intact,0x70u,0},
    {0x1e253209u,SiteKind::intact,0x60u,0},{0x1e26c146u,SiteKind::intact,0x60u,0},{0x1e26c484u,SiteKind::intact,0x58u,0},
    {0x1e26de4fu,SiteKind::intact,0x58u,0},{0x1e28e366u,SiteKind::intact,0x60u,0},{0x1e29795au,SiteKind::intact,0x70u,0},
    {0x1e2b4121u,SiteKind::intact,0x68u,0},{0x1e2b7967u,SiteKind::intact,0x70u,0},{0x1e2bf191u,SiteKind::split,0x68u,-2225761},
    {0x1e2c55d8u,SiteKind::intact,0x68u,0},{0x1e2d5144u,SiteKind::intact,0x60u,0},{0x1e421e62u,SiteKind::intact,0x60u,0},
    {0x1e4244afu,SiteKind::split,0x60u,22156808},{0x1e433178u,SiteKind::intact,0x60u,0},{0x1e436287u,SiteKind::split,0x60u,-216524},
    {0x1e438cd4u,SiteKind::intact,0x70u,0},{0x1e440677u,SiteKind::intact,0x68u,0},{0x1e44a85cu,SiteKind::split,0x68u,-40174210},
    {0x1e44b4b7u,SiteKind::split,0x60u,-51853013},{0x1e44c001u,SiteKind::intact,0x70u,0},{0x1e4676aau,SiteKind::intact,0x60u,0},
    {0x1e5d3d76u,SiteKind::intact,0x68u,0},{0x1e5d812fu,SiteKind::intact,0x70u,0},{0x1e5e08fdu,SiteKind::intact,0x70u,0},
    {0x1e5e49d9u,SiteKind::intact,0x60u,0},{0x1e5fc02eu,SiteKind::intact,0x60u,0},{0x1e605abau,SiteKind::split,0x68u,7665766},
    {0x1e605f1au,SiteKind::intact,0x60u,0},{0x1e612bc3u,SiteKind::intact,0x70u,0},{0x1e614091u,SiteKind::intact,0x70u,0},
    {0x1e61ca2du,SiteKind::intact,0x58u,0},{0x1e61f63eu,SiteKind::intact,0x60u,0},{0x1e621cc0u,SiteKind::intact,0x68u,0},
    {0x1e62363fu,SiteKind::split,0x60u,-21095221},{0x1e6712d9u,SiteKind::split,0x58u,-7813818},{0x1e674b0fu,SiteKind::intact,0x60u,0},
    {0x1e675baau,SiteKind::intact,0x68u,0},{0x1e6778b9u,SiteKind::intact,0x58u,0},{0x1e679937u,SiteKind::intact,0x68u,0},
    {0x1e67b4e9u,SiteKind::split,0x60u,-15678477},{0x1e67f92cu,SiteKind::intact,0x68u,0},{0x1e68bb3au,SiteKind::intact,0x68u,0},
    {0x1e68c7bau,SiteKind::intact,0x60u,0},{0x1e68c989u,SiteKind::intact,0x60u,0},{0x1e690336u,SiteKind::intact,0x68u,0},
    {0x1e6960d1u,SiteKind::split,0x70u,-14039562},{0x1e69d95bu,SiteKind::intact,0x68u,0},{0x1e69df7cu,SiteKind::intact,0x68u,0},
    {0x1e6a1132u,SiteKind::intact,0x68u,0},{0x1e6a1e12u,SiteKind::intact,0x70u,0},{0x1e6ad288u,SiteKind::intact,0x60u,0},
    {0x1e6b8057u,SiteKind::intact,0x60u,0},{0x1e6bc882u,SiteKind::intact,0x68u,0},{0x1e6c724eu,SiteKind::intact,0x68u,0},
    {0x1e6c7282u,SiteKind::split,0x70u,-10599100},{0x1e6ca5a3u,SiteKind::intact,0x68u,0},{0x1e6cae35u,SiteKind::split,0x68u,-9431625},
    {0x1e6cb079u,SiteKind::intact,0x58u,0},{0x1e6cb27cu,SiteKind::intact,0x60u,0},{0x1e6d3961u,SiteKind::intact,0x70u,0},
    {0x1e6d499cu,SiteKind::intact,0x60u,0},{0x1e6d759du,SiteKind::intact,0x70u,0},{0x1e6f294bu,SiteKind::intact,0x58u,0},
    {0x1e6f3696u,SiteKind::intact,0x58u,0},{0x1e6f52eeu,SiteKind::intact,0x60u,0},{0x1e6f7c20u,SiteKind::intact,0x68u,0},
    {0x1e6fbb72u,SiteKind::intact,0x58u,0},{0x1e6fcf8cu,SiteKind::split,0x58u,-10923071},{0x1e71891au,SiteKind::intact,0x68u,0},
    {0x1e71f9f1u,SiteKind::intact,0x60u,0},{0x1e71ff27u,SiteKind::intact,0x68u,0},{0x1e73875du,SiteKind::intact,0x68u,0},
    {0x1e7576f5u,SiteKind::intact,0x68u,0},{0x1e757802u,SiteKind::intact,0x68u,0},{0x1e75ce4eu,SiteKind::intact,0x70u,0},
    {0x1e75e83bu,SiteKind::intact,0x68u,0},{0x1e76846eu,SiteKind::intact,0x60u,0},{0x1e775306u,SiteKind::split,0x68u,-14813636},
    {0x1e78103eu,SiteKind::intact,0x60u,0},{0x1e784811u,SiteKind::intact,0x70u,0},{0x1e93df34u,SiteKind::split,0x68u,17184319},
    {0x1e943ba9u,SiteKind::intact,0x58u,0},{0x1e94415bu,SiteKind::split,0x70u,-477379742},{0x1e94acf9u,SiteKind::intact,0x70u,0},
    {0x1e94b826u,SiteKind::split,0x60u,-9597132},{0x1e94dc1eu,SiteKind::intact,0x68u,0},{0x1e972f48u,SiteKind::intact,0x68u,0},
    {0x1e975bfcu,SiteKind::intact,0x60u,0},{0x1e9950aeu,SiteKind::intact,0x60u,0},{0x1e995845u,SiteKind::intact,0x60u,0},
    {0x1e9bbea8u,SiteKind::split,0x60u,-35843873},{0x1e9bf9a6u,SiteKind::intact,0x78u,0},{0x1e9c769du,SiteKind::split,0x60u,-16008337},
    {0x1e9e2599u,SiteKind::intact,0x60u,0},{0x1e9e263bu,SiteKind::intact,0x70u,0},{0x1e9e43e2u,SiteKind::split,0x68u,3778911},
    {0x1e9e5afdu,SiteKind::intact,0x68u,0},{0x1e9ebf31u,SiteKind::intact,0x70u,0},{0x1e9edcd6u,SiteKind::intact,0x60u,0},
    {0x1ea07414u,SiteKind::intact,0x60u,0},{0x1ea3dd26u,SiteKind::intact,0x60u,0},{0x1ea3e82eu,SiteKind::intact,0x60u,0},
    {0x1ea3f336u,SiteKind::split,0x68u,-36564000},{0x1ea43799u,SiteKind::intact,0x60u,0},{0x1ea51dc5u,SiteKind::intact,0x60u,0},
    {0x1ea539e7u,SiteKind::split,0x60u,-493155485},{0x1ea6ebe5u,SiteKind::intact,0x68u,0},{0x1ea6f6aeu,SiteKind::split,0x68u,-44111265},
    {0x1ea741feu,SiteKind::intact,0x68u,0},{0x1ec0b86du,SiteKind::split,0x68u,-13467774},{0x1ec0d97du,SiteKind::intact,0x68u,0},
    {0x1ec0db19u,SiteKind::intact,0x60u,0},{0x1ec10ec5u,SiteKind::intact,0x60u,0},{0x1ec13a5cu,SiteKind::split,0x58u,-23366747},
    {0x1ec2f5a9u,SiteKind::intact,0x58u,0},{0x1ec4f1f3u,SiteKind::intact,0x68u,0},{0x1ec4f707u,SiteKind::intact,0x70u,0},
    {0x1ec51e76u,SiteKind::intact,0x68u,0},{0x1ec53144u,SiteKind::intact,0x78u,0},{0x1ec6cbf2u,SiteKind::intact,0x60u,0},
    {0x1ec77800u,SiteKind::split,0x78u,-21992231},{0x1ec7840du,SiteKind::intact,0x58u,0},{0x1ec79a25u,SiteKind::intact,0x60u,0},
    {0x1ec7bb01u,SiteKind::split,0x68u,-49079434},{0x1ec7d45fu,SiteKind::intact,0x60u,0},{0x1ec7ef0au,SiteKind::split,0x68u,-11654630},
    {0x1ec8b513u,SiteKind::intact,0x58u,0},{0x1ec94b10u,SiteKind::intact,0x60u,0},{0x1ec9ba98u,SiteKind::split,0x60u,4261771},
    {0x1ecb7dc7u,SiteKind::intact,0x70u,0},{0x1ecbae7cu,SiteKind::intact,0x60u,0},{0x1ecc342bu,SiteKind::intact,0x60u,0},
    {0x1ecc34dbu,SiteKind::intact,0x70u,0},{0x1ecc8a82u,SiteKind::intact,0x58u,0},{0x1ecc8ebbu,SiteKind::intact,0x78u,0},
    {0x1eccd708u,SiteKind::split,0x58u,-5542109},{0x1ece7d4fu,SiteKind::intact,0x68u,0},{0x1ecfa8dcu,SiteKind::intact,0x60u,0},
    {0x1ecfb8b8u,SiteKind::intact,0x70u,0},{0x1ed02facu,SiteKind::split,0x70u,-32400291},{0x1ed05382u,SiteKind::split,0x60u,3795673},
    {0x1ed2251cu,SiteKind::split,0x60u,-10802669},{0x1ed26470u,SiteKind::split,0x58u,-26664511},{0x1ed2678eu,SiteKind::intact,0x68u,0},
    {0x1ed3b059u,SiteKind::split,0x60u,-32944584},{0x1ed3f9b0u,SiteKind::split,0x68u,-18745683},{0x1ed41c17u,SiteKind::split,0x60u,-50680075},
    {0x1ed526a0u,SiteKind::intact,0x60u,0},{0x1ed55187u,SiteKind::intact,0x68u,0},{0x1ed556a1u,SiteKind::intact,0x60u,0},
    {0x1ed587f8u,SiteKind::intact,0x60u,0},{0x1ed5b45bu,SiteKind::intact,0x68u,0},{0x1ed5bb01u,SiteKind::intact,0x60u,0},
    {0x1ed5facbu,SiteKind::intact,0x58u,0},{0x1ed65457u,SiteKind::intact,0x60u,0},{0x1ed81974u,SiteKind::split,0x68u,-42576884},
    {0x1ed82d95u,SiteKind::intact,0x68u,0},{0x1ed8a169u,SiteKind::intact,0x70u,0},{0x1ed8b9b4u,SiteKind::split,0x68u,-52462193},
    {0x1ed98852u,SiteKind::intact,0x70u,0},{0x1edb82bfu,SiteKind::split,0x68u,-25365886},{0x1edb984cu,SiteKind::intact,0x78u,0},
    {0x1edc06fcu,SiteKind::intact,0x58u,0},{0x1edc083au,SiteKind::intact,0x60u,0},{0x1edc117au,SiteKind::intact,0x58u,0},
    {0x1edc2eafu,SiteKind::intact,0x60u,0},{0x1edcae5du,SiteKind::intact,0x60u,0},{0x1ede25a4u,SiteKind::split,0x60u,-33428513},
    {0x1ede5ee7u,SiteKind::intact,0x70u,0},{0x1edee103u,SiteKind::intact,0x58u,0},{0x1edee7d6u,SiteKind::intact,0x60u,0},
    {0x1edf485bu,SiteKind::intact,0x58u,0},{0x1edfa13eu,SiteKind::intact,0x60u,0},{0x1edfbecdu,SiteKind::split,0x78u,-27002393},
    {0x1edfd380u,SiteKind::intact,0x60u,0},{0x1ee102c0u,SiteKind::intact,0x68u,0},{0x1ee112efu,SiteKind::intact,0x60u,0},
    {0x1ee12ef2u,SiteKind::intact,0x78u,0},{0x1ee1783au,SiteKind::intact,0x60u,0},{0x1ee1ef73u,SiteKind::intact,0x58u,0},
    {0x1ee47facu,SiteKind::intact,0x68u,0},{0x1ee482fbu,SiteKind::intact,0x68u,0},{0x1ee672c1u,SiteKind::intact,0x70u,0},
    {0x1ee692edu,SiteKind::intact,0x68u,0},{0x1ee6c45bu,SiteKind::intact,0x60u,0},{0x1ee6de7du,SiteKind::intact,0x58u,0},
    {0x1ee72329u,SiteKind::split,0x68u,-34392358},{0x1ee72674u,SiteKind::intact,0x60u,0},{0x1ee72aeau,SiteKind::intact,0x58u,0},
    {0x1ee76b8bu,SiteKind::intact,0x60u,0},{0x1ee78a8du,SiteKind::intact,0x70u,0},{0x1ee7aaefu,SiteKind::split,0x68u,-30344976},
    {0x1ee99641u,SiteKind::intact,0x60u,0},{0x1ee99c1eu,SiteKind::intact,0x60u,0},{0x1ee9cfc9u,SiteKind::intact,0x60u,0},
    {0x1ee9f617u,SiteKind::intact,0x68u,0},{0x1eea0831u,SiteKind::intact,0x70u,0},{0x1eea375eu,SiteKind::intact,0x60u,0},
    {0x1eea3988u,SiteKind::intact,0x60u,0},{0x1eea77b6u,SiteKind::split,0x70u,-474213271},{0x1ef29b65u,SiteKind::intact,0x60u,0},
    {0x1ef29ca1u,SiteKind::intact,0x70u,0},{0x1ef2d168u,SiteKind::intact,0x58u,0},{0x1ef32b8au,SiteKind::intact,0x60u,0},
    {0x1ef392f1u,SiteKind::intact,0x58u,0},{0x1ef3a8abu,SiteKind::intact,0x68u,0},{0x1ef3d96bu,SiteKind::intact,0x60u,0},
    {0x1ef41589u,SiteKind::intact,0x68u,0},{0x1f0694aeu,SiteKind::intact,0x78u,0},{0x1f075309u,SiteKind::intact,0x68u,0},
    {0x1f09ad31u,SiteKind::intact,0x78u,0},{0x1f09db15u,SiteKind::intact,0x68u,0},{0x1f0a6a26u,SiteKind::intact,0x60u,0},
    {0x1f0ab790u,SiteKind::intact,0x58u,0},{0x1f0aef51u,SiteKind::split,0x60u,-19675977},{0x1f0af42au,SiteKind::split,0x58u,-23386274},
    {0x1f0c8c9bu,SiteKind::split,0x68u,-51318929},{0x1f0cb940u,SiteKind::intact,0x68u,0},{0x1f0d011au,SiteKind::split,0x68u,-53843086},
    {0x1f0d1a30u,SiteKind::split,0x60u,-17420188},{0x1f0d35feu,SiteKind::intact,0x68u,0},{0x1f1fc512u,SiteKind::intact,0x60u,0},
    {0x1f1ffc65u,SiteKind::split,0x68u,-14419804},{0x1f2033fcu,SiteKind::split,0x68u,-33090717},{0x1f2050afu,SiteKind::intact,0x68u,0},
    {0x1f27cbe0u,SiteKind::intact,0x68u,0},{0x1f282e92u,SiteKind::intact,0x60u,0},{0x1f3014ccu,SiteKind::intact,0x60u,0},
    {0x1f30d716u,SiteKind::intact,0x68u,0},{0x1f316bfeu,SiteKind::intact,0x60u,0},{0x1f31715du,SiteKind::split,0x70u,-6398940},
    {0x1f43fef5u,SiteKind::intact,0x60u,0},{0x1f44412du,SiteKind::intact,0x68u,0},{0x1f447edcu,SiteKind::split,0x68u,-22797607},
    {0x1f44f355u,SiteKind::intact,0x68u,0},{0x1f45364cu,SiteKind::intact,0x70u,0},{0x1f45977bu,SiteKind::intact,0x60u,0},
    {0x1f4aa056u,SiteKind::intact,0x68u,0},{0x1f4bbed9u,SiteKind::intact,0x68u,0},{0x1f4bdb11u,SiteKind::intact,0x60u,0},
    {0x1f4c01f7u,SiteKind::intact,0x68u,0},{0x1f4c17a4u,SiteKind::split,0x68u,-22950506},{0x1f4c1824u,SiteKind::intact,0x70u,0},
    {0x1f4c3193u,SiteKind::intact,0x58u,0},{0x1f4c35f9u,SiteKind::intact,0x58u,0},{0x1f4c37fcu,SiteKind::intact,0x60u,0},
    {0x1f50f8d2u,SiteKind::intact,0x70u,0},{0x1f5128ffu,SiteKind::intact,0x68u,0},{0x1f513ec0u,SiteKind::intact,0x68u,0},
    {0x1f5168a1u,SiteKind::split,0x68u,1727105},{0x1f52104cu,SiteKind::intact,0x60u,0},{0x1f522f3eu,SiteKind::intact,0x70u,0},
    {0x1f53af50u,SiteKind::intact,0x60u,0},{0x1f53b716u,SiteKind::intact,0x68u,0},{0x1f62cc4fu,SiteKind::intact,0x60u,0},
    {0x1f62f517u,SiteKind::intact,0x68u,0},{0x1f634e65u,SiteKind::intact,0x58u,0},{0x1f635e61u,SiteKind::intact,0x60u,0},
    {0x1f63d581u,SiteKind::split,0x70u,-56623127},{0x1f6ba2ebu,SiteKind::intact,0x70u,0},{0x1f6c111du,SiteKind::split,0x68u,-27194942},
    {0x1f6c3a2fu,SiteKind::intact,0x60u,0},{0x1f73adedu,SiteKind::intact,0x58u,0},{0x1f73bbd7u,SiteKind::intact,0x60u,0},
    {0x1f73f55eu,SiteKind::intact,0x70u,0},{0x1f740bebu,SiteKind::intact,0x60u,0},{0x1f75e03bu,SiteKind::intact,0x68u,0},
    {0x1f77dd7fu,SiteKind::intact,0x68u,0},{0x1f77fe58u,SiteKind::intact,0x60u,0},{0x1f78020eu,SiteKind::intact,0x58u,0},
    {0x1f7814bbu,SiteKind::split,0x60u,-30145835},{0x1f79c053u,SiteKind::intact,0x68u,0},{0x1f79c6acu,SiteKind::intact,0x68u,0},
    {0x1f7a10dcu,SiteKind::intact,0x60u,0},{0x1f7a4a25u,SiteKind::intact,0x68u,0},{0x1f7a6e04u,SiteKind::intact,0x58u,0},
    {0x1f7a87a5u,SiteKind::split,0x60u,-492574529},{0x1f7a8a87u,SiteKind::intact,0x60u,0},{0x1f7a900eu,SiteKind::intact,0x58u,0},
    {0x1f7b0d05u,SiteKind::intact,0x60u,0},{0x1f7b56abu,SiteKind::intact,0x78u,0},{0x1f7bcc19u,SiteKind::intact,0x70u,0},
    {0x1f7d54d4u,SiteKind::split,0x68u,-26509019},{0x1f7fede6u,SiteKind::split,0x68u,-68169710},{0x1f801830u,SiteKind::intact,0x60u,0},
    {0x1f8176fau,SiteKind::split,0x58u,-44280987},{0x1f81ac7eu,SiteKind::intact,0x60u,0},{0x1f946a3cu,SiteKind::intact,0x60u,0},
    {0x1f94dc03u,SiteKind::split,0x60u,-36295556},{0x1f94ebc3u,SiteKind::split,0x60u,-20223422},{0x1f94ebf2u,SiteKind::intact,0x60u,0},
    {0x1f960440u,SiteKind::intact,0x58u,0},{0x1f964ee6u,SiteKind::split,0x68u,-19522926},{0x1f966edbu,SiteKind::split,0x68u,-59600529},
    {0x1f967f67u,SiteKind::intact,0x60u,0},{0x1f96aaa9u,SiteKind::intact,0x68u,0},{0x1f972b68u,SiteKind::intact,0x60u,0},
    {0x1f9770b8u,SiteKind::intact,0x70u,0},{0x1f979b5eu,SiteKind::intact,0x60u,0},{0x1f99fa4au,SiteKind::split,0x68u,-24181246},
    {0x1f9a4a33u,SiteKind::intact,0x68u,0},{0x1f9ac546u,SiteKind::split,0x60u,-494919105},{0x1f9afc47u,SiteKind::split,0x60u,-43063057},
    {0x1f9b2405u,SiteKind::intact,0x58u,0},{0x1f9b5b37u,SiteKind::intact,0x68u,0},{0x1f9b7e1au,SiteKind::split,0x68u,-32724656},
    {0x1f9bb835u,SiteKind::intact,0x70u,0},{0x1f9bddc5u,SiteKind::intact,0x68u,0},{0x1f9bfa52u,SiteKind::intact,0x68u,0},
    {0x1f9c310au,SiteKind::intact,0x68u,0},{0x1f9c4aacu,SiteKind::intact,0x60u,0},{0x1f9ca2f1u,SiteKind::intact,0x70u,0},
    {0x1f9cd41bu,SiteKind::intact,0x68u,0},{0x1f9ce8bfu,SiteKind::intact,0x68u,0},{0x1f9cffc8u,SiteKind::intact,0x60u,0},
    {0x1f9d03f4u,SiteKind::intact,0x58u,0},{0x1f9d09e3u,SiteKind::intact,0x68u,0},{0x1f9d7c72u,SiteKind::intact,0x60u,0},
    {0x1f9d8ae1u,SiteKind::intact,0x70u,0}
}};

static_assert(sites.size() == 1219);
static_assert(sites.front().rva == 0xa3f04u);
static_assert(sites.back().rva == 0x1f9d8ae1u);

inline constexpr size_t count_kind(SiteKind kind) noexcept {
    size_t count = 0;
    for (const auto& site : sites) if (site.kind == kind) ++count;
    return count;
}
static_assert(count_kind(SiteKind::intact) == intact_site_count);
static_assert(count_kind(SiteKind::split) == split_site_count);

inline void stock_bytes(const Site& site, unsigned char (&out)[8]) noexcept {
    out[0] = 0x89;
    out[1] = 0x04;
    out[2] = 0x8a;
    if (site.kind == SiteKind::intact) {
        out[3] = 0x83;
        out[4] = 0x45;
        out[5] = site.off;
        out[6] = 0xff;
        out[7] = 0x00;
    } else {
        out[3] = 0xe9;
        std::memcpy(out + 4, &site.rel32, sizeof(int32_t));
    }
}

struct TextRange {
    uintptr_t begin{};
    uintptr_t end{};
};

struct SyncConfig {
    using AdjustFn = uint32_t (*)(const SyncConfig*, uint8_t*, uint32_t);
    AdjustFn adjust_fn{};
    size_t range_count{};
    std::array<TextRange, 8> ranges{};
};
static_assert(offsetof(SyncConfig, adjust_fn) == 0);
static_assert(sizeof(SyncConfig) <= 0x100);

struct HandlerContext {
    uint32_t* computed_checksum;
    const uint32_t* original_checksum;
};

inline bool in_text_ranges(const SyncConfig* cfg, const uint32_t* pointer) noexcept {
    if (!cfg || !pointer) return false;
    const auto addr = reinterpret_cast<uintptr_t>(pointer);
    for (size_t i = 0; i < cfg->range_count; ++i) {
        const auto& range = cfg->ranges[i];
        if (addr >= range.begin && addr <= range.end && range.end - addr >= sizeof(uint32_t)) {
            return true;
        }
    }
    return false;
}

inline uint32_t adjust_integrity_checksum(const SyncConfig* cfg, uint8_t* stack_frame, uint32_t current_checksum) noexcept {
    if (!cfg || !stack_frame) return current_checksum;
    const auto frame_addr = reinterpret_cast<uintptr_t>(stack_frame);
    if (frame_addr < 0x10000 || frame_addr > UINTPTR_MAX - 0x90) return current_checksum;
    const uintptr_t stack_base = __readgsqword(0x08);
    const uintptr_t stack_limit = __readgsqword(0x10);
    const bool on_thread_stack = (frame_addr >= stack_limit && frame_addr + 0x90 <= stack_base);

    for (uint32_t frame_offset = 0; frame_offset < 0x90; frame_offset += 8) {
        HandlerContext candidate{};
        std::memcpy(&candidate, stack_frame + frame_offset, sizeof(candidate));
        if (!in_text_ranges(cfg, candidate.original_checksum)) continue;
        const auto computed_addr = reinterpret_cast<uintptr_t>(candidate.computed_checksum);
        if (computed_addr < 0x10000 || computed_addr > UINTPTR_MAX - sizeof(uint32_t)) continue;
        const uintptr_t distance = frame_addr >= computed_addr ? (frame_addr - computed_addr) : (computed_addr - frame_addr);
        if (distance >= 0x1000) continue;
        if (on_thread_stack && (computed_addr < stack_limit || computed_addr + sizeof(uint32_t) > stack_base)) continue;
        if (*candidate.computed_checksum == current_checksum) {
            const uint32_t expected = *candidate.original_checksum;
            *candidate.computed_checksum = expected;
            return expected;
        }
    }
    return current_checksum;
}

inline bool readable_range(uintptr_t address, size_t size) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
    if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const auto region_end = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    return address <= region_end && size <= region_end - address;
}

inline bool external_executable(uintptr_t target, uintptr_t base, size_t image_size) noexcept {
    if (target >= base && target - base < image_size) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<const void*>(target), &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
    if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const DWORD protect = info.Protect & 0xff;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ ||
           protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
}

inline SyncConfig make_sync_config(uintptr_t base, size_t image_size, std::span<const TextRange> explicit_ranges = {}) noexcept {
    SyncConfig cfg{};
    cfg.adjust_fn = &adjust_integrity_checksum;
    if (!explicit_ranges.empty()) {
        const size_t count = std::min(explicit_ranges.size(), cfg.ranges.size());
        for (size_t i = 0; i < count; ++i) cfg.ranges[i] = explicit_ranges[i];
        cfg.range_count = count;
        return cfg;
    }
    if (readable_range(base, 0x1000)) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew <= 0x800) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<uintptr_t>(dos->e_lfanew));
            if (readable_range(reinterpret_cast<uintptr_t>(nt), sizeof(IMAGE_NT_HEADERS64)) &&
                nt->Signature == IMAGE_NT_SIGNATURE &&
                nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                nt->FileHeader.NumberOfSections <= 64) {
                const auto* first_sec = IMAGE_FIRST_SECTION(nt);
                const size_t sec_bytes = static_cast<size_t>(nt->FileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER);
                if (readable_range(reinterpret_cast<uintptr_t>(first_sec), sec_bytes)) {
                    for (WORD i = 0; i < nt->FileHeader.NumberOfSections && cfg.range_count < cfg.ranges.size(); ++i) {
                        const auto& sec = first_sec[i];
                        if ((sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && sec.Misc.VirtualSize > 0) {
                            cfg.ranges[cfg.range_count++] = TextRange{
                                base + sec.VirtualAddress,
                                base + sec.VirtualAddress + sec.Misc.VirtualSize
                            };
                        }
                    }
                }
            }
        }
    }
    if (cfg.range_count == 0 && image_size > 0) {
        cfg.ranges[0] = TextRange{base, base + image_size};
        cfg.range_count = 1;
    }
    return cfg;
}

class NearCode {
public:
    static constexpr size_t capacity = 0x10000;
    static constexpr size_t helper_offset = 0x100;
    static constexpr size_t stubs_offset = 0x200;
    static constexpr size_t stub_stride = 32;
    static_assert(stubs_offset + site_count * stub_stride <= capacity);

private:
    unsigned char* memory_{};

    static bool encode_rel32(uintptr_t next_ip, uintptr_t target, int32_t& out) noexcept {
        const auto delta = static_cast<intptr_t>(target) - static_cast<intptr_t>(next_ip);
        if (delta < INT32_MIN || delta > INT32_MAX) return false;
        out = static_cast<int32_t>(delta);
        return true;
    }

public:
    NearCode() = default;
    NearCode(const NearCode&) = delete;
    NearCode& operator=(const NearCode&) = delete;
    NearCode(NearCode&& other) noexcept : memory_(std::exchange(other.memory_, nullptr)) {}
    NearCode& operator=(NearCode&& other) noexcept {
        if (this != &other) {
            release();
            memory_ = std::exchange(other.memory_, nullptr);
        }
        return *this;
    }
    ~NearCode() { release(); }

    void release() noexcept {
        if (memory_) {
            VirtualFree(memory_, 0, MEM_RELEASE);
            memory_ = nullptr;
        }
    }

    bool allocated() const noexcept { return memory_ != nullptr; }
    uintptr_t code_begin() const noexcept { return reinterpret_cast<uintptr_t>(memory_); }
    uintptr_t code_end() const noexcept { return memory_ ? reinterpret_cast<uintptr_t>(memory_) + capacity : 0; }
    uintptr_t stub_address(size_t index) const noexcept {
        return reinterpret_cast<uintptr_t>(memory_) + stubs_offset + index * stub_stride;
    }

    bool prepare(uintptr_t base, size_t image_size, std::span<const TextRange> explicit_ranges = {}) noexcept {
        release();
        if (!base || !image_size || base > UINTPTR_MAX - image_size) return false;
        constexpr uintptr_t reach = 0x7ff00000ull;
        constexpr uintptr_t floor_addr = 0x10000ull;
        if (image_size >= reach) return false;

        const uintptr_t img_end = base + image_size;
        const uintptr_t limit = (base <= UINTPTR_MAX - reach) ? (base + reach) : UINTPTR_MAX;
        if (limit <= floor_addr + capacity) return false;
        const uintptr_t high = limit - capacity;
        const uintptr_t low = (img_end > reach + floor_addr) ? (img_end - reach) : floor_addr;
        if (low >= high) return false;

        // Prefer placing NearCode above the mapped image first; fall back to
        // the full signed-32-bit window [low, high) (e.g. under Wine/Proton).
        if (img_end < high) {
            memory_ = static_cast<unsigned char*>(near_memory::allocate(img_end, high, limit, capacity));
        }
        if (!memory_) {
            memory_ = static_cast<unsigned char*>(near_memory::allocate(low, high, limit, capacity));
        }
        if (!memory_) return false;

        std::memset(memory_, 0xcc, capacity);

        // 1. Write SyncConfig at offset 0x00.
        const SyncConfig cfg = make_sync_config(base, image_size, explicit_ranges);
        std::memcpy(memory_, &cfg, sizeof(cfg));

        // 2. Write Capstone-verified ABI-preserving sync_helper at offset 0x100.
        // Preserves RFLAGS (pushfq/cld/.../popfq), all 15 GPRs (updating low 32
        // bits of saved RAX with adjusted checksum), and volatile XMM0..XMM5,
        // aligns RSP to 16 bytes with 32-byte Windows x64 shadow space.
        static constexpr unsigned char helper_code[] = {
            0x9c,0xfc,0x50,0x51,0x52,0x53,0x55,0x56,0x57,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x60,0xf3,0x0f,0x7f,0x04,0x24,0xf3,0x0f,0x7f,0x4c,0x24,0x10,0xf3,0x0f,0x7f,0x54,0x24,0x20,0xf3,0x0f,0x7f,0x5c,0x24,0x30,0xf3,0x0f,0x7f,0x64,0x24,0x40,0xf3,0x0f,0x7f,0x6c,0x24,0x50,0x48,0x89,0xe3,0x48,0x83,0xe4,0xf0,0x48,0x83,0xec,0x20,0x41,0x89,0xc0,0x48,0x89,0xea,0x48,0x8d,0x0d,0xa8,0xfe,0xff,0xff,0xff,0x15,0xa2,0xfe,0xff,0xff,0x48,0x89,0xdc,0x89,0x84,0x24,0xd0,0x00,0x00,0x00,0xf3,0x0f,0x6f,0x04,0x24,0xf3,0x0f,0x6f,0x4c,0x24,0x10,0xf3,0x0f,0x6f,0x54,0x24,0x20,0xf3,0x0f,0x6f,0x5c,0x24,0x30,0xf3,0x0f,0x6f,0x64,0x24,0x40,0xf3,0x0f,0x6f,0x6c,0x24,0x50,0x48,0x83,0xc4,0x60,0x41,0x5f,0x41,0x5e,0x41,0x5d,0x41,0x5c,0x41,0x5b,0x41,0x5a,0x41,0x59,0x41,0x58,0x5f,0x5e,0x5d,0x5b,0x5a,0x59,0x58,0x9d,0xc3
        };
        std::memcpy(memory_ + helper_offset, helper_code, sizeof(helper_code));

        // 3. Emit per-site mini-stubs for all 1,219 sites.
        const uintptr_t helper_va = reinterpret_cast<uintptr_t>(memory_) + helper_offset;
        for (size_t i = 0; i < site_count; ++i) {
            const auto& site = sites[i];
            unsigned char* stub = memory_ + stubs_offset + i * stub_stride;
            const uintptr_t stub_va = reinterpret_cast<uintptr_t>(stub);

            int32_t call_rel{};
            if (!encode_rel32(stub_va + 5, helper_va, call_rel)) { release(); return false; }
            stub[0] = 0xe8;
            std::memcpy(stub + 1, &call_rel, sizeof(call_rel));

            // Displaced: mov dword ptr [rdx + rcx*4], eax
            stub[5] = 0x89;
            stub[6] = 0x04;
            stub[7] = 0x8a;

            if (site.kind == SiteKind::intact) {
                // Displaced: add dword ptr [rbp + off], -1
                stub[8] = 0x83;
                stub[9] = 0x45;
                stub[10] = site.off;
                stub[11] = 0xff;

                int32_t back_rel{};
                const uintptr_t resume_va = base + site.rva + 7;
                if (!encode_rel32(stub_va + 17, resume_va, back_rel)) { release(); return false; }
                stub[12] = 0xe9;
                std::memcpy(stub + 13, &back_rel, sizeof(back_rel));
            } else {
                int32_t jmp_rel{};
                const uintptr_t target_va = base + site.rva + 8 + static_cast<intptr_t>(site.rel32);
                if (!encode_rel32(stub_va + 13, target_va, jmp_rel)) { release(); return false; }
                stub[8] = 0xe9;
                std::memcpy(stub + 9, &jmp_rel, sizeof(jmp_rel));
            }
        }

        DWORD previous{};
        if (!VirtualProtect(memory_, capacity, PAGE_EXECUTE_READ, &previous)) {
            release();
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), memory_, capacity);
        return true;
    }

    bool encode_site_patch(size_t index, uintptr_t base, unsigned char (&out)[8]) const noexcept {
        if (!memory_ || index >= site_count) return false;
        const auto& site = sites[index];
        const uintptr_t site_va = base + site.rva;
        int32_t jmp_rel{};
        if (!encode_rel32(site_va + 5, stub_address(index), jmp_rel)) return false;
        out[0] = 0xe9;
        std::memcpy(out + 1, &jmp_rel, sizeof(jmp_rel));
        out[5] = 0x90;
        out[6] = 0x90;
        out[7] = 0x90;
        return true;
    }
};

enum class SiteState : uint8_t {
    original,
    client_patched,
    unknown,
    unreadable,
};

enum class PatchError : uint8_t {
    none,
    unknown_bytes,
    unreadable,
    write_failed,
    active_transaction,
    near_alloc_failed,
    pause_failed,
    not_quiescent,
};

struct Transaction {
    std::array<bool, site_count> owned{};
    std::array<SiteState, site_count> observed{};
    std::array<std::array<unsigned char, 8>, site_count> emitted{};
    size_t applied{};
    size_t reused{};
    unsigned failed_rva{};
    PatchError error{PatchError::none};
    bool rollback_ok{true};

    bool owns_any() const noexcept {
        for (const bool value : owned) if (value) return true;
        return false;
    }

    bool owns_all() const noexcept {
        for (const bool value : owned) if (!value) return false;
        return true;
    }

    template<class Read, class ExecCheck>
    static SiteState inspect(const Site& site, uintptr_t base, size_t image_size, Read& read, ExecCheck& is_external_exec) {
        unsigned char bytes[8]{};
        const size_t len = site.length();
        if (!read(site.rva, bytes, len)) return SiteState::unreadable;

        unsigned char stock[8]{};
        stock_bytes(site, stock);
        if (std::memcmp(bytes, stock, len) == 0) return SiteState::original;

        if (site.kind == SiteKind::intact) {
            // BOIII / CB Servers intact patch: 6A <off> E8 <rel32>
            if (bytes[0] == 0x6a && bytes[1] == site.off && bytes[2] == 0xe8) {
                int32_t rel{};
                std::memcpy(&rel, bytes + 3, sizeof(rel));
                const uintptr_t target = base + site.rva + 7 + static_cast<intptr_t>(rel);
                if (is_external_exec(target, base, image_size)) return SiteState::client_patched;
            }
            // Direct 5-byte E8/E9 + 2-byte NOP
            if ((bytes[0] == 0xe8 || bytes[0] == 0xe9) &&
                ((bytes[5] == 0x90 && bytes[6] == 0x90) || (bytes[5] == 0x66 && bytes[6] == 0x90))) {
                int32_t rel{};
                std::memcpy(&rel, bytes + 1, sizeof(rel));
                const uintptr_t target = base + site.rva + 5 + static_cast<intptr_t>(rel);
                if (is_external_exec(target, base, image_size)) return SiteState::client_patched;
            }
        } else {
            // BOIII / CB Servers split patch: E8 <rel32> followed by original upper 3 rel32 bytes (or 3-byte NOP)
            const bool valid_tail = (std::memcmp(bytes + 5, stock + 5, 3) == 0) ||
                (bytes[5] == 0x90 && bytes[6] == 0x90 && bytes[7] == 0x90) ||
                (bytes[5] == 0x0f && bytes[6] == 0x1f && bytes[7] == 0x00);
            if ((bytes[0] == 0xe8 || bytes[0] == 0xe9) && valid_tail) {
                int32_t rel{};
                std::memcpy(&rel, bytes + 1, sizeof(rel));
                const uintptr_t target = base + site.rva + 5 + static_cast<intptr_t>(rel);
                if (is_external_exec(target, base, image_size)) return SiteState::client_patched;
            }
        }
        return SiteState::unknown;
    }

    template<class Read, class Write>
    bool rollback(Read& read, Write& write) {
        bool ok = true;
        for (size_t i = site_count; i-- > 0;) {
            if (!owned[i]) continue;
            const auto& site = sites[i];
            const size_t len = site.length();
            unsigned char current[8]{};
            if (!read(site.rva, current, len)) {
                ok = false;
                continue;
            }
            unsigned char stock[8]{};
            stock_bytes(site, stock);
            if (std::memcmp(current, stock, len) == 0) {
                owned[i] = false;
            } else if (std::memcmp(current, emitted[i].data(), len) == 0 && write(site.rva, stock, len)) {
                owned[i] = false;
            } else {
                ok = false;
            }
        }
        if (!owns_any()) applied = 0;
        return ok;
    }

    template<class Read, class Write, class ExecCheck>
    bool apply(uintptr_t base, size_t image_size, const NearCode* near_code, Read& read, Write& write, ExecCheck& is_external_exec) {
        if (owns_any()) {
            error = PatchError::active_transaction;
            return false;
        }
        applied = 0;
        reused = 0;
        failed_rva = 0;
        error = PatchError::none;
        rollback_ok = true;

        size_t need_owned = 0;
        for (size_t i = 0; i < site_count; ++i) {
            observed[i] = inspect(sites[i], base, image_size, read, is_external_exec);
            if (observed[i] == SiteState::unknown || observed[i] == SiteState::unreadable) {
                failed_rva = sites[i].rva;
                error = (observed[i] == SiteState::unreadable) ? PatchError::unreadable : PatchError::unknown_bytes;
                return false;
            }
            if (observed[i] == SiteState::client_patched) ++reused;
            else ++need_owned;
        }

        if (need_owned == 0) return true;
        if (!near_code || !near_code->allocated()) {
            for (size_t i = 0; i < site_count; ++i) {
                if (observed[i] == SiteState::original) { failed_rva = sites[i].rva; break; }
            }
            error = PatchError::near_alloc_failed;
            return false;
        }

        for (size_t i = 0; i < site_count; ++i) {
            if (observed[i] != SiteState::original) continue;
            unsigned char patch[8]{};
            if (!near_code->encode_site_patch(i, base, patch)) {
                failed_rva = sites[i].rva;
                error = PatchError::near_alloc_failed;
                rollback_ok = rollback(read, write);
                return false;
            }
            std::memcpy(emitted[i].data(), patch, 8);
            owned[i] = true;
            if (!write(sites[i].rva, patch, sites[i].length())) {
                failed_rva = sites[i].rva;
                error = PatchError::write_failed;
                rollback_ok = rollback(read, write);
                return false;
            }
            ++applied;
        }
        return true;
    }
};

inline Transaction transaction;
inline NearCode thunks;

inline bool write_memory(uintptr_t address, const unsigned char* bytes, size_t size) noexcept {
    DWORD previous{}, unused{};
    if (!VirtualProtect(reinterpret_cast<void*>(address), size, PAGE_EXECUTE_READWRITE, &previous)) return false;
    std::memcpy(reinterpret_cast<void*>(address), bytes, size);
    const bool restored = VirtualProtect(reinterpret_cast<void*>(address), size, previous, &unused) != FALSE;
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), size);
    return restored;
}

inline bool apply(uintptr_t base, size_t image_size = default_image_size, std::span<const TextRange> explicit_ranges = {}) {
    if (transaction.owns_any()) {
        transaction.error = PatchError::active_transaction;
        return false;
    }

    auto read = [&](unsigned rva, void* out, size_t size) {
        SIZE_T count{};
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + rva), out, size, &count) && count == size;
    };
    auto writer = [&](unsigned rva, const unsigned char* bytes, size_t size) {
        return write_memory(base + rva, bytes, size);
    };
    auto exec_check = [](uintptr_t target, uintptr_t img_base, size_t img_size) {
        return external_executable(target, img_base, img_size);
    };

    // Pre-inspect before allocating NearCode or suspending threads: when running
    // under BOIII / CB Servers all 1,219 sites are already client-patched, so zero
    // allocations, zero thread pauses, and zero writes are needed.
    size_t pre_original = 0;
    size_t pre_reused = 0;
    unsigned first_original_rva = 0;
    std::vector<native_compat::AddressRange> owned_ranges;
    owned_ranges.reserve(site_count);

    for (size_t i = 0; i < site_count; ++i) {
        const auto state = Transaction::inspect(sites[i], base, image_size, read, exec_check);
        if (state == SiteState::unknown || state == SiteState::unreadable) {
            transaction.applied = 0;
            transaction.reused = 0;
            transaction.failed_rva = sites[i].rva;
            transaction.error = (state == SiteState::unreadable) ? PatchError::unreadable : PatchError::unknown_bytes;
            transaction.rollback_ok = true;
            return false;
        }
        if (state == SiteState::client_patched) {
            ++pre_reused;
        } else {
            if (pre_original == 0) first_original_rva = sites[i].rva;
            ++pre_original;
            owned_ranges.push_back(native_compat::AddressRange{base + sites[i].rva, base + sites[i].rva + sites[i].length()});
        }
    }

    if (pre_original == 0 && pre_reused == site_count) {
        return transaction.apply(base, image_size, nullptr, read, writer, exec_check);
    }

    // Allocate and seal NearCode BEFORE pausing threads so VirtualAlloc/VirtualProtect
    // never run with foreign threads suspended.
    NearCode candidate_thunks;
    if (!candidate_thunks.prepare(base, image_size, explicit_ranges)) {
        transaction.applied = 0;
        transaction.reused = 0;
        transaction.failed_rva = first_original_rva;
        transaction.error = PatchError::near_alloc_failed;
        transaction.rollback_ok = true;
        return false;
    }

    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        if (attempt > 0) SwitchToThread();
        native_compat::PausedThreads threads;
        if (!threads.pause(true)) {
            transaction.applied = 0;
            transaction.reused = 0;
            transaction.failed_rva = first_original_rva;
            transaction.error = PatchError::pause_failed;
            transaction.rollback_ok = true;
            return false;
        }
        if (!threads.outside(owned_ranges, false)) {
            if (attempt + 1 == 32) {
                transaction.applied = 0;
                transaction.reused = 0;
                transaction.failed_rva = first_original_rva;
                transaction.error = PatchError::not_quiescent;
                transaction.rollback_ok = true;
                return false;
            }
            continue;
        }
        if (!transaction.apply(base, image_size, &candidate_thunks, read, writer, exec_check)) {
            return false;
        }
        thunks = std::move(candidate_thunks);
        return true;
    }
    return false;
}

inline bool restore(uintptr_t base, size_t image_size = default_image_size) {
    (void)image_size;
    if (!transaction.owns_any()) {
        thunks.release();
        return true;
    }

    auto read = [&](unsigned rva, void* out, size_t size) {
        SIZE_T count{};
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + rva), out, size, &count) && count == size;
    };
    auto writer = [&](unsigned rva, const unsigned char* bytes, size_t size) {
        return write_memory(base + rva, bytes, size);
    };

    std::vector<native_compat::AddressRange> active_ranges;
    active_ranges.reserve(site_count + 1);
    for (size_t i = 0; i < site_count; ++i) {
        if (transaction.owned[i]) {
            active_ranges.push_back(native_compat::AddressRange{base + sites[i].rva, base + sites[i].rva + sites[i].length()});
        }
    }
    if (thunks.allocated()) {
        active_ranges.push_back(native_compat::AddressRange{thunks.code_begin(), thunks.code_end()});
    }

    // Hold retired_thunks outside PausedThreads so VirtualFree runs only after
    // all suspended threads have been resumed.
    NearCode retired_thunks;
    bool ok = false;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        if (attempt > 0) SwitchToThread();
        native_compat::PausedThreads threads;
        if (!threads.pause(true)) return false;
        if (!threads.outside(active_ranges, false) && attempt + 1 < 32) continue;
        ok = transaction.rollback(read, writer);
        if (!transaction.owns_any()) {
            retired_thunks = std::move(thunks);
        }
        break;
    }
    return ok;
}

} // namespace pre2023_compat
