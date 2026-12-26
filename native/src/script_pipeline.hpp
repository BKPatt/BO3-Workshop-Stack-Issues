#pragma once
#include "script_composition.hpp"
#include "script_statement_composition.hpp"
#include "script_system_startup.hpp"
#include "script_initialization_includes.hpp"
#include "script_lifecycle.hpp"
#include "script_arity.hpp"
#include "script_class_registry.hpp"
#include "script_callback_registry.hpp"
#include "script_vm_pairing.hpp"
#include "script_system_presence.hpp"
#include "script_system_collisions.hpp"

// One ordered, transactional run of every general script transform over the
// selected providers' fresh sources. Each pass sees the previous passes'
// outputs; nothing is published unless the caller commits the final result.
// No provider IDs or script fingerprints select behavior here.
namespace script_pipeline {
using script_composition::Source;
using script_composition::Result;
using script_composition::View;

inline void adopt(std::vector<Source>& inputs,const Result& pass) {
    for(const auto& output:pass.outputs)for(auto& input:inputs)if(input.active && input.name==output.name) {
        input.bytes=output.bytes;
        if(!output.call_providers.empty())input.call_providers=output.call_providers;
    }
}
inline void absorb(Result& into,Result&& pass,bool replace_bytes) {
    for(auto& output:pass.outputs) {
        const auto found=std::find_if(into.outputs.begin(),into.outputs.end(),[&](const auto& item){return item.name==output.name;});
        if(found==into.outputs.end())into.outputs.push_back(std::move(output));
        else {
            if(replace_bytes)found->bytes=std::move(output.bytes);
            found->functions+=output.functions;found->includes+=output.includes;
        }
    }
    for(auto& [name,providers]:pass.donors)into.donors[name].merge(providers);
    into.diagnostics.insert(into.diagnostics.end(),pass.diagnostics.begin(),pass.diagnostics.end());
}
// `stock` holds the base game's revisions of each script name, for same-named
// replacement composition. `inputs` keep their own storage alive meanwhile.
// `stock_names`, when known, lists every script name with a loaded base-game
// revision; other names shared by providers are custom (see script_arity).
inline Result run(std::vector<Source> inputs,const std::map<std::string,std::vector<View>>& stock,
    const std::set<std::string>* stock_names=nullptr) {
    // Provider bytes before any pass, for pass ownership checks.
    std::map<std::string,View> pristine;
    for(const auto& input:inputs)if(input.active && !input.metadata_only)pristine.emplace(input.name,input.bytes);
    auto startup=script_system_startup::resolve(inputs);adopt(inputs,startup);
    // A composed call that the argument pass cannot give its provider's own
    // copy binds the winner's function. When the composed script already
    // makes that call (`init();` from two providers' same template), running
    // it again initializes the winner twice, e.g. registers its clientfields
    // twice. Compose once more, treating those calls as the winner's own.
    const auto staged=inputs;
    script_arity::ProviderScripts winner_bound;
    Result statements,initialization,lifecycle,arity;
    for(size_t round=0;;++round) {
        inputs=staged;
        statements=script_statement_composition::resolve(inputs,stock,pristine,stock_names,&winner_bound);adopt(inputs,statements);
        initialization=script_initialization_includes::resolve(inputs);adopt(inputs,initialization);
        lifecycle=script_lifecycle::restore_empty(inputs);adopt(inputs,lifecycle);
        script_arity::ProviderScripts refused;
        arity=script_arity::resolve(inputs,stock_names,&refused);adopt(inputs,arity);
        const auto before=winner_bound.size();
        winner_bound.insert(refused.begin(),refused.end());
        if(winner_bound.size()==before || round>=3)break;
    }
    auto classes=script_class_registry::resolve(inputs);adopt(inputs,classes);
    auto result=script_composition::resolve(inputs);
    // Earlier outputs that the final resolver did not rewrite are still owed.
    for(auto prior:{&classes,&arity,&lifecycle,&initialization,&statements,&startup})absorb(result,std::move(*prior),false);
    auto callback_inputs=inputs;
    for(const auto& output:result.outputs)for(auto& input:callback_inputs)
        if(input.active && input.name==output.name)input.bytes=output.bytes;
    absorb(result,script_callback_registry::resolve(callback_inputs),true);
    // Pairing mirrors server dependency edges into the client graph, using the
    // post-transform bytes. Engine-owned linked scripts stay metadata anchors.
    std::vector<script_vm_pairing::Source> pairing;
    for(const auto& input:inputs)if(input.active)pairing.push_back({input.name,input.provider,input.rank,input.bytes,true});
    for(const auto& output:result.outputs)for(auto& input:pairing)if(input.name==output.name)input.bytes=output.bytes;
    absorb(result,script_vm_pairing::resolve(pairing),true);
    // Last: its guards jump to code appended after the function, which the
    // earlier passes' control-flow walks would refuse.
    auto presence_inputs=inputs;
    for(const auto& output:result.outputs)for(auto& input:presence_inputs)
        if(input.active && input.name==output.name)input.bytes=output.bytes;
    absorb(result,script_system_presence::resolve(presence_inputs),true);
    // Same-named system registrations from different providers follow the
    // load order on both VMs. Only an autoexec flag changes.
    auto collision_inputs=inputs;
    for(const auto& output:result.outputs)for(auto& input:collision_inputs)
        if(input.active && input.name==output.name)input.bytes=output.bytes;
    absorb(result,script_system_collisions::resolve(collision_inputs),true);
    return result;
}
}
