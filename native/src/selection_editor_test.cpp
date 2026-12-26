#include "extension.cpp"
#include <iostream>
#include <stdexcept>

void check_editor(bool value,const char* message) {
    if(!value)throw std::runtime_error(message);
}
int native_checks{},load_state{};
bool assets_busy{};
void test_check(int){++native_checks;}
bool test_busy(){return assets_busy;}

int main() {
    check_mod_changes=test_check;mod_assets_busy=test_busy;mod_load_state=&load_state;
    stack_initialized=true;
    mod_change_check_hook(0);
    check_editor(native_checks==1,"Mod update hook bypassed native updates");
    // An unchanged settings mod: the empty stack is loaded first, and the
    // applied stack follows through the lobby once BO3 has left that mod.
    WorkshopData applied{};strcpy_s(applied.publisher_id,"last");
    const auto ranking=std::make_shared<const component_ranking::Config>();
    pending_apply=PendingApply{{applied},ranking,"last","last"};
    std::vector<std::string> sources;bool accept=true;
    const auto run=[&](std::string_view source){sources.emplace_back(source);return accept;};
    check_editor(!continue_pending_apply("last",run) && pending_apply && stack.empty() && sources.empty(),"Applied stack loaded before its settings mod unloaded");
    load_state=2;
    check_editor(!continue_pending_apply("",run) && pending_apply && sources.empty(),"Applied stack interrupted an existing transition");
    load_state=0;assets_busy=true;
    check_editor(!continue_pending_apply("",run) && pending_apply && sources.empty(),"Applied stack interrupted asset loading");
    assets_busy=false;
    check_editor(continue_pending_apply("",run) && !pending_apply && sources.size()==1 &&
        sources[0]=="Engine.LobbyVM_CallFunc('LoadMod',{ugcName=\"last\",ugcType=LuaEnums.MODS_BASE_PATH,ugcVersion=1})" &&
        stack.size()==1 && current_settings_context()=="last" && component_rules.load()==ranking,"Pending stack was not loaded through the lobby");
    check_editor(!continue_pending_apply("",run) && sources.size()==1,"Pending stack loaded twice");
    pending_apply=PendingApply{{applied},ranking,"","last"};accept=false;
    check_editor(!continue_pending_apply("",run) && !pending_apply && stack.empty(),"Refused lobby load left a stack the game did not load");
    check_editor(lua_bindings::boolean_true({1,0,0x27a00000001}),"HKS true rejected stale upper union bytes");
    check_editor(!lua_bindings::boolean_true({1,0,0x27a00000000}),"HKS false accepted stale upper union bytes");
    check_editor(!lua_bindings::boolean_true({3,0,1}),"Non-boolean accepted as frontend permission");
    struct Mod {std::string id;bool gameplay=true;};
    std::vector<Mod> installed{{"first"},{"second"},{"third"},{"loader",false},{"map",false}};
    const auto key=[](const auto& mod){return std::string_view(mod.id);};
    const auto valid=[](const auto& mod){return mod.gameplay;};
    const auto resolve=[&](std::string_view value){return selection_editor::resolve<Mod>(value,installed,key,valid);};
    auto result=resolve("third,first,second");
    check_editor(result && result->size()==3 && (*result)[0].id=="third" && (*result)[1].id=="first" && (*result)[2].id=="second","Explicit order was not preserved");
    result=resolve("second");
    check_editor(result && result->size()==1 && result->front().id=="second","Removing individual providers failed");
    result=resolve("");
    check_editor(result && result->empty(),"Empty selection must unload the stack");
    for(const auto bad:{"first,missing","first,first","first,","first,,second",",first","first,loader","map","../bad","usermaps","first/second","first\nsecond"})
        check_editor(!resolve(bad),"Malformed, duplicate or non-gameplay provider accepted");
    for(int n=0;n<1024;++n)installed.push_back({"fixture_"+std::to_string(n)});
    std::string large;
    for(int n=1023;n>=0;--n){if(!large.empty())large+=',';large+="fixture_"+std::to_string(n);}
    result=resolve(large);
    check_editor(result && result->size()==1024 && result->front().id=="fixture_1023" && result->back().id=="fixture_0","Editor introduced a selection cap or reordered a large request");
    check_editor(selection_editor::lua_string("a\"\\\n\0019")=="\"a\\034\\092\\010\\0019\"","Lua source escaping is unsafe or ambiguous");
    check_editor(selection_editor::lua_string(std::string("\xc3\xa9"))=="\"\\195\\169\"","UTF-8 bytes were not preserved");
    std::cout<<"Ordered replacement, removal, empty selection, invalid requests, 1,024 providers, and safe Lua serialization passed.\n";
}
