#pragma once
#include "script_composition.hpp"

namespace script_arity {
using namespace script_composition;

// Two unlinked copies of one export are the same function when their bytecode
// matches with every relocation operand masked, and the relocations name the
// same imports and string texts at the same offsets. A different alignment
// counts as different; that only ever selects the caller's own copy.
inline bool same_function(const Script& a,const Export& ea,const Script& b,const Export& eb) {
    if(((ea.begin^eb.begin)&15) || ea.params!=eb.params || ea.flags!=eb.flags)return false;
    using Relocation=std::tuple<size_t,int,std::string,uint32_t,uint32_t,uint8_t,uint8_t>;
    const auto canonical=[](const Script& s,const Export& e,std::vector<Relocation>& relocations) {
        Bytes code(s.bytes.begin()+e.begin,s.bytes.begin()+e.end);
        const auto mask=[&](size_t at,size_t size){for(auto k=at;k<at+size;++k)if(k>=e.begin && k<e.end)code[k-e.begin]=0;};
        for(const auto& x:s.imports)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end) {
            // Argument byte (calls) and the aligned 8-byte linker slot.
            const auto slot=(x.flags&15)==1?aligned(ref+2,8):aligned(ref+3,8);
            mask(ref+2,slot+8-(ref+2));
            relocations.emplace_back(ref-e.begin,0,std::string(),x.symbol.first,x.symbol.second,x.params,x.flags);
        }
        for(const auto& x:s.strings)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end) {
            mask(ref,4);relocations.emplace_back(ref-e.begin,1,x.text,0u,0u,uint8_t{},uint8_t{});
        }
        for(const auto& x:s.developer_strings)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end) {
            mask(ref,4);relocations.emplace_back(ref-e.begin,2,std::string(),0u,0u,uint8_t{},uint8_t{});
        }
        while(!code.empty() && !code.back())code.pop_back();
        std::sort(relocations.begin(),relocations.end());
        return code;
    };
    std::vector<Relocation> ra,rb;
    return canonical(a,ea,ra)==canonical(b,eb,rb) && ra==rb;
}
// The function and every same-file helper it reaches through local calls.
inline bool same_closure(const Script& a,const Script& b,Symbol root) {
    std::set<Symbol> seen;std::vector<Symbol> pending{root};
    while(!pending.empty()) {
        const auto symbol=pending.back();pending.pop_back();
        if(!seen.insert(symbol).second)continue;
        if(seen.size()>4096)return false;
        const auto ea=a.exports.find(symbol),eb=b.exports.find(symbol);
        if(ea==a.exports.end() || eb==b.exports.end() || !same_function(a,ea->second,b,eb->second))return false;
        for(const auto& x:b.imports)if((x.flags&0x20) && b.exports.contains(x.symbol) &&
            std::any_of(x.refs.begin(),x.refs.end(),[&](auto ref){return ref>=eb->second.begin && ref<eb->second.end;}))pending.push_back(x.symbol);
    }
    return true;
}

