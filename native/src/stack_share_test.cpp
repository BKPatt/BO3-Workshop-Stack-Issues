#include "stack_share.hpp"
#include <iostream>
#include <set>
#include <stdexcept>

using namespace stack_share;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
Profile sample() {
    return {"1.1.5","24784313","2602139181",{"2987931258","3596966808","2602139181"},"v2;weapons,3596966808+2987931258","w",
        {"0123abcd","89ef4567","00000000"}};
}
// Adds a mod with a fingerprint, keeping the profile's parallel lists aligned.
void add(Profile& profile,const std::string& id){profile.ids.push_back(id);profile.fingerprints.push_back("0badf00d");}
int main() try {
    // Serialization round trip, and every field rule.
    const auto text=serialize(sample());
    check(text && *text=="S2|1.1.5|24784313|w|2602139181|2987931258,3596966808,2602139181|v2;weapons,3596966808+2987931258|"
        "0123abcd,89ef4567,00000000","Unexpected serialization");
    check(deserialize(*text)==sample(),"Round trip failed");
    auto bad=sample();bad.ids.clear();bad.fingerprints.clear();
    check(!serialize(bad),"Empty stack serialized");
    bad=sample();bad.settings="111";
    check(!serialize(bad),"Settings mod outside the stack accepted");
    bad=sample();add(bad,"2987931258");
    check(!serialize(bad),"Duplicate mod accepted");
    bad=sample();bad.ids[0]="12a";
    check(!serialize(bad),"Non-numeric id accepted");
    bad=sample();bad.ranking="v2|x";
    check(!serialize(bad),"Separator inside a field accepted");
    bad=sample();bad.fingerprints.pop_back();
    check(!serialize(bad),"Fingerprint list shorter than the stack accepted");
    bad=sample();bad.fingerprints[1]="89EF4567";
    check(!serialize(bad),"Non-canonical fingerprint accepted");
    for(const auto* layout:{"","B","b|","b,w","abcdefghi"}) {
        bad=sample();bad.layout=layout;
        check(!serialize(bad),"Invalid layout accepted");
    }
    bad=sample();bad.layout="-";
    check(deserialize(*serialize(bad))==bad,"Layout without expansions refused");
    for(const auto* text:{"","S2|1|2|3|3|","S1|1|2|3|3","S1|1|2|3|3||","S1|1|2|4|3|","S1|1|2|3|3,,3|","S1|1|2|3|3,3|",
                          "S2|1|2|b|3|3|","S2|1|2|b|3|3||","S2|1|2|b|3|3||0123abcd,0123abcd","S2|1|2||3|3||0123abcd","S3|1|2|b|3|3||0123abcd"})
        check(!deserialize(text),"Malformed profile accepted");
    check(deserialize("S2|||-|5|5||0123abcd").has_value(),"Minimal profile refused");
    // Workshop Stack 1.2.0/1.2.1 published S1; it still reads, without layout or fingerprints.
    const auto old=deserialize("S1|1.2.1|24784313|5|7,5|v2");
    check(old && old->stack_version=="1.2.1" && old->ids==std::vector<std::string>{"7","5"} && old->layout.empty() &&
        old->fingerprints.empty(),"S1 profile not read");
    check(!serialize(*old),"S1 profile republished without layout");

    // Fingerprints depend on fastfile names and sizes, not on listing order or case.
    const auto print=fingerprint({{"zm_mod.ff",10},{"core_mod.ff",20}});
    check(valid_fingerprint(print) && print==fingerprint({{"CORE_MOD.FF",20},{"zm_mod.ff",10}}),"Fingerprint depends on order or case");
    check(print!=fingerprint({{"zm_mod.ff",11},{"core_mod.ff",20}}) && print!=fingerprint({{"zm_mod.ff",10}}),"Fingerprint ignores a revision");
    check(valid_fingerprint(fingerprint({})),"Empty mod has no fingerprint");

    // Publishing splits into chunks with a checksum header and reads back.
    auto large=sample();
    large.ids.clear();large.fingerprints.clear();
    for(int i=0;i<40;++i)add(large,std::to_string(3000000000ll+i));
    large.settings=large.ids.back();
    const auto presence=publish(large);
    check(presence.size()>3 && presence.at("bo3stack").starts_with(std::to_string(presence.size()-1)+":"),"Header does not count chunks");
    for(const auto& [key,value]:presence)check(key.size()<64 && value.size()<=255,"Rich presence limit exceeded");
    const auto lookup=[&](const Presence& source){return [&source](const std::string& key){
        const auto found=source.find(key);return found==source.end()?std::string():found->second;};};
    Profile read_back;
    check(read(lookup(presence),read_back)==Read::profile && read_back==large,"Chunked profile did not read back");
    check(read(lookup(publish(sample())),read_back)==Read::profile && read_back==sample(),"Single chunk did not read back");
    bad=sample();bad.settings="111";
    check(publish(std::nullopt).empty() && publish(bad).empty(),"Invalid or empty profile published");
    Presence none;
    check(read(lookup(none),read_back)==Read::none,"Absent profile not reported as none");
    // A torn update (one chunk from a different profile) fails its checksum.
    auto torn=presence;torn["bo3stack1"]=publish(sample()).at("bo3stack0").substr(0,chunk_size);
    check(read(lookup(torn),read_back)==Read::unreadable,"Torn profile accepted");
    auto missing=presence;missing.erase("bo3stack0");
    check(read(lookup(missing),read_back)==Read::unreadable,"Missing chunk accepted");
    for(const auto* header:{"0:00000000","9:00000000","x:00000000","1:0000","10:00000000"}) {
        Presence broken{{"bo3stack",header},{"bo3stack0","S1"}};
        check(read(lookup(broken),read_back)==Read::unreadable,"Malformed header accepted");
    }
    // Too large to publish within Steam's key budget: nothing is published.
    auto huge=sample();
    for(int i=0;i<200;++i)add(huge,std::to_string(4000000000ll+i));
    check(serialize(huge) && publish(huge).empty(),"Oversized profile published");
    // Every published key is one this feature owns (stale chunks get cleared).
    const auto owned=owned_keys();
    for(const auto& [key,value]:presence)check(std::find(owned.begin(),owned.end(),key)!=owned.end(),"Unowned key published");

    // XUID text as printed by HKS: x64: hex, decimal or 0x hex, individual accounts only.
    check(parse_xuid("x64:0110000100000003")==76561197960265731ull,"HKS x64 XUID refused");
    check(parse_xuid("76561197960265731")==76561197960265731ull,"Decimal XUID refused");
    check(parse_xuid("0x0110000100000004")==0x0110000100000004ull,"Hex XUID refused");
    check(parse_xuid(" 76561197960265731 ")==76561197960265731ull,"Padded XUID refused");
    for(const auto* text:{"","0","0x","nil","123","0x0170000100000004","0x0110000100000000","765611979602657310000","0x10110000100000004","7656119796026573x","x64:","x64:0x0110000100000003","x640110000100000003"})
        check(!parse_xuid(text),"Invalid XUID accepted");

    // A lobby member list skips unparsable entries and duplicates.
    check(parse_xuids("x64:0110000100000003,nil,76561197960265731,0x0110000100000004,")==
        std::vector<uint64_t>{76561197960265731ull,0x0110000100000004ull},"Member XUID list misread");
    check(parse_xuids("").empty(),"Empty member list produced members");

    // Join decisions.
    const std::set<std::string> all{"2987931258","3596966808","2602139181"};
    const auto has=[&](const std::set<std::string>& set){return [&set](const std::string& id){return set.contains(id);};};
    std::map<std::string,std::string> prints{{"2987931258","0123abcd"},{"3596966808","89ef4567"},{"2602139181","00000000"}};
    const auto print_of=[&](const std::string& id){const auto found=prints.find(id);return found==prints.end()?std::string():found->second;};
    const auto named=[](const std::string& id){return id=="3596966808"?std::string("Nacht (3596966808)"):id;};
    Local local{"1.1.5","24784313","w",std::nullopt};
    const auto decide=[&](const Profile& host){return plan(host,local,has(all),print_of);};
    check(decide(sample()).decision==Decision::apply && decide(sample()).differing.empty(),"Unapplied joiner not told to apply");
    local.applied=sample();
    check(decide(sample()).decision==Decision::matched,"Matching stack not recognized");
    auto reordered=sample();std::swap(reordered.ids[0],reordered.ids[1]);local.applied=reordered;
    check(decide(sample()).decision==Decision::apply,"Different order treated as matched");
    auto ranked=sample();ranked.ranking="v2";local.applied=ranked;
    check(decide(sample()).decision==Decision::apply,"Different ranking treated as matched");
    auto context=sample();context.settings="3596966808";local.applied=context;
    check(decide(sample()).decision==Decision::apply,"Different settings mod treated as matched");
    const std::set<std::string> partial{"2602139181"};
    const auto absent=plan(sample(),local,has(partial),print_of);
    check(absent.decision==Decision::missing_mods && absent.missing==std::vector<std::string>{"2987931258","3596966808"},"Missing mods not listed in order");
    check(message(absent,sample(),local,named).find("2987931258, Nacht (3596966808)")!=std::string::npos &&
        message(absent,sample(),local,named).find("Index Mismatch")!=std::string::npos,"Missing mods not named or consequence not explained");

    // A different installed revision still applies the host's stack, with a warning.
    local.applied=sample();
    prints["3596966808"]="ffffffff";
    const auto revised=decide(sample());
    check(revised.decision==Decision::matched && revised.differing==std::vector<std::string>{"3596966808"},"Different revision not reported");
    check(message(revised,sample(),local,named).find("Your copy of Nacht (3596966808) differs")!=std::string::npos &&
        headline(revised)=="Mod versions differ","Different revision not explained");
    local.applied.reset();
    check(decide(sample()).decision==Decision::apply && decide(sample()).differing.size()==1,"Revision warning blocked the apply");
    prints.erase("3596966808");
    check(decide(sample()).differing.empty(),"Unknown local fingerprint reported as different");
    prints["3596966808"]="89ef4567";
    // An S1 host (1.2.0/1.2.1) publishes no fingerprints or layout.
    auto older=sample();older.fingerprints.clear();older.layout.clear();
    check(decide(older).decision==Decision::apply && decide(older).differing.empty(),"S1 host without fingerprints misjudged");

    // Network tables: an expansion active on only one PC disconnects the joiner.
    local.layout="-";
    const auto layout=decide(sample());
    check(layout.decision==Decision::layout_mismatch && headline(layout)=="Network tables differ" &&
        message(layout,sample(),local,named).find("host: weapon expansion; you: no expansions")!=std::string::npos,
        "Layout mismatch not reported");
    // An unpublished pre-#22 build also published 'b' (BG-cache config strings).
    local.layout="bw";
    check(decide(sample()).decision==Decision::layout_mismatch &&
        message(decide(sample()),sample(),local,named).find("you: expansions bw")!=std::string::npos,"Unknown layout letters matched");
    check(describe_layout("ws")=="weapon and scriptmover clientfield expansions" && describe_layout("s")=="scriptmover clientfield expansion" &&
        describe_layout("wsft")=="weapon, scriptmover clientfield, fx and toplayer clientfield expansions","Layout letters not named");
    local.layout="w";
    local.build="21201493";
    const auto builds=decide(sample());
    check(builds.decision==Decision::build_mismatch && message(builds,sample(),local,named).find("21201493")!=std::string::npos,"Build mismatch not reported");
    local.build="24784313";local.stack_version="1.1.4";
    check(decide(sample()).decision==Decision::version_mismatch,"Version mismatch not reported");
    check(decide(older).decision==Decision::version_mismatch,"Version mismatch with an S1 host not reported");
    check(message({Decision::matched,{},{}},sample(),local,named).empty() && message({Decision::apply,{},{}},sample(),local,named).empty(),
        "Silent decisions produced text");
    for(const auto decision:{Decision::build_mismatch,Decision::version_mismatch,Decision::missing_mods,Decision::layout_mismatch})
        check(!headline(Plan{decision,{},{}}).empty() && headline(Plan{decision,{},{}}).size()<=24,"Toast headline missing or too long");
    check(headline(Plan{Decision::matched,{},{}}).empty() && headline(Plan{Decision::apply,{},{}}).empty(),"Silent decisions produced a headline");

    // The host's view of lobby members.
    check(member_state(Read::profile,sample(),sample())==Member::matched,"Matching member reported");
    check(member_state(Read::unreadable,sample(),sample())==Member::pending,"Torn member profile reported");
    check(member_state(Read::none,{},sample())==Member::no_profile,"Member without a profile not reported");
    auto member=sample();member.fingerprints[2]="11111111";
    check(member_state(Read::profile,member,sample())==Member::different &&
        member_message(Member::different,"Friend",member,sample()).find("a different revision")!=std::string::npos,"Member revision difference not named");
    member=sample();member.stack_version="1.2.1";member.layout.clear();member.fingerprints.clear();
    check(member_message(Member::different,"Friend",member,sample()).find("Workshop Stack 1.2.1 (you have 1.1.5)")!=std::string::npos,"Member version not named");
    member=sample();std::swap(member.ids[0],member.ids[1]);
    check(member_message(Member::different,"Friend",member,sample()).find("different mods or order")!=std::string::npos,"Member order not named");
    member=sample();member.layout="-";
    check(member_message(Member::different,"Friend",member,sample()).find("network tables: no expansions (you: weapon expansion)")!=std::string::npos,
        "Member layout not named");
    check(member_message(Member::no_profile,"Friend",{},sample()).starts_with("Friend shows no Workshop Stack status") &&
        member_message(Member::no_profile,"Friend",{},sample()).find("Index Mismatch")!=std::string::npos,"Member without Stack not explained");
    for(const auto state:{Member::no_profile,Member::different})
        check(!member_headline(state).empty() && member_headline(state).size()<=24,"Member headline missing or too long");
    check(member_message(Member::matched,"Friend",sample(),sample()).empty() && member_headline(Member::pending).empty(),
        "Silent member states produced text");
    std::cout<<"stack share tests passed\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<"\n";
    return 1;
}
