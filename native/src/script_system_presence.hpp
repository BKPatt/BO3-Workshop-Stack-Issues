#pragma once
#include "script_composition.hpp"
#include "script_lifecycle.hpp"
#include "script_opcode_semantics.hpp"

// Stock system::ignore(name) records a disabled placeholder in
// level.system_funcs[name] so a later registration of that system is skipped.
// A mod that detects a running system with isdefined(level.system_funcs[name])
// cannot tell such a placeholder from the real system. Alone, a mod only sees
// its own ignore calls; in a stack another mod's ignore call makes the
// detector fire (for example a guard that ends the game when it sees a script
// injector it believes is loaded).
//
// When a different selected provider calls system::ignore, each presence test
// in a provider's active script also requires the record not to be ignored.
// The stock owner of the contract, scripts without such a provider, and tests
// whose key is not a plain cached local are left unchanged. No provider IDs or
// script fingerprints select this.
namespace script_system_presence {
using namespace script_composition;
namespace ops = script_opcode_semantics;
using script_lifecycle::identifier;
inline constexpr Symbol ignore_call{identifier("system"),identifier("ignore")};
inline constexpr uint32_t system_funcs=identifier("system_funcs");
inline constexpr uint32_t ignore_field=identifier("ignore");

inline bool contract_owner(std::string_view name) {
    return name=="scripts/shared/system_shared.gsc" || name=="scripts/shared/system_shared.csc";
}
inline bool calls_ignore(const Script& script) {
    for(const auto& call:script.imports)if(call.symbol==ignore_call && !call.refs.empty())return true;
    return false;
}

struct Site { size_t push,after; };
// Presence tests in one function: [cached local][level.system_funcs][EvalArray][IsDefined],
// with no branch landing after the first instruction of the window.
inline std::vector<Site> sites(const Script& script,const Export& e) {
    const auto b=script.bytes;auto walked=e;walked.flags=0;
    const auto body=inspect_body(script,walked,true);
    std::vector<Site> found;
    for(const auto at:body.instructions) {
        if(!ops::is(ops::eval_local_cached,read16(b,at)))continue;
        const size_t field=at+4;
        if(!body.instructions.contains(offset(field)) || !ops::is(ops::eval_level_field,read16(b,field)))continue;
        const auto hash=aligned(field+2,4);
        if(hash+4>b.size() || read32(b,hash)!=system_funcs)continue;
        const auto array=hash+4,defined=array+2;
        if(!body.instructions.contains(offset(array)) || !ops::is(ops::eval_array,read16(b,array)))continue;
        if(!body.instructions.contains(offset(defined)) || !ops::is(ops::is_defined,read16(b,defined)))continue;
        if(body.targets.contains(offset(field)) || body.targets.contains(offset(array)) || body.targets.contains(offset(defined)))continue;
        found.push_back({at,defined+2});
    }
    return found;
}

// Returns the rewritten script, or nothing when it has no eligible test.
inline std::optional<Bytes> rewrite(View source,size_t* rewritten=nullptr) {
    const Script script(source);script.unlinked();
    std::vector<Site> all;
    for(const auto& [_,e]:script.exports) { auto found=sites(script,e);all.insert(all.end(),found.begin(),found.end()); }
    if(all.empty())return std::nullopt;
    Bytes out(source.begin(),source.end());
    const auto op=[&](uint16_t value){ out.resize(aligned(out.size(),2));const auto at=out.size();out.resize(at+2);put16(out,at,value); };
    const auto field=[&](uint16_t value,uint32_t hash){ op(value);out.resize(aligned(out.size(),4));append32(out,hash); };
    const auto branch=[&](uint16_t value){ op(value);const auto at=out.size();out.resize(at+2);return at; };
    const auto link=[&](size_t operand,size_t destination) {
        const auto delta=int64_t(destination)-int64_t(operand+2);
        require(delta>=INT16_MIN && delta<=INT16_MAX,"Presence guard branch out of range");
        put16(out,operand,static_cast<uint16_t>(static_cast<int16_t>(delta)));
    };
    size_t count=0;
    for(const auto& site:all) {
        out.resize(aligned(out.size(),16));const auto stub=out.size();
        const auto entry=int64_t(stub)-int64_t(site.push+4);
        if(entry<INT16_MIN || entry>INT16_MAX) { out.resize(stub);continue; }
        const auto record=[&]{
            out.insert(out.end(),source.begin()+site.push,source.begin()+site.push+4); // Same cached local.
            field(ops::emit_eval_level_field,system_funcs);op(ops::emit_eval_array);
        };
        record();op(ops::emit_is_defined);const auto absent=branch(ops::emit_jump_on_false);
        record();op(ops::emit_cast_field_object);field(ops::emit_eval_field,ignore_field);op(ops::emit_is_defined);
        const auto unflagged=branch(ops::emit_jump_on_false);
        record();op(ops::emit_cast_field_object);field(ops::emit_eval_field,ignore_field);
        const auto ignored=branch(ops::emit_jump_on_true);
        const auto present=out.size();op(ops::emit_get_byte);out.push_back(1);out.resize(aligned(out.size(),2));
        const auto back_present=branch(ops::emit_jump);
        const auto missing=out.size();op(ops::emit_get_zero);const auto back_missing=branch(ops::emit_jump);
        try {
            link(absent,missing);link(unflagged,present);link(ignored,missing);
            link(back_present,site.after);link(back_missing,site.after);
        } catch(const std::exception&) { out.resize(stub);continue; }
        put16(out,site.push,ops::emit_jump);put16(out,site.push+2,static_cast<uint16_t>(static_cast<int16_t>(entry)));
        ++count;
    }
    if(!count)return std::nullopt;
    put32(out,48,offset(out.size()-script.code_begin));
    (void)Script(out);
    if(rewritten)*rewritten=count;
    return out;
}

inline Result resolve(const std::vector<Source>& inputs) {
    Result result;
    std::set<std::string> ignorers;
    for(const auto& input:inputs)if(input.active && !input.metadata_only && !input.provider.empty()) {
        try { if(calls_ignore(Script(input.bytes)))ignorers.insert(input.provider); } catch(const std::exception&) {}
    }
    if(ignorers.empty())return result;
    for(const auto& input:inputs) {
        if(!input.active || input.metadata_only || input.provider.empty() || contract_owner(input.name))continue;
        if(std::none_of(ignorers.begin(),ignorers.end(),[&](const auto& p){return p!=input.provider;}))continue;
        // Only scripts that name the field at all can test it; skip the rest unparsed.
        constexpr std::array<unsigned char,4> field{system_funcs&0xff,(system_funcs>>8)&0xff,(system_funcs>>16)&0xff,system_funcs>>24};
        if(std::search(input.bytes.begin(),input.bytes.end(),field.begin(),field.end())==input.bytes.end())continue;
        try {
            size_t count=0;
            if(auto out=rewrite(input.bytes,&count)) {
                result.diagnostics.push_back("System presence tests honor ignore: "+input.name+" sites="+std::to_string(count));
                result.outputs.push_back({input.name,std::move(*out),0,0});
            }
        } catch(const std::exception& error) {
            result.diagnostics.push_back("System presence rewrite refused for "+input.name+": "+error.what());
        }
    }
    return result;
}
}
