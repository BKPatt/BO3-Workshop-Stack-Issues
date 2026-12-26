#include "gametype_settings.hpp"
#include <iostream>
#include <stdexcept>

void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}

// Excerpts of the inspected files: the base game's, T6MOD's (perk switches in
// reused settings) and WaW's (zeroes for settings it does not use).
constexpr std::string_view stock_default="gametype_setting\tdisableContracts\t\t0\ngametype_setting\tleaderBonus\t0\n"
    "gametype_setting\tscorelimit\t\t5\ngametype_setting\tplayerMaxHealth\t100\n";
constexpr std::string_view stock_zclassic="gametype_setting\tscorelimit\t\t7500\ngametype_setting\tstartRound\t\t1\n";
constexpr std::string_view t6_zclassic="// make sure to reserve any time settings for things that actually need it.\r\n\r\n"
    "gametype_setting\tscorelimit\t\t0\t// Starting points\r\n"
    "gametype_setting\tdisableContracts\t1\t// double tap\r\n"
    "gametype_setting\tdestroyTime\t\t4\t// Perk Limit\r\n";
constexpr std::string_view waw_zclassic="gametype_setting\tscorelimit\t\t7500\n//ints\n"
    "gametype_setting\tdestroyTime\t\t\t\t\t\t\t0\ngametype_setting\tDisableContracts\t0\n"
    "/*gametype_setting\tdefuseTime\t3\ngametype_setting\tplantTime\t2*/\n//gametype_setting\tkothMode\n"
    "gametype_setting hotpotato 0; gametype_setting voipDeadHearKiller 1 //mutator\n";

std::vector<unsigned char> bytes(std::string_view hex) {
    std::vector<unsigned char> result;
    for(size_t i=0;i+1<hex.size();i+=2)result.push_back(static_cast<unsigned char>(std::stoi(std::string(hex.substr(i,2)),nullptr,16)));
    return result;
}

// Code captured from the running 21201493 image (RVAs as addresses).
void natives() {
    using namespace gametype_settings;
    const auto server=bytes("40534883ec2033d233c9e861a988ff488bc8488bd8e8167a680083f8ff74348d48fb33d283f901488bcb7613e8bf7b680033c98bd0"
        "4883c4205be9018788ffe86c7a680033c90f28c84883c4205be9dd8588ff4883c4205bc3");
    const auto client=bytes("40534883ec2033d28d4a01e800d56200488bc8488bd8e8b5a5420183f8ff743c8d50fb488bcb83fa01761833d2e85ea74201b901000000"
        "8bd04883c4205be99db2620033d2e806a64201b9010000000f28c84883c4205be974b162004883c4205bc3");
    check(server.size()==pattern_size(server_builtin) && client.size()==pattern_size(client_builtin),"Patterns cover the whole builtins");
    const auto a=builtin_targets(server.data(),0x1a61150,false),b=builtin_targets(client.data(),0xcbe5b0,true);
    check(a && b && *a==*b,"Both VMs' builtins call the same natives");
    check(a->argument==0x12ebac0 && a->type==0x20e8b80 && a->integer==0x20e8d40 && a->push_integer==0x12e9890 &&
          a->real==0x20e8c00 && a->push_real==0x12e9780,"Call targets decode from the verified operands");
    check(!builtin_targets(server.data(),0x1a61150,true),"A builtin is checked against its own VM's pattern");
    auto changed=server;changed[0x2a]^=1;
    check(!builtin_targets(changed.data(),0x1a61150,false),"Changed instructions are refused");
    const auto type=bytes("40534883ec40488b15eb327814488bd9488d4c2420e876063c004c8d0de706eb00488d542420488d4c242041b801000000e8da0e3c00"
        "84c0750983c8ff4883c4405bc3488d542420488d4c24204c8bcb41b801000000e8b50e3c0084c074db488b4424304885c074d18b40244883c4405bc3");
    const auto integer=bytes("48895c2408574883ec400fb6fa488b1524317814488bd9488d4c2420e8af043c004c8d0d2005eb00488d542420488d4c242041b8"
        "01000000e8130d3c0084c0750d33c0488b5c24504883c4405fc3488d542420488d4c24204c8bcb41b801000000e8ea0c3c0084c074d7488d056f587814"
        "4084ff488d153d587814488d4c2420480f45d0e8b7063c00488b5c24504883c4405fc3");
    const auto real=bytes("48895c2408574883ec400fb6fa488b1564327814488bd9488d4c2420e8ef053c004c8d0d6006eb00488d542420488d4c242041b8"
        "01000000e8530e3c0084c0750e0f57c0488b5c24504883c4405fc3488d542420488d4c24204c8bcb41b801000000e8290e3c0084c074d6488d05ae597814"
        "4084ff488d157c597814488d4c2420480f45d0e8d6043c00488b5c24504883c4405fc3");
    check(type.size()==pattern_size(type_reader) && matches(type.data(),type_reader),"The type reader is verified");
    check(integer.size()==pattern_size(integer_reader) && matches(integer.data(),integer_reader) &&
          real.size()==pattern_size(real_reader) && matches(real.data(),real_reader),"Both value readers are verified");
    check(!matches(integer.data(),real_reader),"Readers are not interchangeable");
    // 24784313 (live): same code, moved data operands.
    const auto integer_24=bytes("48895c2408574883ec400fb6fa488b15e4377814488bd9488d4c2420e8af043c004c8d0df00aeb00488d542420488d4c242041b8"
        "01000000e8130d3c0084c0750d33c0488b5c24504883c4405fc3488d542420488d4c24204c8bcb41b801000000e8ea0c3c0084c074d7488d052f5f7814"
        "4084ff488d15fd5e7814488d4c2420480f45d0e8b7063c00488b5c24504883c4405fc3");
    check(matches(integer_24.data(),integer_reader),"The current Steam build's reader is verified too");
    check(matches(bytes("4883ec28e847f7ffff8bc84883c428e900000000").data(),argument_reader) &&
          matches(bytes("48895c24084889742410574883ec2048").data(),integer_pusher) &&
          matches(bytes("48895c2408574883ec304863d9").data(),real_pusher),"Argument and result natives are verified");
    BuiltinRecord record{builtin_hash,1,1,0,0x7ff6c4d21150,0,0};
    check(valid(record),"The live builtin record is accepted");
    record.maximum=2;check(!valid(record),"A record with another arity is refused");
}

