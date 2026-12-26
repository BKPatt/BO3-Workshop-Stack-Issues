#pragma once
#include "script_composition.hpp"
#include "script_callback_opcodes.hpp"

namespace script_class_registry {
using namespace script_composition;
using script_callback_registry::Code;
using script_callback_registry::code;
struct Reader {
    const Script& script;size_t p,end;
    void op(Code expected) {require(p+2<=end && code(read16(script.bytes,p))==expected,"Changed class initializer instruction");p+=2;}
    uint32_t word() {p=aligned(p,4);require(p+4<=end,"Truncated class operand");const auto value=read32(script.bytes,p);p+=4;return value;}
    const Import& reference(bool function) {
        const auto at=p;op(function?Code::GetFunction:Code::ScriptFunctionCall);
        p=aligned(p+(function?0:1),8)+8;require(p<=end,"Truncated class reference");
        const Import* found=nullptr;
        for(const auto& item:script.imports)if(std::find(item.refs.begin(),item.refs.end(),at)!=item.refs.end()) {
            require(!found,"Ambiguous class relocation");found=&item;
        }
        require(found && (function?found->flags==1:(found->flags==0x22 && !found->params)),"Changed class reference metadata");
        return *found;
    }
};
struct Slot {size_t begin,end,key_operand;Symbol method;uint32_t key;};
struct Initializer {Export function;size_t finish;std::vector<Slot> slots,aliases;};
// Recognize the complete compiler-generated declaration, including the class
// object and every vtable write. Arbitrary autoexec code is never replayed.
inline Initializer inspect(const Script& script,const Export& function) {
    require(function.flags==6 && !function.params,"Not a private class initializer");
    Reader r{script,function.begin,function.end};Initializer result{function,0,{},{}};
    r.op(Code::CheckClearParams);r.op(Code::PreScriptCall);const auto& create=r.reference(false);
    require(create.symbol.second==0xa8fb77bd,"Changed class object factory"); // native spawnstruct
    r.op(Code::GetZero);r.op(Code::GetClassesObject);r.op(Code::EvalFieldVariableRef);
    const auto class_id=r.word();require(class_id==function.symbol.second,"Class initializer identity differs");
    r.op(Code::EvalArrayRef);r.op(Code::SetVariableField);
    std::set<uint32_t> keys;std::set<Symbol> methods;
    while(r.p+2<=r.end && code(read16(script.bytes,r.p))==Code::GetFunction) {
        require(result.slots.size()<1024,"Class slot budget");Slot slot{};slot.begin=r.p;
        slot.method=r.reference(true).symbol;
        const auto method=script.exports.find(slot.method);
        require(slot.method.first==class_id && method!=script.exports.end() && !(method->second.flags&7),"Class method is not an owned export");
        r.op(Code::GetInteger);slot.key_operand=aligned(r.p,4);slot.key=r.word();
        r.op(Code::GetZero);r.op(Code::GetClassesObject);r.op(Code::EvalFieldVariable);
        require(r.word()==class_id,"Vtable belongs to another class");
        r.op(Code::EvalArray);r.op(Code::CastFieldObject);r.op(Code::EvalFieldVariableRef);
        require(r.word()==0xb684a6d1,"Changed native vtable field");
        r.op(Code::EvalArrayRef);r.op(Code::SetVariableField);slot.end=r.p;
        require(keys.insert(slot.key).second,"Duplicate class slot");result.slots.push_back(slot);
    }
    result.finish=r.p;r.op(Code::End);require(r.end-r.p<16,"Unexpected class initializer tail");
    require(keys.contains(0x9b385ca5) && keys.contains(0x5fba2032),"Missing class constructor/destructor");
    for(const auto& slot:result.slots)if(!keys.contains(slot.method.second) && methods.insert(slot.method).second)
        result.aliases.push_back(slot);
    for(const auto& string:script.strings)for(const auto ref:string.refs)
        require(ref<function.begin || ref>=function.end,"Unexpected class string relocation");
    for(const auto& string:script.developer_strings)for(const auto ref:string.refs)
        require(ref<function.begin || ref>=function.end,"Unexpected class debug relocation");
    // All import fixups inside the initializer must coincide with parsed calls.
    std::set<size_t> refs{function.begin+4};
    for(const auto& slot:result.slots)refs.insert(slot.begin);
    for(const auto& call:script.imports)for(const auto ref:call.refs)if(ref>=function.begin && ref<function.end)
        require(refs.contains(ref),"Unexpected class import relocation");
    return result;
}
inline Bytes adapt(const Script& script,const std::vector<Initializer>& initializers) {
    script.unlinked();Bytes out(script.bytes.begin(),script.bytes.end());
    struct Copy {size_t from,to,length;};std::vector<Copy> copies;
    const auto emit=[&](Code expected) {
        for(uint16_t value=0;value<0x4000;++value)if(code(value)==expected) {
            const auto at=out.size();out.resize(at+2);put16(out,at,value);return;
        }
        throw std::runtime_error("Missing native class opcode");
    };
    const auto word=[&](Code op,uint32_t value) {emit(op);out.resize(aligned(out.size(),4));append32(out,value);};
    for(const auto& item:initializers) {
        const auto& e=item.function;
        const auto start=out.size()+((e.begin-out.size())&15);out.resize(start);
        out.insert(out.end(),script.bytes.begin()+e.begin,script.bytes.begin()+item.finish);
        copies.push_back({e.begin,start,item.finish-e.begin});
        // Keep every declared alias. Add the missing method-name lookup without
        // replacing another slot or changing function bodies/argument policy.
        for(const auto& slot:item.aliases) {
            const auto to=out.size();emit(Code::GetFunction);out.resize(aligned(out.size(),8));
            append32(out,slot.method.second);append32(out,0);copies.push_back({slot.begin,to,2});
            word(Code::GetInteger,slot.method.second);emit(Code::GetZero);emit(Code::GetClassesObject);
            word(Code::EvalFieldVariable,slot.method.first);emit(Code::EvalArray);emit(Code::CastFieldObject);
            word(Code::EvalFieldVariableRef,0xb684a6d1);emit(Code::EvalArrayRef);emit(Code::SetVariableField);
        }
        out.insert(out.end(),script.bytes.begin()+item.finish,script.bytes.begin()+item.finish+2);
        put32(out,e.record+4,offset(start));
    }
    const auto code_end=offset(out.size());out.resize(aligned(out.size(),4));const auto imports=offset(out.size());
    out.insert(out.end(),script.bytes.begin()+read32(script.bytes,36),script.bytes.begin()+script.imports_end);
    size_t count=script.imports.size();
    for(const auto& call:script.imports) {
        std::vector<uint32_t> refs;
        for(const auto& copy:copies)for(const auto ref:call.refs)if(ref>=copy.from && ref<copy.from+copy.length)
            refs.push_back(offset(copy.to+ref-copy.from));
        if(refs.empty())continue;
        require(++count<=UINT16_MAX && refs.size()<=UINT16_MAX,"Class relocation budget");const auto record=out.size();
        out.insert(out.end(),script.bytes.begin()+call.record,script.bytes.begin()+call.record+12);
        put16(out,record+8,static_cast<uint16_t>(refs.size()));for(const auto ref:refs)append32(out,ref);
    }
    put32(out,36,imports);put16(out,60,static_cast<uint16_t>(count));put32(out,48,code_end-offset(script.code_begin));
    const Script final(out);
    for(const auto& item:initializers)require(inspect(final,final.exports.at(item.function.symbol)).aliases.empty(),"Class alias verification failed");
    return out;
}
inline Result resolve(const std::vector<Source>& sources) {
    Result result;std::map<std::string,size_t> counts;
    for(const auto& source:sources)if(source.active)++counts[source.name];
    for(const auto& source:sources)if(source.active && !source.metadata_only && !source.provider.empty() && counts[source.name]==1)try {
        const Script script(source.bytes);script.unlinked();std::vector<Initializer> initializers;size_t aliases=0;
        for(const auto& [_,e]:script.exports)if(e.flags==6 && !e.params)try {
            auto item=inspect(script,e);if(item.aliases.empty())continue;
            aliases+=item.aliases.size();initializers.push_back(std::move(item));
        } catch(const std::exception&) {} // Stateful/unknown autoexec stays native.
        if(!initializers.empty())result.outputs.push_back({source.name,adapt(script,initializers),aliases,0});
    } catch(const std::exception& error) {result.diagnostics.push_back(source.name+" class registry: "+error.what());}
    return result;
}
}
