#include "client_plugin.hpp"
#include <cstdio>
#include <set>
#include <stdexcept>
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() {
    using client_plugin::ActiveMod;
    size_t cases=0;
    const auto mod=[](const char* id,const char* zone,const char* content,uint32_t state) {
        ActiveMod result{};
        strcpy_s(result.publisher_id,id);strcpy_s(result.zone_directory,zone);strcpy_s(result.content_directory,content);
        result.load_state=state;
        return result;
    };
    std::set<std::string> files{
        "C:\\Steam\\steamapps\\workshop\\content\\311210\\3798094543\\bo3_stack.dll",
        "D:\\BO3\\mods\\bo3_workshop_stack\\zone\\bo3_stack.dll",
        "C:\\Steam\\steamapps\\workshop\\content\\311210\\2987931258\\bo3_stack.dll"};
    const auto exists=[&](const std::string& path){return files.contains(path);};
    const auto workshop="C:\\Steam\\steamapps\\workshop\\content\\311210\\3798094543";
    // The Workshop item and a manual mods/ install are found once the switch completed.
    check(client_plugin::stack_dll(mod("3798094543",workshop,workshop,2),exists)==std::string(workshop)+"\\bo3_stack.dll","Workshop copy not found");++cases;
    check(client_plugin::stack_dll(mod("bo3_workshop_stack","D:\\BO3\\mods\\bo3_workshop_stack\\zone\\","D:\\BO3\\mods\\bo3_workshop_stack",2),exists)==
        std::string("D:\\BO3\\mods\\bo3_workshop_stack\\zone\\bo3_stack.dll"),"Manual install not found");++cases;
    // The content folder is used when the zone folder has no DLL.
    check(client_plugin::stack_dll(mod("3798094543","C:\\elsewhere",workshop,2),exists).has_value(),"Content folder not used");++cases;
    // After the switch the engine reports IDLE (observed) or COMPLETE; never
    // while loading or in an unknown state.
    check(client_plugin::stack_dll(mod("3798094543",workshop,workshop,0),exists).has_value(),"Finished (idle) switch refused");++cases;
    check(!client_plugin::stack_dll(mod("3798094543",workshop,workshop,1),exists),"Loading state accepted");++cases;
    check(!client_plugin::stack_dll(mod("3798094543",workshop,workshop,7),exists),"Unknown state accepted");++cases;
    // Another mod's bo3_stack.dll is never loaded.
    const auto other="C:\\Steam\\steamapps\\workshop\\content\\311210\\2987931258";
    check(!client_plugin::stack_dll(mod("2987931258",other,other,2),exists),"Another mod's DLL accepted");++cases;
    check(!client_plugin::stack_dll(mod("37980945430",workshop,workshop,2),exists),"Prefix id accepted");++cases;
    // An unterminated id is bounded and refused.
    {auto record=mod("3798094543",workshop,workshop,2);memset(record.publisher_id,'3',sizeof(record.publisher_id));
     check(!client_plugin::stack_dll(record,exists),"Unterminated id accepted");++cases;}
    // Relative and parent-referencing folders are refused.
    files.insert("mods\\bo3_workshop_stack\\bo3_stack.dll");
    check(!client_plugin::stack_dll(mod("bo3_workshop_stack","mods\\bo3_workshop_stack","",2),exists),"Relative folder accepted");++cases;
    files.insert("C:\\Steam\\steamapps\\workshop\\content\\311210\\3798094543\\..\\2987931258\\bo3_stack.dll");
    check(!client_plugin::stack_dll(mod("3798094543","C:\\Steam\\steamapps\\workshop\\content\\311210\\3798094543\\..\\2987931258","",2),exists),"Parent reference accepted");++cases;
    // A missing DLL is not a candidate.
    check(!client_plugin::stack_dll(mod("3798094543","C:\\missing","C:\\missing",2),exists),"Missing DLL accepted");++cases;
    // Settling: the same candidate for the needed polls; a change or gap restarts.
    {
        client_plugin::Settle settle;
        const std::optional<std::string> a="a",b="b",none;
        check(!settle.observe(a,3) && !settle.observe(a,3) && settle.observe(a,3),"Stable candidate not accepted");++cases;
        client_plugin::Settle changed;
        check(!changed.observe(a,3) && !changed.observe(a,3) && !changed.observe(b,3) && !changed.observe(b,3) && changed.observe(b,3),"Changed candidate not restarted");++cases;
        client_plugin::Settle gap;
        check(!gap.observe(a,3) && !gap.observe(a,3) && !gap.observe(none,3) && !gap.observe(a,3),"Gap not restarted");++cases;
    }
    printf("client plugin: %zu cases passed\n",cases);
    return 0;
}
