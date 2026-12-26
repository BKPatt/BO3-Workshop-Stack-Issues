#pragma once
#include "script_lifecycle.hpp"

namespace script_system_startup {
using namespace script_composition;
using script_lifecycle::identifier;
inline const Import& import_at(const Script& script,size_t ref) {
    for(const auto& call:script.imports)
        if(std::find(call.refs.begin(),call.refs.end(),ref)!=call.refs.end())return call;
    throw std::runtime_error("Startup call has no relocation");
}
struct Prefix {size_t begin{},end{};std::vector<Import> calls;};
// Only lift unconditional, zero-argument external calls which precede the
// stock callback registrations. Arbitrary initializer bodies remain untouched.
inline Prefix prefix(const Script& script) {
    const auto found=script.exports.find({identifier("clientids"),identifier("__init__")});
    require(found!=script.exports.end(),"Clientids system initializer missing");
    const auto& e=found->second;script.unlinked();
    require(!e.params && !e.flags && opcode(read16(script.bytes,e.begin))==Op::parameters,"Changed system initializer signature");
    const auto body=inspect_body(script,e);
    size_t p=e.begin+2;Prefix result{p,p,{}};
    while(p+4<e.end && opcode(read16(script.bytes,p))==Op::pre_call && opcode(read16(script.bytes,p+2))==Op::call) {
        const auto& call=import_at(script,p+2);
        require(call.flags==2 && !call.params,"Initializer prefix is not an external zero-argument call");
        auto end=aligned(p+5,8)+8;
        require(end+2<=e.end && opcode(read16(script.bytes,end))==Op::discard,"Initializer return value is used");
        auto copy=call;copy.refs={offset(p+2)};result.calls.push_back(std::move(copy));p=end+2;
    }
    result.end=p;
    // The remainder must be stock callback wiring. This proves moving the
    // prefix cannot cross a condition, wait, local-state dependency or cleanup.
    size_t callbacks=0;
    while(p+4<e.end && opcode(read16(script.bytes,p))==Op::pre_call && opcode(read16(script.bytes,p+2))==Op::function_ref) {
        const auto& function=import_at(script,p+2);
        require(function.flags==0x21 && !function.params && function.symbol.first==identifier("clientids"),"Unexpected system callback target");
        p=aligned(p+4,8)+8;
        require(p+2<e.end && opcode(read16(script.bytes,p))==Op::call,"Missing callback registration");
        const auto& call=import_at(script,p);
        require(call.flags==2 && call.params==1 && call.symbol.first==identifier("callback") &&
            (call.symbol.second==identifier("on_start_gametype") || call.symbol.second==identifier("on_connect") ||
             call.symbol.second==identifier("on_spawned")),"Unexpected callback registration");
        p=aligned(p+3,8)+8;
        require(p+2<=e.end && opcode(read16(script.bytes,p))==Op::discard,"Callback return value is used");
        p+=2;++callbacks;
    }
    require(callbacks && (read16(script.bytes,p)==0x10 || read16(script.bytes,p)==0x2010),"Unsupported system initialization flow");
    require(body.calls.size()==result.calls.size()+callbacks*2 && body.strings.empty(),"Unexpected startup relocations");
    return result;
}
// An active script that calls system::ignore and names the clientids system.
inline bool ignores_clientids(const std::vector<Source>& sources) {
    const Symbol ignore{identifier("system"),identifier("ignore")};
    for(const auto& source:sources)if(source.active && !source.metadata_only && source.name.ends_with(".gsc"))try {
        const Script script(source.bytes);
        if(std::none_of(script.imports.begin(),script.imports.end(),[&](const Import& call){return call.symbol==ignore;}))continue;
        if(std::any_of(script.strings.begin(),script.strings.end(),[](const String& value){return value.text=="clientids";}))return true;
    } catch(const std::exception&) {}
    return false;
}
inline Result resolve(const std::vector<Source>& sources) {
    Result result;
    constexpr std::string_view name="scripts/zm/gametypes/_clientids.gsc";
    try {
        const Source* winner=nullptr;std::map<std::string,const Source*> active;
        for(const auto& source:sources)if(source.active) {
            require(active.emplace(source.name,&source).second,"Ambiguous active script");
            if(source.name==name)winner=&source;
        }
        if(!winner || winner->provider.empty() || winner->metadata_only)return result;
        const Script script(winner->bytes);
        // A generated autoexec marker makes repeated idle passes idempotent.
        const Symbol marker{identifier("bo3stack_systems"),identifier("registrations")};
        if(script.exports.contains(marker))return result;
        const auto original=prefix(script);
        // The winner's own startup runs as shipped: its initializers already
        // run in its __init__, and some of its callbacks call them again (a
        // second run registers clientfields twice). Only other providers'
        // initializers that the winner does not call are added.
        std::set<Symbol> own;for(const auto& call:original.calls)own.insert(call.symbol);
        struct Init {Symbol symbol;std::string file;};std::map<Symbol,Init> initializers;
        for(const auto& source:sources)if(&source!=winner && source.name==name && !source.metadata_only && !source.provider.empty()) {
            const Script donor(source.bytes);const auto startup=prefix(donor);
            for(const auto& call:startup.calls) {
                if(own.contains(call.symbol))continue;
                std::string binding;
                for(auto file:donor.includes) {
                    if(!file.ends_with(".gsc"))file+=".gsc";
                    const auto target=active.find(file);if(target==active.end())continue;
                    const Script library(target->second->bytes);const auto function=library.exports.find(call.symbol);
                    if(function!=library.exports.end() && !(function->second.flags&4) && accepts(function->second,call)) {
                        require(!(function->second.flags&2) && !function->second.params,"Initializer dependency has an incompatible startup contract");
                        binding=file;break;
                    }
                }
                require(!binding.empty(),"Initializer dependency is unresolved");
                auto [item,inserted]=initializers.emplace(call.symbol,Init{call.symbol,binding});
                require(inserted || item->second.file==binding,"Initializer binding differs between providers");
            }
        }
        // A provider's system::ignore("clientids") would also skip the winner's
        // custom startup; only then does its registration get its own name.
        const bool rename=!original.calls.empty() && ignores_clientids(sources);
        if(initializers.empty() && !rename)return result;
        require(script.exports.size()<UINT16_MAX,"Startup export table full");
        std::vector<std::string> includes{"scripts/shared/system_shared"};
        for(const auto& [_,init]:initializers)includes.push_back(init.file.substr(0,init.file.size()-4));
        // Adding a dependency must preserve every already-resolved external
        // binding in the winning script, including the stock callback setup.
        auto bindings=[&](const std::vector<std::string>& files,const Import& call) {
            if(const auto own=script.exports.find(call.symbol);own!=script.exports.end() && accepts(own->second,call))return std::string(name);
            for(auto file:files) {
                if(!file.ends_with(".gsc"))file+=".gsc";
                const auto source=active.find(file);if(source==active.end())continue;
                const Script target(source->second->bytes);const auto e=target.exports.find(call.symbol);
                if(e!=target.exports.end() && !(e->second.flags&4) && accepts(e->second,call))return file;
            }
            return std::string();
        };
        auto expanded=script.includes;expanded.insert(expanded.end(),includes.begin(),includes.end());
        for(const auto& call:script.imports)if(!(call.flags&0x20)) {
            const auto before=bindings(script.includes,call),after=bindings(expanded,call);
            require(before.empty() || before==after,"Startup include changes a winning binding");
        }
        for(const auto& [_,init]:initializers)
            require(bindings(expanded,Import{init.symbol,0,0,1,{}})==init.file,"Startup initializer would bind to a different ordered export");
        const Import registration{{identifier("system"),identifier("register")},0,4,2,{}};
        const auto registration_bindings=bindings(expanded,registration);
        // Workshop Stack is injected after BO3 has normally linked the
        // frontend.  In that common startup path the stock system_shared
        // source is no longer available as immutable bytecode, even though
        // the engine's active database still owns the linked export.  A
        // missing captured source is therefore different from an unresolved
        // selected provider: selected sources are captured while they are
        // fresh and would be present in `active` here.  Preserve the engine's
        // own linker as the authority for this dependency, while continuing
        // to reject ambiguous or explicitly supplied providers.
        if(registration_bindings.empty())
            require(!active.contains("scripts/shared/system_shared.gsc"),"Engine system registration dependency missing");
        auto out=script_dependencies::merge(winner->bytes,includes);
        const String* system_label=nullptr;uint32_t custom_label=0;
        if(rename) {
            // A custom initializer and its callbacks form one lifecycle that a
            // provider's ignore of the stock clientids system would skip whole.
            // Give this structurally verified custom registration its own name;
            // it still registers once, and the stock ignore remains untouched.
            for(const auto& [_,e]:script.exports)if(e.flags==2 && !e.params && e.end>=e.begin+52) {
                if(opcode(read16(script.bytes,e.begin+8))!=Op::function_ref || opcode(read16(script.bytes,e.begin+32))!=Op::call)continue;
                const auto& callback=import_at(script,e.begin+8);
                const auto& registration_call=import_at(script,e.begin+32);
                if(callback.symbol!=Symbol{identifier("clientids"),identifier("__init__")} || callback.flags!=0x21 || callback.params ||
                   registration_call.symbol!=registration.symbol || registration_call.flags!=2 || registration_call.params!=4)continue;
                auto checked=e;checked.flags=0;const auto body=inspect_body(script,checked);
                require(body.calls.size()==2 && body.strings==std::set<uint32_t>{offset(e.begin+28)},"Changed custom system registration body");
                for(const auto& value:script.strings)if(value.text=="clientids" && value.refs==std::vector<uint32_t>{offset(e.begin+28)}) {
                    require(!system_label,"Ambiguous custom system registration");system_label=&value;
                }
            }
            require(system_label,"Custom system registration could not be isolated");
            custom_label=offset(out.size());constexpr std::string_view label="bo3stack_custom_clientids";
            out.insert(out.end(),label.begin(),label.end());out.push_back(0);
            put32(out,system_label->refs.front(),custom_label);
        }
        struct NewCall {Symbol symbol;uint32_t ref;uint8_t params,flags;};std::vector<NewCall> calls;
        struct NewString {uint32_t text,ref;};std::vector<NewString> strings;
        std::vector<std::pair<Init,uint32_t>> work;
        for(const auto& [_,init]:initializers) {
            const auto text=offset(out.size());
            const auto label="bo3stack_init_"+std::to_string(init.symbol.first)+"_"+std::to_string(init.symbol.second);
            out.insert(out.end(),label.begin(),label.end());out.push_back(0);work.push_back({init,text});
        }
        out.resize(aligned(out.size(),16));const auto entry=offset(out.size());
        auto op=[&](uint16_t value){auto at=out.size();out.resize(at+2);put16(out,at,value);};
        op(0x200d);
        for(const auto& [init,text]:work) {
            op(0x200e);op(0x26a2);op(0x2455); // PreScriptCall; two undefined shutdown callbacks.
            auto ref=offset(out.size());op(0x3949);out.resize(aligned(out.size(),8));append32(out,init.symbol.second);append32(out,0);
            calls.push_back({init.symbol,ref,0,1});
            op(0x303f);out.resize(aligned(out.size(),4));strings.push_back({text,offset(out.size())});append32(out,text);
            ref=offset(out.size());op(0x2cd7);out.push_back(0);out.resize(aligned(out.size(),8));append32(out,registration.symbol.second);append32(out,0);
            calls.push_back({registration.symbol,ref,4,2});op(0x3d83);
        }
        op(0x2010);const auto code_end=offset(out.size());
        out.resize(aligned(out.size(),4));const auto exports=offset(out.size());
        const auto old_exports=read32(script.bytes,32);
        out.insert(out.end(),script.bytes.begin()+old_exports,script.bytes.begin()+old_exports+script.exports.size()*20);
        append32(out,0);append32(out,entry);append32(out,marker.second);append32(out,marker.first);
        out.insert(out.end(),{0,2,0,0});
        const auto imports=offset(out.size());size_t count=0;
        for(const auto& call:script.imports) {
            if(call.refs.empty())continue;++count;
            const auto at=out.size();out.insert(out.end(),script.bytes.begin()+call.record,script.bytes.begin()+call.record+12);
            put16(out,at+8,static_cast<uint16_t>(call.refs.size()));for(auto ref:call.refs)append32(out,ref);
        }
        for(const auto& call:calls) {
            ++count;append32(out,call.symbol.second);append32(out,call.symbol.first);
            out.insert(out.end(),{1,0,call.params,call.flags});append32(out,call.ref);
        }
        require(count<=UINT16_MAX && script.strings.size()+strings.size()<=UINT16_MAX,"Startup relocation table full");
        const auto string_table=offset(out.size());
        out.insert(out.end(),script.bytes.begin()+read32(script.bytes,24),script.bytes.begin()+script.strings_end);
        if(system_label)put32(out,string_table+system_label->record-read32(script.bytes,24),custom_label);
        for(auto value:strings){append32(out,value.text);append32(out,1);append32(out,value.ref);}
        put32(out,32,exports);put16(out,58,static_cast<uint16_t>(script.exports.size()+1));
        put32(out,36,imports);put16(out,60,static_cast<uint16_t>(count));
        put32(out,24,string_table);put16(out,56,static_cast<uint16_t>(script.strings.size()+strings.size()));
        put32(out,48,code_end-offset(script.code_begin));
        const Script final(out);auto generated=final.exports.at(marker);generated.flags=0;
        const auto body=inspect_body(final,generated);
        require(body.calls.size()==calls.size() && body.strings.size()==strings.size(),"Generated startup relocation validation failed");
        (void)inspect_body(final,final.exports.at({identifier("clientids"),identifier("__init__")}));
        result.outputs.push_back({std::string(name),std::move(out),initializers.size(),includes.size()});
    } catch(const std::exception& error) {result.outputs.clear();result.diagnostics.push_back(std::string("System startup refused: ")+error.what());}
    return result;
}
}