// A native import with more arguments than the selected export does not link.
// Keep that export (and all compatible callers) intact. An incompatible caller
// can use a separate, checked copy of the first compatible provider function.
// This is not permission to change an export's declared arity or discard args.
//
// With `stock_names`, the same separate copy also serves a provider whose call
// binds to another provider's export in a script name the base game does not
// load (two mods shipping the same custom script path), when the caller's own
// provider ships that script and its function differs. Each mod alone always
// ran its own copy. Stock script names keep normal priority: a replacement of
// a base-game script is meant to apply to every caller. So does a script with
// an initializer in either copy: it is a system whose one live instance (and
// the state its initializer set up) belongs to the winner.
inline bool has_initializer(const Script& script) {
    return std::any_of(script.exports.begin(),script.exports.end(),[](const auto& e){return (e.second.flags&2)!=0;});
}
// `provider`'s own copy of the custom script `bound` (another provider's live
// copy) whose function the call runs instead: its index, or sources.size()
// when the call keeps the live function.
inline size_t own_copy(const std::vector<Source>& sources,const std::map<size_t,Script>& parsed,size_t bound,
    const std::string& provider,const Import& call,const std::set<std::string>& stock_names) {
    if(!parsed.contains(bound) || sources[bound].metadata_only || sources[bound].provider.empty() || sources[bound].provider==provider ||
       stock_names.contains(sources[bound].name) || has_initializer(parsed.at(bound)))return sources.size();
    for(size_t i=0;i<sources.size();++i)if(parsed.contains(i) && !sources[i].active && !sources[i].metadata_only &&
        sources[i].provider==provider && sources[i].name==sources[bound].name) {
        const auto& donor=parsed.at(i);const auto e=donor.exports.find(call.symbol);
        if(e==donor.exports.end() || (e->second.flags&6) || !accepts(e->second,call) || has_initializer(donor))continue;
        return same_closure(parsed.at(bound),donor,call.symbol)?sources.size():i;
    }
    return sources.size();
}
// (provider, script name) pairs. See resolve below.
using ProviderScripts=std::set<std::pair<std::string,std::string>>;
struct PairedCopy {std::string provider,name,paired;auto operator<=>(const PairedCopy&) const=default;};
inline Result resolve_pass(const std::vector<Source>& sources,const std::set<std::string>* stock_names,
    const ProviderScripts& forbidden,std::map<std::pair<std::string,std::string>,size_t>& copied,std::set<PairedCopy>& dependent) {
    Result result;
    std::map<std::string,size_t> active;
    std::set<std::string> ambiguous;
    std::set<Symbol> symbols;
    std::map<size_t,Script> parsed;
    std::map<size_t,Bytes> changed;
    std::map<size_t,size_t> counts;
    for(size_t i=0;i<sources.size();++i)try {
        const auto& script=parsed.emplace(i,Script(sources[i].bytes)).first->second;
        for(const auto& [symbol,_]:script.exports)symbols.insert(symbol);
        for(const auto& call:script.imports)symbols.insert(call.symbol);
        if(sources[i].active && !active.emplace(sources[i].name,i).second)ambiguous.insert(sources[i].name);
    } catch(const std::exception&) {}
    for(const auto& name:ambiguous)active.erase(name);
    using Key=std::tuple<size_t,size_t,Symbol>;
    std::map<Key,Symbol> aliases;
    size_t attempts=0;
    for(const auto& [name,caller]:active) {
        if(sources[caller].metadata_only)continue;
        // Metadata offsets remain valid until this caller itself receives an
        // appended dependency. Reparse before each import transaction.
        size_t ordinal=0;
        while(true) {
            const auto& consumer=parsed.at(caller);
            if(ordinal>=consumer.imports.size())break;
            const auto call=consumer.imports[ordinal++];
            if(call.refs.empty() || (call.flags&0x20))continue;
            const bool reference=(call.flags&15)==1;
            std::vector<size_t> scope{caller};
            for(auto include:consumer.includes) {
                if(!include.ends_with(".gsc") && !include.ends_with(".csc"))include+=name.ends_with(".csc")?".csc":".gsc";
                if(const auto found=active.find(include);found!=active.end() &&
                    std::find(scope.begin(),scope.end(),found->second)==scope.end())scope.push_back(found->second);
            }
            size_t owner=sources.size(),bound=sources.size();
            for(const auto i:scope) {
                const auto& script=parsed.at(i);const auto e=script.exports.find(call.symbol);
                if(e!=script.exports.end() && (i==caller || !(e->second.flags&4))) {
                    if(accepts(e->second,call)){bound=i;break;}
                    if(owner==sources.size())owner=i;
                }
            }
            // The calling provider: the script's own, unless a composition
            // pass copied this call (every reference) from another provider.
            const std::string* calling=&sources[caller].provider;
            if(const auto& tags=sources[caller].call_providers;!tags.empty()) {
                const std::string* tagged=nullptr;bool uniform=true;
                for(const auto ref:call.refs) {
                    const auto tag=tags.find(ref);
                    if(tag==tags.end() || (tagged && *tagged!=tag->second)){uniform=false;break;}
                    tagged=&tag->second;
                }
                // It runs that provider's own copy only while that provider
                // also runs its own code on the paired VM (.gsc/.csc): its
                // script there is the live one, it ships none, or its calls
                // there run its own copy too. Otherwise this VM alone would run
                // that provider's code, e.g. register the client half of a
                // clientfield that the server never registers; bind as an
                // ordinary call instead.
                if(uniform && tagged && bound!=sources.size() && *tagged!=sources[caller].provider) {
                    auto paired=sources[bound].name;
                    if(paired.ends_with(".csc") || paired.ends_with(".gsc"))paired[paired.size()-3]=paired.ends_with(".csc")?'g':'c';
                    const auto peer=active.find(paired);
                    const bool ships=paired!=sources[bound].name && std::any_of(sources.begin(),sources.end(),
                        [&](const Source& s){return s.provider==*tagged && s.name==paired;});
                    if(!ships || (peer!=active.end() && sources[peer->second].provider==*tagged))calling=tagged;
                    else if(!forbidden.contains({*tagged,sources[bound].name})) {
                        calling=tagged;dependent.insert({*tagged,sources[bound].name,paired});
                    }
                    else result.diagnostics.push_back(name+" donated call "+std::to_string(call.symbol.first)+":"+std::to_string(call.symbol.second)+
                        " binds the winner: provider "+*tagged+" does not run "+paired);
                } else if(uniform && tagged)calling=tagged;
            }
            // The caller's own provider copy of a shared custom script.
            const size_t own=bound!=sources.size() && stock_names && bound!=caller?
                own_copy(sources,parsed,bound,*calling,call,*stock_names):sources.size();
            if(own==sources.size() && (reference || bound!=sources.size() || owner==sources.size()))continue;
            try {
                require(++attempts<=1024,"Argument adapter budget exhausted");
                const auto target=own==sources.size()?owner:bound;
                require(!sources[target].metadata_only,"Cannot adapt metadata-only engine export");
                consumer.unlinked();parsed.at(target).unlinked();
                std::vector<size_t> candidates;
                if(own!=sources.size())candidates.push_back(own);
                else for(size_t i=0;i<sources.size();++i)if(parsed.contains(i) && !sources[i].active && !sources[i].metadata_only && !sources[i].provider.empty() && sources[i].name==sources[target].name) {
                    const auto& donor=parsed.at(i);const auto e=donor.exports.find(call.symbol);
                    if(e!=donor.exports.end() && !(e->second.flags&6) && accepts(e->second,call))candidates.push_back(i);
                }
                require(!candidates.empty(),"No compatible provider export for argument count");
                std::sort(candidates.begin(),candidates.end(),[&](auto a,auto b){return std::tie(sources[a].rank,a)<std::tie(sources[b].rank,b);});
                const auto donor=candidates.front();
                require(candidates.size()==1 || sources[candidates[1]].rank!=sources[donor].rank,"Ambiguous argument adapter provider");
                const Key key{target,donor,call.symbol};
                auto transaction=changed;
                Symbol alias{};
                std::set<Symbol> reserved;
                std::map<Key,Symbol> new_aliases;
                size_t added=0;
                if(const auto existing=aliases.find(key);existing!=aliases.end())alias=existing->second;
                else {
                    const auto& original=parsed.at(donor);original.unlinked();
                    // Local helpers share a private implementation contract.
                    // Keep the entire reachable local closure together; even a
                    // same-arity helper can have different provider semantics.
                    std::set<Symbol> closure;
                    std::vector<Symbol> pending{call.symbol};
                    while(!pending.empty()) {
                        const auto symbol=pending.back();pending.pop_back();
                        if(!closure.insert(symbol).second)continue;
                        require(closure.size()<=4096,"Argument adapter local closure budget exhausted");
                        const auto body=inspect_body(original,original.exports.at(symbol));
                        for(const auto& dependency:original.imports)if((dependency.flags&0x20) &&
                            std::any_of(dependency.refs.begin(),dependency.refs.end(),[&](auto ref){return body.calls.contains(ref);})) {
                            const auto helper=original.exports.find(dependency.symbol);
                            if(helper==original.exports.end())continue; // Native builtin.
                            require(accepts(helper->second,dependency),"Provider local helper has incompatible arguments");
                            pending.push_back(dependency.symbol);
                        }
                    }
                    uint32_t seed=2166136261u;
                    const auto mix=[&](unsigned char c){seed=(seed^c)*16777619u;};
                    for(const auto c:sources[donor].name)mix(static_cast<unsigned char>(c));mix(0);
                    for(const auto c:sources[donor].provider)mix(static_cast<unsigned char>(c));mix(0);
                    for(const auto c:sources[donor].bytes)mix(c);
                    Bytes renamed(sources[donor].bytes.begin(),sources[donor].bytes.end());
                    std::map<Symbol,Symbol> names;
                    for(const auto symbol:closure) {
                        uint32_t hash=seed;
                        for(const auto n:{symbol.first,symbol.second})for(unsigned shift=0;shift<32;shift+=8)hash=(hash^static_cast<unsigned char>(n>>shift))*16777619u;
                        const Symbol next{0xb035a817u,hash};
                        const Key local_key{target,donor,symbol};
                        const auto prior=aliases.find(local_key);
                        require((!symbols.contains(next) || (prior!=aliases.end() && prior->second==next)) && reserved.insert(next).second,"Argument adapter symbol collision");
                        new_aliases[local_key]=next;
                        names[symbol]=next;const auto& e=original.exports.at(symbol);
                        put32(renamed,e.record+8,next.second);put32(renamed,e.record+12,next.first);
                    }
                    alias=names.at(call.symbol);
                    for(const auto& dependency:original.imports)if(const auto found=names.find(dependency.symbol);found!=names.end()) {
                        put32(renamed,dependency.record,found->second.second);put32(renamed,dependency.record+4,found->second.first);
                    }
                    auto inputs=sources;
                    for(const auto& [i,data]:transaction)inputs[i].bytes=data;
                    inputs[donor].bytes=renamed;
                    auto composed=script_composition::resolve(inputs,{{sources[target].name,{alias}}},false);
                    const auto root=std::find_if(composed.outputs.begin(),composed.outputs.end(),[&](const auto& x){return x.name==sources[target].name && Script(x.bytes).exports.contains(alias);});
                    if(root==composed.outputs.end()) {
                        const auto failure=std::find_if(composed.diagnostics.begin(),composed.diagnostics.end(),[&](const auto& x){return x.starts_with(sources[target].name+" lifecycle:");});
                        throw std::runtime_error("Argument adapter dependency closure refused"+(failure==composed.diagnostics.end()?std::string():": "+*failure));
                    }
                    for(auto& output:composed.outputs) {
                        const auto i=active.at(output.name);added+=output.functions;
                        transaction[i]=std::move(output.bytes);
                    }
                    require(Script(transaction.at(target)).exports.contains(alias),"Argument adapter export missing");
                }
                if(!transaction.contains(caller))transaction[caller]=Bytes(sources[caller].bytes.begin(),sources[caller].bytes.end());
                auto& rewritten=transaction.at(caller);
                const Script final_caller(rewritten);
                // Appending exports can move import records; their ordinal and
                // original references must still describe this exact call.
                require(ordinal<=final_caller.imports.size(),"Argument adapter caller changed");
                const auto& final_call=final_caller.imports[ordinal-1];
                require(final_call.symbol==call.symbol && final_call.refs==call.refs && final_call.params==call.params,"Argument adapter import changed");
                put32(rewritten,final_call.record,alias.second);put32(rewritten,final_call.record+4,alias.first);
                changed=std::move(transaction);aliases.insert(new_aliases.begin(),new_aliases.end());aliases[key]=alias;
                symbols.insert(reserved.begin(),reserved.end());counts[target]+=added;
                for(const auto& [i,data]:changed)parsed.insert_or_assign(i,Script(data));
                if(own!=sources.size()) {
                    ++copied[{sources[own].provider,sources[target].name}];
                    result.diagnostics.push_back(name+" provider copy: "+sources[target].name+" symbol "+
                        std::to_string(call.symbol.first)+":"+std::to_string(call.symbol.second)+" uses provider "+sources[own].provider);
                }
            } catch(const std::exception& error) {
                result.diagnostics.push_back(name+(own==sources.size()?" argument adapter: ":" provider copy: ")+error.what());
            }
        }
    }
    for(auto& [i,data]:changed)result.outputs.push_back({sources[i].name,std::move(data),counts[i],0});
    return result;
}
// A donated call whose provider lost both halves of a custom .gsc/.csc pair
// runs that provider's copy only if the provider's calls into the other half
// got its copy as well. Each refusal is final, so this settles in a few passes.
// `winner_bound`, when given, receives the (provider, script) pairs whose
// donated calls bind the winner instead.
inline Result resolve(const std::vector<Source>& sources,const std::set<std::string>* stock_names=nullptr,
    ProviderScripts* winner_bound=nullptr) {
    ProviderScripts forbidden;
    while(true) {
        std::map<std::pair<std::string,std::string>,size_t> copied;std::set<PairedCopy> dependent;
        auto result=resolve_pass(sources,stock_names,forbidden,copied,dependent);
        bool changed=false;
        for(const auto& item:dependent)
            if(!copied.contains({item.provider,item.paired}) && forbidden.insert({item.provider,item.name}).second)changed=true;
        if(!changed) {
            if(winner_bound)*winner_bound=forbidden;
            return result;
        }
    }
}
}
