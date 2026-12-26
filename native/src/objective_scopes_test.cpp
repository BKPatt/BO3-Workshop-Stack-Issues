#include "objective_scopes.hpp"
#include <iostream>
#include <stdexcept>

void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
using Tokens=std::set<std::string>;

std::string handler(std::string_view tag){return "\x1bLua...GetObjectiveName..."+std::string(tag);}

void run() {
    {
        const auto tokens=objective_scopes::json_tokens(R"({"data":[{"id":"t6_revive","x":"a\"b"},{"id":"rush"}],"n":52,"bad":")");
        check(tokens==Tokens{"data","id","t6_revive","x","a\"b","rush","n","bad"},"JSON tokens keep keys, values and escapes, drop unterminated text");
    }
    const std::vector<std::string> order{"t6","cw"};
    objective_scopes::Storage store;
    store.capture_module("t6","ui/hud/t6hud.lua",handler("t6"));
    store.capture_module("cw","ui/waypoint/objectiveutils.lua",handler("cw"));
    store.capture_module({},"ui/hud/t6hud.lua",handler("t6"),true);
    store.capture_module({},"ui/waypoint/objectiveutils.lua",handler("cw"),true);
    store.capture_table("t6",{"shared_a","shared_b","t6_revive","rush"});
    store.capture_table("cw",{"shared_a","shared_b","cw_health","3d_prompt_image"});
    check(!store.plan("ui/hud/t6hud",order),"Unknown stock objectives disable scoping");
    store.capture_table({},{"shared_a","shared_b"});

    const auto t6=store.plan("ui/hud/t6hud",order);
    check(t6 && t6->provider=="t6" && t6->hidden==std::vector<std::string>{"3d_prompt_image","cw_health"},
        "Another handler mod's own objectives are hidden from this mod; stock and own objectives are not");
    check(t6->bytes && *t6->bytes==handler("t6"),"The scoped module executes the verified active source");
    check(t6->environment_key.size()<95 && t6->loaded_key.size()<95,"Scope keys fit the native lookup bound");
    const auto cw=store.plan("ui/waypoint/objectiveutils",order);
    check(cw && cw->provider=="cw" && cw->hidden==std::vector<std::string>{"rush","t6_revive"},"Routing is symmetric");
    check(cw->digest!=t6->digest,"Each provider scope has its own identity");
    {
        std::string reason;
        check(!store.plan("ui/hud/none",order,&reason) && reason=="module is not active","A declined plan names its reason");
        check(store.handled("ui/hud/t6hud") && !store.handled("ui/hud/none"),"Handler modules are known by path");
    }

    check(!store.plan("ui/hud/t6hud",{"t6"}),"A mod alone is never scoped");
    check(!store.plan("ui/hud/other",order),"Modules without an active capture are not scoped");

    {
        objective_scopes::Storage copy;
        copy.capture_table({},{"shared_a"});
        copy.capture_module("t6","ui/hud/t6hud.lua",handler("t6"));
        copy.capture_module({},"ui/hud/t6hud.lua",handler("t6"),true);
        copy.capture_module("cw","ui/waypoint/objectiveutils.lua",handler("cw"));
        copy.capture_module({},"ui/waypoint/objectiveutils.lua",handler("displacing-winner"),true);
        copy.capture_table("cw",{"cw_health"});
        check(!copy.plan("ui/hud/t6hud",order),"Objectives of a mod whose handler is not active stay shared");

        copy.capture_module({},"ui/waypoint/objectiveutils.lua",handler("cw"),true);
        const auto untabled=copy.plan("ui/hud/t6hud",order);
        check(untabled && untabled->hidden==std::vector<std::string>{"cw_health"},"A handler without its own table still keeps stock objectives");

        copy.capture_module("cw","ui/hud/t6hud.lua",handler("t6"));
        check(!copy.plan("ui/hud/t6hud",order),"Identical active source from two providers has no single owner");
    }
    {
        objective_scopes::Storage plain;
        plain.capture_table({},{"shared_a"});
        plain.capture_module("t6","ui/hud/t6hud.lua","no objective lookup");
        plain.capture_module({},"ui/hud/t6hud.lua","no objective lookup",true);
        plain.capture_module("cw","ui/waypoint/objectiveutils.lua",handler("cw"));
        plain.capture_module({},"ui/waypoint/objectiveutils.lua",handler("cw"),true);
        plain.capture_table("cw",{"cw_health"});
        check(!plain.plan("ui/hud/t6hud",order),"Modules that never resolve objectives keep the engine loader");
        check(!plain.plan("ui/waypoint/objectiveutils",order),"Nothing is hidden when no other mod handles its own objectives");
    }
    {
        objective_scopes::Storage large;
        large.capture_table({},{});
        large.capture_module("a","ui/a.lua",handler("a"));large.capture_module({},"ui/a.lua",handler("a"),true);
        large.capture_module("b","ui/b.lua",handler("b"));large.capture_module({},"ui/b.lua",handler("b"),true);
        Tokens many;for(size_t n=0;n<=objective_scopes::maximum_hidden;++n)many.insert("objective_"+std::to_string(n));
        large.capture_table("b",many);
        check(!large.plan("ui/a",{"a","b"}),"An unbounded hidden set disables scoping");
    }

    store.clear_providers();
    check(store.stock_known(),"Stack changes keep the stock table");
    check(!store.plan("ui/hud/t6hud",order),"Provider state is rebuilt from the next zone load");

    objective_scopes::Plan quoted{"p","m","d","BO3StackObjectiveScope_d","BO3StackObjectiveLoaded_d",nullptr,{"a\"b\\c","\n"}};
    const auto request=objective_scopes::request_source(quoted);
    check(request.find(R"("a\"b\\c")")!=request.npos && request.find(R"("\010")")!=request.npos,"Request quoting escapes Lua strings");
    std::cout<<"Objective scopes route provider objectives, keep stock and own objectives, and fail open.\n";
}

int main() {
    try {run();return 0;}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
