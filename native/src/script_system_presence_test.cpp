#include "script_system_presence.hpp"
#include <iostream>
#include <variant>
using namespace script_composition;
namespace ops=script_opcode_semantics;
using script_lifecycle::identifier;
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }

// One autoexec detector: isdefined(level.system_funcs[<local 0>]), then End.
// `ignorer` adds an unrelated function calling system::ignore instead.
Bytes fixture(bool ignorer,bool target_inside=false) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    auto op=[&](uint16_t n){b.resize(aligned(b.size(),2));const auto at=b.size();b.resize(at+2);put16(b,at,n);};
    uint32_t ref=0;
    if(ignorer) {
        op(0x200e);ref=offset(b.size());op(0x2cd7);b.push_back(0);b.resize(aligned(b.size(),8));append32(b,identifier("ignore"));append32(b,0);
        op(0x3d83);op(0x10);
    } else {
        if(target_inside) { op(ops::emit_jump);const auto at=b.size();b.resize(at+2);put16(b,at,4); } // Lands on the field load.
        op(0x2315);b.push_back(0);b.push_back(0);                    // EvalLocalVariableCached 0
        op(ops::emit_eval_level_field);b.resize(aligned(b.size(),4));append32(b,identifier("system_funcs"));
        op(ops::emit_eval_array);op(ops::emit_is_defined);op(0x10);
    }
    put32(b,20,0x100);put32(b,48,offset(b.size()-0x100));b.resize(aligned(b.size(),4));
    put32(b,32,offset(b.size()));put16(b,58,1);
    append32(b,0);append32(b,0x100);append32(b,identifier(ignorer?"setup":"detector"));append32(b,identifier("test"));
    b.push_back(0);b.push_back(ignorer?0:2);b.resize(b.size()+2);
    put32(b,36,offset(b.size()));put16(b,60,ignorer?1:0);
    if(ignorer) {append32(b,identifier("ignore"));append32(b,identifier("system"));b.insert(b.end(),{1,0,1,2});append32(b,ref);}
    put32(b,24,offset(b.size()));put16(b,56,0);put32(b,28,offset(b.size()));
    return b;
}

// Interpreter for the opcode subset used by the detector and its guard.
struct Undefined {};
struct Record { std::optional<int> ignore; };
using Value=std::variant<Undefined,int,std::string,const Record*>;
int run(const Bytes& b,const std::string& key,const std::map<std::string,Record>& systems) {
    std::vector<Value> stack;const Record* object=nullptr;size_t p=read32(b,20);
    for(int steps=0;steps<200;++steps) {
        p=aligned(p,2);const auto v=read16(b,p);p+=2;
        const auto pop=[&]{check(!stack.empty(),"Stack underflow");auto x=stack.back();stack.pop_back();return x;};
        const auto truth=[&]{auto x=pop();check(std::holds_alternative<int>(x),"Branch on non-int");return std::get<int>(x)!=0;};
        const auto displacement=[&]{p=aligned(p,2);const auto d=static_cast<int16_t>(read16(b,p));p+=2;return d;};
        if(v==0x10) { auto x=pop();check(std::holds_alternative<int>(x),"Detector result is not an int");return std::get<int>(x); }
        else if(ops::is(ops::eval_local_cached,v)) { check(b[p]==0,"Unexpected local");p+=1;stack.push_back(key); }
        else if(v==ops::emit_eval_level_field) { p=aligned(p,4);check(read32(b,p)==identifier("system_funcs"),"Unexpected level field");p+=4;stack.push_back(std::string("<system_funcs>")); }
        else if(v==ops::emit_eval_array) {
            pop();auto k=pop();const auto found=systems.find(std::get<std::string>(k));
            if(found==systems.end())stack.push_back(Undefined{});else stack.push_back(&found->second);
        }
        else if(v==ops::emit_is_defined) { auto x=pop();stack.push_back(std::holds_alternative<Undefined>(x)?0:1); }
        else if(v==ops::emit_cast_field_object) { auto x=pop();check(std::holds_alternative<const Record*>(x),"Cast of non-object");object=std::get<const Record*>(x); }
        else if(v==ops::emit_eval_field) {
            p=aligned(p,4);check(read32(b,p)==identifier("ignore") && object,"Unexpected field read");p+=4;
            if(object->ignore)stack.push_back(*object->ignore);else stack.push_back(Undefined{});
        }
        else if(v==ops::emit_jump_on_false) { const auto d=displacement();if(!truth())p+=d; }
        else if(v==ops::emit_jump_on_true) { const auto d=displacement();if(truth())p+=d; }
        else if(v==ops::emit_jump) { const auto d=displacement();p+=d; }
        else if(v==ops::emit_get_byte) { stack.push_back(int(b[p]));p+=1; }
        else if(v==ops::emit_get_zero) stack.push_back(0);
        else throw std::runtime_error("Interpreter met an unexpected opcode");
    }
    throw std::runtime_error("Detector did not finish");
}