void run() {
    using namespace gametype_settings;
    natives();
    check(gametype("gamedata/gamesettings/zm/gamesettings_zclassic.cfg")=="zclassic","Zombies settings files name their gametype");
    check(gametype("GameData\\GameSettings\\ZM\\GameSettings_Default.cfg")=="default","Names compare case-insensitively");
    check(gametype("gamedata/gamesettings/mp/gamesettings_tdm.cfg").empty() && gametype("gamedata/gamesettings/zm/gamesettings_.cfg").empty() &&
          gametype("gamedata/gamesettings/zm/gamesettings_a/b.cfg").empty() && gametype("ui/t6/lobby.lua").empty(),"Other assets are not settings files");

    {
        const auto values=parse(waw_zclassic);
        check(values.at("disablecontracts")=="0" && values.at("destroytime")=="0","Commands are read case-insensitively, any spacing");
        check(!values.contains("defusetime") && !values.contains("planttime") && !values.contains("kothmode"),"Commented commands are ignored");
        check(values.at("hotpotato")=="0" && values.at("voipdeadhearkiller")=="1","Semicolons separate commands and trailing comments end them");
        check(parse(t6_zclassic).at("scorelimit")=="0","CRLF files and trailing comments parse");
        check(parse("gametype_setting a 1\ngametype_setting A 2\n").at("a")=="2","The last command for a setting wins");
        check(parse("set a 1\ngametype_setting b\n").empty(),"Other commands and incomplete commands are ignored");
    }
    check(integer("1")==1u && integer("-1")==0xffffffffu && !integer("1.5") && !integer("") && !integer("x") && !integer("99999999999"),
        "Integer settings parse exactly or not at all");
    check(real("0.5")==0.5f && real("2")==2.0f && !real("1e99") && !real("a"),"Float settings parse exactly or not at all");

    Storage store;
    check(!store.capture("t6","ui/t6/lobby.lua","gametype_setting a 1"),"Only settings files are recorded");
    store.capture("t6","gamedata/gamesettings/zm/gamesettings_zclassic.cfg",t6_zclassic);
    store.capture("waw","gamedata/gamesettings/zm/gamesettings_zclassic.cfg",waw_zclassic);
    check(store.defined("disablecontracts") && store.defined("destroytime") && !store.defined("playermaxhealth"),
        "Only settings a mod's files define are candidates");
    check(store.value("t6","zclassic","disablecontracts")=="1" && !store.value("t6","zclassic","leaderbonus"),
        "A mod's own gametype file answers alone; a fallback to an unseen base-game default file does not");
    store.capture({},"gamedata/gamesettings/zm/gamesettings_default.cfg",stock_default);
    check(store.value("t6","zclassic","disablecontracts")=="1" && store.value("waw","zclassic","disablecontracts")=="0",
        "Each mod sees its own gametype file's value for a setting both reuse");
    check(store.value("t6","zclassic","destroytime")=="4" && store.value("waw","zclassic","destroytime")=="0","Every reused setting is per mod");
    check(store.value("waw","zclassic","leaderbonus")=="0" && store.value("t6","zclassic","playermaxhealth")=="100",
        "Settings missing from a mod's gametype file come from the base game's default file");
    check(!store.value("waw","zclassic","unknown"),"Settings no file defines keep the engine value");
    check(!store.value("t6","zstandard","disablecontracts"),"A gametype the mod ships no file for keeps the engine value");
    check(!store.value("other","zclassic","disablecontracts") && !store.value({},"zclassic","disablecontracts"),
        "Mods without settings files and base-game scripts keep the engine value");
    check(!store.value("t6","default","disablecontracts"),"The default file is not a gametype");

    store.capture("bo2","gamedata/gamesettings/zm/gamesettings_default.cfg","gametype_setting leaderBonus 3\n");
    check(!store.value("bo2","zclassic","leaderbonus"),"A mod with only a default file needs the base game's gametype file");
    store.capture({},"gamedata/gamesettings/zm/gamesettings_zclassic.cfg",stock_zclassic);
    check(store.stock_known("ZClassic") && store.value("bo2","zclassic","leaderbonus")=="3" && store.value("bo2","zclassic","scorelimit")=="7500",
        "The base game's gametype file still overrides a mod's default file");

    store.clear_providers();
    check(!store.value("t6","zclassic","disablecontracts") && !store.defined("disablecontracts"),"A new stack forgets mod files");
    check(store.stock_known("zclassic") && store.stock_known("default"),"The base game's files stay");
    std::cout<<"Gametype settings resolve per mod, keep base-game fallbacks and fail open.\n";
}

int main() {
    try {run();return 0;}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
