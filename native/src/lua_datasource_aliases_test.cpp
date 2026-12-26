#include "lua_datasource_aliases.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

// Private captured fixtures: the stock compiled pause list widget
// (ui/uieditor/widgets/startmenu/startmenu_gameoptions_zm, zm_patch) and two
// Workshop providers' replacements of it. No bytecode is bundled.
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::string load(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);check(file.good(),"Missing fixture");
    return std::string((std::istreambuf_iterator<char>(file)),{});
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        check(argc==2,"Supply the captured fixture directory");
        const std::filesystem::path root(argv[1]);
        const auto stock=load(root/L"stock__ui_startmenu_gameoptions_zm.luac");
        const auto characters=load(root/L"bo2chars__ui_startmenu_gameoptions_zm.luac");
        const auto waw=load(root/L"waw__ui_startmenu_gameoptions_zm.luac");
        using namespace lua_datasource_aliases;
        check(bound(stock)==std::set<std::string>{"StartMenuGameOptions"},"Stock binds the pause list to StartMenuGameOptions");
        check(definitions(stock)->empty(),"Stock defines its source elsewhere (datasources.lua)");
        // BO2 Character Mod binds and defines its own source instead.
        check(bound(characters)==std::set<std::string>{"ModStartMenuGameOptions"},"Replacement binding not found");
        check(definitions(characters)==std::set<std::string>{"ModStartMenuGameOptions"},"Replacement definition not found");
        check(alias(stock,characters)==Alias{"StartMenuGameOptions","ModStartMenuGameOptions"},"Replacement source is not linked to the stock one");
        // WaW redefines the stock source itself: nothing to link.
        check(bound(waw)==std::set<std::string>{"StartMenuGameOptions"} && !alias(stock,waw),"A replacement keeping the stock source was linked");
        // Identical modules, and non-bytecode, link nothing.
        check(!alias(stock,stock) && !alias("not bytecode",characters) && !alias(stock,characters.substr(0,characters.size()-1)),
            "Unrelated or damaged modules were linked");
        std::cout<<"Replacement data source aliases passed on captured pause list fixtures\n";
        return 0;
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
