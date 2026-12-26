#include "script_class_registry.hpp"
#include <fstream>
#include <iostream>
using namespace script_class_registry;
void check(bool ok,const char* reason) {if(!ok)throw std::runtime_error(reason);}
constexpr uint32_t cls=3456;
constexpr Symbol initializer{123,cls};
Bytes fixture(bool collision=false) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    struct Call {Symbol symbol;size_t ref;bool function;};std::vector<Call> calls;
    const auto op=[&](Code expected) {for(uint16_t n=0;n<0x4000;++n)if(code(n)==expected) {const auto at=b.size();b.resize(at+2);put16(b,at,n);return;}throw std::runtime_error("Opcode missing");};
    const auto word=[&](Code kind,uint32_t value) {op(kind);b.resize(aligned(b.size(),4));append32(b,value);};
    const auto call=[&](Symbol symbol,bool function) {calls.push_back({symbol,b.size(),function});op(function?Code::GetFunction:Code::ScriptFunctionCall);if(!function)b.push_back(0);b.resize(aligned(b.size(),8));append32(b,symbol.second);append32(b,0);};
    op(Code::CheckClearParams);op(Code::PreScriptCall);call({123,0xa8fb77bd},false);
    op(Code::GetZero);op(Code::GetClassesObject);word(Code::EvalFieldVariableRef,cls);op(Code::EvalArrayRef);op(Code::SetVariableField);
    std::vector<std::pair<uint32_t,uint32_t>> slots{{333,999},{0x9b385ca5,0x9b385ca5},{0x5fba2032,0x5fba2032}};
    if(collision)slots.push_back({444,333});
    for(const auto& [method,key]:slots) {
        call({cls,method},true);word(Code::GetInteger,key);op(Code::GetZero);op(Code::GetClassesObject);
        word(Code::EvalFieldVariable,cls);op(Code::EvalArray);op(Code::CastFieldObject);
        word(Code::EvalFieldVariableRef,0xb684a6d1);op(Code::EvalArrayRef);op(Code::SetVariableField);
    }
    op(Code::End);std::vector<std::pair<uint32_t,uint32_t>> methods;
    for(const auto& [method,key]:slots) {b.resize(aligned(b.size(),16));methods.push_back({method,offset(b.size())});op(Code::CheckClearParams);op(Code::End);}
    const auto end=offset(b.size());b.resize(aligned(b.size(),4));const auto exports=offset(b.size());
    const auto row=[&](Symbol symbol,uint32_t begin,uint8_t flags) {append32(b,0);append32(b,begin);append32(b,symbol.second);append32(b,symbol.first);b.insert(b.end(),{0,flags,0,0});};
    row(initializer,0x100,6);for(const auto& [method,begin]:methods)row({cls,method},begin,0);
    const auto imports=offset(b.size());for(const auto& c:calls) {append32(b,c.symbol.second);append32(b,c.symbol.first);b.insert(b.end(),{1,0,0,static_cast<unsigned char>(c.function?1:0x22)});append32(b,offset(c.ref));}
    put32(b,20,0x100);put32(b,48,end-0x100);put32(b,32,exports);put16(b,58,static_cast<uint16_t>(methods.size()+1));put32(b,36,imports);put16(b,60,static_cast<uint16_t>(calls.size()));return b;
}
int main(int argc,char** argv)try {
    if(argc==3) {
        std::ifstream file(argv[1],std::ios::binary);Bytes bytes{std::istreambuf_iterator<char>(file),{}};
        const auto result=script_class_registry::resolve({{"scripts/captured.gsc","arbitrary-provider",0,bytes,true}});
        for(const auto& d:result.diagnostics)std::cout<<d<<'\n';
        check(result.outputs.size()==1,"Captured class did not adapt");const auto& output=result.outputs.front();
        std::ofstream out(argv[2],std::ios::binary);out.write(reinterpret_cast<const char*>(output.bytes.data()),static_cast<std::streamsize>(output.bytes.size()));
        std::cout<<output.functions<<" aliases added\n";return 0;
    }
    const auto original=fixture();const Script source(original);const auto before=inspect(source,source.exports.at(initializer));
    check(before.aliases.size()==1,"Missing key not found");
    const auto result=script_class_registry::resolve({{"scripts/test.gsc","future-provider",0,original,true}});
    check(result.outputs.size()==1,"Valid class repair refused");const auto& out=result.outputs.front().bytes;const Script final(out);
    const auto after=inspect(final,final.exports.at(initializer));
    check(after.aliases.empty() && after.slots.size()==4,"Alias closure incomplete");
    std::map<uint32_t,Symbol> table;for(const auto& slot:after.slots)table[slot.key]=slot.method;
    check(table.at(333)==table.at(999) && table.at(333)==Symbol{cls,333},"Original/new method lookups differ");
    for(const auto& [symbol,e]:source.exports)if(symbol!=initializer)check(final.exports.at(symbol).begin==e.begin,"Original method relocated");
    check(std::equal(original.begin()+source.code_begin,original.begin()+source.code_end,out.begin()+source.code_begin),"Original bytecode modified");
    check(script_class_registry::resolve({{"scripts/test.gsc","updated-provider",0,out,true}}).outputs.empty(),"Class aliases are not idempotent");
    check(script_class_registry::resolve({{"scripts/test.gsc","",0,original,true}}).outputs.empty(),"Unowned class modified");
    check(script_class_registry::resolve({{"scripts/test.gsc","p",0,original,true,true}}).outputs.empty(),"Metadata source modified");
    check(script_class_registry::resolve({{"scripts/test.gsc","p",0,original,false}}).outputs.empty(),"Inactive donor modified");
    check(script_class_registry::resolve({{"scripts/test.gsc","p",0,original,true},{"scripts/test.gsc","q",1,original,true}}).outputs.empty(),"Ambiguous owner modified");
    const auto conflicting=fixture(true);const auto repaired=script_class_registry::resolve({{"scripts/test.gsc","p",0,conflicting,true}});
    check(repaired.outputs.size()==1,"Independent alias missing");const Script conflict(repaired.outputs[0].bytes);
    for(const auto& slot:inspect(conflict,conflict.exports.at(initializer)).slots)if(slot.key==333)check(slot.method.second==444,"Declared key overwritten");
    // Mutate every parsed instruction and identity field independently.
    size_t mutations=0;
    for(size_t at=before.function.begin;at<=before.finish;at+=2) {
        if(code(read16(original,at))==Code::unknown)continue;
        auto changed=original;put16(changed,at,0);
        if(script_class_registry::resolve({{"scripts/test.gsc","p",0,changed,true}}).outputs.empty())++mutations;
    }
    check(mutations>=35,"Incomplete class instruction refusal coverage");
    std::cout<<"Class aliases preserve slots, ownership, alignment and method bodies; "<<mutations<<" mutations refused\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
