#include "xpak_dependencies.hpp"
#include "stream_routing.hpp"
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool ok,const char* message) {
    if(!ok)throw std::runtime_error(message);
}

struct BuiltZoneInfo {
    std::string zone_name;
    std::vector<std::string> values;
    std::vector<xpak_dependencies::KeyValueEntry> entries;
    xpak_dependencies::ZoneKeyValues header{};

    BuiltZoneInfo(std::string name,std::vector<std::pair<std::string,std::string>> kv_rows)
        : zone_name(std::move(name)) {
        values.reserve(kv_rows.size());
        entries.reserve(kv_rows.size());
        for(auto& [k,v]:kv_rows) {
            values.push_back(std::move(v));
            entries.push_back({xpak_dependencies::com_hash_string(k,64),0,values.back().c_str()});
        }
        header.name=zone_name.c_str();
        header.count=static_cast<int32_t>(entries.size());
        header.padding=0;
        header.entries=entries.empty()?nullptr:entries.data();
    }
};

template<class Owned>
std::vector<std::string> collect_all(xpak_dependencies::Registry& reg,const char* zone,
    const std::vector<std::string>& providers,Owned&& owned,bool* out_passthrough=nullptr,bool* out_overflow=nullptr) {
    if(out_passthrough)*out_passthrough=false;
    if(out_overflow)*out_overflow=false;
    std::vector<std::string> out;
    const char* cursor=nullptr;
    for(size_t guard=0;guard<256;++guard) {
        bool overflow=false;
        const auto status=reg.next("xpak_read",zone,&cursor,providers,owned,&overflow);
        if(overflow && out_overflow)*out_overflow=true;
        if(status==xpak_dependencies::Handled::passthrough) {
            if(out_passthrough)*out_passthrough=true;
            return out;
        }
        if(status==xpak_dependencies::Handled::exhausted) {
            check(cursor==nullptr,"Exhausted iteration must reset *cursor to nullptr");
            return out;
        }
        check(cursor!=nullptr,"Yielded iteration left *cursor nullptr");
        out.emplace_back(cursor);
    }
    throw std::runtime_error("Cursor loop did not terminate");
}
} // namespace

