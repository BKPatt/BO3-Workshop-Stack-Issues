#include "extension.cpp"
#include <fstream>
#include <iostream>
#include <thread>

void check_stream(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
const char dep_map[]="zm_factory",dep_shared[]="zm_levelcommon";
int native_map_steps{};
bool dependencies(const char* kind,const char* zone,const char** cursor) {
    // Under per-provider AssetType 55 (0x37) xpak_read capture, native #1's
    // zone_dependency("xpak_read", "zm_mod", ...) can return false immediately
    // when [ON 1] ships zero XPAKs (e.g. ZM Bots). Only stock/map zones pass
    // through to the native dependency table.
    if(std::string(kind)=="xpak_read" && std::string(zone)=="zm_mod") {
        *cursor=nullptr;
        return false;
    }
    check_stream(std::string(kind)=="xpak_read" && std::string(zone)=="zm_factory",
        "Aliased mod zone leaked to native zone_dependency");
    ++native_map_steps;
    if(!*cursor){*cursor=dep_map;return true;}
    if(*cursor==dep_map){*cursor=dep_shared;return true;}
    *cursor=nullptr;return false;
}
int native_path(const char*,const char*,int size,char* out,int,const char*){return snprintf(out,size,"stock");}
AssetEntry swapped_bank{};
AssetEntry* link_bank(AssetEntry* entry,int){return entry && entry->type==10?&swapped_bank:entry;}
const char* stream_test_zone(const AssetEntry* entry){return entry->rest[0]==1?"zm_mod":"core_common";}
bool read_sound(bool streamed,void*,void*) {
    char path[512];
    path_hook("snd/all/zm_mod.all",streamed?".sabs":".sabl",sizeof(path),path,1,"2");
    check_stream(std::string(path).find("/1/snd/all/zm_mod.all.")!=std::string::npos,"Background sound read lost the bank's owner");
    return true;
}
int main() {
    stack_initialized=true;
    zone_dependency=dependencies;zone_path=native_path;link_asset=link_bank;
    const auto root=std::filesystem::temp_directory_path()/("bo3-stream-test-"+std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(root/"1");std::filesystem::create_directories(root/"2");std::filesystem::create_directories(root/"3");
    struct Cleanup {std::filesystem::path root;~Cleanup(){std::error_code ec;std::filesystem::remove_all(root,ec);}} cleanup{root};
    for(const auto* id:{"1","2"}) {
        std::ofstream(root/id/"zm_mod.xpak")<<"fixture";
        WorkshopData mod{};strcpy_s(mod.publisher_id,id);
        strcpy_s(mod.zone_directory,(root/id).generic_string().c_str());remember_stream_provider(mod);
    }
    {
        // Provider "3": gun mod with custom weapon XPAKs (including localized en_*)
        // plus an unowned stock reference in its 0x37 zone_info asset.
        std::ofstream(root/"3"/"zm_mod.xpak")<<"fixture";
        std::ofstream(root/"3"/"en_t7_ppsh.xpak")<<"fixture";
        WorkshopData mod3{};strcpy_s(mod3.publisher_id,"3");
        strcpy_s(mod3.zone_directory,(root/"3").generic_string().c_str());remember_stream_provider(mod3);
    }
    // 1. Conventional stem fallback when an aliased mod zone had no 0x37 asset:
    // succeeds even though native #1's zm_mod has zero xpak_read entries.
    const char* first_alias=nullptr;
    for(const auto* id:{"1","2"}) {
        const auto zone="mm"+std::string(id)+"_zm_mod";
        const char* cursor=nullptr;
        check_stream(dependency_hook("xpak_read",zone.c_str(),&cursor),"Missing first dependency");
        check_stream(std::string(cursor)==zone,"Owned XPAK was not uniquely named");
        if(id[0]=='1')first_alias=cursor;else check_stream(cursor!=first_alias,"Providers shared an alias pointer");
        char path[512];
        path_hook(cursor,".xpak",sizeof(path),path,1,"2");
        check_stream(std::filesystem::path(path)==root/id/"zm_mod.xpak","XPAK opened from the wrong provider");
        check_stream(!dependency_hook("xpak_read",zone.c_str(),&cursor) && !cursor,"Dependency iterator did not terminate");
    }
    // Unload enumerates the same aliases even after the menu clears selection.
    stack.clear();const char* cursor=nullptr;
    check_stream(dependency_hook("xpak_read","mm1_zm_mod",&cursor) && cursor==first_alias,"Unload could not find the loaded XPAK identity");

    // 2. Captured AssetType 55 (0x37) xpak_read entries via asset_hook:
    // [ON 1] = "1" with 0 xpak_read entries, [ON 3] = "3" with custom weapon XPAKs.
    xpak_dependencies::ZoneKeyValues empty_kv{"zm_mod",0,0,nullptr};
    AssetEntry kv1_entry{55,0,&empty_kv,{}};
    current_extra="1";current_zone="zm_mod";
    asset_hook(&kv1_entry,0);

    const std::array<xpak_dependencies::KeyValueEntry,3> mod3_rows{{
        {xpak_dependencies::xpak_read_hash,0,"zm_mod"},
        {xpak_dependencies::xpak_read_hash,0,"core_patch"}, // unowned -> must NOT leak unaliased
        {xpak_dependencies::xpak_read_hash,0,"t7_ppsh"},    // owned via en_t7_ppsh.xpak
    }};
    xpak_dependencies::ZoneKeyValues mod3_kv{"zm_mod",static_cast<int32_t>(mod3_rows.size()),0,mod3_rows.data()};
    AssetEntry kv3_entry{55,0,&mod3_kv,{}};
    current_extra="3";current_zone="mm3_zm_mod";
    asset_hook(&kv3_entry,0);

    cursor=nullptr;
    check_stream(!dependency_hook("xpak_read","zm_mod",&cursor) && !cursor,
        "Empty unaliased #1 mod leaked XPAK dependencies");
    cursor=nullptr;
    check_stream(dependency_hook("xpak_read","mm3_zm_mod",&cursor) && std::string(cursor)=="mm3_zm_mod",
        "Gun mod below empty #1 lost its base zm_mod.xpak");
    check_stream(dependency_hook("xpak_read","mm3_zm_mod",&cursor) && std::string(cursor)=="mm3_t7_ppsh",
        "Gun mod lost its custom localized weapon XPAK or leaked unowned core_patch");
    check_stream(!dependency_hook("xpak_read","mm3_zm_mod",&cursor) && !cursor,
        "Gun mod XPAK iteration did not terminate cleanly");

    // 3. Stock/map zones still pass straight through to native zone_dependency.
    cursor=nullptr;
    check_stream(dependency_hook("xpak_read","zm_factory",&cursor) && cursor==dep_map,"Map zone dependency did not pass through");
    check_stream(dependency_hook("xpak_read","zm_factory",&cursor) && cursor==dep_shared,"Map shared dependency did not pass through");
    check_stream(!dependency_hook("xpak_read","zm_factory",&cursor) && !cursor,"Map zone dependency did not terminate");
    check_stream(native_map_steps==3,"Unexpected native map iteration count");

    auto parsed=stack_logic::parse_stream_alias("en_mm2_extra_dependency.xpak",{"1","2"});
    check_stream(parsed && parsed->provider=="2" && parsed->resource=="en_extra_dependency.xpak","Localized streaming dependency lost its provider");
    for(const char* bad:{"../mm2_zm_mod.xpak","mm2_../bad.xpak","mm99_zm_mod.xpak","mm2_zm_mod.ff","snd/mm2_zm_mod.xpak"})
        check_stream(!stack_logic::parse_stream_alias(bad,{"1","2"}),"An unrelated/unsafe stream alias was accepted");
    int incoming{},linked{};AssetEntry entry{10,0,&incoming};swapped_bank={10,0,&linked};
    entry.rest[0]=1;swapped_bank.rest[0]=1;asset_zone_name=stream_test_zone;
    priority_table.store(std::make_shared<const asset_priority::Table>(asset_priority::Table{{"zm_mod",{0,"1"}}}));
    current_extra="1";asset_hook(&entry,0);
    check_stream(sound_owners.at(&incoming)=="1" && sound_owners.at(&linked)=="1","Linked bank ownership was lost when headers changed");
    open_sound_bank=read_sound;void* load=&linked;
    std::exception_ptr failed;
    std::thread worker([&]{try {
        current_extra="2";
        check_stream(sound_bank_hook(true,nullptr,&load),"Streamed sound read failed");
        check_stream(sound_bank_hook(false,nullptr,&load),"Loaded sound read failed");
        check_stream(current_extra=="2","Sound callback did not restore the caller's provider");
    } catch(...){failed=std::current_exception();}});
    worker.join();if(failed)std::rethrow_exception(failed);
    current_extra.clear();entry.rest[0]=2;swapped_bank.rest[0]=2;asset_hook(&entry,0);
    check_stream(!sound_owners.contains(&incoming) && !sound_owners.contains(&linked),"Stock bank reuse retained a stale mod owner");
    std::cout<<"Actual callbacks passed per-provider 0x37 XPAK capture, empty-#1 gun mod XPAKs, localized custom weapon XPAKs, unload identities, map passthrough, swapped sound headers, background bank reads and TLS restoration.\n";
}
