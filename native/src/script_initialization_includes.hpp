#pragma once
#include "script_composition.hpp"

namespace script_initialization_includes {
using namespace script_composition;
// Includes are executable dependencies: loading a script also executes its
// autoexec exports. A dependency need not be referenced by a surviving call.
inline Result resolve(const std::vector<Source>& sources) {
    Result result;std::map<std::string,const Source*> active;
    std::map<std::string,Script> scripts;std::set<std::string> ambiguous;
    for(const auto& source:sources)if(source.active)try {
        if(!active.emplace(source.name,&source).second)ambiguous.insert(source.name);
        scripts.emplace(source.name,Script(source.bytes));
    } catch(const std::exception&) {}
    for(const auto& name:ambiguous){active.erase(name);scripts.erase(name);}
    const auto normalize=[](std::string dependency,std::string_view caller) {
        if(!dependency.ends_with(".gsc") && !dependency.ends_with(".csc"))dependency+=caller.ends_with(".csc")?".csc":".gsc";
        return dependency;
    };
    std::map<std::string,std::set<std::string>> graph;
    std::map<std::string,std::vector<std::string>> added;
    // Each donor's additions, in load order (highest priority first).
    std::map<std::string,std::vector<std::vector<std::string>>> groups;
    for(const auto& [name,script]:scripts)for(const auto& include:script.includes) {
        auto dependency=normalize(include,name);if(scripts.contains(dependency))graph[name].insert(std::move(dependency));
    }
    const auto initializes=[&](const std::string& start) {
        std::vector<std::string> pending{start};std::set<std::string> seen;
        while(!pending.empty()) {
            auto name=std::move(pending.back());pending.pop_back();
            if(!seen.insert(name).second)continue;
            require(seen.size()<=4096,"Initializer include traversal budget exceeded");
            for(const auto& [_,e]:scripts.at(name).exports)if(e.flags&2)return true;
            for(const auto& next:graph[name])pending.push_back(next);
        }
        return false;
    };
    std::vector<const Source*> donors;
    for(const auto& source:sources)if(!source.active && !source.metadata_only && !source.provider.empty() && scripts.contains(source.name) &&
        !active.at(source.name)->metadata_only && !active.at(source.name)->provider.empty())donors.push_back(&source);
    std::sort(donors.begin(),donors.end(),[](auto a,auto b){return std::tie(a->rank,a->name,a->provider)<std::tie(b->rank,b->name,b->provider);});
    for(const auto donor:donors)try {
        const Script source(donor->bytes);source.unlinked();const auto& target=scripts.at(donor->name);
        std::vector<std::string> mine;
        for(const auto& include:source.includes) {
            const auto dependency=normalize(include,donor->name);
            if(!scripts.contains(dependency) || graph[donor->name].contains(dependency) || !initializes(dependency))continue;
            try {
                // Native script registration records identity before traversing
                // includes, then orders dependencies before autoexec. Cycles
                // are supported and covered on both exact Steam profiles.
                target.unlinked();
                const auto binding=[&](const Import& call,bool expanded) {
                    std::vector<std::string> scope{donor->name};
                    for(const auto& include:target.includes)scope.push_back(normalize(include,donor->name));
                    scope.insert(scope.end(),added[donor->name].begin(),added[donor->name].end());
                    if(expanded)scope.push_back(dependency);
                    for(const auto& name:scope) {
                        if(!scripts.contains(name))continue;
                        const auto e=scripts.at(name).exports.find(call.symbol);
                        if(e!=scripts.at(name).exports.end() && (name==donor->name || !(e->second.flags&4)) && accepts(e->second,call))return name;
                    }
                    return std::string();
                };
                for(const auto& call:target.imports)if(!(call.flags&0x20)) {
                    const auto before=binding(call,false),after=binding(call,true);
                    require(before.empty() || before==after,"Initializer include changes a winning function binding");
                }
                graph[donor->name].insert(dependency);added[donor->name].push_back(dependency);mine.push_back(dependency);
            } catch(const std::exception& error) {result.diagnostics.push_back(donor->name+" initializer "+dependency+": "+error.what());}
        }
        if(!mine.empty())groups[donor->name].push_back(std::move(mine));
    } catch(const std::exception& error) {result.diagnostics.push_back(donor->name+" initializer source: "+error.what());}
    try {
        for(const auto& [name,donor_groups]:groups) {
            // Each later (lower-priority) group goes in front of the earlier
            // ones, so initialization runs from the lowest priority up to the
            // winner's own includes.
            Bytes bytes(scripts.at(name).bytes.begin(),scripts.at(name).bytes.end());size_t count=0;
            const auto suffix=name.substr(name.size()-4);
            for(const auto& group:donor_groups) {
                std::vector<std::string> includes;
                for(auto dependency:group){dependency.resize(dependency.size()-4);includes.push_back(std::move(dependency));}
                const auto front=same_bindings_in_front(Script(bytes),includes,[&](const std::string& file)->const Script* {
                    const auto target=scripts.find(file+suffix);return target==scripts.end()?nullptr:&target->second;
                });
                if(!front)result.diagnostics.push_back(name+" initializer includes follow the winner's (a call would bind differently)");
                bytes=script_dependencies::merge(bytes,includes,front);count+=includes.size();
            }
            result.outputs.push_back({name,std::move(bytes),0,count});
        }
    } catch(const std::exception& error) {result.outputs.clear();result.diagnostics.push_back(std::string("Initializer include transaction refused: ")+error.what());}
    return result;
}
}