int main() {
    try {
    using namespace xpak_dependencies;

    // Verify Com_HashString constants and validation guards.
    check(xpak_read_hash==0x0001c4d6u,"xpak_read hash mismatch");
    check(com_hash_string("",64)==0u,"Empty Com_HashString mismatch");

    {
        Registry bad_reg;
        ZoneKeyValues invalid{};
        check(!bad_reg.capture_zone_info("","zm_mod",&invalid),"Accepted empty provider");
        check(!bad_reg.capture_zone_info("../bad","zm_mod",&invalid),"Accepted invalid provider");
        check(!bad_reg.capture_zone_info("111","zm_mod",nullptr),"Accepted null header");
        check(!bad_reg.capture_zone_info("111","zm_mod",&invalid),"Accepted null zone_kv->name");
        invalid.name="zm_mod";
        invalid.count=-1;
        check(!bad_reg.capture_zone_info("111","zm_mod",&invalid),"Accepted negative count");
        invalid.count=4097;
        check(!bad_reg.capture_zone_info("111","zm_mod",&invalid),"Accepted count > 4096");
        invalid.count=1;
        invalid.entries=nullptr;
        check(!bad_reg.capture_zone_info("111","zm_mod",&invalid),"Accepted non-zero count with null entries");
    }

    // Disk ownership mock: provider -> set of .xpak files on disk (supporting localized en_<pak>.xpak too).
    std::map<std::string,std::set<std::string>> disk_xpaks;
    const auto owned=[&](const std::string& provider,const std::string& pak) {
        const auto it=disk_xpaks.find(provider);
        if(it==disk_xpaks.end())return false;
        if(it->second.contains(pak+".xpak"))return true;
        for(const char* lang:stack_logic::supported_languages)
            if(it->second.contains(std::string(lang)+"_"+pak+".xpak"))return true;
        return false;
    };

    // Scenario 1: #1 non-XPAK mod (ZM Bots, xpak_read = []) above #2 Gun Mod (zm_mod.xpak).
    {
        Registry reg;
        const std::vector<std::string> providers{"2546848269","1814901007"};
        disk_xpaks.clear();
        disk_xpaks["1814901007"]={"zm_mod.xpak"};

        BuiltZoneInfo bots_zm("zm_mod",{{"other_key","ignored"}});
        BuiltZoneInfo gun_zm("zm_mod",{{"xpak_read","zm_mod"}});
        check(reg.capture_zone_info("2546848269","zm_mod",&bots_zm.header),"Failed to capture #1 empty xpak_read");
        check(reg.capture_zone_info("1814901007","mm1814901007_zm_mod",&gun_zm.header),"Failed to capture #2 xpak_read");
        check(reg.has_captured("2546848269","zm_mod") && reg.captured_paks("2546848269","zm_mod")->empty(),
            "Empty xpak_read was not recorded as captured-empty");

        bool passthrough=false;
        const auto p1=collect_all(reg,"zm_mod",providers,owned,&passthrough);
        check(!passthrough && p1.empty(),"#1 ZM Bots yielded unexpected xpaks or fell through");
        const auto p2=collect_all(reg,"mm1814901007_zm_mod",providers,owned,&passthrough);
        check(!passthrough && p2==std::vector<std::string>{"mm1814901007_zm_mod"},
            "#2 Gun Mod lost its zm_mod.xpak when #1 had xpak_read=[]");
        const auto routed=stack_logic::parse_stream_alias(p2[0]+".xpak",providers);
        check(routed && routed->provider=="1814901007" && routed->resource=="zm_mod.xpak",
            "Yielded alias did not round-trip through parse_stream_alias");
    }

    // Scenario 2: #1 BO1 Weapon Pack (core_mod xpak_read = []) above #2 T6MOD (core_mod.xpak).
    {
        Registry reg;
        const std::vector<std::string> providers{"1111111111","2222222222"};
        disk_xpaks.clear();
        disk_xpaks["2222222222"]={"core_mod.xpak"};

        BuiltZoneInfo bo1_core("core_mod",{});
        BuiltZoneInfo t6_core("core_mod",{{"xpak_read","core_mod"}});
        check(reg.capture_zone_info("1111111111","core_mod",&bo1_core.header),"Capture #1 BO1 core_mod failed");
        check(reg.capture_zone_info("2222222222","mm2222222222_core_mod",&t6_core.header),"Capture #2 T6 core_mod failed");

        const auto p1=collect_all(reg,"core_mod",providers,owned);
        const auto p2=collect_all(reg,"mm2222222222_core_mod",providers,owned);
        check(p1.empty() && p2==std::vector<std::string>{"mm2222222222_core_mod"},
            "#2 T6MOD lost core_mod.xpak behind #1 empty core_mod");
    }

    // Scenario 3: #1 mod above #4 AAE with 45 custom weapon .xpaks (ppsh, raygun, ...).
    {
        Registry reg;
        const std::vector<std::string> providers{"100","200","300","2631943123"};
        disk_xpaks.clear();
        std::vector<std::pair<std::string,std::string>> aae_kv;
        std::vector<std::string> expected_aae;
        for(int i=0;i<45;++i) {
            const std::string stem=i==0?"ppsh":i==1?"raygun":"aae_weapon_"+std::to_string(i);
            aae_kv.emplace_back("xpak_read",stem);
            disk_xpaks["2631943123"].insert(stem+".xpak");
            expected_aae.push_back("mm2631943123_"+stem);
        }
        BuiltZoneInfo top_core("core_mod",{});
        BuiltZoneInfo aae_core("core_mod",aae_kv);
        check(reg.capture_zone_info("100","core_mod",&top_core.header),"Capture #1 failed");
        check(reg.capture_zone_info("2631943123","mm2631943123_core_mod",&aae_core.header),"Capture #4 AAE failed");

        const auto yielded=collect_all(reg,"mm2631943123_core_mod",providers,owned);
        check(yielded==expected_aae,"#4 AAE did not load all 45 custom weapon .xpaks in order");
    }

    // Scenario 4 (RC1 Failure 1C): #1 AAE with 45 custom .xpaks above #2 non-XPAK mod,
    // plus unowned entries in a mod's own xpak_read list: #2 MUST yield ZERO unaliased #1 names!
    {
        Registry reg;
        const std::vector<std::string> providers{"2631943123","2546848269"};
        disk_xpaks.clear();
        std::vector<std::pair<std::string,std::string>> aae_kv;
        std::vector<std::string> expected_top;
        for(int i=0;i<45;++i) {
            const std::string stem=i==0?"ppsh":i==1?"raygun":"aae_wpn_"+std::to_string(i);
            aae_kv.emplace_back("xpak_read",stem);
            // Leave index 10 missing on disk to verify missing files are skipped, never yielded unaliased!
            if(i!=10) {
                disk_xpaks["2631943123"].insert(stem+".xpak");
                expected_top.push_back("mm2631943123_"+stem);
            }
        }
        // Also give #2 a bogus xpak_read entry that #2 does NOT own on disk (only #1 owns ppsh.xpak!).
        BuiltZoneInfo aae_zm("zm_mod",aae_kv);
        BuiltZoneInfo bots_zm("zm_mod",{{"xpak_read","ppsh"},{"xpak_read","missing_pak"}});
        check(reg.capture_zone_info("2631943123","zm_mod",&aae_zm.header),"Capture #1 AAE failed");
        check(reg.capture_zone_info("2546848269","mm2546848269_zm_mod",&bots_zm.header),"Capture #2 failed");

        const auto top_out=collect_all(reg,"zm_mod",providers,owned);
        check(top_out==expected_top && top_out.size()==44,"#1 AAE did not skip missing disk xpak or alias owned ones");
        const auto second_out=collect_all(reg,"mm2546848269_zm_mod",providers,owned);
        check(second_out.empty(),"#2 leaked unowned/unaliased xpak names!");
    }

    // Scenario 5: Localized en_mm<id>_zm_mod vs mm<id>_zm_mod, companion pools,
    // duplicate pak entries in one xpak_read, and shared pak across core_mod & zm_mod (cursor uniqueness!).
    {
        Registry reg;
        const std::vector<std::string> providers{"3786997314"};
        disk_xpaks.clear();
        disk_xpaks["3786997314"]={
            "en_zm_mod.xpak",
            "shared_guns.xpak",
            "core_only.xpak",
            "zm_only.xpak",
            "ritz_pool_waw.xpak"
        };

        BuiltZoneInfo en_zm("en_zm_mod",{}); // Localized fastfile typically has xpak_read = []
        BuiltZoneInfo base_core("core_mod",{
            {"xpak_read","shared_guns"},
            {"xpak_read","shared_guns"}, // duplicate in same zone
            {"xpak_read","core_only"}
        });
        BuiltZoneInfo base_zm("zm_mod",{
            {"xpak_read","shared_guns"}, // same pak name in different zone of same provider!
            {"xpak_read","zm_mod"},      // satisfied by localized en_zm_mod.xpak on disk
            {"xpak_read","zm_only"}
        });
        BuiltZoneInfo pool_waw("ritz_pool_waw",{{"xpak_read","ritz_pool_waw"}});

        check(reg.capture_zone_info("3786997314","en_mm3786997314_zm_mod",&en_zm.header),"Capture en_zm_mod failed");
        check(reg.capture_zone_info("3786997314","mm3786997314_core_mod",&base_core.header),"Capture core_mod failed");
        check(reg.capture_zone_info("3786997314","mm3786997314_zm_mod",&base_zm.header),"Capture zm_mod failed");
        check(reg.capture_zone_info("3786997314","mm3786997314_ritz_pool_waw",&pool_waw.header),"Capture ritz_pool_waw failed");

        // Interleave cursor iterations of core_mod and zm_mod simultaneously to prove
        // their "mm3786997314_shared_guns" cursor tokens have distinct addresses and states!
        const char* core_cur=nullptr;
        const char* zm_cur=nullptr;
        check(reg.next("xpak_read","mm3786997314_core_mod",&core_cur,providers,owned)==Handled::yielded,"core step 1");
        check(reg.next("xpak_read","mm3786997314_zm_mod",&zm_cur,providers,owned)==Handled::yielded,"zm step 1");
        check(std::string(core_cur)=="mm3786997314_shared_guns" && std::string(zm_cur)=="mm3786997314_shared_guns",
            "First shared_guns token text wrong");
        check(core_cur!=zm_cur,"Distinct zones sharing a pak name must receive distinct cursor token addresses");

        check(reg.next("xpak_read","mm3786997314_core_mod",&core_cur,providers,owned)==Handled::yielded &&
              std::string(core_cur)=="mm3786997314_core_only","core step 2 failed or duplicated shared_guns");
        check(reg.next("xpak_read","mm3786997314_core_mod",&core_cur,providers,owned)==Handled::exhausted && !core_cur,
            "core step 3 did not exhaust");

        check(reg.next("xpak_read","mm3786997314_zm_mod",&zm_cur,providers,owned)==Handled::yielded &&
              std::string(zm_cur)=="mm3786997314_zm_mod","zm step 2 failed localized disk match");
        check(reg.next("xpak_read","mm3786997314_zm_mod",&zm_cur,providers,owned)==Handled::yielded &&
              std::string(zm_cur)=="mm3786997314_zm_only","zm step 3 failed");
        check(reg.next("xpak_read","mm3786997314_zm_mod",&zm_cur,providers,owned)==Handled::exhausted && !zm_cur,
            "zm step 4 did not exhaust");

        check(collect_all(reg,"en_mm3786997314_zm_mod",providers,owned).empty(),"en_zm_mod empty list was clobbered by zm_mod");
        check(collect_all(reg,"mm3786997314_ritz_pool_waw",providers,owned)==
              std::vector<std::string>{"mm3786997314_ritz_pool_waw"},"Companion pool xpak routing failed");
    }

    // Scenario 6: Uncaptured aliased zone fallback + stock/map zone passthrough + non-xpak_read passthrough.
    {
        Registry reg;
        const std::vector<std::string> providers{"555","666"};
        disk_xpaks.clear();
        disk_xpaks["555"]={"ritz_pool_bo1.xpak"};

        bool passthrough=false;
        const auto fb_owned=collect_all(reg,"mm555_ritz_pool_bo1",providers,owned,&passthrough);
        check(!passthrough && fb_owned==std::vector<std::string>{"mm555_ritz_pool_bo1"},
            "Uncaptured aliased zone with matching disk xpak did not yield fallback");

        const auto fb_empty=collect_all(reg,"mm666_zm_mod",providers,owned,&passthrough);
        check(!passthrough && fb_empty.empty(),
            "Uncaptured aliased zone without disk xpak must exhaust, never passthrough to #1");

        const auto stock=collect_all(reg,"zm_prototype",providers,owned,&passthrough);
        check(passthrough && stock.empty(),"Stock map zone did not passthrough to native zone_dependency");

        const char* cur=nullptr;
        check(reg.next("other_kind","mm555_ritz_pool_bo1",&cur,providers,owned)==Handled::passthrough,
            "Non-xpak_read kind did not passthrough");
    }

    // Scenario 7: 64-char filename buffer boundary (size+3 < 64 => max aliased size 60; size 61 overflows!).
    {
        Registry reg;
        const std::string provider="1234567890"; // "mm1234567890_" is 13 chars
        const std::vector<std::string> providers{provider};
        const std::string ok_pak(60-13,'a');   // aliased length == 60 -> 60 + 3 == 63 < 64 (OK)
        const std::string bad_pak(61-13,'b');  // aliased length == 61 -> 61 + 3 == 64 >= 64 (OVERFLOW)
        disk_xpaks.clear();
        disk_xpaks[provider]={ok_pak+".xpak",bad_pak+".xpak"};

        BuiltZoneInfo ok_kv("zm_mod",{{"xpak_read",ok_pak}});
        check(reg.capture_zone_info(provider,"mm"+provider+"_zm_mod",&ok_kv.header),"Capture 60-char alias failed");
        bool passthrough=false,overflow=false;
        const auto ok_res=collect_all(reg,("mm"+provider+"_zm_mod").c_str(),providers,owned,&passthrough,&overflow);
        check(!passthrough && !overflow && ok_res.size()==1 && ok_res[0].size()==60,"60-char aliased xpak was rejected");

        // Reload same zone with 61-char aliased xpak -> overwrites in-place and triggers overflow on aliased zone!
        BuiltZoneInfo bad_kv("zm_mod",{{"xpak_read",bad_pak}});
        check(reg.capture_zone_info(provider,"mm"+provider+"_zm_mod",&bad_kv.header),"Capture 61-char alias failed");
        const auto bad_res=collect_all(reg,("mm"+provider+"_zm_mod").c_str(),providers,owned,&passthrough,&overflow);
        check(!passthrough && overflow && bad_res.empty(),"61-char aliased xpak did not report buffer overflow");

        // Unaliased #1 zone with 61-char aliased name falls back to unaliased pak stem (length 48, 48+3 < 64).
        check(reg.capture_zone_info(provider,"core_mod",&bad_kv.header),"Capture unaliased core_mod failed");
        const auto fallback_unaliased=collect_all(reg,"core_mod",providers,owned,&passthrough,&overflow);
        check(!passthrough && !overflow && fallback_unaliased==std::vector<std::string>{bad_pak},
            "Unaliased #1 zone did not fall back to unaliased pak stem when mm-prefixed name exceeded 60 chars");
    }

    std::cout<<"Per-provider 0x37 xpak_read capture, 45-xpak AAE isolation, unowned leak prevention, localized/companion cursor safety, and 64-byte bounds passed.\n";
    } catch(const std::exception& error) {
        std::cerr<<"TEST FAILED: "<<error.what()<<'\n';
        return 1;
    }
}
