#include "component_ranking.hpp"
#include <iostream>
#include <stdexcept>

using namespace component_ranking;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() try {
    const std::vector<std::string> stack{"111","222","333"};
    // Round trip in descriptor order, independent of insertion order.
    Config config;
    config.groups["scripts"]={"333","111"};
    config.groups["weapons"]={"222","333","111"};
    const auto text=encode(config);
    check(text=="v2;weapons,222+333+111;scripts,333+111","Unexpected encoding");
    const auto decoded=decode(text);
    check(decoded && *decoded==config,"Round trip failed");
    // v1 single winners are accepted; asset rows ignored.
    const auto legacy=decode("v1;c,weapons,333;a,23,6162,111;c,audio,222");
    check(legacy && legacy->groups.at("weapons")==Ranking{"333"} && legacy->groups.at("audio")==Ranking{"222"} && legacy->groups.size()==2,"v1 not accepted");
    check(decode("")->empty() && decode("v2")->empty(),"Empty forms refused");
    // Malformed input is refused as a whole.
    for(const auto* bad:{"v3;weapons,1","v2;unknown,1","v2;weapons,1+1","v2;weapons,","v2;weapons,1;weapons,2","v2;weapons,a/b","v2weapons,1","v1;x,weapons,1"})
        check(!decode(bad),"Malformed ranking accepted");
    // Ordering: ranked providers first in ranked order, then stack order.
    const auto weapon=[&](const char* a,size_t pa,const char* b,size_t pb){return incoming_wins(config,23,a,pa,b,pb);};
    check(weapon("222",1,"111",0) && weapon("333",2,"111",0) && !weapon("111",0,"333",2),"Ranked weapon order ignored");
    // Partial ranking: named first, the rest in stack order.
    check(incoming_wins(config,54,"333",2,"222",1) && incoming_wins(config,54,"111",0,"222",1) && !incoming_wins(config,54,"222",1,"111",0),"Partial ranking wrong");
    // Groups without a ranking and uncategorized types keep stack order.
    check(incoming_wins(config,6,"111",0,"222",1) && !incoming_wins(config,85,"333",2,"111",0),"Unranked group changed order");
    // Strict total order (irreflexive, transitive) for every type/provider triple.
    for(int type=0;type<=102;++type)for(size_t a=0;a<3;++a)for(size_t b=0;b<3;++b) {
        check(!incoming_wins(config,type,stack[a],a,stack[a],a),"Order not irreflexive");
        if(a==b)continue;
        check(incoming_wins(config,type,stack[a],a,stack[b],b)!=incoming_wins(config,type,stack[b],b,stack[a],a),"Order not total");
        for(size_t c=0;c<3;++c)if(c!=a && c!=b && incoming_wins(config,type,stack[a],a,stack[b],b) && incoming_wins(config,type,stack[b],b,stack[c],c))
            check(incoming_wins(config,type,stack[a],a,stack[c],c),"Order not transitive");
    }
    // Pruning removes absent providers and no-op rankings, keeps partial ones.
    Config stale;
    stale.groups["weapons"]={"999","333"};
    stale.groups["audio"]={"111","222"};   // same as stack prefix: no-op
    stale.groups["models"]={"222"};        // partial, not a no-op
    stale.groups["textures"]={"999"};      // nothing left
    const auto pruned=prune(stale,stack);
    check(pruned.groups.size()==2 && pruned.groups.at("weapons")==Ranking{"333"} && pruned.groups.at("models")==Ranking{"222"},"Pruning wrong");
    std::cout<<"Component ranking passed encoding, legacy decode, malformed refusal, partial and total ordering, and pruning.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
