#include "hud_widget_bindings.hpp"
#include "lua_stock_tables.hpp"
#include "lua_model_registry.hpp"
#include <iostream>
#include <stdexcept>

void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void word(std::string& out,uint32_t value){out.append(reinterpret_cast<const char*>(&value),4);}
uint32_t instruction(unsigned op,unsigned a,unsigned b,unsigned c){return (op<<25)|(b<<17)|(c<<8)|a;}
uint32_t wide(unsigned op,unsigned a,unsigned bx){return (op<<25)|(bx<<8)|a;}
void function(std::string& out,const std::vector<uint32_t>& code,const std::vector<std::string>& constants,
    const std::vector<std::string>& children={}) {
    word(out,0);word(out,0);out+=char(0);word(out,8);word(out,static_cast<uint32_t>(code.size()));word(out,0);
    while(out.size()%4)out+=char(0);
    for(auto i:code)word(out,i);
    word(out,static_cast<uint32_t>(constants.size()));
    for(const auto& text:constants){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
    word(out,0);word(out,0);word(out,static_cast<uint32_t>(children.size()));
    for(const auto& child:children)out+=child;
}
// A widget whose constructor (a child function) reads CoD.RowWidget and a
// non-CoD field with a widget-like name.
std::string chunk() {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(out,0);
    function(out,{wide(6,0,0),instruction(81,0,0,1),instruction(84,0,0,0),instruction(84,0,0,0),instruction(9,0,1,0)},
        {"CoD","Header"},{});
    // Replace the main function's child count (last word) with one child.
    out.resize(out.size()-4);word(out,1);
    function(out,{wide(6,1,0),instruction(81,2,1,1),instruction(84,0,0,0),instruction(84,0,0,0),
        wide(6,3,2),instruction(0,4,3,3),instruction(84,0,0,0),instruction(84,0,0,0),
        wide(6,1,0),wide(25,1,4),instruction(0,5,1,5),instruction(84,0,0,0),instruction(84,0,0,0),instruction(9,0,1,0)},
        {"CoD","RowWidget","Engine","OtherWidget","text","Overwritten"});
    return out;
}
// A stock module's main chunk: CoD.Loading = {} and Engine.Other = {}; a
// child function's assignment is not a top-level definition.
std::string definitions_chunk() {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(out,0);
    function(out,{wide(6,0,0),instruction(52,1,0,0),instruction(15,0,1,1),wide(6,2,2),instruction(15,2,3,1),
        instruction(81,0,0,4),instruction(84,0,0,0),instruction(84,0,0,0),instruction(15,0,5,1)},
        {"CoD","Loading","Engine","Other","Header","Nested"});
    out.resize(out.size()-4);word(out,1);
    function(out,{wide(6,0,0),instruction(15,0,1,0)},{"CoD","Inner"});
    return out;
}
int main() try {
    namespace hb=hud_widget_bindings;
    check(hb::hud_menu("ui/uieditor/menus/hud/t7hud_zm_factory") && !hb::hud_menu("ui/uieditor/menus/lobby/lobby"),"HUD menu path");
    check(hb::owner("nacht","uem",true,true)==std::optional<std::string>("nacht"),"HUD provider's own copy not preferred");
    check(hb::owner("nacht","uem",false,true)==std::optional<std::string>(""),"Stock copy not used");
    check(!hb::owner("nacht","uem",false,false),"Binding without a source");
    check(!hb::owner("nacht","nacht",true,true) && !hb::owner("","uem",true,true) && !hb::owner("nacht","",true,true),
        "Binding the linked or a stock HUD");
    check(hb::menu_origin("ztweaks",std::string("uem"))==hb::MenuOrigin::foreign &&
        hb::menu_origin("ztweaks",std::string("ztweaks"))==hb::MenuOrigin::own && hb::menu_origin("ztweaks",std::nullopt)==hb::MenuOrigin::stock,
        "Menu origin wrong");
    check(hb::mark_source("\"a/b\"").find("s.marks[\"a/b\"]=k")!=std::string::npos &&
        hb::attribute_source("\"a/b\"",hb::MenuOrigin::foreign).find("local origin=\"foreign\"")!=std::string::npos,"Menu origin sources wrong");
    const auto bytes=chunk();
    const auto names=hb::class_references(bytes);
    check(names && *names==std::set<std::string>{"Header","RowWidget"},"CoD class references wrong");
    for(size_t n=0;n<bytes.size();++n)check(!hb::class_references(std::string_view(bytes).substr(0,n)),"Truncated chunk accepted");
    check(!hb::class_references(bytes+"x"),"Trailing bytes accepted");
    // CoD[key] with the key loaded as a constant (AAE's CoD.AAEPowerUps.new).
    {
        std::string keyed("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(keyed,0);
        function(keyed,{wide(6,0,0),wide(25,1,1),instruction(10,2,0,1),wide(25,3,2),instruction(10,4,3,3),
            instruction(10,5,0,0x100|3)},{"CoD","PowerUps","Other","Direct"});
        check(hb::class_references(keyed)==std::optional<std::set<std::string>>(std::set<std::string>{"PowerUps","Direct"}),
            "CoD[key] references wrong");
    }
    // Old-style vararg functions (`arg`) carry flags 1|2|4 (AAE's hud.lua).
    auto vararg=bytes;vararg[14+4+8]=7;
    check(hb::class_references(vararg)==names,"Vararg flags refused");
    vararg[14+4+8]=8;
    check(!hb::class_references(vararg),"Unknown vararg flag accepted");
    const auto index=hb::class_index({"ui/uieditor/widgets/scoreboard/rowwidget","ui/uieditor/widgets/a/header",
        "ui/uieditor/widgets/b/header","ui/uieditor/menus/hud/otherwidget","ui/t6/rowwidget2"});
    check(hb::class_module("RowWidget",index)==std::optional<std::string>("ui/uieditor/widgets/scoreboard/rowwidget"),"Class module not found");
    check(!hb::class_module("Header",index),"Ambiguous class module matched");
    check(!hb::class_module("OtherWidget",index),"Non-widget module matched");
    const auto defined=definitions_chunk();
    check(hb::class_definitions(defined)==std::optional<std::set<std::string>>(std::set<std::string>{"Loading"}),"CoD definitions wrong");
    for(size_t n=0;n<defined.size();++n)check(!hb::class_definitions(std::string_view(defined).substr(0,n)),"Truncated definitions accepted");
    // The same main chunk assigns CoD.Header.Nested: a field of an existing
    // class table, not a definition. Engine.Other and the child's write are not.
    check(hb::class_field_writes(defined)==std::optional<std::set<std::string>>(std::set<std::string>{"Header"}),"CoD field writes wrong");
    for(size_t n=0;n<defined.size();++n)check(!hb::class_field_writes(std::string_view(defined).substr(0,n)),"Truncated field writes accepted");
    {
        // CoD.PowerUps read through a constant key, a field write in SETFIELD's
        // other form (82), then the register reused for a non-CoD value.
        std::string keyed("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(keyed,0);
        function(keyed,{wide(6,0,0),instruction(10,1,0,0x100|1),instruction(82,1,2,0x100|2),
            wide(6,1,3),instruction(15,1,2,0)},{"CoD","PowerUps","Names","Engine"});
        check(hb::class_field_writes(keyed)==std::optional<std::set<std::string>>(std::set<std::string>{"PowerUps"}),
            "CoD[key] field writes wrong");
    }
    namespace st=lua_stock_tables;
    const std::set<std::string> stock{"Loading"},reads{"Loading","Zombie","Header"},nil{"Loading","Zombie"};
    check(st::wanted("t6","aae",stock,reads,nil)==std::optional<std::vector<std::string>>(std::vector<std::string>{"Loading"}),
        "Stock table not wanted");
    check(!st::wanted("aae","aae",stock,reads,nil) && !st::wanted("","aae",stock,reads,nil),"Same or stock consumer filled");
    check(!st::wanted("t6","aae",stock,reads,{"Zombie"}),"Public entry replaced");
    check(!st::wanted("t6","aae",{},reads,nil),"Entry the source module does not define filled");
    namespace mr=lua_model_registry;
    {
        const std::vector<mr::Copy> selected{{"uem","a"},{"t6","b"},{"aae","c"},{"other","b"}};
        const auto copies=mr::replays(selected,mr::Copy{"","s"},"b");
        check(copies.size()==3 && copies[0].provider=="uem" && copies[1].provider=="aae" && copies[2].provider.empty(),
            "Model registry replays wrong");
        check(mr::replays(selected,mr::Copy{"","a"},"a").size()==2,"Stock copy equal to a provider's replayed twice");
        check(mr::replays({{"t6","b"}},{},"b").empty(),"Linked copy replayed");
    }
    std::cout<<"HUD widget bindings passed ownership, class references, definitions, stock tables, truncation and class modules.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
