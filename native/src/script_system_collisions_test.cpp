#include "script_system_collisions.hpp"
#include <iostream>
using namespace script_composition;
using script_lifecycle::identifier;
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }

// A system script: autoexec __init__sytem__ registers `system` with a reference
// to its own __init__; `extra` adds an unrelated call to the autoexec.
Bytes fixture(const char* space,const char* system,bool extra=false) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    auto op=[&](uint16_t n){b.resize(aligned(b.size(),2));const auto at=b.size();b.resize(at+2);put16(b,at,n);};
    const auto call=[&]{op(0x2cd7);const auto ref=offset(b.size()-2);b.push_back(0);b.resize(aligned(b.size(),8));b.resize(b.size()+8);return ref;};
    op(0x200e);const auto function_ref=call();
    op(0x0001);b.resize(aligned(b.size(),4));const auto string_ref=offset(b.size());b.resize(b.size()+4);
    const auto register_ref=call();op(0x3d83);
    uint32_t extra_ref=0;if(extra){extra_ref=call();op(0x3d83);}
    op(0x10);b.resize(aligned(b.size(),16));
    const auto init=offset(b.size());op(0x0d);op(0x10);
    put32(b,20,0x100);put32(b,48,offset(b.size()-0x100));b.resize(aligned(b.size(),4));
    put32(b,32,offset(b.size()));put16(b,58,2);
    for(const auto& [name,at,flags]:{std::tuple{"__init__sytem__",0x100u,2},std::tuple{"__init__",init,0}}) {
        append32(b,0);append32(b,at);append32(b,identifier(name));append32(b,identifier(space));
        b.push_back(0);b.push_back(static_cast<unsigned char>(flags));b.resize(b.size()+2);
    }
    put32(b,36,offset(b.size()));put16(b,60,extra?3:2);
    append32(b,identifier("__init__"));append32(b,identifier(space));b.insert(b.end(),{1,0,0,0x21});append32(b,function_ref);
    append32(b,identifier("register"));append32(b,identifier("system"));b.insert(b.end(),{1,0,4,2});append32(b,register_ref);
    if(extra){append32(b,identifier("other"));append32(b,identifier("elsewhere"));b.insert(b.end(),{1,0,0,2});append32(b,extra_ref);}
    const auto text=offset(b.size());b.insert(b.end(),system,system+strlen(system)+1);b.resize(aligned(b.size(),4));
    put32(b,24,offset(b.size()));put16(b,56,1);append32(b,text);b.insert(b.end(),{1,0,0,0});append32(b,string_ref);
    put32(b,28,offset(b.size()));
    return b;
}
// A script that includes `name` (so the VM graph links it).
Bytes includer(const char* name) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    put32(b,20,0x100);b.resize(0x102);put16(b,0x100,0x10);put32(b,48,2);b.resize(aligned(b.size(),4));
    put32(b,32,offset(b.size()));put16(b,58,0);put32(b,36,offset(b.size()));put16(b,60,0);
    const auto text=offset(b.size());b.insert(b.end(),name,name+strlen(name)+1);b.resize(aligned(b.size(),4));
    put32(b,12,offset(b.size()));b[0x44]=1;append32(b,text);
    put32(b,24,offset(b.size()));put16(b,56,0);put32(b,28,offset(b.size()));
    return b;
}
bool autoexec(const Bytes& bytes,const char* space) {
    const Script script(bytes);return script.exports.at({identifier(space),identifier("__init__sytem__")}).flags&2;
}

int main() try {
    const auto high=fixture("high_phd","zm_perk_phd"),low=fixture("low_phd","ZM_PERK_PHD");
    const auto root=includer("scripts/zm/high_phd");
    check(script_system_collisions::registration_autoexec(Script(high),Script(high).exports.at({identifier("high_phd"),identifier("__init__sytem__")})).has_value(),
        "Pure registration autoexec recognized");
    // Rank 0 wins regardless of the order the sources are listed.
    for(const bool reversed:{false,true}) {
        std::vector<Source> sources{
            {"scripts/zm/high_phd.csc","100",0,high,true},
            {"scripts/zm/low_phd.csc","200",3,low,true},
            {"scripts/zm/root.csc","100",0,root,true}};
        if(reversed)std::reverse(sources.begin(),sources.end());
        const auto result=script_system_collisions::resolve(sources);
        check(result.outputs.size()==1 && result.outputs[0].name=="scripts/zm/low_phd.csc","Only the lower-priority script changes");
        check(!autoexec(result.outputs[0].bytes,"low_phd"),"Lower-priority registration no longer autoexecs");
        Bytes expected(low.begin(),low.end());
        const Script parsed(low);expected[parsed.exports.at({identifier("low_phd"),identifier("__init__sytem__")}).record+17]&=~2u;
        check(result.outputs[0].bytes==expected,"Only the autoexec flag byte changes");
    }
    // Each VM resolves its own graph; a client-only collision leaves the server alone.
    {
        const auto result=script_system_collisions::resolve({
            {"scripts/zm/high_phd.gsc","100",0,high,true},{"scripts/zm/low_phd.csc","200",3,low,true},{"scripts/zm/root.gsc","100",0,root,true}});
        check(result.outputs.empty(),"Different VMs never collide");
    }
    // Same provider, engine-owned, winner not linked, or extra autoexec work: native.
    {
        const auto twin=fixture("twin_phd","zm_perk_phd");
        check(script_system_collisions::resolve({{"scripts/zm/high_phd.csc","100",0,high,true},{"scripts/zm/twin_phd.csc","100",0,twin,true},
            {"scripts/zm/root.csc","100",0,root,true}}).outputs.empty(),"Same-provider registrations stay native");
        check(script_system_collisions::resolve({{"scripts/zm/high_phd.csc","100",0,high,true},{"scripts/zm/low_phd.csc","200",3,low,true},
            {"scripts/zm/stock_phd.csc","",9,fixture("stock_phd","zm_perk_phd"),true,true},{"scripts/zm/root.csc","100",0,root,true}}).outputs.empty(),
            "Engine registration leaves the group native");
        check(script_system_collisions::resolve({{"scripts/zm/high_phd.csc","100",0,high,true},{"scripts/zm/low_phd.csc","200",3,low,true}}).outputs.empty(),
            "An unincluded winner never suppresses the only linked registration");
        const auto busy=fixture("low_phd","zm_perk_phd",true);
        check(script_system_collisions::resolve({{"scripts/zm/high_phd.csc","100",0,high,true},{"scripts/zm/low_phd.csc","200",3,busy,true},
            {"scripts/zm/root.csc","100",0,root,true}}).outputs.empty(),"An autoexec doing other work is never disabled");
        check(script_system_collisions::resolve({{"scripts/zm/high_phd.csc","100",0,high,true},{"scripts/zm/low_phd.csc","200",3,fixture("low_phd","zm_perk_other"),true},
            {"scripts/zm/root.csc","100",0,root,true}}).outputs.empty(),"Different system names never collide");
    }
    std::cout<<"script system collisions passed\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<"\n";return 1;
}
