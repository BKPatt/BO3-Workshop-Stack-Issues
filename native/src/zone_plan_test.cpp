#include "zone_plan.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
using stack_logic::ZoneInfo;
using stack_logic::ZonePlan;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Mod {
    std::string id;
    bool core=false,zm=false,mp=false,cp=false;
    std::set<std::string> companions{};
};
const auto id=[](const Mod& m){return m.id;};
const auto has=[](const Mod& m,std::string_view name){
    if(name=="core_mod")return m.core;
    if(name=="zm_mod")return m.zm;
    if(name=="mp_mod")return m.mp;
    if(name=="cp_mod")return m.cp;
    return m.companions.contains(std::string(name));
};
int main() {
    const int buffer=42;
    const std::array requested{
        ZoneInfo{"core_mod",0x40,0x80,2,3,&buffer,sizeof(buffer)},
        ZoneInfo{"zm_mod",0x100,0x200,4,5,nullptr,0},
        ZoneInfo{"mp_mod",0x400,0x800,6,7,nullptr,0},
        ZoneInfo{"zm_owchallenge",0x1000,0x2000,8,9,&buffer,sizeof(buffer)}
    };
    // Cover the old boundary and growth across deque blocks. Short provider IDs
    // also exercise names that std::string stores inline (dangling if moved).
    for(const int count:{0,1,4,5,6,32,128,512}) {
        std::vector<Mod> mods;
        for(int i=0;i<count;i++)mods.push_back({std::to_string(i+1),true,true,true});
        ZonePlan plan(requested,mods,has,id);
        const size_t per_zone=std::max(count,1);
        check(plan.zones.size()==per_zone*3+1,"Package count omitted or duplicated a provider");
        for(size_t kind=0;kind<3;kind++)for(size_t provider=0;provider<per_zone;provider++) {
            const auto& zone=plan.zones[kind*per_zone+provider];
            const auto& original=requested[kind];
            const std::string expected=provider?"mm"+mods[provider].id+"_"+original.name:original.name;
            check(zone.name && expected==zone.name,"Package name was corrupted or load order changed");
            check(zone.alloc_flags==original.alloc_flags && zone.alloc_slot==original.alloc_slot &&
                  zone.buffer==original.buffer && zone.buffer_size==original.buffer_size,"Package allocation/buffer metadata changed");
            check(zone.free_flags==(provider?0:original.free_flags) && zone.free_slot==(provider?0:original.free_slot),"An extra package inherited unload flags");
        }
        check(plan.zones.back().name==requested.back().name && plan.zones.back().free_flags==0x2000,"Custom map was expanded or altered");
    }
    const std::vector<Mod> sparse{{"empty",false,false,false},{"first",true,false,true},
        {"second",false,true,false},{"third",true,true,true},{"fourth",true,false,false},{"fifth",true,true,false}};
    ZonePlan mixed(requested,sparse,has,id);
    const std::vector<std::string> expected{"core_mod","mmthird_core_mod","mmfourth_core_mod","mmfifth_core_mod",
        "zm_mod","mmthird_zm_mod","mmfifth_zm_mod","mp_mod","mmthird_mp_mod","zm_owchallenge"};
    check(mixed.zones.size()==expected.size(),"Missing per-mode packages changed expansion count");
    for(size_t i=0;i<expected.size();i++)check(expected[i]==mixed.zones[i].name,"First available provider or sparse order is wrong");

    const std::array startup{ZoneInfo{"core_common",1,2,3,4,nullptr,0}};
    ZonePlan injected(startup,sparse,has,id);
    check(injected.zones.size()==5 && std::string(injected.zones[1].name)=="core_mod" &&
          std::string(injected.zones.back().name)=="mmfifth_core_mod","Startup omitted selected core packages");
    for(size_t i=1;i<injected.zones.size();i++)check(injected.zones[i].alloc_flags==0x40 && !injected.zones[i].free_flags && !injected.zones[i].free_slot,"Injected core package metadata is wrong");
    const std::array restore{ZoneInfo{nullptr,0x40,7,2,8,nullptr,0}};
    ZonePlan restored(restore,sparse,has,id);
    check(restored.zones.size()==4 && std::string(restored.zones[0].name)=="core_mod" && restored.zones[0].free_flags==7,"Missing stock core package was not restored");
    const std::vector<Mod> empty;
    ZonePlan untouched(restore,empty,has,id);
    check(untouched.zones.size()==1 && !untouched.zones[0].name,"An empty stack changed an unload request");
    ZonePlan no_requests({},sparse,has,id);
    check(no_requests.zones.empty(),"An empty load request manufactured packages");
    const std::array with_core{startup[0],requested[0]};
    ZonePlan once(with_core,sparse,has,id);
    check(once.zones.size()==5,"Core-common startup duplicated existing core packages");
    const std::array zombies{ZoneInfo{"zm_common",0x80,0,0,0,nullptr,0}};
    const std::vector<Mod> core_last{{"first",false,true,false},{"second",false,true,false},{"last",true,false,false}};
    ZonePlan missing_zombies(zombies,core_last,has,id);
    check(missing_zombies.zones.size()==3 && std::string(missing_zombies.zones[1].name)=="zm_mod" &&
          std::string(missing_zombies.zones[2].name)=="mmsecond_zm_mod","A core-only last selection hid earlier Zombies packages");
    check(missing_zombies.zones[1].alloc_flags==0x100 && missing_zombies.zones[1].free_flags==0x80 &&
          missing_zombies.zones[2].alloc_flags==0x100 && missing_zombies.zones[2].free_flags==0,"Restored Zombies metadata differs from the native load");
    ZonePlan empty_zombies(zombies,empty,has,id);
    check(empty_zombies.zones.size()==1,"Empty selection added a Zombies package");
    const std::array with_zombies{zombies[0],requested[1]};
    ZonePlan zombies_once(with_zombies,core_last,has,id);
    check(zombies_once.zones.size()==3,"Existing Zombies request was duplicated");

    // RC4: Restore mp_mod on mp_common and cp_mod on cp_common (0x100, 0x80),
    // and expand explicit cp_mod requests across providers.
    {
        const std::array mp_mode{ZoneInfo{"mp_common",0x80,0,0,0,nullptr,0}};
        const std::vector<Mod> mp_stack{{"m1",true,false,true,false},{"m2",false,false,true,false},{"m3",true,true,false,false}};
        ZonePlan restored_mp(mp_mode,mp_stack,has,id);
        check(restored_mp.zones.size()==3 &&
              std::string(restored_mp.zones[1].name)=="mp_mod" &&
              std::string(restored_mp.zones[2].name)=="mmm2_mp_mod","mp_common did not restore mp_mod packages");
        check(restored_mp.zones[1].alloc_flags==0x100 && restored_mp.zones[1].free_flags==0x80 &&
              restored_mp.zones[2].alloc_flags==0x100 && restored_mp.zones[2].free_flags==0,"Restored mp_mod metadata wrong");

        const std::array cp_mode{ZoneInfo{"cp_common",0x80,0,0,0,nullptr,0}};
        const std::vector<Mod> cp_stack{{"c1",true,false,false,true},{"c2",false,false,false,true},{"c3",true,true,false,false}};
        ZonePlan restored_cp(cp_mode,cp_stack,has,id);
        check(restored_cp.zones.size()==3 &&
              std::string(restored_cp.zones[1].name)=="cp_mod" &&
              std::string(restored_cp.zones[2].name)=="mmc2_cp_mod","cp_common did not restore cp_mod packages");
        check(restored_cp.zones[1].alloc_flags==0x100 && restored_cp.zones[1].free_flags==0x80 &&
              restored_cp.zones[2].alloc_flags==0x100 && restored_cp.zones[2].free_flags==0,"Restored cp_mod metadata wrong");

        const std::array explicit_cp{cp_mode[0],ZoneInfo{"cp_mod",0x100,0x80,4,5,nullptr,0}};
        ZonePlan cp_once(explicit_cp,cp_stack,has,id);
        check(cp_once.zones.size()==3 &&
              std::string(cp_once.zones[1].name)=="cp_mod" &&
              std::string(cp_once.zones[2].name)=="mmc2_cp_mod","Explicit cp_mod was duplicated or not expanded");
    }

    // RC2: Companion weapon-pool & audio scheduling + zm_levelcommon + 0x8000 unload propagation.
    {
        const auto has_stock_true=[](const char* z){return std::string_view(z)=="zm_levelcommon";};
        const auto has_stock_false=[](const char*){return false;};

        // 1. Single-mod stack (stack.size() == 1, e.g. 3786997314 Dutchman's Vanilla+) on classic map zm_prototype.
        const std::vector<Mod> single_ritz{
            {"3786997314",true,true,false,false,{"ritz_mod_audio","ritz_pool_waw","ritz_pool_bo1","ritz_pool_bo2","ritz_pool_bo3"}}
        };
        for(const char* classic_map:{
            "zm_prototype","zm_asylum","zm_sumpf","zm_giant","zm_coast",
            "zm_nuked","zm_die","zm_pentagon","zm_prison","zm_buried"}) {
            const std::array map_req{ZoneInfo{classic_map,0x800,0,7,0,nullptr,0}};
            ZonePlan single_plan(map_req,single_ritz,has,id,has_stock_true);
            const std::vector<std::string> exp{
                classic_map,
                "zm_levelcommon",
                "mm3786997314_ritz_mod_audio",
                "mm3786997314_ritz_pool_waw",
                "mm3786997314_ritz_pool_bo1",
                "mm3786997314_ritz_pool_bo2",
                "mm3786997314_ritz_pool_bo3"
            };
            check(single_plan.zones.size()==exp.size(),"Single-mod companion schedule count mismatch");
            for(size_t i=0;i<exp.size();++i)check(exp[i]==single_plan.zones[i].name,"Single-mod companion schedule order/alias mismatch");
            check(single_plan.zones[1].alloc_flags==0x8000 && single_plan.zones[1].free_flags==0 && single_plan.zones[1].alloc_slot==7,
                "zm_levelcommon flags/slot wrong");
            for(size_t i=2;i<exp.size();++i)
                check(single_plan.zones[i].alloc_flags==0x8040 && single_plan.zones[i].free_flags==0 && single_plan.zones[i].alloc_slot==7,
                    "Companion zone flags/slot wrong");
        }

        // 2. Modern BO3 map (e.g. zm_zod) schedules companion zones WITHOUT injecting extra zm_levelcommon.
        const std::array zod_req{ZoneInfo{"zm_zod",0x800,0,5,0,nullptr,0}};
        ZonePlan zod_plan(zod_req,single_ritz,has,id,has_stock_true);
        check(zod_plan.zones.size()==6 && std::string(zod_plan.zones[0].name)=="zm_zod" &&
              std::string(zod_plan.zones[1].name)=="mm3786997314_ritz_mod_audio","zm_zod wrongly injected zm_levelcommon");

        // 3. Classic map when stock zm_levelcommon is absent on disk -> skip zm_levelcommon, still schedule companions.
        const std::array giant_req{ZoneInfo{"en_zm_giant_patch",0x800,0,3,0,nullptr,0}};
        ZonePlan no_stock_lc(giant_req,single_ritz,has,id,has_stock_false);
        check(no_stock_lc.zones.size()==6 && std::string(no_stock_lc.zones[1].name)=="mm3786997314_ritz_mod_audio",
            "Missing stock zm_levelcommon was scheduled anyway");

        // 4. Multi-mod stack (stack.size() >= 2) with extra custom ritz_pool_* stem and pre-existing zm_levelcommon.
        const std::vector<Mod> multi_ritz{
            {"111",true,true,false,false,{"ritz_mod_audio","ritz_pool_waw"}},
            {"222",true,true,false,false,{}},
            {"333",false,true,false,false,{"ritz_pool_bo2","ritz_pool_custom_iw"}}
        };
        const std::array already_lc{
            ZoneInfo{"zm_levelcommon",0x800,0,9,0,nullptr,0},
            ZoneInfo{"zm_prototype",0x800,0,9,0,nullptr,0}
        };
        ZonePlan multi_plan(already_lc,multi_ritz,has,id,has_stock_true,
            [](const Mod& m){return m.id=="333"?std::vector<std::string>{"ritz_pool_custom_iw","not_a_companion"}:std::vector<std::string>{};});
        const std::vector<std::string> multi_exp{
            "zm_levelcommon",
            "zm_prototype",
            "mm111_ritz_mod_audio",
            "mm111_ritz_pool_waw",
            "mm333_ritz_pool_bo2",
            "mm333_ritz_pool_custom_iw"
        };
        check(multi_plan.zones.size()==multi_exp.size(),"Multi-mod companion schedule count mismatch");
        for(size_t i=0;i<multi_exp.size();++i)check(multi_exp[i]==multi_plan.zones[i].name,"Multi-mod companion schedule order mismatch");

        // 5. Audio-only companion without any ritz_pool_* must NOT inject zm_levelcommon.
        const std::vector<Mod> audio_only{{"444",true,true,false,false,{"ritz_mod_audio"}}};
        const std::array proto_req{ZoneInfo{"zm_prototype",0x800,0,2,0,nullptr,0}};
        ZonePlan audio_plan(proto_req,audio_only,has,id,has_stock_true);
        check(audio_plan.zones.size()==2 && std::string(audio_plan.zones[1].name)=="mm444_ritz_mod_audio",
            "Audio-only companion injected zm_levelcommon without a weapon pool");

        // 6. MP map load must NOT schedule Zombies companion pools; level unload must set free_flags |= 0x8000.
        const std::array mp_map_switch{ZoneInfo{"mp_sector",0x800,0x800,4,4,nullptr,0}};
        ZonePlan mp_switch_plan(mp_map_switch,single_ritz,has,id,has_stock_true);
        check(mp_switch_plan.zones.size()==1 && (mp_switch_plan.zones[0].free_flags&0x8800)==0x8800,
            "MP map switch either added Zombies pools or missed 0x8000 unload flag");

        const std::array level_unload{ZoneInfo{nullptr,0,0x800,0,4,nullptr,0}};
        ZonePlan unload_plan(level_unload,empty,has,id,has_stock_true);
        check(unload_plan.zones.size()==1 && unload_plan.zones[0].free_flags==0x8800,
            "Level unload did not propagate 0x8000 companion free flag");

        const std::array zm_map_switch{ZoneInfo{"zm_asylum",0x800,0x800,6,6,nullptr,0}};
        ZonePlan zm_switch_plan(zm_map_switch,single_ritz,has,id,has_stock_true);
        check(zm_switch_plan.zones.size()==7 && zm_switch_plan.zones[0].free_flags==0x8800 &&
              std::string(zm_switch_plan.zones[1].name)=="zm_levelcommon",
            "Direct Zombies map-to-map switch failed to free 0x8000 or schedule companions");
    }

    // GitHub #46: All-around Enhancement (core only) then Killfeed (core and
    // Zombies), applied after AAE alone. The lobby dropped the LoadMod that
    // follows the stock unload and entered the Zombies lobby with no mod; a
    // planned zm_mod then stopped BO3 ("Could not find zone 'en_zm_mod'").
    using stack_logic::loadable_selection;
    const std::vector<Mod> issue46{{"2631943123",true,false,false},{"3570579829",true,true,true}};
    ZonePlan no_mod(zombies,loadable_selection(issue46,""),has,id);
    check(no_mod.zones.size()==1 && std::string(no_mod.zones[0].name)=="zm_common","A stack with no active mod planned mod packages");
    ZonePlan no_mod_core(restore,loadable_selection(issue46,""),has,id);
    check(no_mod_core.zones.size()==1 && !no_mod_core.zones[0].name,"A stack with no active mod named BO3's empty core package");
    ZonePlan settings_active(zombies,loadable_selection(issue46,"2631943123"),has,id);
    check(settings_active.zones.size()==2 && std::string(settings_active.zones[1].name)=="zm_mod","An active settings mod lost the stack's Zombies package");
    check(loadable_selection(issue46,"other").size()==2,"Any active mod must keep the whole stack routable");
    std::cout<<"Package plans through 512 providers, mp/cp mode restoration, companion pools, zm_levelcommon, and 0x8000 unload passed.\n";
}
