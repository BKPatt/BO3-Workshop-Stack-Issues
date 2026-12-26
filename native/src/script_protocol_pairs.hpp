#pragma once
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

// A script's server .gsc and client .csc halves are one network protocol:
// clientfield registrations, their order, bit widths and callbacks must agree
// or BO3 disconnects with "Clientfield Mismatch". Asset priority picks each
// file on its own, so a mod can win the server half (nobody else ships it)
// while another mod's client half wins. The client half then follows the
// provider whose server half is active, when that provider ships it. A
// selected provider that ships only the server half was built and tested
// against the stock client half, so another mod's client half (built for that
// mod's own server half) gives way to stock when stock has one, unless that
// mod's server statements were composed into the active server half, or that
// mod ships no server half of its own: such a client half is the mod's own
// client entry point (TF's _zm_ffotd.csc starts its _zm_mod.csc, whose server
// half runs from another script), not the losing half of a pair. The
// displaced client half stays available to composition as a donor. No mod IDs.
namespace script_protocol_pairs {
inline std::optional<std::string> server_counterpart(std::string_view client) {
    if(!client.starts_with("scripts/") || !client.ends_with(".csc"))return {};
    std::string server(client);
    server[server.size()-3]='g';
    return server;
}
// Providers are Workshop IDs; empty means engine/stock. Returns the provider
// whose client half should be active ("" for stock), or nothing to keep
// ordinary priority.
inline std::optional<std::string> client_provider(const std::string& client_active,const std::string& server_active,
    bool server_selected,bool server_provider_ships_client,bool client_selected=false,bool stock_ships_client=false,
    bool client_provider_ships_server=true) {
    if(client_active.empty() || server_active.empty() || client_active==server_active)return {};
    if(!server_selected)return {};
    if(server_provider_ships_client)return server_active;
    if(client_selected && stock_ships_client && client_provider_ships_server)return std::string();
    return {};
}
// Statement composition can carry the displaced client provider's server
// statements (and their includes) into the active server half; the stock
// client half then lacks that provider's client registrations. Returns the
// stock-paired client halves (name -> provider whose half was displaced) to
// keep with their own provider, excluding ones already kept.
inline std::set<std::string> donor_clients(const std::map<std::string,std::string>& stock_paired,
    const std::map<std::string,std::set<std::string>>& server_donors,const std::set<std::string>& kept) {
    std::set<std::string> result;
    for(const auto& [client,provider]:stock_paired) {
        const auto server=server_counterpart(client);
        if(!server || provider.empty() || kept.contains(client))continue;
        if(const auto donors=server_donors.find(*server);donors!=server_donors.end() && donors->second.contains(provider))result.insert(client);
    }
    return result;
}
}
