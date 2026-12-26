#include "provider_lua.hpp"
#include <iostream>
#include <stdexcept>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() try {
    provider_lua::Storage storage;
    storage.capture("tf","ui/t6/lobby/lobbymenus.lua","tf menus");
    storage.capture("tf","ui/t6/lobby/lobbymenubuttons.lua","tf buttons");
    storage.capture("tf","ui/uieditor/menus/tfoptions/main.lua","tf options");
    storage.capture("aae","ui/t6/lobby/lobbymenus.lua","aae menus");
    storage.capture("aae","ui/uieditor/menus/tfoptions/main.lua","aae bundled options");
    storage.capture("aae","scripts/zm/not_ui.lua","ignored");
    storage.capture("","ui/t6/lobby/lobbymenus.lua","stock lobby menus");
    storage.capture("","ui/t6/lobby/unshipped.lua","stock only");
    check(storage.get("aae","scripts/zm/not_ui").has_value(),"Provider Lua outside ui/ not captured");
    check(storage.get("","ui/t6/lobby/lobbymenus") && *storage.get("","ui/t6/lobby/lobbymenus")->bytes=="stock lobby menus",
        "Stock copy of a shipped module not kept");
    check(!storage.get("","ui/t6/lobby/unshipped"),"Stock copy kept for a module no provider ships");
    // Stock zones (zm_common) can load before the mod zones: the stock copy
    // waits and is kept once a provider ships the same module.
    storage.capture("","ui/uieditor/widgets/hud/early.lua","stock early");
    check(!storage.get("","ui/uieditor/widgets/hud/early"),"Waiting stock copy exposed before a provider ships it");
    storage.capture("uem","ui/uieditor/widgets/hud/early.lua","uem early");
    check(storage.get("","ui/uieditor/widgets/hud/early") && *storage.get("","ui/uieditor/widgets/hud/early")->bytes=="stock early",
        "Earlier stock copy not kept when a provider ships the module");
    check(storage.modules().contains("ui/uieditor/widgets/hud/early") && storage.modules().contains("ui/t6/lobby/unshipped") &&
        !storage.modules().contains("ui/t6/lobby/missing"),"Known modules wrong");
    check(storage.stock("ui/t6/lobby/unshipped") && *storage.stock("ui/t6/lobby/unshipped")->bytes=="stock only" &&
        *storage.stock("ui/uieditor/widgets/hud/early")->bytes=="stock early" && !storage.stock("ui/t6/lobby/missing"),"Stock copies wrong");
    // AAE's copies won.
    storage.capture("","ui/t6/lobby/lobbymenus.lua","aae menus",true);
    storage.capture("","ui/uieditor/menus/tfoptions/main.lua","aae bundled options",true);
    check(storage.displaced("tf","ui/uieditor/menus/tfoptions/main") && !storage.displaced("aae","ui/uieditor/menus/tfoptions/main"),
        "Displacement not detected");
    check(!storage.displaced("tf","ui/t6/lobby/lobbymenubuttons"),"Module without a linked version reported displaced");
    check(!storage.displaced("tf","ui/missing"),"Missing module reported displaced");
    const auto providers=storage.catalog_providers({"aae","tf","other"});
    check(providers.size()==2 && providers[0].id=="aae" && providers[0].active && providers[1].id=="tf" && !providers[1].active,
        "Catalog providers wrong");
    check(storage.active_provider("ui/uieditor/menus/tfoptions/main",{"tf","aae"})==std::optional<std::string>("aae"),"Active provider wrong");
    check(!storage.active_provider("ui/t6/lobby/lobbymenubuttons",{"tf"}),"Unlinked module has an owner");
    // A changed provider version replaces the old copy and its byte count.
    storage.capture("tf","ui/uieditor/menus/tfoptions/main.lua","tf options v2");
    check(*storage.get("tf","ui/uieditor/menus/tfoptions/main")->bytes=="tf options v2","Copy not replaced");
    // Bounded: an oversized inventory refuses new copies without losing old ones.
    provider_lua::Storage small;
    const std::string chunk(4*1024*1024,'x');
    size_t accepted=0;
    for(int i=0;i<40;++i)if(small.capture("p","ui/m"+std::to_string(i)+".lua",chunk))++accepted;
    check(accepted==32 && small.exhausted() && small.get("p","ui/m0"),"Byte limit not enforced");
    // A widget follows its menu: UEM's container serves only UEM's lobby,
    // which AAE's lobby displaced; a widget-only mod keeps normal priority.
    provider_lua::Storage widgets;
    widgets.capture("uem","ui/uieditor/widgets/lobby/common/leftcontainer.lua","uem container");
    widgets.capture("uem","ui/uieditor/menus/lobby/lobby.lua","require(\"ui.uieditor.widgets.Lobby.Common.LeftContainer\") uem lobby");
    widgets.capture("aae","ui/uieditor/menus/lobby/lobby.lua","require(\"ui.uieditor.widgets.Lobby.Common.LeftContainer\") aae lobby");
    widgets.capture("btn","ui/uieditor/widgets/lobby/common/button.lua","button only");
    widgets.capture("","ui/uieditor/widgets/lobby/common/leftcontainer.lua","stock container");
    widgets.capture("","ui/uieditor/widgets/lobby/common/leftcontainer.lua","uem container",true);
    widgets.capture("","ui/uieditor/menus/lobby/lobby.lua","require(\"ui.uieditor.widgets.Lobby.Common.LeftContainer\") aae lobby",true);
    widgets.capture("","ui/uieditor/widgets/lobby/common/button.lua","button only",true);
    check(widgets.private_to_displaced("uem","ui/uieditor/widgets/lobby/common/leftcontainer")==std::optional<std::string>("ui/uieditor/menus/lobby/lobby"),
        "Private widget of a displaced menu not detected");
    check(!widgets.private_to_displaced("btn","ui/uieditor/widgets/lobby/common/button"),"Widget-only replacement treated as private");
    check(*widgets.get("","ui/uieditor/widgets/lobby/common/leftcontainer")->bytes=="stock container","Stock container not kept");
    // If the provider's own menu wins, its widget is not private to a loser.
    widgets.capture("","ui/uieditor/menus/lobby/lobby.lua","require(\"ui.uieditor.widgets.Lobby.Common.LeftContainer\") uem lobby",true);
    check(!widgets.private_to_displaced("uem","ui/uieditor/widgets/lobby/common/leftcontainer"),"Widget of a winning menu treated as private");
    storage.clear();
    check(!storage.get("tf","ui/t6/lobby/lobbymenus") && storage.catalog_providers({"tf"}).empty(),"Clear kept sources");
    // Boot-time stock copies survive a clear and wait for the next stack.
    check(storage.stock("ui/t6/lobby/lobbymenus") && *storage.stock("ui/t6/lobby/lobbymenus")->bytes=="stock lobby menus" &&
        !storage.get("","ui/t6/lobby/lobbymenus"),"Stock copy lost or exposed after clear");
    storage.capture("uem","ui/t6/lobby/lobbymenus.lua","uem menus");
    check(storage.get("","ui/t6/lobby/lobbymenus") && *storage.get("","ui/t6/lobby/lobbymenus")->bytes=="stock lobby menus",
        "Stock copy not kept for the next stack");
    std::cout<<"Provider Lua passed capture, stock copies, displacement, catalog providers, widget ownership, replacement and byte limit.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
