#pragma once
#include "script_lifecycle.hpp"
#include "script_callback_opcodes.hpp"

// The stock perk API is a keyed, first-writer callback registry. Include cycles
// can visit paired scripts in different orders in the two VMs. Give recognized
// paired callers a stable priority without reordering any initializer. Unknown
// callers, changed contracts and callbacks already consumed keep native policy.
namespace script_callback_registry {
using namespace script_composition;
using script_lifecycle::identifier;
inline constexpr Symbol registration{identifier("zm_perks"),identifier("register_perk_clientfields")};
inline constexpr Symbol consumer{identifier("zm_perks"),identifier("perks_register_clientfield")};
inline constexpr Symbol original_consumer{0xb035cb01,0x100};
inline constexpr uint32_t registry=identifier("_custom_perks");
inline constexpr uint32_t locked=identifier("bo3stack_perk_callbacks_consumed");
inline std::array<uint32_t,2> fields(bool client) {
    return {identifier("clientfield_register"),identifier(client?"clientfield_code_callback":"clientfield_set")};
}
inline uint32_t owner_field(unsigned field) {return identifier(field?"bo3stack_callback_owner_1":"bo3stack_callback_owner_0");}
inline uint32_t value_field(unsigned field) {return identifier(field?"bo3stack_callback_value_1":"bo3stack_callback_value_0");}
struct Reader {
    const Script& script;size_t p,end;
    void op(Code expected) {require(p+2<=end && code(read16(script.bytes,p))==expected,"Changed callback registry instruction");p+=2;}
    uint32_t word() {p=aligned(p,4);require(p+4<=end,"Truncated callback registry operand");const auto n=read32(script.bytes,p);p+=4;return n;}
    void local(unsigned index) {op(Code::EvalLocalVariableCached);require(p<end && script.bytes[p]==index,"Changed callback registry argument");p=aligned(p+1,2);}
    size_t branch(Code kind) {op(kind);require(p+2<=end,"Truncated callback registry branch");const auto target=int64_t(p+2)+static_cast<int16_t>(read16(script.bytes,p));p+=2;require(target>=0 && size_t(target)<=end,"Callback registry branch escapes function");return aligned(size_t(target),2);}
    void field(uint32_t name,bool write=false) {local(2);op(Code::EvalLevelFieldVariable);require(word()==registry,"Changed callback registry object");op(Code::EvalArray);op(Code::CastFieldObject);op(write?Code::EvalFieldVariableRef:Code::EvalFieldVariable);require(word()==name,"Changed callback registry field");}
    const Import& call() {
        const auto start=p;op(Code::ScriptFunctionCall);p=aligned(p+1,8)+8;require(p<=end,"Truncated registry call");
        for(const auto& call:script.imports)if(std::find(call.refs.begin(),call.refs.end(),start)!=call.refs.end())return call;
        throw std::runtime_error("Registry call relocation missing");
    }
};
inline size_t prologue(const Script& script,const Export& e,unsigned count) {
    Reader r{script,e.begin,e.end};r.op(Code::SafeCreateLocalVariables);
    require(r.p<e.end && script.bytes[r.p++]==count,"Changed registry local layout");
    for(unsigned i=0;i<count;++i){r.p=aligned(r.p,4);bounds(script.bytes,r.p,5);r.p+=5;}
    r.p=aligned(r.p+1,2);require(r.p<=e.end,"Truncated registry parameters");return r.p;
}
inline size_t validate(const Script& script,bool client) {
    script.unlinked();const auto& e=script.exports.at(registration);
    require(e.params==3 && !e.flags,"Changed callback registration signature");
    const auto start=prologue(script,e,3);Reader r{script,start,e.end};unsigned assertions=0;
    while(code(read16(script.bytes,r.p))==Code::DevblockBegin) {
        require(++assertions<=3,"Unexpected registry debug prefix");const auto end=r.branch(Code::DevblockBegin);
        r.op(Code::PreScriptCall);r.op(Code::GetString);(void)r.word();
        r.local(3-assertions);r.op(Code::IsDefined);const auto& call=r.call();
        require(call.symbol.second==identifier("assert") && call.flags==0x32 && call.params==2,"Changed registry assertion");
        r.op(Code::DecTop);require(r.p==end,"Changed registry debug branch");
    }
    r.op(Code::PreScriptCall);r.local(2);const auto& ensure=r.call();
    require(ensure.symbol==Symbol{registration.first,identifier("_register_undefined_perk")} && ensure.flags==0x22 && ensure.params==1,"Changed registry construction");
    r.op(Code::DecTop);
    unsigned index=0;
    for(auto field:fields(client)) {
        r.field(field);r.op(Code::IsDefined);const auto end=r.branch(Code::JumpOnTrue);
        r.local(1-index++);r.field(field,true);r.op(Code::SetVariableField);
        require(r.p==end,"Changed first-writer callback policy");
    }
    r.op(Code::End);require(e.end-r.p<16,"Unexpected callback registration tail");
    (void)inspect_body(script,e);
    const auto& dispatch=script.exports.at(consumer);
    require(!dispatch.params && !dispatch.flags,"Changed callback consumer signature");
    const auto body=inspect_body(script,dispatch,true);
    for(const auto instruction:body.instructions)if(opcode(read16(script.bytes,instruction))==Op::finish)
        require(code(read16(script.bytes,instruction))==Code::End,"Callback consumer returns a value");
    for(const auto& call:script.imports)if(std::any_of(call.refs.begin(),call.refs.end(),[&](auto ref){return body.calls.contains(ref);}))
        require(call.symbol!=consumer && call.symbol!=registration,"Recursive callback consumer");
    return start-e.begin;
}

struct Emitter {
    Bytes& bytes;
    struct Call {Symbol symbol;uint32_t ref;uint8_t params,flags;};
    std::vector<Call> calls;
    void op(uint16_t n) {const auto at=bytes.size();bytes.resize(at+2);put16(bytes,at,n);}
    void word_op(uint16_t op_value,uint32_t n) {op(op_value);bytes.resize(aligned(bytes.size(),4));append32(bytes,n);}
    void local(unsigned n) {op(0x57);bytes.push_back(static_cast<unsigned char>(n));bytes.resize(aligned(bytes.size(),2));}
    void field(uint32_t name,bool write=false) {local(2);word_op(0x27,registry);op(0x4f);op(0x3f);word_op(write?0x11:0x84,name);}
    size_t jump(uint16_t value) {op(value);const auto at=bytes.size();bytes.resize(at+2);return at;}
    void to(size_t at,size_t target) {const auto delta=int64_t(target)-int64_t(at+2);require(delta>=INT16_MIN && delta<=INT16_MAX,"Callback adapter branch overflow");put16(bytes,at,static_cast<uint16_t>(delta));}
    void call(Symbol name,uint8_t params,uint8_t flags) {const auto ref=offset(bytes.size());op(0x76);bytes.push_back(0);bytes.resize(aligned(bytes.size(),8));append32(bytes,name.second);append32(bytes,0);calls.push_back({name,ref,params,flags});}
};
inline Symbol alias(uint32_t rank) {return {0xb035cb01,0x1000+rank};}
inline Bytes adapt(const Script& source,bool client,const std::vector<uint32_t>& ranks) {
    const auto prefix=validate(source,client);
    require(!source.exports.contains(original_consumer),"Callback consumer alias collision");
    auto renamed=Bytes(source.bytes.begin(),source.bytes.end());const auto& original=source.exports.at(consumer);
    put32(renamed,original.record+8,original_consumer.second);put32(renamed,original.record+12,original_consumer.first);
    renamed[original.record+17]=4;
    const Script donor(renamed);const auto copy=donor.exports.at(original_consumer);
    auto out=append(source,{{&donor,copy,inspect_body(donor,copy)}});
    const Script base(out);const auto old_exports=read32(out,32),old_imports=read32(out,36);
    const auto exports_count=base.exports.size(),imports_count=base.imports.size(),imports_end=base.imports_end;
    const auto consumer_record=base.exports.at(consumer).record-old_exports;
    Emitter emit{out,{}};
    out.resize(aligned(out.size(),16));const auto wrapper=offset(out.size());
    emit.op(0xd);emit.word_op(0x100,1);emit.word_op(0x242,locked);emit.op(0x110);
    emit.op(0xe);emit.call(original_consumer,0,0x22);emit.op(0x112);emit.op(0x10);
    struct NewExport {Symbol symbol;uint32_t begin;};std::vector<NewExport> additions;
    for(const auto rank:ranks) {
        require(rank<1024 && !source.exports.contains(alias(rank)),"Callback registration alias collision/budget");
        const auto& registration_export=source.exports.at(registration);
        out.resize(aligned(out.size(),16)+(registration_export.begin&15));const auto begin=offset(out.size());
        out.insert(out.end(),source.bytes.begin()+registration_export.begin,source.bytes.begin()+registration_export.begin+prefix);
        additions.push_back({alias(rank),begin});
        emit.op(0xe);emit.local(0);emit.local(1);emit.local(2);emit.call(registration,3,0x22);emit.op(0x112);
        emit.word_op(0x27,locked);emit.op(0x70);const auto closed=emit.jump(0x5f);
        unsigned index=0;
        for(const auto field:fields(client)) {
            const auto owner=owner_field(index),shadow=value_field(index),argument=1-index++;
            emit.local(argument);emit.op(0x70);const auto undefined=emit.jump(0x96);
            // Metadata is usable only while the stored callback still matches
            // our last write. Another mod may have assigned the public field.
            emit.field(owner);emit.op(0x70);const auto no_owner=emit.jump(0x96);
            emit.field(field);emit.field(shadow);emit.op(0x6c);const auto changed=emit.jump(0x96);
            emit.word_op(0x100,rank);emit.field(owner);emit.op(0x47);const auto better=emit.jump(0x5f);
            const auto keep=emit.jump(0x22);
            const auto unowned=out.size();emit.to(no_owner,unowned);emit.to(changed,unowned);
            // A known caller can claim the value the original registrar just
            // installed. It cannot replace an unowned, different callback.
            emit.field(field);emit.local(argument);emit.op(0x6c);const auto unknown=emit.jump(0x96);
            emit.to(better,out.size());
            emit.local(argument);emit.field(field,true);emit.op(0x110);
            emit.local(argument);emit.field(shadow,true);emit.op(0x110);
            emit.word_op(0x100,rank);emit.field(owner,true);emit.op(0x110);
            for(const auto jump:{undefined,keep,unknown})emit.to(jump,out.size());
        }
        emit.to(closed,out.size());emit.op(0x10);
    }
    const auto end=offset(out.size());out.resize(aligned(out.size(),4));const auto exports=offset(out.size());
    // Copy from a separate buffer: insertion must not invalidate its iterators.
    const Bytes export_rows(out.begin()+old_exports,out.begin()+old_exports+exports_count*20);
    out.insert(out.end(),export_rows.begin(),export_rows.end());put32(out,exports+consumer_record+4,wrapper);
    for(const auto& item:additions) {append32(out,0);append32(out,item.begin);append32(out,item.symbol.second);append32(out,item.symbol.first);out.insert(out.end(),{3,0,0,0});}
    const auto imports=offset(out.size());const Bytes import_rows(out.begin()+old_imports,out.begin()+imports_end);
    out.insert(out.end(),import_rows.begin(),import_rows.end());
    for(const auto& call:emit.calls) {append32(out,call.symbol.second);append32(out,call.symbol.first);out.insert(out.end(),{1,0,call.params,call.flags});append32(out,call.ref);}
    require(exports_count+additions.size()<=UINT16_MAX && imports_count+emit.calls.size()<=UINT16_MAX,"Callback adapter table budget");
    put32(out,32,exports);put16(out,58,static_cast<uint16_t>(exports_count+additions.size()));
    put32(out,36,imports);put16(out,60,static_cast<uint16_t>(imports_count+emit.calls.size()));put32(out,48,end-offset(source.code_begin));
    const Script final(out);for(const auto& item:additions)(void)inspect_body(final,final.exports.at(item.symbol));
    (void)inspect_body(final,final.exports.at(consumer));return out;
}

inline Result resolve(const std::vector<Source>& sources) {
    Result result;
    try {
        std::map<std::string,size_t> active;std::map<size_t,Script> scripts;
        for(size_t i=0;i<sources.size();++i)if(sources[i].active) {
            require(active.emplace(sources[i].name,i).second,"Ambiguous active callback source");
            scripts.emplace(i,Script(sources[i].bytes));
        }
        const std::string server="scripts/zm/_zm_perks.gsc",client="scripts/zm/_zm_perks.csc";
        if(!active.contains(server) || !active.contains(client))return result;
        const auto si=active.at(server),ci=active.at(client);
        if(sources[si].metadata_only || sources[ci].metadata_only || sources[si].provider.empty() || sources[si].provider!=sources[ci].provider)return result;
        if(scripts.at(si).exports.contains(original_consumer) || scripts.at(ci).exports.contains(original_consumer))return result;
        (void)validate(scripts.at(si),false);(void)validate(scripts.at(ci),true);
        struct Caller {size_t server,client,rank;std::string stem,provider;};std::vector<Caller> callers;
        const auto targets=[&](size_t i,size_t library) {
            if(sources[i].metadata_only || sources[i].provider.empty())return false;
            const auto& script=scripts.at(i);bool requested=false;
            for(const auto& call:script.imports)if(call.symbol==registration && !call.refs.empty()) {
                require(call.flags==2 && call.params==3,"Unsupported registry invocation");requested=true;
            }
            if(!requested)return false;
            std::vector<size_t> scope{i};
            for(auto name:script.includes) {
                if(!name.ends_with(".gsc") && !name.ends_with(".csc"))name+=sources[i].name.ends_with(".csc")?".csc":".gsc";
                if(active.contains(name))scope.push_back(active.at(name));
            }
            for(auto target:scope)if(const auto e=scripts.at(target).exports.find(registration);e!=scripts.at(target).exports.end() && (target==i || !(e->second.flags&4)) && accepts(e->second,Import{registration,0,3,2,{}}))return target==library;
            return false;
        };
        for(const auto& [name,i]:active)if(name.ends_with(".gsc") && i!=si) {
            auto stem=name.substr(0,name.size()-4);const auto paired=active.find(stem+".csc");if(paired==active.end())continue;
            const auto j=paired->second;
            if(sources[i].provider!=sources[j].provider || sources[i].rank!=sources[j].rank)continue;
            if(targets(i,si) && targets(j,ci))callers.push_back({i,j,sources[i].rank,std::move(stem),sources[i].provider});
        }
        std::sort(callers.begin(),callers.end(),[](const auto& a,const auto& b){return std::tie(a.rank,a.stem,a.provider)<std::tie(b.rank,b.stem,b.provider);});
        if(callers.empty())return result;
        require(callers.size()<=1024,"Callback owner budget exceeded");
        std::map<size_t,std::string> priorities;
        for(const auto& caller:callers) {
            const auto [at,inserted]=priorities.emplace(caller.rank,caller.provider);
            require(inserted || at->second==caller.provider,"Ambiguous callback provider priority");
        }
        std::set<Symbol> symbols;for(const auto& [_,script]:scripts){for(const auto& [symbol,e]:script.exports)symbols.insert(symbol);for(const auto& call:script.imports)symbols.insert(call.symbol);}
        require(!symbols.contains(original_consumer),"Consumer alias already visible");
        std::vector<uint32_t> ranks;
        for(uint32_t rank=0;rank<callers.size();++rank) {
            require(!symbols.contains(alias(rank)),"Registration alias already visible");ranks.push_back(rank);
            for(const auto i:{callers[rank].server,callers[rank].client}) {
                const auto& script=scripts.at(i);script.unlinked();auto bytes=Bytes(script.bytes.begin(),script.bytes.end());
                for(const auto& call:script.imports)if(call.symbol==registration) {put32(bytes,call.record,alias(rank).second);put32(bytes,call.record+4,alias(rank).first);}
                result.outputs.push_back({sources[i].name,std::move(bytes),0,0});
            }
        }
        result.outputs.push_back({server,adapt(scripts.at(si),false,ranks),ranks.size()+1,0});
        result.outputs.push_back({client,adapt(scripts.at(ci),true,ranks),ranks.size()+1,0});
    } catch(const std::exception& error) {
        result.outputs.clear();result.diagnostics.push_back(std::string("Callback registry transaction refused: ")+error.what());
    }
    return result;
}
}
