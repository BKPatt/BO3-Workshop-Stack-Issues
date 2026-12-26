#include "script_protocol_pairs.hpp"
#include <iostream>
#include <stdexcept>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}

int main() try {
    using namespace script_protocol_pairs;
    check(server_counterpart("scripts/shared/clientfield_shared.csc")=="scripts/shared/clientfield_shared.gsc","Counterpart name");
    check(!server_counterpart("scripts/shared/clientfield_shared.gsc"),"Server half has no server counterpart");
    check(!server_counterpart("ui/foo.csc") && !server_counterpart("scripts/x.lua"),"Only client scripts pair");
    // Server half won by A (only A ships it), client half by B: follow A.
    check(client_provider("B","A",true,true)=="A","Client half did not follow the server provider");
    // Same provider, stock on either side, unselected or missing halves: keep priority.
    check(!client_provider("A","A",true,true),"Same provider changed");
    check(!client_provider("B","",true,true),"Stock server half pulled a client half");
    check(!client_provider("","A",true,true),"Stock client half replaced");
    check(!client_provider("B","A",false,true),"Unselected server provider used");
    check(!client_provider("B","A",true,false),"Server provider without a client half used");
    // A server provider that ships no client half pairs with stock's, when the
    // active client half belongs to another selected mod and stock has one.
    check(client_provider("B","A",true,false,true,true)==std::string(),"Client half did not follow stock");
    check(client_provider("B","A",true,true,true,true)=="A","Shipped client half lost to stock");
    check(!client_provider("B","A",true,false,false,true),"Unselected client provider replaced");
    check(!client_provider("B","A",true,false,true,false),"Missing stock client half used");
    check(!client_provider("B","A",false,false,true,true),"Unselected server provider pulled stock");
    // GitHub #27: a client half whose mod ships no server half of that script
    // is that mod's own client entry point (TF's _zm_ffotd.csc); it keeps
    // ordinary priority when another mod wins only the server half.
    check(!client_provider("B","A",true,false,true,true,false),"A client-only entry point was replaced by stock");
    check(client_provider("B","A",true,false,true,true,true)==std::string(),"A displaced pair half did not follow stock");
    check(client_provider("B","A",true,true,true,true,false)=="A","Server provider's own client half lost");
    check(!client_provider("B","",true,false,true,true),"Stock server half pulled stock");
    check(!client_provider("A","A",true,false,true,true),"Same provider changed to stock");
    // B's server statements composed into A's server half: B's client half stays.
    const std::string ffotd="scripts/zm/_zm_ffotd.csc",perks="scripts/zm/_zm_perks.csc";
    const std::map<std::string,std::string> paired{{ffotd,"B"},{perks,"C"}};
    const std::map<std::string,std::set<std::string>> donors{{"scripts/zm/_zm_ffotd.gsc",{"B","D"}},{"scripts/zm/_zm_perks.gsc",{"D"}}};
    check(donor_clients(paired,donors,{})==std::set<std::string>{ffotd},"Donor client half not kept");
    check(donor_clients(paired,donors,{ffotd}).empty(),"Kept client half retried again");
    check(donor_clients(paired,{},{}).empty(),"Uncomposed server half kept a client half");
    check(donor_clients({{ffotd,""}},donors,{}).empty(),"Stock client provider kept");
    check(donor_clients({{"scripts/zm/_zm_ffotd.gsc","B"}},donors,{}).empty(),"Server name treated as client half");
    std::cout<<"Script protocol pairs passed counterpart naming and follow-the-server policy.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