int main() try {
    check(identifier("system_funcs")==0x7f4a0caa && identifier("ignore")==0x2bafb34f,"Field hashes");
    for(const auto v:ops::eval_local_cached)check(opcode(v)==Op::byte,"Cached local layout");
    for(const auto v:ops::eval_level_field)check(opcode(v)==Op::dword,"Level field layout");
    for(const auto v:ops::eval_array)check(opcode(v)==Op::plain,"EvalArray layout");
    for(const auto v:ops::is_defined)check(opcode(v)==Op::plain,"IsDefined layout");
    check(ops::is(ops::eval_level_field,ops::emit_eval_level_field) && ops::is(ops::eval_array,ops::emit_eval_array) &&
        ops::is(ops::is_defined,ops::emit_is_defined),"Canonical emitters are listed aliases");
    check(opcode(ops::emit_jump)==Op::jump && opcode(ops::emit_jump_on_false)==Op::condition && opcode(ops::emit_jump_on_true)==Op::condition &&
        opcode(ops::emit_get_byte)==Op::byte && opcode(ops::emit_get_zero)==Op::plain && opcode(ops::emit_cast_field_object)==Op::plain &&
        opcode(ops::emit_eval_field)==Op::dword,"Emitted layouts");

    const auto detector=fixture(false),setup=fixture(true);
    const std::map<std::string,Record> systems{{"active",{}},{"enabled",{0}},{"disabled",{1}}};
    check(run(detector,"disabled",systems)==1,"Original detector should see the placeholder");

    size_t count=0;const auto rewritten=script_system_presence::rewrite(detector,&count);
    check(rewritten && count==1,"Presence test was not rewritten");
    check(run(*rewritten,"missing",systems)==0,"Missing system reported present");
    check(run(*rewritten,"active",systems)==1,"Registered system without ignore field lost");
    check(run(*rewritten,"enabled",systems)==1,"Registered enabled system lost");
    check(run(*rewritten,"disabled",systems)==0,"Ignored placeholder still reported present");
    check(!script_system_presence::rewrite(fixture(false,true)),"Branch into the test window was rewritten");

    using Source=script_composition::Source;
    auto outputs=[&](std::vector<Source> inputs){return script_system_presence::resolve(inputs).outputs.size();};
    check(outputs({{"scripts/a/detector.gsc","A",0,detector,true},{"scripts/b/setup.gsc","B",1,setup,true}})==1,"Cross-provider ignore not honored");
    check(outputs({{"scripts/a/detector.gsc","A",0,detector,true},{"scripts/a/setup.gsc","A",0,setup,true}})==0,"Single-provider behavior changed");
    check(outputs({{"scripts/a/detector.gsc","A",0,detector,true},{"scripts/b/setup.gsc","B",1,setup,false}})==0,"Inactive ignore call counted");
    check(outputs({{"scripts/a/detector.gsc","",0,detector,true},{"scripts/b/setup.gsc","B",1,setup,true}})==0,"Stock script rewritten");
    check(outputs({{"scripts/shared/system_shared.gsc","A",0,detector,true},{"scripts/b/setup.gsc","B",1,setup,true}})==0,"Contract owner rewritten");
    std::cout<<"System presence tests honor cross-provider ignore placeholders; stock, owner and single-provider scripts unchanged.\n";
    return 0;
} catch(const std::exception& error) { std::cerr<<error.what()<<"\n";return 1; }
