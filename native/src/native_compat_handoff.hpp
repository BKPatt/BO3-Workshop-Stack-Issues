#pragma once
#include <array>
#include <string_view>

// A payload listed here performs its own compatibility initialization, so its
// verified bootstrap must observe original game bytes. This is an exact
// payload/bootstrap/game contract, not a Workshop-ID or mod-name rule.
namespace native_compat_handoff {
struct Owner {
    std::string_view game_hash,payload_hash,bootstrap;
};

inline constexpr std::string_view legacy_game_hash=
    "9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5";
inline constexpr std::string_view current_game_hash=
    "51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323";
inline constexpr std::string_view uem_134_payload_hash=
    "a2a8d492f1fabcf3f1a3912f46a8ac790570569208232e87fbda4f360a294153";
// All-around Enhancement 4.0.0 loads this runtime from its conditions module.
inline constexpr std::string_view aae_400_payload_hash=
    "016ba5559c4f66cd8de864e4a85a8e7de573e97f4716ec0fd476558c9b4165c3";
// All-around Enhancement 4.1.2 (full and Lite share this runtime).
inline constexpr std::string_view aae_412_payload_hash=
    "a3b86e433a03f451032a5289b507f146d011fb547cb9a47482579af2068065b3";
inline constexpr std::array owners{
    Owner{legacy_game_hash,uem_134_payload_hash,"ui/t6/border"},
    Owner{legacy_game_hash,aae_400_payload_hash,"ui/uieditor/conditions"},
    Owner{current_game_hash,aae_400_payload_hash,"ui/uieditor/conditions"},
    Owner{legacy_game_hash,aae_412_payload_hash,"ui/uieditor/conditions"},
    Owner{current_game_hash,aae_412_payload_hash,"ui/uieditor/conditions"}
};

inline bool bootstrap(std::string_view path) {
    for(const auto& owner:owners)if(owner.bootstrap==path)return true;
    return false;
}
inline bool takes_compatibility_ownership(std::string_view game_hash,std::string_view payload_hash,std::string_view bootstrap) {
    for(const auto& owner:owners)
        if(owner.game_hash==game_hash && owner.payload_hash==payload_hash && owner.bootstrap==bootstrap)return true;
    return false;
}
inline bool takes_runtime_ownership(std::string_view game_hash,std::string_view payload_hash) {
    for(const auto& owner:owners)
        if(owner.game_hash==game_hash && owner.payload_hash==payload_hash)return true;
    return false;
}
}
