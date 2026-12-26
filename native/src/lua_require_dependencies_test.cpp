#include "lua_require_dependencies.hpp"
#include "lua_module_exports.hpp"
#include "lua_patch_wrappers.hpp"
#include "lua_stock_widget_fields.hpp"
#include <fstream>
#include <iostream>
#include <filesystem>

void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void word(std::string& out,uint32_t value){out.append(reinterpret_cast<const char*>(&value),4);}
uint32_t instruction(unsigned op,unsigned a,unsigned b,unsigned c){return (op<<25)|(b<<17)|(c<<8)|a;}
std::string fixture(const std::vector<std::string>& imports,bool conditional=false,bool tail=false) {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);
    word(out,0);word(out,0);word(out,0);out+=char(2);word(out,3);
    word(out,static_cast<uint32_t>(imports.size()*3+1+(conditional?1:0)+(tail?1:0)));word(out,0);
    while(out.size()%4)out+=char(0);
    if(conditional)word(out,instruction(28,0,128,0));
    for(size_t n=0;n<imports.size();++n) {
        word(out,instruction(6,0,0,0));word(out,instruction(25,1,0,static_cast<unsigned>(n+1)));word(out,instruction(2,0,2,1));
    }
    if(tail)word(out,instruction(7,1,0,0));
    word(out,instruction(9,0,1,0));
    word(out,static_cast<uint32_t>(imports.size()+1));
    for(const auto& text:[&]{auto all=imports;all.insert(all.begin(),"require");return all;}()) {
        out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);
    }
    word(out,1);word(out,0);word(out,0);return out;
}
std::string widget(std::string name,bool cached=false,const std::vector<uint32_t>& extra={},const std::vector<std::string>& imports={}) {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(out,0);
    std::vector<std::string> constants={"CoD","InheritFrom","LUI","UIElement",name,"new","Engine","DataSources","ListHelper_SetupDataSource","ExtraData","require"};
    std::vector<uint32_t> code;
    for(const auto& dependency:imports) {
        constants.push_back(dependency);
        code.push_back(instruction(6,0,0,10));code.push_back(instruction(25,1,0,static_cast<unsigned>(constants.size()-1)));code.push_back(instruction(2,0,2,1));
    }
    const std::vector<uint32_t> begin={instruction(6,0,0,0),instruction(6,1,0,1),instruction(6,2,0,2),instruction(cached?81:0,2,2,3)};
    code.insert(code.end(),begin.begin(),begin.end());
    code.push_back(instruction(84,0,0,0));code.push_back(instruction(84,0,0,0));
    const std::vector<uint32_t> tail={instruction(2,1,2,2),instruction(15,0,4,1),instruction(74,2,0,0),instruction(15,1,5,2)};
    code.insert(code.end(),tail.begin(),tail.end());code.insert(code.end(),extra.begin(),extra.end());code.push_back(instruction(9,0,1,0));
    word(out,0);word(out,0);out+=char(2);word(out,8);word(out,static_cast<uint32_t>(code.size()));word(out,0);
    while(out.size()%4)out+=char(0);for(auto i:code)word(out,i);
    word(out,static_cast<uint32_t>(constants.size()));
    for(const auto& text:constants){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
    word(out,1);word(out,0);word(out,1);
    word(out,0);word(out,0);out+=char(0);word(out,2);word(out,1);word(out,0);
    while(out.size()%4)out+=char(0);word(out,instruction(9,0,1,0));word(out,0);word(out,1);word(out,0);word(out,0);
    return out;
}
// A utility module: EnableGlobals() then `function Name() end` for each name.
std::string globals(const std::vector<std::string>& names,const std::vector<uint32_t>& extra={}) {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(out,0);
    std::vector<std::string> constants={"EnableGlobals"};
    std::vector<uint32_t> code={instruction(6,0,0,0),instruction(77,0,1,1)};
    for(size_t n=0;n<names.size();++n) {
        constants.push_back(names[n]);
        code.push_back(instruction(74,0,0,static_cast<unsigned>(n)));code.push_back(instruction(27,0,0,static_cast<unsigned>(n+1)));
    }
    code.insert(code.end(),extra.begin(),extra.end());code.push_back(instruction(9,0,1,0));
    word(out,0);word(out,0);out+=char(2);word(out,2);word(out,static_cast<uint32_t>(code.size()));word(out,0);
    while(out.size()%4)out+=char(0);for(auto i:code)word(out,i);
    word(out,static_cast<uint32_t>(constants.size()));
    for(const auto& text:constants){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
    word(out,1);word(out,0);word(out,static_cast<uint32_t>(names.size()));
    for(size_t n=0;n<names.size();++n) {
        word(out,0);word(out,0);out+=char(0);word(out,2);word(out,1);word(out,0);
        while(out.size()%4)out+=char(0);word(out,instruction(9,0,1,0));word(out,0);word(out,1);word(out,0);word(out,0);
    }
    return out;
}
void global_export_tests() {
    namespace ex=lua_module_exports;
    // Reaper's subscription helpers win over T6MOD's, which also define the
    // helper T6MOD's HUD widgets call.
    const auto reaper=globals({"SubscribeToVisibilityBit","SubscribeToModelAndUpdateState"});
    const auto t6=globals({"SubscribeToVisibilityBit","SubscribeToModelAndUpdateState","SubscribeToVisibilityBitAndUpdateElementState"});
    const auto t6_definition=ex::inspect(t6);
    check(t6_definition && t6_definition->exports==std::set<ex::Key>{{"_G","SubscribeToVisibilityBit"},{"_G","SubscribeToModelAndUpdateState"},
        {"_G","SubscribeToVisibilityBitAndUpdateElementState"}},"Global function definitions lost");
    check(!ex::inspect(globals({"A","A"})),"Duplicate global definition accepted");
    check(!ex::inspect(globals({"A"},{instruction(6,0,0,0),instruction(27,0,0,1)})),"Non-closure global accepted");
    check(!ex::inspect(globals({"A"},{instruction(6,1,0,0),instruction(77,1,2,1)})),"EnableGlobals with arguments accepted");
    const std::string path="ui/subscriptionutils";
    ex::Storage storage;
    storage.capture("reaper",path+".lua",reaper,false);storage.capture("t6mod",path+".lua",t6,false);
    storage.capture({},path+".lua",reaper,true);
    auto plan=storage.plan(path,{"reaper","t6mod"});
    check(plan.size()==1 && plan[0].source.provider=="t6mod" &&
        plan[0].missing==std::set<ex::Key>{{"_G","SubscribeToVisibilityBitAndUpdateElementState"}},"Displaced global helper not planned");
    check(!storage.safe_prerequisites(path,{"ui/other"},{"reaper","t6mod"}),"Utility module admitted as a replayable prerequisite");
    storage.capture({},path+".lua",t6,true);
    check(storage.plan(path,{"t6mod","reaper"}).empty(),"Winner defining every helper still restored");
    // Outside widgets, a module that also publishes CoD fields is not restored.
    storage.clear();
    const auto mixed=widget("Mixed");
    storage.capture("a","ui/t7/utility/mixed.lua",mixed,false);storage.capture("b","ui/t7/utility/mixed.lua",widget("Other"),false);
    storage.capture({},"ui/t7/utility/mixed.lua",mixed,true);
    check(storage.plan("ui/t7/utility/mixed",{"a","b"}).empty(),"Non-widget class module restored");
}
void export_tests() {
    global_export_tests();
    namespace ex=lua_module_exports;
    check(ex::marker(std::string(64,'a'),std::string(239,'b')).size()<96,"UI export marker exceeds native lookup bound");
    check(ex::marker("digest","one")!=ex::marker("digest","two") && ex::marker("one","path")!=ex::marker("two","path"),"UI export marker aliases a different source");
    const auto alpha=widget("Alpha"),beta=widget("Beta",true),duplicate=widget("Alpha",true);
    const auto alias=widget("AliasClass",false,{instruction(82,0,9,2)});
    check(ex::inspect(alias)->exports==std::set<ex::Key>{{"CoD","AliasClass"},{"CoD","ExtraData"}},"Deferred constructor alias lost");
    check(!ex::inspect(widget("AliasClass",false,{instruction(6,0,0,7),instruction(82,0,9,2)})),"Function published as a data source");
    check(ex::inspect(alpha)->exports==std::set<ex::Key>{{"CoD","Alpha"}},"Declarative class lost");
    check(ex::inspect(beta)->exports==std::set<ex::Key>{{"CoD","Beta"}},"Cached field rejected");
    check(!ex::inspect(widget("X",false,{instruction(6,3,0,6)})),"Engine access replayed");
    check(!ex::inspect(widget("X",false,{instruction(28,0,128,0)})),"Conditional initializer replayed");
    check(!ex::inspect(widget("X",false,{instruction(0,3,0,6),instruction(15,3,5,2)})),"Borrowed class modified");
    check(!ex::inspect(widget("X",false,{instruction(2,2,1,1)})),"Deferred constructor called eagerly");
    check(!ex::inspect(widget("X",false,{instruction(74,2,0,1)})),"Invalid child reference accepted");
    check(!ex::inspect(widget("X",false,{instruction(84,1,0,0)})),"Unexpected closure capture accepted");
    check(!ex::inspect(widget("X",false,{instruction(7,8,0,0)})),"Invalid register accepted");
    const std::vector<uint32_t> data_code={instruction(6,0,0,7),instruction(6,1,0,8),instruction(25,2,0,9),
        instruction(74,3,0,0),instruction(13,4,1,0),instruction(2,1,4,2),instruction(15,0,9,1)};
    const auto data=ex::inspect(widget("X",false,data_code));
    check(data && data->exports==std::set<ex::Key>{{"CoD","X"},{"DataSources","ExtraData"}},"Deferred data source lost");
    auto invalid_factory=data_code;invalid_factory[3]=instruction(25,3,0,9);
    check(!ex::inspect(widget("X",false,invalid_factory)),"Arbitrary data source callback accepted");
    for(size_t n=0;n<alpha.size();++n)check(!ex::inspect(std::string_view(alpha).substr(0,n)),"Truncated module accepted");
    auto bad=beta;bad[44+4*4]=1;check(!ex::inspect(bad),"Nonzero field cache accepted");
    check(!ex::inspect(alpha+"trailing"),"Unparsed trailing bytes accepted");
    ex::Storage storage;const std::string path="ui/uieditor/widgets/test/library";
    storage.capture("alpha",path+".lua",alpha,false);storage.capture("beta",path+".lua",beta,false);
    storage.capture("gamma",path+".lua",duplicate,false);storage.capture({},path+".lua",alpha,true);
    const auto plan=storage.plan(path,{"alpha","beta","gamma"});
    check(plan.size()==1 && plan[0].source.provider=="beta" && plan[0].missing==std::set<ex::Key>{{"CoD","Beta"}},"Winner or selected export priority lost");
    check(storage.plan(path,{"alpha","gamma"}).empty(),"Unselected class restored");
    storage.capture({},path+".lua",beta,true);
    const auto reverse=storage.plan(path,{"beta","gamma","alpha"});
    check(reverse.size()==1 && reverse[0].source.provider=="gamma","Equivalent export did not follow load order");
    storage.capture("gamma",path+".lua","unsupported",false);
    check(storage.plan(path,{"beta","gamma"}).empty(),"Stale unsupported provider restored");
    // Unknown active winners never restore stale exports, whereas a selected
    // non-declarative winner (e.g. Dutchman's startmenu_gameoptions_zm above
    // AAE's declarative module) still gap-fills displaced declarative exports.
    storage.capture({},path+".lua",widget("Unknown"),true);
    check(storage.plan(path,{"alpha","beta"}).empty(),"Unknown winner restored stale exports");
    storage.capture("nondecl",path+".lua","non-declarative winner bytecode",false);
    storage.capture({},path+".lua","non-declarative winner bytecode",true);
    const auto nondecl_plan=storage.plan(path,{"nondecl","alpha","beta"});
    check(nondecl_plan.size()==2 && nondecl_plan[0].source.provider=="alpha" &&
        nondecl_plan[0].missing==std::set<ex::Key>{{"CoD","Alpha"}} &&
        nondecl_plan[1].source.provider=="beta" &&
        nondecl_plan[1].missing==std::set<ex::Key>{{"CoD","Beta"}},
        "Selected non-declarative winner did not gap-fill displaced declarative exports");
    // Pure global-function helpers under ui_mp/ also qualify.
    {
        ex::Storage mp_storage;
        const std::string mp_path="ui_mp/t6/hud/helperutils";
        const auto h1=globals({"HelperOne"}),h2=globals({"HelperOne","HelperTwo"});
        mp_storage.capture("p1",mp_path+".lua",h1,false);
        mp_storage.capture("p2",mp_path+".lua",h2,false);
        mp_storage.capture({},mp_path+".lua",h1,true);
        const auto mp_plan=mp_storage.plan(mp_path,{"p1","p2"});
        check(mp_plan.size()==1 && mp_plan[0].source.provider=="p2" &&
            mp_plan[0].missing==std::set<ex::Key>{{"_G","HelperTwo"}},"ui_mp global helper not planned");
    }
    storage.clear();check(storage.plan(path,{"alpha","beta"}).empty(),"Old exports survived clear");

    const std::string dependency="ui/uieditor/widgets/test/dependency",leaf="ui/uieditor/widgets/test/leaf";
    const auto donor=widget("Alpha",false,{}, {dependency});
    storage.capture("alpha",path+".lua",alpha,false);storage.capture("beta",path+".lua",donor,false);
    storage.capture({},path+".lua",alpha,true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Unknown active prerequisite replayed");
    storage.capture({},dependency+".lua",alias,true);
    check(storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Declarative displaced prerequisite lost");
    check(!storage.safe_prerequisites(path,{dependency},{"alpha"}),"Unselected prerequisite replayed");
    check(!storage.safe_prerequisites(path,{leaf},{"alpha","beta"}),"Undeclared prerequisite replayed");
    storage.capture({},dependency+".lua",widget("Dependency",false,{}, {leaf}),true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Unknown transitive prerequisite replayed");
    storage.capture({},leaf+".lua",widget("Leaf",false,{instruction(6,3,0,6)}),true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Native bootstrap prerequisite replayed");
    storage.capture({},leaf+".lua",widget("Leaf"),true);
    check(storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Verified transitive prerequisites lost");
    storage.capture({},leaf+".lua",widget("Leaf",false,{}, {path}),true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"New prerequisite cycle replayed");
    storage.capture({},leaf+".lua",widget("Leaf"),true);
    storage.capture({},path+".lua",widget("Changed"),true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Unknown winner restored old prerequisites");
    storage.capture({},path+".lua",alpha,true);
    storage.capture({},dependency+".lua","changed unsupported source",true);
    check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Stale prerequisite validation survived source change");
    storage.clear();check(!storage.safe_prerequisites(path,{dependency},{"alpha","beta"}),"Prerequisites survived VM retirement");
}
void wrapper_tests() {
    namespace pw=lua_patch_wrappers;
    // Two mods patch the same public module over one untouched original.
    const auto ultimis=fixture({"ui.uieditor.modifyfunctionsog"});
    const auto t6=fixture({"lua.Shared.LobbyData","ui.uieditor.modifyFunctionsOg","ui.uieditor.modifyFunctions_helper"});
    pw::Storage storage;
    storage.capture("ultimis","ui/uieditor/modifyfunctions.lua",ultimis);
    storage.capture("t6","ui/uieditor/modifyfunctions.lua",t6);
    storage.capture("","ui/uieditor/modifyfunctions.lua",ultimis,true);
    auto plan=storage.plan("ui/uieditor/modifyfunctions",{"tf","ultimis","t6"});
    check(plan && plan->steps.size()==1 && plan->steps[0].provider=="t6" && *plan->steps[0].bytes==t6,
        "Displaced sibling wrapper was not replayed before the winner");
    storage.capture("","ui/uieditor/modifyfunctions.lua",t6,true);
    plan=storage.plan("ui/uieditor/modifyfunctions",{"t6","ultimis"});
    check(plan && plan->steps.size()==1 && plan->steps[0].provider=="ultimis","Reverse order lost the other wrapper");
    const auto third=fixture({"ui.uieditor.modifyfunctionsog","ui.extra"});
    storage.capture("third","ui/uieditor/modifyfunctions.lua",third);
    plan=storage.plan("ui/uieditor/modifyfunctions",{"t6","third","ultimis"});
    check(plan && plan->steps.size()==2 && plan->steps[0].provider=="ultimis" && plan->steps[1].provider=="third",
        "Displaced wrappers must run lowest priority first");
    check(!storage.plan("ui/uieditor/modifyfunctions",{"t6"}),"A single provider needs no replay");
    // Displaced non-wrapper versions are skipped rather than aborting other
    // mods' valid wrappers; a winning non-wrapper still replays displaced valid
    // wrappers before its own body runs.
    const auto non_wrapper=fixture({"ui.uieditor.something"});
    storage.capture("other","ui/uieditor/modifyfunctions.lua",non_wrapper);
    plan=storage.plan("ui/uieditor/modifyfunctions",{"t6","other","ultimis"});
    check(plan && plan->steps.size()==1 && plan->steps[0].provider=="ultimis",
        "Displaced non-wrapper aborted valid wrapper replay or was itself replayed");
    storage.capture("","ui/uieditor/modifyfunctions.lua",non_wrapper,true);
    plan=storage.plan("ui/uieditor/modifyfunctions",{"other","t6","ultimis"});
    check(plan && plan->steps.size()==2 && plan->steps[0].provider=="ultimis" && plan->steps[1].provider=="t6",
        "Winning non-wrapper did not replay displaced valid wrappers lowest-first");
    storage.capture("","ui/uieditor/modifyfunctions.lua",t6,true);
    check(storage.plan("ui/uieditor/modifyfunctions",{"t6","ultimis"}).has_value(),"Unselected provider affected the plan");
    // ui_mp/ patch wrappers (e.g. ui_mp/t6/zombie/basezombie) are captured and planned.
    {
        pw::Storage mp;
        const auto char_mod=fixture({"ui_mp.t6.zombie.basezombieog"});
        const auto aae_bz=fixture({"ui_mp.t6.zombie.basezombieog","ui.uieditor.widgets.hud.aaecursorhint"});
        const auto repl_bz=fixture({"ui.uieditor.widgets.other"});
        mp.capture("char","ui_mp/t6/zombie/basezombie.lua",char_mod);
        mp.capture("aae","ui_mp/t6/zombie/basezombie.lua",aae_bz);
        mp.capture("repl","ui_mp/t6/zombie/basezombie.lua",repl_bz);
        mp.capture("","ui_mp/t6/zombie/basezombie.lua",char_mod,true);
        const auto mp_plan=mp.plan("ui_mp/t6/zombie/basezombie",{"char","repl","aae"});
        check(mp_plan && mp_plan->steps.size()==1 && mp_plan->steps[0].provider=="aae",
            "ui_mp/t6/zombie/basezombie wrapper was not replayed");
        mp.capture("","ui_mp/t6/zombie/basezombie.lua",repl_bz,true);
        const auto repl_plan=mp.plan("ui_mp/t6/zombie/basezombie",{"repl","char","aae"});
        check(repl_plan && repl_plan->steps.size()==2 && repl_plan->steps[0].provider=="aae" && repl_plan->steps[1].provider=="char",
            "Non-wrapper basezombie winner did not replay displaced wrappers");
    }
    // Girls' Frontline names its untouched originals "<module>_og"; T6MOD's
    // conditions wrapper still has to run under it (IsGameModeVar).
    {
        pw::Storage mixed;
        const auto gfl=fixture({"ui.uieditor.conditions_og"});
        const auto t6mod=fixture({"ui.uieditor.conditionsOg"});
        mixed.capture("gfl","ui/uieditor/conditions.lua",gfl);
        mixed.capture("t6","ui/uieditor/conditions.lua",t6mod);
        mixed.capture("","ui/uieditor/conditions.lua",gfl,true);
        const auto mixed_plan=mixed.plan("ui/uieditor/conditions",{"gfl","t6"});
        check(mixed_plan && mixed_plan->steps.size()==1 && mixed_plan->steps[0].provider=="t6",
            "A wrapper over \"<module>_og\" did not replay the displaced \"<module>og\" wrapper");
        mixed.capture("other","ui/uieditor/conditions.lua",fixture({"ui.uieditor.conditions_ogx"}));
        check(!mixed.plan("ui/uieditor/conditions",{"gfl","other"}),"An unshipped sibling was taken for the original");
        const auto skip_invalid=mixed.plan("ui/uieditor/conditions",{"gfl","other","t6"});
        check(skip_invalid && skip_invalid->steps.size()==1 && skip_invalid->steps[0].provider=="t6",
            "An unshipped sibling aborted unrelated valid wrappers");
        // The Definitive BO1/BO2 Character Mods load "modifyfunctionsund".
        const auto chars=fixture({"ui.uieditor.modifyfunctionsund"});
        const auto gfl_mf=fixture({"ui.uieditor.modifyfunctions_og"});
        mixed.capture("bo1","ui/uieditor/modifyfunctions.lua",chars);
        mixed.capture("gfl","ui/uieditor/modifyfunctions.lua",gfl_mf);
        mixed.capture("","ui/uieditor/modifyfunctions.lua",gfl_mf,true);
        check(!mixed.plan("ui/uieditor/modifyfunctions",{"gfl","bo1"}),"An unshipped sibling counted as a displaced wrapper");
        mixed.capture("bo1","ui/uieditor/modifyfunctionsund.lua",fixture({"ui.uieditor.other"}));
        mixed.capture("","ui/uieditor/modifyfunctions.lua",chars,true);
        const auto und_plan=mixed.plan("ui/uieditor/modifyfunctions",{"bo1","gfl"});
        check(und_plan && und_plan->steps.size()==1 && und_plan->steps[0].provider=="gfl",
            "A wrapper over a shipped \"<module>und\" sibling was not recognized");
        mixed.capture("long","ui/uieditor/modifyfunctions.lua",fixture({"ui.uieditor.modifyfunctionsextension"}));
        mixed.capture("long","ui/uieditor/modifyfunctionsextension.lua",fixture({"ui.uieditor.other"}));
        check(!mixed.plan("ui/uieditor/modifyfunctions",{"bo1","long"}),"A long-suffixed module was taken for a displaced wrapper");
    }
    // Unknown winners, non-wrappers and conditional prefixes are never replayed.
    storage.capture("","ui/uieditor/modifyfunctions.lua",fixture({"ui.uieditor.modifyfunctionsog","x"}),true);
    check(!storage.plan("ui/uieditor/modifyfunctions",{"t6","ultimis"}),"Unknown winner borrowed displaced wrappers");
    pw::Storage plain;
    plain.capture("a","ui/test/menu.lua",fixture({"ui.test.dependency"}));
    plain.capture("b","ui/test/menu.lua",fixture({"ui.test.other"}));
    plain.capture("","ui/test/menu.lua",fixture({"ui.test.dependency"}),true);
    check(!plain.plan("ui/test/menu",{"a","b"}),"Ordinary replacement module body was replayed");
    pw::Storage conditional;
    conditional.capture("a","ui/x/mod.lua",fixture({"ui.x.modog"}));
    conditional.capture("b","ui/x/mod.lua",fixture({"ui.x.modog"},true));
    conditional.capture("","ui/x/mod.lua",fixture({"ui.x.modog"}),true);
    check(!conditional.plan("ui/x/mod",{"a","b"}),"Conditional wrapper prefix was trusted");
    conditional.clear();check(!conditional.plan("ui/x/mod",{"a","b"}),"Cleared wrapper generation retained sources");
}
// A list root as the compiler emits it (codutilityrequire): literal requires,
// `if <global>.<field> then <requires> end` blocks as GETGLOBAL, cached
// GETFIELD (two cache words), TEST c=0 and a forward JMP, then RETURN. Steps
// with the same nonempty guard form one block.
struct Chunk {std::vector<uint32_t> code;std::vector<std::string> constants{"require"};};
Chunk listing(const std::vector<lua_require_dependencies::Import>& steps) {
    Chunk out;
    const auto k=[&](const std::string& text) {
        const auto it=std::find(out.constants.begin(),out.constants.end(),text);
        if(it!=out.constants.end())return static_cast<unsigned>(it-out.constants.begin());
        out.constants.push_back(text);return static_cast<unsigned>(out.constants.size()-1);
    };
    const auto require=[&](const std::string& name) {
        out.code.push_back(instruction(6,0,0,0));out.code.push_back(instruction(25,1,0,k(name)));out.code.push_back(instruction(2,0,2,1));
    };
    for(size_t n=0;n<steps.size();) {
        if(steps[n].guard.empty()){require(steps[n++].name);continue;}
        size_t end=n;while(end<steps.size() && steps[end].guard==steps[n].guard)++end;
        std::vector<std::string> parts;size_t begin=0;
        for(size_t dot;(dot=steps[n].guard.find('.',begin))!=std::string::npos;begin=dot+1)parts.push_back(steps[n].guard.substr(begin,dot-begin));
        parts.push_back(steps[n].guard.substr(begin));
        out.code.push_back(instruction(6,0,0,k(parts[0])));
        for(size_t p=1;p<parts.size();++p) {
            out.code.push_back(instruction(81,0,0,k(parts[p])));out.code.push_back(instruction(84,0,0,0));out.code.push_back(instruction(84,0,0,0));
        }
        const auto bx=static_cast<unsigned>(65535+3*(end-n));
        out.code.push_back(instruction(79,0,0,0));out.code.push_back(instruction(28,0,bx>>9,bx&511));
        for(;n<end;++n)require(steps[n].name);
    }
    out.code.push_back(instruction(9,0,1,0));
    return out;
}
std::string serialize(const Chunk& chunk) {
    std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);
    word(out,0);word(out,0);word(out,0);out+=char(2);word(out,3);
    word(out,static_cast<uint32_t>(chunk.code.size()));word(out,0);
    while(out.size()%4)out+=char(0);
    for(auto i:chunk.code)word(out,i);
    word(out,static_cast<uint32_t>(chunk.constants.size()));
    for(const auto& text:chunk.constants){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
    word(out,1);word(out,0);word(out,0);return out;
}
void guarded_list_tests() {
    namespace dep=lua_require_dependencies;
    using I=dep::Import;
    // The shapes ZShare and TF's Zombie Options ship for codutilityrequire:
    // the stock list and its `if CoD.isPC then` block, plus each mod's own require.
    const std::vector<I> stock={{"ui.T7.Utility.OverlayUtility",""},{"ui.T7.Utility.LobbyUtility",""}};
    auto zshare=stock,tf=stock,third=stock;
    zshare.insert(zshare.end(),{{"ui.T7.Utility.PCUtility","CoD.isPC"},{"ui.T7.Utility.ModsUtility","CoD.isPC"},{"ui.zshare.zsharesettings",""}});
    tf.insert(tf.end(),{{"ui.T7.Utility.PCUtility","CoD.isPC"},{"ui.T7.Utility.TFPCUtility","CoD.isPC"},{"ui.T7.Utility.ModsUtility","CoD.isPC"}});
    third.insert(third.end(),{{"ui.T7.Utility.PCUtility","CoD.isPC"},{"ui.third.menu",""},{"ui.T7.Utility.PCUtility",""}});
    const auto zs_bytes=serialize(listing(zshare)),tf_bytes=serialize(listing(tf)),third_bytes=serialize(listing(third));
    const auto scanned=dep::scan(zs_bytes);
    check(scanned && scanned->list,"Guarded require-list root not recognized");
    check(scanned->sequence==std::vector<I>({{"ui/t7/utility/overlayutility",""},{"ui/t7/utility/lobbyutility",""},
        {"ui/t7/utility/pcutility","CoD.isPC"},{"ui/t7/utility/modsutility","CoD.isPC"},{"ui/zshare/zsharesettings",""}}),"Guarded list sequence or guard lost");
    check(dep::prefix(zs_bytes)==std::vector<std::string>({"ui/t7/utility/overlayutility","ui/t7/utility/lobbyutility"}),"Straight-line prefix changed by guarded list");
    check(dep::scan(serialize(listing({{"ui.a","CoD.x.y.z"}})))->list,"Nested field guard rejected");
    check(dep::scan(serialize(listing({{"ui.a","CoD.isPC"},{"ui.b","CoD.isMP"}})))->list,"Consecutive guarded blocks rejected");
    // Refused shapes: anything that is not a plain field test over whole requires.
    const auto refused=[&](auto edit,const char* message) {
        auto chunk=listing(tf);edit(chunk);
        const auto result=dep::scan(serialize(chunk));
        check(result && !result->list && result->sequence.empty(),message);
    };
    const auto at=[](Chunk& chunk,unsigned op)->uint32_t& {
        return *std::find_if(chunk.code.begin(),chunk.code.end(),[&](uint32_t i){return (i>>25)==op;});
    };
    refused([&](Chunk& c){at(c,79)=instruction(79,0,0,1);},"Negated guard trusted");
    refused([&](Chunk& c){auto& j=at(c,28);j+=1<<8;},"Jump into a require call trusted");
    refused([&](Chunk& c){auto& j=at(c,28);j+=30<<8;},"Jump past the return trusted");
    refused([&](Chunk& c){at(c,84)=instruction(7,0,0,0);},"Uncached field test trusted");
    refused([&](Chunk& c){auto& g=at(c,81);g=instruction(81,1,0,(g>>8)&511);},"Field test on another register trusted");
    refused([&](Chunk& c){c.constants.push_back("is PC");at(c,81)=instruction(81,0,0,static_cast<unsigned>(c.constants.size()-1));},"Non-identifier guard trusted");
    refused([&](Chunk& c){c.code.insert(c.code.end()-1,instruction(7,1,0,0));},"Module body after a guarded block trusted");
    refused([&](Chunk& c){auto g=std::find_if(c.code.begin(),c.code.end(),[](uint32_t i){return (i>>25)==28;});c.code.insert(g+1,instruction(7,1,0,0));},
        "Statement inside a guarded block trusted");
    // A displaced guarded list loads its own requires after the winner,
    // guards kept, skipping those the winner already makes.
    dep::Storage storage;const std::string path="ui/t7/utility/codutilityrequire";
    storage.capture("zs",path+".lua",zs_bytes);storage.capture("tf",path+".lua",tf_bytes);
    storage.capture({},path+".lua",zs_bytes,true);
    auto plan=storage.plan(path,{"zs","tf"});
    check(plan && plan->lists && plan->imports.empty() && plan->after==std::vector<I>({{"ui/t7/utility/tfpcutility","CoD.isPC"}}),
        "Displaced guarded import lost when ZShare wins");
    storage.capture({},path+".lua",tf_bytes,true);
    const auto reverse=storage.plan(path,{"tf","zs"});
    check(reverse && reverse->after==std::vector<I>({{"ui/zshare/zsharesettings",""}}) && reverse->digest!=plan->digest,
        "Displaced unconditional import after a guarded block lost when TF wins");
    storage.capture("third",path+".lua",third_bytes);
    plan=storage.plan(path,{"tf","zs","third"});
    check(plan && plan->after==std::vector<I>({{"ui/third/menu",""},{"ui/t7/utility/pcutility",""},{"ui/zshare/zsharesettings",""}}),
        "Lowest-priority list, guard differences or duplicates mishandled");
    check(!storage.plan(path,{"tf"}),"Unselected guarded list restored");
    // A winner or displaced version with a body keeps the prerequisite path.
    storage.capture("third",path+".lua",fixture({"ui.T7.Utility.OverlayUtility","ui.third.menu"},false,true));
    plan=storage.plan(path,{"tf","zs","third"});
    check(plan && !plan->lists && plan->after.empty() && plan->imports==std::vector<std::string>({"ui/third/menu"}),
        "Mixed list and body module used list restoration");
    auto both=zshare;both.push_back({"ui.T7.Utility.TFPCUtility","CoD.isPC"});
    storage.capture("tf",path+".lua",serialize(listing(both)));storage.capture({},path+".lua",serialize(listing(both)),true);
    check(!storage.plan(path,{"tf","zs"}),"Winner that already makes every import restored them");
    // Restoring an import must not create a loader cycle back to the root.
    storage.capture("zs",path+".lua",serialize(listing({{"ui.zshare.other",""}})));
    storage.capture("zs","ui/zshare/other.lua",serialize(listing({{"ui.T7.Utility.CoDUtilityRequire",""}})));
    check(!storage.plan(path,{"tf","zs"}),"Displaced list import that requires the root restored");
    storage.clear();check(!storage.plan(path,{"tf","zs"}),"Cleared generation retained guarded lists");
}
int main(int argc,char** argv) {
    try {
        namespace dep=lua_require_dependencies;
        if(argc>2 && std::string_view(argv[1])=="--widget-fields") {
            for(int n=2;n<argc;++n){std::ifstream input(argv[n],std::ios::binary);std::string data((std::istreambuf_iterator<char>(input)),{});
                auto fields=lua_stock_widget_fields::inspect_widget_fields(data);check(!fields.empty(),"Captured stock widget module had no constructors");
                std::cout<<std::filesystem::path(argv[n]).filename().string()<<"\n";
                for(const auto& [target,names]:fields){std::cout<<"  "<<target<<":";for(const auto& f:names)std::cout<<" "<<f;std::cout<<"\n";}
            }return 0;
        }
        if(argc>2 && std::string_view(argv[1])=="--exports") {
            for(int n=2;n<argc;++n){std::ifstream input(argv[n],std::ios::binary);std::string data((std::istreambuf_iterator<char>(input)),{});
                auto definition=lua_module_exports::inspect(data);check(definition.has_value(),"Captured declarative module not recognized");
                std::cout<<std::filesystem::path(argv[n]).filename().string()<<"\n";
                for(const auto& [root,key]:definition->exports)std::cout<<"  "<<root<<"."<<key<<"\n";
            }return 0;
        }
        if(argc==3 && (std::string_view(argv[1])=="--inventory" || std::string_view(argv[1])=="--safe-inventory")) {
            dep::Storage storage;std::set<std::string> names;std::vector<std::string> order;
            lua_module_exports::Storage exports;
            const bool safe=std::string_view(argv[1])=="--safe-inventory";
            std::ifstream list(argv[2]);std::string line;
            while(std::getline(list,line)) {
                std::vector<std::string> fields;size_t begin{};
                for(size_t end;(end=line.find('\t',begin))!=std::string::npos;begin=end+1)fields.push_back(line.substr(begin,end-begin));
                fields.push_back(line.substr(begin));check(fields.size()==4,"Invalid inventory row");
                std::ifstream input(fields[2],std::ios::binary);std::string data((std::istreambuf_iterator<char>(input)),{});
                storage.capture(fields[0],fields[1],data);
                exports.capture(fields[0],fields[1],data,false);
                if(fields[3]=="1"){storage.capture({},fields[1],data,true);exports.capture({},fields[1],data,true);}
                if(std::find(order.begin(),order.end(),fields[0])==order.end())order.push_back(fields[0]);
                if(auto name=dep::module_name(fields[1]))names.insert(*name);
            }
            size_t count{};
            for(const auto& name:names)if(auto plan=storage.plan(name,order)) {
                if(safe && !exports.safe_prerequisites(name,plan->imports,order))continue;
                std::cout<<name;for(const auto& imported:plan->imports)std::cout<<"\t"<<imported;
                for(const auto& item:plan->after)std::cout<<"\tafter:"<<(item.guard.empty()?"":item.guard+"?")<<item.name;
                std::cout<<"\n";++count;
            }
            std::cout<<"PLANS "<<count<<"\n";return 0;
        }
        if(argc>1) {
            for(int n=1;n<argc;++n) {
                std::ifstream input(argv[n],std::ios::binary);std::string data((std::istreambuf_iterator<char>(input)),{});
                auto imports=dep::prefix(data);check(imports.has_value(),"Captured prefix not recognized");
                std::cout<<std::filesystem::path(argv[n]).filename().string()<<"\n";
                for(const auto& item:*imports)std::cout<<"  "<<item<<"\n";
            }
            return 0;
        }
        const auto first=fixture({"ui.test.common","ui.test.first"});
        const auto second=fixture({"ui.test.common","ui.test.second"});
        const auto third=fixture({"ui.test.third","ui.test.second"});
        check(dep::prefix(first)==std::vector<std::string>({"ui/test/common","ui/test/first"}),"Literal prerequisites lost");
        check(dep::prefix(fixture({"ui.test.guarded"},true))==std::vector<std::string>{},"Conditional require replayed");
        check(!dep::module_name("../native") && !dep::module_name("ui//invalid") && !dep::module_name("x64:abcdef"),"Unknown module name accepted");
        auto invalid=first;invalid[5]=0x0d;check(!dep::prefix(invalid),"Different bytecode version accepted");
        check(!dep::prefix(first.substr(0,first.size()-14)),"Truncated string accepted");
        // Modules with a body keep the prerequisite path (list roots are below).
        const auto first_body=fixture({"ui.test.common","ui.test.first"},false,true);
        const auto second_body=fixture({"ui.test.common","ui.test.second"},false,true);
        const auto third_body=fixture({"ui.test.third","ui.test.second"},false,true);
        dep::Storage storage;
        storage.capture("alpha","ui/test/library.lua",first_body);storage.capture("beta","ui/test/library.lua",second_body);
        storage.capture("gamma","ui/test/library.lua",third_body);storage.capture("","ui/test/library.lua",first_body,true);
        auto plan=storage.plan("ui/test/library",{"alpha","beta","gamma"});
        check(plan && !plan->lists && plan->after.empty() && plan->imports==std::vector<std::string>({"ui/test/third","ui/test/second"}),"Order, winner, or duplicate handling changed");
        check(storage.plan("ui/test/library",{"alpha"})==std::nullopt,"Unselected provider leaked");
        storage.capture("gamma","ui/test/third.lua",fixture({"ui.test.library"}));
        check(!storage.plan("ui/test/library",{"alpha","beta","gamma"}),"New require cycle accepted");
        storage.capture("gamma","ui/test/third.lua",fixture({}));
        storage.capture("","ui/test/library.lua",second_body,true);
        auto reverse=storage.plan("ui/test/library",{"beta","alpha"});
        check(reverse && reverse->imports==std::vector<std::string>({"ui/test/first"}) && reverse->digest!=plan->digest,"Changed winner reused old VM marker");
        storage.capture("alpha","ui/test/library.lua","new unsupported format");
        check(!storage.plan("ui/test/library",{"beta","alpha"}),"Old dependency survived unsupported provider update");
        storage.capture("","ui/test/library.lua",fixture({"ui.test.changed"}),true);
        check(!storage.plan("ui/test/library",{"alpha","beta","gamma"}),"Unknown winner borrowed stale dependencies");
        storage.clear();check(!storage.plan("ui/test/library",{"alpha","beta","gamma"}),"Cleared generation retained imports");
        // Require-list roots: only literal requires, then the final return.
        check(dep::scan(first)->list,"Require-list root not recognized");
        check(!dep::scan(fixture({"ui.test.guarded"},true))->list,"Conditional require list trusted");
        check(!dep::scan(fixture({"ui.test.first"},false,true))->list,"Module with a body treated as a require list");
        check(!dep::scan(fixture({}))->list,"Empty module treated as a require list");
        storage.capture("alpha","ui/test/library.lua",first);storage.capture("beta","ui/test/library.lua",second);
        storage.capture("","ui/test/library.lua",first,true);
        plan=storage.plan("ui/test/library",{"alpha","beta"});
        check(plan && plan->lists && plan->imports.empty() && plan->after==std::vector<dep::Import>({{"ui/test/second",""}}),"Displaced require-list imports lost");
        storage.capture("beta","ui/test/library.lua",fixture({"ui.test.common","ui.test.second"},false,true));
        plan=storage.plan("ui/test/library",{"alpha","beta"});
        check(plan && !plan->lists && plan->after.empty(),"Displaced module body treated as a require list");
        storage.capture("","ui/test/library.lua",fixture({"ui.test.common","ui.test.second"},false,true),true);
        check(!storage.plan("ui/test/library",{"alpha","beta"}) || !storage.plan("ui/test/library",{"alpha","beta"})->lists,"Winning module body treated as a require list");
        storage.clear();
        guarded_list_tests();
        export_tests();
        wrapper_tests();
        // Stock widget child-field bytecode inspection (Workshop Report #4).
        {
            namespace swf=lua_stock_widget_fields;
            std::string out("\x1bLua\x51\x0e\x01\x04\x08\x04\x04\0\0\0",14);word(out,0);
            const std::vector<std::string> main_consts={"CoD","fe_RightContainerWithoutRightBoxes","InheritFrom","LUI","UIElement","new","createMenu","T7Hud_zm_genesis"};
            const std::vector<uint32_t> main_code={
                instruction(6,0,0,0),instruction(6,1,0,2),instruction(6,2,0,3),
                instruction(81,2,2,4),instruction(84,0,0,0),instruction(84,0,0,0),
                instruction(2,1,2,2),instruction(15,0,1,1),
                instruction(74,2,0,0),instruction(15,1,5,2),
                instruction(6,3,0,3),instruction(81,3,3,6),instruction(84,0,0,0),instruction(84,0,0,0),
                instruction(74,4,0,1),instruction(15,3,7,4),
                instruction(9,0,1,0)
            };
            word(out,0);word(out,0);out+=char(2);word(out,8);word(out,static_cast<uint32_t>(main_code.size()));word(out,0);
            while(out.size()%4)out+=char(0);for(auto i:main_code)word(out,i);
            word(out,static_cast<uint32_t>(main_consts.size()));
            for(const auto& text:main_consts){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
            word(out,1);word(out,0);word(out,2);

            auto append_child=[&](uint32_t params,const std::vector<std::string>& cconsts,const std::vector<uint32_t>& ccode) {
                word(out,0);word(out,params);out+=char(0);word(out,12);word(out,static_cast<uint32_t>(ccode.size()));word(out,0);
                while(out.size()%4)out+=char(0);for(auto i:ccode)word(out,i);
                word(out,static_cast<uint32_t>(cconsts.size()));
                for(const auto& text:cconsts){out+=char(4);word(out,static_cast<uint32_t>(text.size()+1));word(out,0);out+=text;out+=char(0);}
                word(out,1);word(out,0);word(out,0);
            };
            auto jmp_forward=[](unsigned delta)->uint32_t {
                const unsigned bx=65535u+delta;
                return (28u<<25)|((bx&0x1ffffu)<<8);
            };
            // Child 0: CoD.fe_RightContainerWithoutRightBoxes.new(menu, controller) -> self in reg 2;
            // attaches RJoystickbtn (reg 3) unconditionally, skips SplitscreenBanner inside a forward JMP,
            // and sets id & clipsPerState (excluded).
            append_child(2,{"LUI","UIElement","new","addElement","RJoystickbtn","id","clipsPerState","default","SplitscreenBanner"},{
                instruction(6,2,0,0),instruction(0,2,2,1),instruction(0,2,2,2),instruction(2,2,1,2),
                instruction(15,2,5,256|7), // self.id = "default" (excluded)
                jmp_forward(8), // conditional forward jump over 8 instructions
                instruction(6,3,0,0),instruction(0,3,3,1),instruction(0,3,3,2),instruction(2,3,1,2),
                instruction(8,4,2,256|3),instruction(7,6,3,0),instruction(2,4,3,1),
                instruction(15,2,8,3), // self.SplitscreenBanner = reg3 (conditional -> excluded!)
                instruction(6,3,0,0),instruction(0,3,3,1),instruction(0,3,3,2),instruction(2,3,1,2),
                instruction(8,4,2,256|3),instruction(7,6,3,0),instruction(2,4,3,1), // self:addElement(reg3)
                instruction(15,2,4,3), // self.RJoystickbtn = reg3 (unconditional -> included!)
                instruction(52,7,0,1),instruction(15,2,6,7), // self.clipsPerState = {} (excluded)
                instruction(9,2,2,0)
            });
            // Child 1: LUI.createMenu.T7Hud_zm_genesis(controller) -> self in reg 1; attaches InventoryWidgetGenesis & fullscreenContainer.
            append_child(1,{"CoD","Menu","NewForUIEditor","T7Hud_zm_genesis","LUI","UIElement","new","addElement","InventoryWidgetGenesis","fullscreenContainer"},{
                instruction(6,1,0,0),instruction(0,1,1,1),instruction(0,1,1,2),instruction(25,2,0,3),instruction(2,1,2,2),
                instruction(6,2,0,4),instruction(0,2,2,5),instruction(0,2,2,6),instruction(2,2,1,2),
                instruction(8,4,1,256|7),instruction(7,6,2,0),instruction(2,4,3,1),
                instruction(15,1,8,2),
                instruction(6,3,0,4),instruction(0,3,3,5),instruction(0,3,3,6),instruction(2,3,1,2),
                instruction(8,4,1,256|7),instruction(7,6,3,0),instruction(2,4,3,1),
                instruction(15,1,9,3),
                instruction(9,1,2,0)
            });

            const auto fields=swf::inspect_widget_fields(out);
            check(fields.size()==2,"Stock widget and menu constructors not inspected");
            check(fields.at("CoD.fe_RightContainerWithoutRightBoxes")==std::set<std::string>{"RJoystickbtn"},
                "Stock widget child fields included non-elements or missed RJoystickbtn");
            check(fields.at("LUI.createMenu.T7Hud_zm_genesis")==std::set<std::string>{"InventoryWidgetGenesis","fullscreenContainer"},
                "Stock HUD menu child fields missed InventoryWidgetGenesis or fullscreenContainer");
            const auto lua_src=swf::register_source(fields);
            check(lua_src.find("RJoystickbtn")!=std::string::npos && lua_src.find("InventoryWidgetGenesis")!=std::string::npos,
                "Generated stock widget field registration source missing entries");
        }
        std::cout<<"Generic Lua prerequisite and declarative export preservation passed\n";
    } catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
