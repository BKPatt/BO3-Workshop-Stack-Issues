#include "script_callback_registry.hpp"
#include <iostream>
#include <optional>
#include <numeric>
using namespace script_callback_registry;
void check(bool ok,const char* reason) {if(!ok)throw std::runtime_error(reason);}
struct Function {Symbol name;uint32_t begin;uint8_t params;};
Bytes fixture(bool client) {
    Bytes bytes(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(bytes.data(),magic,8);
    Emitter emit{bytes,{}};std::vector<Function> functions{{registration,0x100,3}};
    emit.op(0x1d2);bytes.push_back(3);
    for(const auto name:{11u,12u,13u}){bytes.resize(aligned(bytes.size(),4));append32(bytes,name);bytes.push_back(0);}
    bytes.push_back(0);bytes.resize(aligned(bytes.size(),2));
    emit.op(0xe);emit.local(2);emit.call({registration.first,identifier("_register_undefined_perk")},1,0x22);emit.op(0x112);
    unsigned index=0;
    for(auto field:fields(client)) {
        emit.field(field);emit.op(0x70);auto done=emit.jump(0x5f);
        emit.local(1-index++);emit.field(field,true);emit.op(0x110);emit.to(done,bytes.size());
    }
    emit.op(0x10);bytes.resize(aligned(bytes.size(),16));functions.push_back({consumer,offset(bytes.size()),0});emit.op(0xd);emit.op(0x10);
    const auto end=offset(bytes.size());bytes.resize(aligned(bytes.size(),4));const auto exports=offset(bytes.size());
    for(const auto& f:functions){append32(bytes,0);append32(bytes,f.begin);append32(bytes,f.name.second);append32(bytes,f.name.first);bytes.insert(bytes.end(),{f.params,0,0,0});}
    const auto imports=offset(bytes.size());
    for(const auto& call:emit.calls){append32(bytes,call.symbol.second);append32(bytes,call.symbol.first);bytes.insert(bytes.end(),{1,0,call.params,call.flags});append32(bytes,call.ref);}
    put32(bytes,20,0x100);put32(bytes,48,end-0x100);put32(bytes,32,exports);put16(bytes,58,static_cast<uint16_t>(functions.size()));put32(bytes,36,imports);put16(bytes,60,static_cast<uint16_t>(emit.calls.size()));return bytes;
}
Bytes caller() {
    auto b=fixture(false);const Script script(b);put32(b,script.exports.at(registration).record+8,identifier("init"));
    for(const auto& call:script.imports){put32(b,call.record,registration.second);put32(b,call.record+4,registration.first);b[call.record+10]=3;b[call.record+11]=2;}
    return script_dependencies::merge(b,{"scripts/zm/_zm_perks"});
}
struct Value {
    enum Type {undefined,integer,function,key,array,object} type=undefined;
    uint64_t n=0;
    bool operator==(const Value&) const=default;
};
Value integer(uint64_t n){return {Value::integer,n};}
Value callback(uint64_t n){return {Value::function,n};}
struct Vm {
    std::map<std::pair<uint64_t,uint32_t>,Value> data;
    bool client;size_t original_calls=0,consumer_calls=0;
    Value get(uint64_t key,uint32_t field) const {const auto at=data.find({key,field});return at==data.end()?Value{}:at->second;}
    void invoke(const Script& script,Symbol name,std::array<Value,3> arguments={}) {
        std::array<Value,3> locals{arguments[2],arguments[1],arguments[0]};std::vector<Value> stack;
        uint64_t object=0;std::pair<uint64_t,uint32_t> reference{};bool has_ref=false;size_t p=script.exports.at(name).begin;
        const auto pop=[&](){check(!stack.empty(),"VM stack underflow");auto v=stack.back();stack.pop_back();return v;};
        const auto word=[&](){p=aligned(p,4);auto v=read32(script.bytes,p);p+=4;return v;};
        size_t instructions=0;
        while(++instructions<2048) {
            p=aligned(p,2);const auto at=p;const auto op=code(read16(script.bytes,p));p+=2;
            switch(op) {
            case Code::SafeCreateLocalVariables: {const auto n=script.bytes[p++];for(unsigned i=0;i<n;++i)p=aligned(p,4)+5;++p;break;}
            case Code::CheckClearParams:case Code::PreScriptCall:break;
            case Code::EvalLocalVariableCached:stack.push_back(locals.at(script.bytes[p++]));break;
            case Code::GetInteger:stack.push_back(integer(word()));break;
            case Code::EvalLevelFieldVariable:{const auto field=word();stack.push_back(field==registry?Value{Value::array,0}:get(0,field));break;}
            case Code::EvalArray:{check(pop().type==Value::array,"Expected registry array");const auto key=pop();check(key.type==Value::key,"Registry key argument changed");stack.push_back({Value::object,key.n});break;}
            case Code::CastFieldObject:{const auto v=pop();check(v.type==Value::object,"Expected perk object");object=v.n;break;}
            case Code::EvalFieldVariable:stack.push_back(get(object,word()));break;
            case Code::EvalFieldVariableRef:reference={object,word()};has_ref=true;break;
            case Code::EvalLevelFieldVariableRef:reference={0,word()};has_ref=true;break;
            case Code::SetVariableField:check(has_ref,"Missing field reference");data[reference]=pop();has_ref=false;break;
            case Code::IsDefined:stack.push_back(integer(pop().type!=Value::undefined));break;
            case Code::SuperEqual:{auto rhs=pop(),lhs=pop();stack.push_back(integer(lhs==rhs));break;}
            case Code::LessThan:{auto rhs=pop(),lhs=pop();check(lhs.type==Value::integer && rhs.type==Value::integer,"Invalid priority comparison");stack.push_back(integer(lhs.n<rhs.n));break;}
            case Code::Jump:case Code::JumpOnFalse:case Code::JumpOnTrue:{auto delta=static_cast<int16_t>(read16(script.bytes,p));p+=2;bool take=true;if(op!=Code::Jump){auto value=pop();check(value.type==Value::integer,"Invalid branch value");take=(value.n!=0)==(op==Code::JumpOnTrue);}if(take)p=static_cast<size_t>(static_cast<int64_t>(p)+delta);break;}
            case Code::ScriptFunctionCall:{
                const Import* call=nullptr;for(const auto& c:script.imports)if(std::find(c.refs.begin(),c.refs.end(),at)!=c.refs.end())call=&c;
                check(call,"Missing generated import");p=aligned(p+1,8)+8;
                if(call->symbol==registration) {
                    check(call->params==3,"Changed original registration arguments");const auto key=pop(),first=pop(),second=pop();check(key==arguments[0] && first==arguments[1] && second==arguments[2],"Original argument order changed");
                    ++original_calls;unsigned i=0;for(auto f:fields(client)){const auto v=i++?second:first;if(get(key.n,f).type==Value::undefined)data[{key.n,f}]=v;}
                } else {check(call->symbol==original_consumer && !call->params,"Unexpected generated call");++consumer_calls;}
                stack.push_back({});break;
            }
            case Code::DecTop:(void)pop();break;
            case Code::End:check(stack.empty(),"Generated function leaks VM stack values");return;
            default:throw std::runtime_error("Unexpected generated instruction");
            }
        }
        throw std::runtime_error("Generated function did not terminate");
    }
};
int main()try {
    for(bool client:{false,true}) {
        const auto original=fixture(client);const Script input(original);
        const auto output=adapt(input,client,{0,1,2,3});const Script script(output);
        check(std::equal(original.begin()+input.code_begin,original.begin()+input.code_end,output.begin()+input.code_begin),"Original bytecode changed");
        check(script.exports.at(registration).begin==input.exports.at(registration).begin,"Original registrar replaced");
        std::array<unsigned,4> order{0,1,2,3};
        do {
            Vm vm{{},client};
            for(auto rank:order)vm.invoke(script,alias(rank),{Value{Value::key,100},callback(0x100000000ull+rank),callback(0x200000000ull+rank)});
            check(vm.original_calls==4,"A registration call was skipped");
            check(vm.get(100,fields(client)[0])==callback(0x100000000ull) && vm.get(100,fields(client)[1])==callback(0x200000000ull),"Callback result depends on order");
            check(vm.data.size()==6,"Unbounded owner metadata");
        } while(std::next_permutation(order.begin(),order.end()));
        Vm vm{{},client};
        const std::array<Value,3> low{Value{Value::key,100},callback(30),callback(31)},high{Value{Value::key,100},callback(10),callback(11)};
        vm.invoke(script,alias(3),low);vm.invoke(script,consumer);vm.invoke(script,alias(0),high);
        check(vm.consumer_calls==1 && vm.get(100,fields(client)[0])==low[1],"Consumed callback replaced");
        Vm unknown{{},client};unknown.data[{100,fields(client)[0]}]=callback(99);unknown.invoke(script,alias(0),high);
        check(unknown.get(100,fields(client)[0])==callback(99) && unknown.get(100,fields(client)[1])==high[2],"Unknown owner replaced or missing callback lost");
        Vm overwritten{{},client};overwritten.invoke(script,alias(3),low);overwritten.data[{100,fields(client)[0]}]=callback(99);overwritten.invoke(script,alias(0),high);
        check(overwritten.get(100,fields(client)[0])==callback(99),"Stale ownership allowed replacement");
        Vm partial{{},client};partial.invoke(script,alias(0),{Value{Value::key,100},{},callback(11)});partial.invoke(script,alias(3),low);
        check(partial.get(100,fields(client)[0])==low[1] && partial.get(100,fields(client)[1])==callback(11),"Undefined callback displaced a defined callback");
        partial.invoke(script,alias(1),{Value{Value::key,101},callback(50),callback(51)});
        check(partial.get(100,fields(client)[1])==callback(11) && partial.get(101,fields(client)[1])==callback(51),"Registry keys share ownership");
        Vm same{{},client};same.invoke(script,alias(0),high);same.invoke(script,alias(3),high);same.invoke(script,alias(1),low);
        check(same.get(100,fields(client)[0])==high[1],"Repeated callback weakened owner priority");
        auto changed=original;put16(changed,input.exports.at(registration).begin,0xd);bool refused=false;try{(void)adapt(Script(changed),client,{0});}catch(const std::exception&){refused=true;}check(refused,"Changed registrar accepted");
        changed=original;put16(changed,input.exports.at(consumer).begin+2,0xa3);refused=false;
        try{(void)adapt(Script(changed),client,{0});}catch(const std::exception&){refused=true;}check(refused,"Value-returning consumer accepted");
    }
    auto server=fixture(false),client=fixture(true),a=caller(),b=caller();
    std::vector<Source> sources{{"scripts/zm/_zm_perks.gsc","library",0,server,true},{"scripts/zm/_zm_perks.csc","library",0,client,true},
        {"scripts/test/a.gsc","alpha",1,a,true},{"scripts/test/a.csc","alpha",1,a,true},
        {"scripts/test/b.gsc","beta",2,b,true},{"scripts/test/b.csc","beta",2,b,true}};
    const auto result=script_callback_registry::resolve(sources);check(result.outputs.size()==6,"Paired callback plan incomplete");
    for(const auto& output:result.outputs)if(output.name.find("/test/")!=std::string::npos) {
        const Script rewritten(output.bytes);const auto rank=output.name.find("/a.")!=std::string::npos?0u:1u;
        check(rewritten.imports[0].symbol==alias(rank),"Paired caller priority differs");
    }
    auto already=sources;for(const auto& output:result.outputs)for(auto& source:already)if(source.name==output.name)source.bytes=output.bytes;
    check(script_callback_registry::resolve(already).outputs.empty(),"Repeated planning accumulates wrappers");
    sources[4].rank=sources[5].rank=1;check(script_callback_registry::resolve(sources).outputs.empty(),"Tied provider priority accepted");sources[4].rank=sources[5].rank=2;
    auto foreign=fixture(false);const Script f(foreign);foreign[f.exports.at(registration).record+16]=1;foreign[f.exports.at(registration).record+17]=0x20;
    auto shadowed=script_dependencies::merge(a,{"scripts/test/variadic"});
    const Script shadow_script(shadowed);const auto include_table=read32(shadowed,12);
    const auto first=read32(shadowed,include_table),second=read32(shadowed,include_table+4);put32(shadowed,include_table,second);put32(shadowed,include_table+4,first);
    sources[2].bytes=sources[3].bytes=shadowed;sources.push_back({"scripts/test/variadic.gsc","other",3,foreign,true});sources.push_back({"scripts/test/variadic.csc","other",3,foreign,true});
    check(script_callback_registry::resolve(sources).outputs.size()==4,"Earlier variadic native binding displaced");
    sources.resize(6);sources[2].bytes=sources[3].bytes=a;
    sources[1].provider="other";check(script_callback_registry::resolve(sources).outputs.empty(),"Mismatched library owners accepted");sources[1].provider="library";
    sources[3].provider="other";check(script_callback_registry::resolve(sources).outputs.size()==4,"Unpaired caller received an adapter");
    auto damaged=client;const Script c(client);damaged[c.exports.at(registration).record+16]=4;sources[1].bytes=damaged;
    check(script_callback_registry::resolve(sources).outputs.empty(),"Partial transaction escaped invalid client contract");
    std::cout<<"Paired callback priority, generated VM execution, ownership and lifecycle tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
