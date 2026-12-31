#include "stack_logic.hpp"
#include "asset_priority.hpp"
#include <iostream>
#include <stdexcept>
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){
    using namespace stack_logic;
    const auto key=[](const auto& v){return v;};
    std::vector<std::string> chosen;
    select(chosen,std::string("2602139181"),key);
    for(int i=0;i<20;i++)select(chosen,std::string("2602139181"),key);
    select(chosen,std::string("2242220555"),key);
    check(chosen==std::vector<std::string>{"2602139181","2242220555"},"Repeated engine polling duplicated or removed a mod");
    select(chosen,std::string("third"),key);select(chosen,std::string("fourth"),key);
    select(chosen,std::string("fifth"),key);select(chosen,std::string("fifth"),key);
    check(chosen==std::vector<std::string>{"2602139181","2242220555","third","fourth","fifth"},"Fifth selection replaced or reordered a prior mod");
    for(int i=0;i<4096;i++)check(select(chosen,"bulk_"+std::to_string(i),key),"A new selection was rejected");
    check(chosen.size()==4101 && chosen[3]=="fourth" && chosen[4]=="fifth","Large stack lost earlier selections");
    const auto original=chosen;
    for(int i=4095;i>=0;i--)check(!select(chosen,"bulk_"+std::to_string(i),key),"Polling added a duplicate");
    check(chosen==original,"Polling reordered a large stack");
    for(const int i:{0,4,31,127,1023,4095}) {
        const auto id="bulk_"+std::to_string(i);
        const auto routed=parse_alias("bp_mm"+id+"_zm_mod",chosen);
        check(routed && routed->provider==id && routed->resource=="bp_zm_mod","A large-stack provider was not routed");
    }
    chosen.clear();select(chosen,std::string("fresh"),key);
    check(chosen.size()==1 && chosen[0]=="fresh","Unload retained a stale selection");
    check(!valid_id("") && !valid_id("usermaps") && !valid_id("../bad") && !valid_id(std::string(32,'1')),"Invalid publisher ID accepted");
    check(valid_id("local_mod-1"),"Local identifier rejected");
    const std::vector<std::string> ids{"2602139181","2242220555","3786997314","local_mod-1"};
    auto alias=parse_alias("en_mm2242220555_zm_mod",ids);
    check(alias && alias->provider=="2242220555" && alias->resource=="en_zm_mod","Localized alias routed to the wrong provider");

    // Verify cp_mod and companion pool/audio classifiers.
    check(mod_zone("core_mod") && mod_zone("zm_mod") && mod_zone("mp_mod") && mod_zone("cp_mod"),"Standard mod_zone rejected a supported mode");
    check(!mod_zone("ritz_pool_waw") && !mod_zone("ritz_mod_audio"),"Companion zone was misclassified as a primary mode mod_zone");
    check(companion_pool_zone("ritz_pool_waw") && companion_pool_zone("ritz_pool_bo1") &&
          companion_pool_zone("ritz_pool_bo2") && companion_pool_zone("ritz_pool_bo3") &&
          companion_pool_zone("ritz_pool_custom_99"),"Valid companion pool zone rejected");
    check(companion_pool_zone("ritz_pool_"+std::string(30,'a')),"Max-length 40-char companion pool zone rejected");
    check(!companion_pool_zone("ritz_pool_") &&
          !companion_pool_zone("ritz_pool_"+std::string(31,'a')) &&
          !companion_pool_zone("ritz_pool_WAW") &&
          !companion_pool_zone("ritz_pool_../x") &&
          !companion_pool_zone("ritz_pool_a-b") &&
          !companion_pool_zone("ritz_mod_audio"),"Invalid companion pool zone accepted");
    check(companion_audio_zone("ritz_mod_audio") && !companion_audio_zone("ritz_pool_waw"),"Companion audio classifier failed");
    check(companion_zone("ritz_mod_audio") && companion_zone("ritz_pool_bo3") && !companion_zone("zm_mod"),"companion_zone classifier failed");
    check(routable_mod_zone("cp_mod") && routable_mod_zone("ritz_mod_audio") && routable_mod_zone("ritz_pool_waw") &&
          !routable_mod_zone("zm_prototype"),"routable_mod_zone classifier failed");

    for(const auto& prefix:{"bp","ea","en","es","fr","ge","it","ja","po","ru","sc","tc"}) {
        const std::string localized=std::string(prefix)+"_";
        for(const auto& zone:{"core_mod","zm_mod","mp_mod","cp_mod",
            "ritz_mod_audio","ritz_pool_waw","ritz_pool_bo1","ritz_pool_bo2","ritz_pool_bo3"}) {
            const auto unlocalized=parse_alias(std::string("mm3786997314_")+zone,ids);
            check(unlocalized && unlocalized->provider=="3786997314" && unlocalized->resource==zone,
                "Unlocalized mode/companion alias failed to route");
            const auto translated=parse_alias(localized+"mm2242220555_"+zone,ids);
            check(translated && translated->provider=="2242220555" && translated->resource==localized+zone,
                "A supported language alias lost its prefix/provider");
        }
    }
    alias=parse_alias("mmlocal_mod-1_core_mod",ids);
    check(alias && alias->resource=="core_mod","Underscore in publisher ID broke alias parsing");
    for(const auto& bad:{"zm_owchallenge","zm_common","some_mm2242220555_zm_mod","mm999_zm_mod",
        "mm2242220555_../zm_mod","snd/mm2242220555_zm_mod","mm2242220555_mp_map",
        "mm2242220555_ritz_pool_","mm2242220555_ritz_pool_BAD","mm2242220555_ritz_other"})
        check(!parse_alias(bad,ids),"Unrelated map/resource was mistaken for a stack alias");
    for(const auto& bad:{"../zm_mod","a/../../x","/zm_mod","C:/x","a//b","a/./b","\\\\server\\x"})
        check(!safe_resource(bad),"Unsafe resource path accepted");
    check(safe_resource("snd/en/zm_mod.en.sabs") && safe_resource("en_zm_mod"),"Valid resource rejected");

    // Verify asset_priority companion priority resolution & table generation.
    {
        using asset_priority::Kind;
        using asset_priority::Rank;
        using asset_priority::resolve_companion_priority;
        check(asset_priority::base_zone("en_mm3786997314_ritz_pool_waw_patch")=="mm3786997314_ritz_pool_waw",
            "base_zone did not normalize localized companion patch zone");
        check(asset_priority::base_zone("zm_prototype")=="zm_prototype" &&
              asset_priority::base_zone("mp_mod")=="mp_mod" &&
              asset_priority::base_zone("cp_mod")=="cp_mod",
            "base_zone stripped a mode prefix that is not a language code");

        struct PriorityMod {
            std::string id;
            bool core,zm,mp,cp,audio,waw,bo1,bo2,bo3;
        };
        const std::vector<PriorityMod> pmods{
            {"11",true,true,false,true,true,true,false,false,true},
            {"22",true,true,true,true,false,true,true,false,false},
        };
        const auto has_p=[](const PriorityMod& m,std::string_view z) {
            if(z=="core_mod")return m.core;
            if(z=="zm_mod")return m.zm;
            if(z=="mp_mod")return m.mp;
            if(z=="cp_mod")return m.cp;
            if(z=="ritz_mod_audio")return m.audio;
            if(z=="ritz_pool_waw")return m.waw;
            if(z=="ritz_pool_bo1")return m.bo1;
            if(z=="ritz_pool_bo2")return m.bo2;
            if(z=="ritz_pool_bo3")return m.bo3;
            return false;
        };
        const auto table=asset_priority::make_table(pmods,has_p,[](const PriorityMod& m){return m.id;});
        const auto* cp1=asset_priority::find(table,"en_cp_mod");
        const auto* cp2=asset_priority::find(table,"en_mm22_cp_mod_patch");
        check(cp1 && cp1->position==0 && cp1->provider=="11" && cp1->kind==Kind::standard_mod,"First cp_mod rank wrong");
        check(cp2 && cp2->position==1 && cp2->provider=="22" && cp2->kind==Kind::standard_mod,"Second cp_mod rank wrong");
        const auto* aud1=asset_priority::find(table,"en_mm11_ritz_mod_audio");
        check(aud1 && aud1->position==0 && aud1->provider=="11" && aud1->kind==Kind::standard_mod,"Companion audio must have standard_mod kind");
        const auto* pool1_waw=asset_priority::find(table,"en_mm11_ritz_pool_waw_patch");
        const auto* pool1_bo3=asset_priority::find(table,"mm11_ritz_pool_bo3");
        const auto* pool2_waw=asset_priority::find(table,"mm22_ritz_pool_waw");
        const auto* pool2_bo1=asset_priority::find(table,"mm22_ritz_pool_bo1");
        check(pool1_waw && pool1_waw->kind==Kind::fallback_pool && pool1_waw->position==0,"Mod 1 waw pool rank wrong");
        check(pool1_bo3 && pool1_bo3->kind==Kind::fallback_pool && pool1_bo3->position==0,"Mod 1 bo3 pool rank wrong");
        check(pool2_waw && pool2_waw->kind==Kind::fallback_pool && pool2_waw->position==1,"Mod 2 waw pool rank wrong");
        check(pool2_bo1 && pool2_bo1->kind==Kind::fallback_pool && pool2_bo1->position==1,"Mod 2 bo1 pool rank wrong");

        const auto* std1=asset_priority::find(table,"zm_mod");
        const auto* std2=asset_priority::find(table,"mm22_zm_mod");

        // 1. Companion audio (0x8040, standard_mod) beats all stock zones including the active map.
        check(resolve_companion_priority(aud1,nullptr,"mm11_ritz_mod_audio","core_common","zm_prototype")==1 &&
              resolve_companion_priority(nullptr,aud1,"core_common","mm11_ritz_mod_audio","zm_prototype")==0,
            "Companion audio did not beat core_common");
        check(resolve_companion_priority(aud1,nullptr,"en_mm11_ritz_mod_audio","zm_prototype","zm_prototype")==1 &&
              resolve_companion_priority(nullptr,aud1,"zm_prototype","en_mm11_ritz_mod_audio","zm_prototype")==0,
            "Companion audio did not beat active map zone");

        // 2. Ordinary standard_mod vs stock delegates to native priority (std::nullopt).
        check(!resolve_companion_priority(std1,nullptr,"zm_mod","zm_prototype","zm_prototype").has_value() &&
              !resolve_companion_priority(nullptr,std1,"zm_prototype","zm_mod","zm_prototype").has_value(),
            "Ordinary standard_mod vs stock should defer to native zone_priority");

        // 3. Fallback pool beats common/patch/levelcommon stock zones in both directions.
        for(const char* stock:{"core_common","zm_common","zm_levelcommon","en_zm_levelcommon","core_patch","zm_patch","zm_other_map"}) {
            check(resolve_companion_priority(pool1_waw,nullptr,"mm11_ritz_pool_waw",stock,"zm_prototype")==1 &&
                  resolve_companion_priority(nullptr,pool1_waw,stock,"mm11_ritz_pool_waw","zm_prototype")==0,
                "Fallback pool did not beat non-active-map stock zone");
        }

        // 4. Active map zone (and localized/patch variants) beats fallback pool in both directions!
        for(const char* map_variant:{"zm_prototype","en_zm_prototype","zm_prototype_patch","en_zm_prototype_patch"}) {
            check(resolve_companion_priority(pool1_waw,nullptr,"mm11_ritz_pool_waw",map_variant,"zm_prototype")==0 &&
                  resolve_companion_priority(nullptr,pool1_waw,map_variant,"mm11_ritz_pool_waw","zm_prototype")==1,
                "Fallback pool overrode the active map zone");
        }

        // 5. standard_mod ALWAYS beats fallback_pool regardless of provider index (even #2 zm_mod over #1 ritz_pool_waw!).
        check(resolve_companion_priority(std1,pool1_bo3,"zm_mod","mm11_ritz_pool_bo3","zm_prototype")==1 &&
              resolve_companion_priority(pool1_bo3,std1,"mm11_ritz_pool_bo3","zm_mod","zm_prototype")==0,
            "Same-provider standard_mod did not beat its own fallback_pool");
        check(resolve_companion_priority(std2,pool1_waw,"mm22_zm_mod","mm11_ritz_pool_waw","zm_prototype")==1 &&
              resolve_companion_priority(pool1_waw,std2,"mm11_ritz_pool_waw","mm22_zm_mod","zm_prototype")==0,
            "Lower-ranked provider standard_mod did not beat higher-ranked provider fallback_pool");
        check(resolve_companion_priority(aud1,pool2_waw,"mm11_ritz_mod_audio","mm22_ritz_pool_waw","zm_prototype")==1 &&
              resolve_companion_priority(pool2_waw,aud1,"mm22_ritz_pool_waw","mm11_ritz_mod_audio","zm_prototype")==0,
            "Companion audio did not beat fallback_pool");

        // 6. fallback_pool vs fallback_pool (same or different providers) returns std::nullopt.
        check(!resolve_companion_priority(pool1_waw,pool1_bo3,"mm11_ritz_pool_waw","mm11_ritz_pool_bo3","zm_prototype").has_value(),
            "Same-provider fallback pools did not defer to load order");
        check(!resolve_companion_priority(pool1_waw,pool2_waw,"mm11_ritz_pool_waw","mm22_ritz_pool_waw","zm_prototype").has_value(),
            "Cross-provider fallback pools did not defer to component_ranking");
    }

    std::cout<<"4,101 ordered selections, cp_mod, companion classifiers/aliases, and companion priority resolution passed.\n";
}
