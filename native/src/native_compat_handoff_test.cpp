#include "native_compat_handoff.hpp"
#include <iostream>
#include <stdexcept>

void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}

int main() {
    using namespace native_compat_handoff;
    constexpr std::string_view legacy="9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5";
    check(takes_compatibility_ownership(legacy,uem_134_payload_hash,"ui/t6/border"),"Verified UEM 1.3.4 ownership was not recognized");
    check(!takes_compatibility_ownership(legacy,uem_134_payload_hash,"ui/uieditor/conditions") &&
        !takes_compatibility_ownership(legacy,"unknown","ui/t6/border") &&
        !takes_compatibility_ownership("unknown",uem_134_payload_hash,"ui/t6/border"),
        "Unverified payload, game, or bootstrap received compatibility ownership");
    for(const auto game:{legacy_game_hash,current_game_hash})
        check(takes_compatibility_ownership(game,aae_400_payload_hash,"ui/uieditor/conditions"),
            "Verified All-around Enhancement 4.0.0 ownership was not recognized");
    check(!takes_compatibility_ownership(legacy,aae_400_payload_hash,"ui/t6/border") &&
        !takes_compatibility_ownership(current_game_hash,uem_134_payload_hash,"ui/t6/border") &&
        !takes_compatibility_ownership("unknown",aae_400_payload_hash,"ui/uieditor/conditions"),
        "All-around Enhancement 4.0.0 ownership leaked to another bootstrap, payload or game");
    check(bootstrap("ui/t6/border") && bootstrap("ui/uieditor/conditions") && !bootstrap("ui/t6/lobby/lobbymenus"),
        "Bootstrap list does not match the owners");
    check(takes_runtime_ownership(legacy,uem_134_payload_hash) && !takes_runtime_ownership(current_game_hash,uem_134_payload_hash),
        "UEM 1.3.4 runtime ownership did not follow its verified game build");
    for(const auto game:{legacy_game_hash,current_game_hash}) {
        check(takes_runtime_ownership(game,aae_400_payload_hash) && takes_runtime_ownership(game,aae_412_payload_hash),
            "Verified AAE runtime ownership was not recognized across builds");
        check(!takes_runtime_ownership(game,"unknown"),"Unverified payload received runtime ownership");
    }
    check(!takes_runtime_ownership("unknown",aae_412_payload_hash),"Unverified game received runtime ownership");
    std::cout<<"Verified native compatibility handoff remains an exact payload/bootstrap/game contract.\n";
}
