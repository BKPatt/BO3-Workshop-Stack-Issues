#pragma once
#include "script_lifecycle.hpp"

// Stock system::register keeps the first registration of a system name and
// silently ignores later ones. When two selected providers ship different
// scripts that register the same system name, the survivor depends on the
// order each VM runs autoexecs, which differs between the server and client
// graphs. One VM then initializes provider A's system and the other provider
// B's, so e.g. their perk clientfield registrations disagree (Clientfield
// Mismatch). Apply the numbered load order instead, on each VM: the
// highest-priority provider's registration stays an autoexec; a lower-priority
// provider's pure registration autoexec stops being one. Its functions stay
// defined and callable. Same-provider and engine registrations keep native
// first-writer behavior.
namespace script_system_collisions {
using namespace script_composition;
using script_lifecycle::identifier;
inline constexpr Symbol registration{identifier("system"),identifier("register")};

struct Registration {std::string system;const Export* function;};
// An autoexec whose only work is one system::register call with a constant
// name; every other relocation in it refers to the script's own functions.
inline std::optional<Registration> registration_autoexec(const Script& script,const Export& e) {
    if(!(e.flags&2) || e.params)return {};
    std::optional<uint32_t> call;
    for(const auto& import:script.imports)for(const auto ref:import.refs) {
        if(ref<e.begin || ref>=e.end)continue;
        if(import.symbol==registration && import.params==4 && import.flags==2) {
            if(call)return {};
            call=ref;
        } else if(!script.exports.contains(import.symbol) || (import.flags&15)!=1)return {};
    }
    if(!call)return {};
    const String* name=nullptr;uint32_t at=0;
    for(const auto& text:script.strings)for(const auto ref:text.refs) {
        if(ref<e.begin || ref>=e.end)continue;
        if(ref>*call)return {};
        if(!name || ref>at){name=&text;at=ref;}
    }
    if(!name || name->text.empty())return {};
    std::string system=name->text;
    for(auto& c:system)c=static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return Registration{std::move(system),&e};
}

inline Result resolve(const std::vector<Source>& sources) {
    Result result;
    struct Entry {size_t source;std::string provider;size_t rank;size_t record;std::string script;};
    // (VM suffix, system name) -> provider registrations; engine registrations
    // leave a group to native behavior.
    std::map<std::pair<std::string,std::string>,std::vector<Entry>> groups;
    std::set<std::pair<std::string,std::string>> engine;
    std::map<std::string,std::set<std::string>> included; // suffix -> included script names
    for(size_t i=0;i<sources.size();++i) {
        const auto& source=sources[i];
        if(!source.active || (!source.name.ends_with(".gsc") && !source.name.ends_with(".csc")))continue;
        const auto suffix=source.name.substr(source.name.size()-4);
        try {
            const Script script(source.bytes);
            for(auto include:script.includes) {
                if(!include.ends_with(".gsc") && !include.ends_with(".csc"))include+=suffix;
                included[suffix].insert(include);
            }
            const bool owned=!source.metadata_only && !source.provider.empty();
            if(owned)script.unlinked();
            for(const auto& [_,e]:script.exports)if(const auto found=registration_autoexec(script,e)) {
                const std::pair key{suffix,found->system};
                if(owned)groups[key].push_back({i,source.provider,source.rank,e.record,source.name});
                else engine.insert(key);
            }
        } catch(const std::exception&) {}
    }
    std::map<size_t,Bytes> edits;
    for(auto& [key,entries]:groups) {
        std::set<std::string> providers;for(const auto& entry:entries)providers.insert(entry.provider);
        if(providers.size()<2 || engine.contains(key))continue;
        const auto best=std::min_element(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.rank<b.rank;});
        // One script per provider and a winner the VM's graph includes; never
        // leave a VM with no registration for a system some script wanted.
        const auto winner=best->provider;
        if(std::count_if(entries.begin(),entries.end(),[&](const auto& e){return e.provider==winner;})!=1)continue;
        if(!included[key.first].contains(best->script)) {
            result.diagnostics.push_back("System registration "+key.second+" ("+key.first+") left native: winning "+best->script+" is not included");
            continue;
        }
        for(const auto& entry:entries)if(entry.provider!=winner) {
            auto& bytes=edits.try_emplace(entry.source,Bytes(sources[entry.source].bytes.begin(),sources[entry.source].bytes.end())).first->second;
            bytes[entry.record+17]&=static_cast<unsigned char>(~2u);
            result.diagnostics.push_back("System registration "+key.second+" ("+key.first+") keeps provider "+winner+" "+best->script+
                "; lower-priority "+entry.provider+" "+entry.script+" no longer autoexecs it");
        }
    }
    for(auto& [i,bytes]:edits)try {
        const Script check(bytes);check.unlinked();
        result.outputs.push_back({sources[i].name,std::move(bytes),0,0});
    } catch(const std::exception& error) {
        result.diagnostics.push_back("System registration edit refused for "+sources[i].name+": "+error.what());
    }
    return result;
}
}
