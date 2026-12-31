#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include "compat_sites_24784313.hpp"

namespace game_build {
// Keep the prior build for users downpatching for old T7. Add profiles; do not
// replace existing identities or infer addresses from a version/range delta.
struct Addresses {
    uintptr_t script_error=0x12ea450;
    uintptr_t allocate_asset=0x13e9e50;
    uintptr_t asset_zone_name=0x1420490;
    uintptr_t link_asset=0x14228e0;
    uintptr_t load_assets=0x14236c0;
    uintptr_t prepare_return=0x1423a0c;
    uintptr_t schedule_return=0x1423a18;
    uintptr_t schedule_zones=0x1423a70;
    uintptr_t asset_priority=0x1423d20;
    uintptr_t try_load=0x1425030;
    uintptr_t prepare_zones=0x1426970;
    uintptr_t package_require=0x1d1cb20;
    uintptr_t lua_to_string=0x1d3f2f0;
    uintptr_t lua_load_buffer=0x1d3f9b0;
    uintptr_t lua_pcall=0x1d41fc0;
    uintptr_t menu_info=0x1fdd300;
    uintptr_t menu_set_mod=0x1fdd570;
    uintptr_t zone_path=0x20c96e0;
    uintptr_t check_mod_changes=0x20c9b80;
    uintptr_t load_mod_by_id=0x20ca870;
    uintptr_t game_error=0x20ec0b0;
    uintptr_t print_error=0x20f0720;
    uintptr_t mod_assets_busy=0x20f3220;
    uintptr_t zone_dependency=0x20fc5a0;
    uintptr_t draw_mod_label=0x2230980;
    uintptr_t open_sound_bank=0x2513720;
    uintptr_t register_weapon=0x26726a0;
    uintptr_t clear_weapons=0x2671160;
    uintptr_t free_hunk_allocation=0x22774e0;
    uintptr_t reset_bg_cache=0xa8310;
    uintptr_t weapon_registry=0x19bf4310;
    uintptr_t weapon_count=0x19bf5314;
    uintptr_t script_vm=0x5124840;
    uintptr_t script_position=0x513dd30;
    uintptr_t asset_pools=0x93883f0;
    // DB name hash buckets and the native 32-byte entry array (same data RVAs
    // on both Steam builds). Read-only: used to find the active script owner.
    uintptr_t asset_hash_buckets=0x9391980;
    uintptr_t asset_entries=0x9448b80;
    uintptr_t active_mod=0x1670dd20;
    uintptr_t mod_load_state=0x1670e1e8;
    uintptr_t mods_pool=0x1670e1f0;
    // Engine installed-mods lookups (count by zone type, record by publisher
    // id). Community clients redirect these to their own pool; 0 keeps the
    // engine pool as the only catalog.
    uintptr_t ugc_get_count=0;
    uintptr_t ugc_get_by_id=0;
    // getgametypesetting records in the server and client builtin tables and
    // the g_gametype dvar pointer (gametype_settings.hpp). 0 keeps every
    // script on the engine's values.
    uintptr_t server_gametype_setting=0x32c7900;
    uintptr_t client_gametype_setting=0x32634d0;
    uintptr_t gametype_dvar=0x17960bd0;
    // Storage-context lookup (controller, type, index), the availability
    // check it calls and the slot table it scans (provider_storage.hpp).
    uintptr_t storage_context=0x221a640;
    uintptr_t storage_available=0x221a9c0;
    uintptr_t storage_slots=0x1788eac0;
    // BG-cache type table and checksum records read by diagnostic helpers.
    uintptr_t bg_cache_types=0x3256720;
    uintptr_t bg_cache_checksums=0x3ec4df0;
};
inline constexpr Addresses legacy_addresses{};
inline constexpr Addresses updated_addresses=[] {
    Addresses result;
    result.package_require=0x1d1c6c0;
    result.lua_to_string=0x1d3ec30;
    result.lua_load_buffer=0x1d3f2f0;
    result.lua_pcall=0x1d41900;
    result.menu_info=0x1fdcc40;
    result.menu_set_mod=0x1fdceb0;
    result.zone_path=0x20c9020;
    result.check_mod_changes=0x20c94c0;
    result.load_mod_by_id=0x20ca1b0;
    result.register_weapon=0x2671fe0;
    result.clear_weapons=0x2670aa0;
    result.free_hunk_allocation=0x2276e20;
    result.game_error=0x20eb9f0;
    result.print_error=0x20f0060;
    result.mod_assets_busy=0x20f2b60;
    result.zone_dependency=0x20fbee0;
    result.draw_mod_label=0x22302c0;
    result.open_sound_bank=0x2513060;
    result.ugc_get_count=0x20c9be0;
    result.ugc_get_by_id=0x20c99a0;
    result.storage_context=0x2219f80;
    result.storage_available=0x221a300;
    // getgametypesetting records and the g_gametype pointer keep their data
    // RVAs on this build (measured live); the helpers they call moved.
    return result;
}();
inline constexpr Addresses pre2023_addresses=[] {
    Addresses result;
    result.script_error=0x12ea430;
    result.allocate_asset=0x13e9e30;
    result.asset_zone_name=0x1420470;
    result.link_asset=0x14228c0;
    result.load_assets=0x14236a0;
    result.prepare_return=0x14239ec;
    result.schedule_return=0x14239f8;
    result.schedule_zones=0x1423a50;
    result.asset_priority=0x1423d00;
    result.try_load=0x1425010;
    result.prepare_zones=0x1426950;
    result.package_require=0x1d28ef0;
    result.lua_to_string=0x1d4b6c0;
    result.lua_load_buffer=0x1d4bd80;
    result.lua_pcall=0x1d4e390;
    result.menu_info=0x1fe93c0;
    result.menu_set_mod=0x1fe9630;
    result.zone_path=0x20d57a0;
    result.check_mod_changes=0x20d5c40;
    result.load_mod_by_id=0x20d6930;
    result.game_error=0x20f8170;
    result.print_error=0x2148b20;
    result.mod_assets_busy=0x214b620;
    result.zone_dependency=0x21549a0;
    result.draw_mod_label=0x228cde0;
    result.open_sound_bank=0x258c1d0;
    result.register_weapon=0x26eb150;
    result.clear_weapons=0x26e9c10;
    result.free_hunk_allocation=0x22d3940;
    result.reset_bg_cache=0xa8310;
    result.weapon_registry=0x19c73290;
    result.weapon_count=0x19c74294;
    result.script_vm=0x51a3840;
    result.script_position=0x51c4f30;
    result.asset_pools=0x94073f0;
    result.asset_hash_buckets=0x9410980;
    result.asset_entries=0x94c7b80;
    result.active_mod=0x1678cca0;
    result.mod_load_state=0x1678d168;
    result.mods_pool=0x1678d170;
    result.ugc_get_count=0x20d6360;
    result.ugc_get_by_id=0x20d6120;
    result.server_gametype_setting=0x3346900;
    result.client_gametype_setting=0x32e24d0;
    result.gametype_dvar=0x179dfad0;
    result.storage_context=0x2276ab0;
    result.storage_available=0x2276e30;
    result.storage_slots=0x1790d9c0;
    result.bg_cache_types=0x32d5720;
    result.bg_cache_checksums=0x3f43df0;
    return result;
}();
static_assert(std::size(compat_sites)==std::size(compat_sites_24784313));
using Sites=std::span<const CompatSite>;
struct Profile {
    const char* steam_build;
    const char* sha256;
    uint32_t checksum,image_size;
    Addresses addresses;
    Sites sites;
    bool has_steam_capacity_tables=true;
    bool pre2023_arxan=false;
};
inline constexpr Profile legacy{
    "21201493", "9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5",
    0x6517980,0x1d74b000,legacy_addresses,compat_sites
};
inline constexpr Profile updated{
    "24784313", "51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323",
    0x6531394,0x1d75bc00,updated_addresses,compat_sites_24784313
};
inline constexpr Profile pre2023{
    "10631950", "66b95eb4667bd5b3b3d230e7bed1d29ccd261d48ca2699f01216c863be24ff44",
    0x888c368,0x1fab7000,pre2023_addresses,{},false,true
};
inline constexpr std::array profiles{&legacy,&updated,&pre2023};
inline constexpr const Profile* find(std::string_view hash) {
    for(const auto profile:profiles)if(hash==profile->sha256)return profile;
    return nullptr;
}
inline constexpr bool matches_image(const Profile& profile,uint32_t checksum,uint32_t size) {
    return checksum==profile.checksum && size==profile.image_size;
}
// Assigned once, after exact file and mapped-image validation, before installing
// hooks. The legacy default also permits isolated callback regression fixtures.
inline Addresses addresses=legacy_addresses;
inline std::string unsupported_message(const std::string& observed) {
    const std::string shown=observed.empty()?"<unreadable>":observed;
    std::string result="Unsupported BO3 executable. No game patches were applied.\n\nObserved SHA-256: "+shown+"\nSupported Windows Steam executables:";
    for(const auto profile:profiles)result+="\nBuild "+std::string(profile->steam_build)+" - Expected SHA-256: "+profile->sha256;
    result+="\n\nUnmodified current Steam BO3 (Build 24784313) works directly on Windows and Linux (Proton) with no downpatch needed."
            "\nFor downpatched T7 setups, use Build 21201493 (download_depot 311210 311211 7651791086710252932) or pre-March-2023 Build 10631950."
            "\nNote: March 2023 Build 10650222 (manifest 9084453472036406216 from older Linux/T7 guides) and native Linux/macOS executables are different binaries and are not supported.";
    return result;
}
}
