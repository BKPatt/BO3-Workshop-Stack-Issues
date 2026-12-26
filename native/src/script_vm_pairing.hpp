#pragma once
#include "script_lifecycle.hpp"

// Mirror server dependency edges into the paired client graph. Database
// presence alone does not load a script or execute its registrations. In
// particular, a mod file including _load does not make _load its parent.
namespace script_vm_pairing {
using namespace script_composition;

inline std::string paired(std::string name) {
    if(name.ends_with(".gsc")){name.resize(name.size()-4);name+=".csc";}
    return name;
}
inline std::string include_name(std::string name) {
    if(name.ends_with(".gsc") || name.ends_with(".csc"))name.resize(name.size()-4);
    return name;
}
inline std::string normalize(std::string dependency,std::string_view caller) {
    if(!dependency.ends_with(".gsc") && !dependency.ends_with(".csc"))
        dependency+=caller.ends_with(".csc")?".csc":".gsc";
    return dependency;
}
inline bool registers_clientfields(const Script& script) {
    constexpr Symbol registration{script_lifecycle::identifier("clientfield"),script_lifecycle::identifier("register")};
    return std::any_of(script.imports.begin(),script.imports.end(),[&](const auto& call) {
        return call.symbol==registration && !call.refs.empty() && (call.flags&15)!=1;
    });
}

inline Result resolve(const std::vector<Source>& sources) {
    Result result;
    std::map<std::string,const Source*> active;
    std::map<std::string,Script> scripts;
    std::set<std::string> ambiguous;
    for(const auto& source:sources)if(source.active)try {
        if(!active.emplace(source.name,&source).second)ambiguous.insert(source.name);
        scripts.emplace(source.name,Script(source.bytes));
    } catch(const std::exception& error) {result.diagnostics.push_back(source.name+": "+error.what());}
    for(const auto& name:ambiguous){active.erase(name);scripts.erase(name);}

    std::map<std::string,std::vector<std::string>> graph,reverse;
    std::set<std::string> required;
    std::vector<std::string> pending;
    for(const auto& [name,script]:scripts)if(name.ends_with(".gsc")) {
        if(registers_clientfields(script)){required.insert(name);pending.push_back(name);}
        for(const auto& include:script.includes) {
            const auto dependency=normalize(include,name);
            if(!dependency.ends_with(".gsc") || !scripts.contains(dependency))continue;
            graph[name].push_back(dependency);reverse[dependency].push_back(name);
        }
    }
    // Reach a fixed point even for include cycles and shared descendants.
    while(!pending.empty()) {
        auto name=std::move(pending.back());pending.pop_back();
        for(const auto& parent:reverse[name])if(required.insert(parent).second)pending.push_back(parent);
    }
    if(required.empty())return result;
    const auto compatible=[&](const std::string& server) {
        const auto client=paired(server);
        return scripts.contains(client) && active.at(server)->provider==active.at(client)->provider;
    };
    std::map<std::string,std::vector<std::string>> additions;
    const auto client_closure=[&](const std::string& start,bool expanded) {
        std::set<std::string> seen;
        std::vector<std::string> work{start};
        while(!work.empty()) {
            auto name=std::move(work.back());work.pop_back();
            if(!seen.insert(name).second)continue;
            require(seen.size()<=4096,"Client dependency traversal budget exceeded");
            const auto found=scripts.find(name);
            if(found==scripts.end())throw std::runtime_error("Missing client dependency: "+name);
            for(const auto& include:found->second.includes)work.push_back(normalize(include,name));
            if(expanded)if(const auto extra=additions.find(name);extra!=additions.end())
                work.insert(work.end(),extra->second.begin(),extra->second.end());
        }
        return seen;
    };
    for(const auto& parent:required) {
        if(!compatible(parent))continue;
        const auto target=paired(parent);
        // A server-only initializer may bridge to a paired registration owner.
        // Stop at the first paired node: its own outgoing edges are handled
        // separately. Never walk toward a common dependency and attach the
        // caller there; that inverted edge loads unrelated maps globally.
        std::set<std::string> visited{parent};
        std::vector<std::string> frontier;
        std::function<void(const std::string&)> visit=[&](const std::string& name) {
            for(const auto& dependency:graph[name]) {
                if(!required.contains(dependency) || !visited.insert(dependency).second)continue;
                if(scripts.contains(paired(dependency))) {
                    if(compatible(dependency))frontier.push_back(paired(dependency));
                    else result.diagnostics.push_back(target+" client VM pairing: sibling provider mismatch for "+dependency);
                } else visit(dependency);
            }
        };
        visit(parent);
        std::set<std::string> seen;
        try {seen=client_closure(target,true);}
        catch(const std::exception& error) {
            result.diagnostics.push_back(target+" client VM pairing: "+error.what());continue;
        }
        for(const auto& client:frontier)try {
            if(seen.contains(client))continue;
            // A proposed sibling must have all its native includes available.
            // Existing incomplete/unloaded map assets are not repaired by
            // importing them into a shared loader.
            const auto closure=client_closure(client,true);
            // A sibling whose own includes already reach the target would
            // close an include cycle. The engine links includes first, so
            // scripts the target's own dependents need (e.g. registrations
            // into the target's system) would run their autoexecs before the
            // target's. Only the scripts' own includes count: a sibling that
            // reaches the target only through includes this pairing added is
            // loaded by nothing else, and skipping it leaves its clientfields
            // registered on the server only (Kino's _zm_lightning_chain.csc
            // under _zm_aat_dead_wire.csc).
            if(client_closure(client,false).contains(target)) {
                result.diagnostics.push_back(target+" client VM pairing: "+client+" already includes it; cycle not added");
                continue;
            }
            additions[target].push_back(client);
            seen.insert(closure.begin(),closure.end());
        } catch(const std::exception& error) {result.diagnostics.push_back(target+" client VM pairing: "+error.what());}
    }
    for(const auto& [target,dependencies]:additions)try {
        std::vector<std::string> names;
        for(const auto& dependency:dependencies)names.push_back(include_name(dependency));
        auto merged=script_dependencies::merge(scripts.at(target).bytes,names);
        if(merged.size()!=scripts.at(target).bytes.size())result.outputs.push_back({target,std::move(merged),0,names.size()});
    } catch(const std::exception& error) {result.diagnostics.push_back(target+" client VM pairing: "+error.what());}
    return result;
}
}
