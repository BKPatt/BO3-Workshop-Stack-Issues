#include "script_lifecycle.hpp"
#include "script_system_startup.hpp"
#include "script_initialization_includes.hpp"
#include "script_asset_lookup.hpp"
#include <fstream>
#include <iostream>
#include <filesystem>
#include <sstream>
using namespace script_composition;
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
struct Function { uint32_t name;uint8_t params=0;std::vector<std::tuple<uint32_t,uint8_t,uint8_t>> calls;bool text=false;bool branching=false; };
Bytes fixture(std::vector<Function> functions,std::vector<std::string> includes={}) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    struct E { uint32_t name,at;uint8_t params; };std::vector<E> exports;
    struct I {uint32_t name,ref;uint8_t params,flags;};std::vector<I> imports;
    std::vector<uint32_t> strings;
    auto op=[&](uint16_t n){const auto at=b.size();b.resize(at+2);put16(b,at,n);};
    for(const auto& f:functions) {
        b.resize(aligned(b.size(),16));exports.push_back({f.name,offset(b.size()),f.params});
        op(0xd); // CheckClearParams
        if(f.branching) {
            const auto start=exports.back().at;
            op(0x394a);append32(b,0x38); // Switch table at start+0x40.
            op(0x1c);b.resize(aligned(b.size(),4));strings.push_back(offset(b.size()));append32(b,0);op(0x10);
            b.resize(start+0x3e);op(0x15);append32(b,1); // EndSwitch, one string case.
            strings.push_back(offset(b.size()));append32(b,0);append32(b,static_cast<uint32_t>(-0x44));
        }
        if(f.text) {op(0x1c);b.resize(aligned(b.size(),4));strings.push_back(offset(b.size()));append32(b,0);}
        for(const auto& [name,params,flags]:f.calls) {
            const auto ref=offset(b.size());op(0x76);b.push_back(params);b.resize(aligned(b.size(),8)+8);
            imports.push_back({name,ref,params,flags});
        }
        op(0x10);
    }
    put32(b,20,0x100);put32(b,48,offset(b.size()-0x100));
    std::vector<uint32_t> names;
    for(const auto& name:includes) {names.push_back(offset(b.size()));b.insert(b.end(),name.begin(),name.end());b.push_back(0);}
    b.resize(aligned(b.size(),4));put32(b,12,offset(b.size()));b[68]=static_cast<uint8_t>(names.size());
    for(const auto at:names)append32(b,at);
    put32(b,32,offset(b.size()));put16(b,58,static_cast<uint16_t>(exports.size()));
    for(const auto& e:exports) {append32(b,0);append32(b,e.at);append32(b,e.name);append32(b,123);b.push_back(e.params);b.push_back(0);b.resize(b.size()+2);}
    put32(b,36,offset(b.size()));put16(b,60,static_cast<uint16_t>(imports.size()));
    for(const auto& i:imports) {append32(b,i.name);append32(b,123);const auto at=b.size();b.resize(at+4);put16(b,at,1);b[at+2]=i.params;b[at+3]=i.flags;append32(b,i.ref);}
    const auto text=offset(b.size());b.insert(b.end(),{'h','e','l','l','o',0});
    for(const auto ref:strings)put32(b,ref,text);
    b.resize(aligned(b.size(),4));put32(b,24,offset(b.size()));put16(b,56,strings.empty()?0:1);
    if(!strings.empty()){append32(b,text);append32(b,offset(strings.size()));for(const auto ref:strings)append32(b,ref);}
    return b;
}
Bytes read_file(const std::filesystem::path& path) {std::ifstream f(path,std::ios::binary);check(bool(f),"Cannot read fixture");return {std::istreambuf_iterator<char>(f),{}};}
Bytes startup_fixture(uint32_t initializer,bool prefix=true) {
    using script_lifecycle::identifier;
    auto b=fixture({{identifier("__init__"),0}} ,{"scripts/test/init","scripts/shared/callback_shared","scripts/shared/system_shared"});
    // Keep synthetic bytecode separate from its metadata, as real compilers do.
    auto code=b;code.resize(0x100);std::vector<std::tuple<Symbol,uint32_t,uint8_t,uint8_t>> calls;
    auto op=[&](uint16_t value){auto at=code.size();code.resize(at+2);put16(code,at,value);};
    auto call=[&](Symbol symbol,uint8_t params,uint8_t flags) {
        auto ref=offset(code.size());op(flags==0x21?0x3949:0x2cd7);
        if(flags!=0x21)code.push_back(0);
        code.resize(aligned(code.size(),8));append32(code,symbol.second);append32(code,0);
        calls.emplace_back(symbol,ref,params,flags);
    };
    op(0x200d);
    if(prefix){op(0x200e);call({777,initializer},0,2);op(0x3d83);}
    op(0x200e);call({identifier("clientids"),identifier("init")},0,0x21);
    call({identifier("callback"),identifier("on_start_gametype")},1,2);op(0x3d83);op(0x2010);
    code.resize(aligned(code.size(),16));const auto registration=offset(code.size());
    op(0x200d);op(0x200e);op(0x26a2);op(0x2455);
    call({identifier("clientids"),identifier("__init__")},0,0x21);
    op(0x303f);code.resize(aligned(code.size(),4));const auto label_ref=offset(code.size());append32(code,0);
    call({identifier("system"),identifier("register")},4,2);op(0x3d83);op(0x2010);
    const auto end=offset(code.size());code.resize(aligned(code.size(),4));
    const auto exports=offset(code.size());append32(code,0);append32(code,0x100);append32(code,identifier("__init__"));append32(code,identifier("clientids"));code.insert(code.end(),{0,0,0,0});
    append32(code,0);append32(code,registration);append32(code,identifier("register_system"));append32(code,identifier("clientids"));code.insert(code.end(),{0,2,0,0});
    const auto imports=offset(code.size());
    for(const auto& [symbol,ref,params,flags]:calls){append32(code,symbol.second);append32(code,symbol.first);code.insert(code.end(),{1,0,params,flags});append32(code,ref);}
    const auto label=offset(code.size());code.insert(code.end(),{'c','l','i','e','n','t','i','d','s',0});put32(code,label_ref,label);
    code.resize(aligned(code.size(),4));put32(code,24,offset(code.size()));append32(code,label);append32(code,1);append32(code,label_ref);
    put32(code,32,exports);put16(code,58,2);put32(code,36,imports);put16(code,60,static_cast<uint16_t>(calls.size()));put16(code,56,1);
    put32(code,48,end-0x100);code[68]=0;
    return script_dependencies::merge(code,Script(b).includes);
}
int main(int argc,char** argv)try {
    if(argc==3) {
        // TSV supplied by private capture tooling: active, rank, provider, name, path.
        std::ifstream rows(argv[1]);check(bool(rows),"Cannot read manifest");std::vector<Bytes> bytes;std::vector<Source> sources;std::string row;
        while(std::getline(rows,row)) {
            std::istringstream line(row);std::string active,rank,provider,name,path;
            std::getline(line,active,'\t');std::getline(line,rank,'\t');std::getline(line,provider,'\t');std::getline(line,name,'\t');std::getline(line,path);
            bytes.push_back(read_file(path));sources.push_back({name,provider,std::stoull(rank),{},active=="1"});
        }
        for(size_t i=0;i<sources.size();++i)sources[i].bytes=bytes[i];
        auto startup=script_system_startup::resolve(sources);
        for(auto& input:sources)for(const auto& output:startup.outputs)if(input.active && input.name==output.name)input.bytes=output.bytes;
        auto initialization=script_initialization_includes::resolve(sources);
        for(auto& input:sources)for(const auto& output:initialization.outputs)if(input.active && input.name==output.name)input.bytes=output.bytes;
        auto result=script_lifecycle::restore_empty(sources);
        for(auto prior:{&initialization,&startup}) {
            for(auto& output:prior->outputs) {
                const auto found=std::find_if(result.outputs.begin(),result.outputs.end(),[&](const auto& item){return item.name==output.name;});
                if(found==result.outputs.end())result.outputs.push_back(std::move(output));
                else {found->functions+=output.functions;found->includes+=output.includes;}
            }
            result.diagnostics.insert(result.diagnostics.end(),prior->diagnostics.begin(),prior->diagnostics.end());
        }
        std::filesystem::create_directories(argv[2]);
        for(const auto& x:result.outputs) {
            auto path=std::filesystem::path(argv[2])/std::filesystem::path(x.name).filename();std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(x.bytes.data()),x.bytes.size());
            std::cout<<"COMPOSED "<<x.name<<" functions="<<x.functions<<" includes="<<x.includes<<" bytes="<<x.bytes.size()<<"\n";
        }
        for(const auto& message:result.diagnostics)std::cout<<"REFUSED "<<message<<"\n";
        std::cout<<"OUTPUTS "<<result.outputs.size()<<"\n";return 0;
    }

    const auto space=script_lifecycle::identifier("zm_ffotd");
    const auto hook=script_lifecycle::identifier("main_end");
    auto make=[&](bool content) {
        auto b=fixture({{hook,0,{},content}});
        put32(b,read32(b,32)+12,space);return b;
    };
    auto winner=make(false),donor=make(true);
    const std::string name="scripts/zm/_zm_ffotd.csc";
    std::vector<Source> sources{{name,"amber",0,winner,true},{name,"violet",1,donor,false}};
    auto result=script_lifecycle::restore_empty(sources);
    check(result.outputs.size()==1,"Empty engine lifecycle hook hid an implementation");
    auto merged=result.outputs[0].bytes;const Script parsed(merged);
    check(parsed.exports.size()==1 && parsed.strings.size()==1,"Lifecycle implementation was not retained");
    const auto body=inspect_body(parsed,parsed.exports.at({space,hook}));
    check(body.strings.size()==1,"Lifecycle string relocation lost");
    sources[0].bytes=merged;check(script_lifecycle::restore_empty(sources).outputs.empty(),"Lifecycle composition repeated");
    sources[0].bytes=donor;sources[1].bytes=winner;
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Nonempty winning hook was replaced");
    sources[0].bytes=winner;sources[1].bytes=donor;
    sources[0].name=sources[1].name="scripts/test/library.csc";
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Arbitrary no-op function was replaced");
    sources[0].name=sources[1].name=name;
    auto damaged=donor;put16(damaged,Script(donor).exports.at({space,hook}).begin+2,0xffff);sources[1].bytes=damaged;
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Invalid donor opcode accepted");
    sources[1].bytes=donor;sources.push_back({name,"indigo",1,donor,false});
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Ambiguous lifecycle donor accepted");
    auto switching=fixture({{hook,0,{},false,true}});put32(switching,read32(switching,32)+12,space);
    sources={{name,"amber",0,winner,true},{name,"violet",1,switching,false}};
    auto switched=script_lifecycle::restore_empty(sources);
    for(const auto& message:switched.diagnostics)std::cerr<<message<<"\n";
    check(switched.outputs.size()==1,"Switch lifecycle body was discarded");
    const Script switch_script(switched.outputs[0].bytes);
    check(inspect_body(switch_script,switch_script.exports.at({space,hook})).strings.size()==2,"Switch case string relocations lost");
    auto invalid_switch=switching;put32(invalid_switch,0x148,0x7fffffff);sources[1].bytes=invalid_switch;
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Switch target outside donor accepted");
    invalid_switch=switching;put32(invalid_switch,0x148,static_cast<uint32_t>(-8));sources[1].bytes=invalid_switch;
    check(script_lifecycle::restore_empty(sources).outputs.empty(),"Branch into switch data accepted");
    // Independent startup has no provider IDs or creator-specific hashes.
    auto primary=startup_fixture(101),secondary=startup_fixture(202),stock=startup_fixture(0,false);
    auto library=fixture({{101,0},{202,0}}),system=fixture({{script_lifecycle::identifier("register"),4}});
    for(const auto& [_,e]:Script(library).exports)put32(library,e.record+12,777);
    put32(system,read32(system,32)+12,script_lifecycle::identifier("system"));
    const std::string system_name="scripts/zm/gametypes/_clientids.gsc";
    sources={{system_name,"amber",0,primary,true},{system_name,"violet",1,secondary,false},
        {system_name,"indigo",2,primary,false},{"scripts/test/init.gsc","amber",0,library,true},
        {"scripts/shared/system_shared.gsc","",3,system,true}};
    auto start=script_system_startup::resolve(sources);
    check(start.outputs.size()==1 && start.outputs[0].functions==1,"Another provider's initializer lost, or the winner's own duplicated");
    {
        // A winner alone, or with providers that call only its own initializers,
        // keeps its startup exactly as shipped (its callbacks may run them again).
        const std::vector<Source> alone{sources[0],sources[3],sources[4]};
        check(script_system_startup::resolve(alone).outputs.empty(),"A single provider's startup was rewritten");
        const std::vector<Source> same{sources[0],sources[2],sources[3],sources[4]};
        check(script_system_startup::resolve(same).outputs.empty(),"Providers sharing the winner's initializer rewrote its startup");
    }
    {
        auto duplicate_primary=script_dependencies::merge(primary,{"scripts/test/duplicate"});
        auto duplicate_secondary=script_dependencies::merge(secondary,{"scripts/test/duplicate"});
        auto ordered=sources;ordered[0].bytes=duplicate_primary;ordered[1].bytes=duplicate_secondary;
        ordered.push_back({"scripts/test/duplicate.gsc","last",4,library,true});
        const auto composed=script_system_startup::resolve(ordered);
        check(composed.diagnostics.empty() && composed.outputs.size()==1 && composed.outputs[0].functions==1,
            "Later duplicate startup export displaced the first native binding");
    }
    // The frontend may have linked the stock system_shared dependency before
    // the extension is injected.  Its immutable source is then absent from
    // the capture set, but the engine still owns the linked export.  Startup
    // composition must retain the verified custom registrations in that
    // situation instead of discarding the whole transaction.
    auto engine_linked=sources;
    engine_linked.erase(std::remove_if(engine_linked.begin(),engine_linked.end(),[](const auto& source) {
        return source.name=="scripts/shared/system_shared.gsc";
    }),engine_linked.end());
    const auto linked_start=script_system_startup::resolve(engine_linked);
    check(linked_start.outputs.size()==1 && linked_start.outputs[0].functions==1,
        "Linked engine system dependency discarded custom registrations");
    const auto renamed=[](const Script& script) {
        return std::count_if(script.strings.begin(),script.strings.end(),[](const auto& s){return s.text=="bo3stack_custom_clientids";});
    };
    const Symbol ids_init{script_lifecycle::identifier("clientids"),script_lifecycle::identifier("__init__")};
    auto retained=start.outputs[0].bytes;const Script retained_script(retained);
    check(!renamed(retained_script),"Custom registration renamed although no provider ignores clientids");
    check(inspect_body(retained_script,retained_script.exports.at(ids_init)).calls.size()==3,"The winner's own initializer no longer runs in its __init__");
    {
        // Another provider ignoring the stock clientids system would skip the
        // winner's whole custom startup: only then does it get its own name.
        auto ignoring=fixture({{1,0,{{script_lifecycle::identifier("ignore"),1,2}},true}});
        put32(ignoring,Script(ignoring).imports.front().record+4,script_lifecycle::identifier("system"));
        const auto label=offset(ignoring.size());ignoring.insert(ignoring.end(),{'c','l','i','e','n','t','i','d','s',0});
        put32(ignoring,read32(ignoring,24),label);
        auto with_ignore=sources;with_ignore.push_back({"scripts/test/ignore.gsc","violet",1,ignoring,true});
        const auto ignored=script_system_startup::resolve(with_ignore);
        check(ignored.outputs.size()==1,"Startup not adapted to a provider ignoring clientids");
        const Script adapted(ignored.outputs[0].bytes);
        check(renamed(adapted)==1 && inspect_body(adapted,adapted.exports.at(ids_init)).calls.size()==3,"Ignored custom startup was not kept whole under its own name");
        const std::vector<Source> alone_ignored{sources[0],sources[3],sources[4],with_ignore.back()};
        const auto single=script_system_startup::resolve(alone_ignored);
        check(single.outputs.size()==1 && single.outputs[0].functions==0 && renamed(Script(single.outputs[0].bytes))==1,
            "A single provider's startup was not protected from another provider's ignore");
    }
    sources[0].bytes=retained;check(script_system_startup::resolve(sources).outputs.empty(),"Startup registrations duplicated on repeated pass");
    sources[0].bytes=stock;check(script_system_startup::resolve(sources).outputs.size()==1,"Stock winner hid custom initializers");
    sources[0].bytes=primary;auto invalid=secondary;put16(invalid,0x102,0xffff);sources[1].bytes=invalid;
    check(script_system_startup::resolve(sources).outputs.empty(),"Malformed initializer partially committed");
    sources[1].bytes=secondary;sources[3].name="scripts/test/missing.gsc";
    check(script_system_startup::resolve(sources).outputs.empty(),"Unresolved initializer was registered");
    auto consumer=fixture({{1,0}}),displaced=fixture({{1,0}},{"scripts/test/service"});
    auto automatic=fixture({{99,0}});automatic[read32(automatic,32)+17]=2;
    sources={{"scripts/test/main.csc","amber",0,consumer,true},{"scripts/test/main.csc","violet",1,displaced,false},
        {"scripts/test/service.csc","indigo",2,automatic,true}};
    auto initialized=script_initialization_includes::resolve(sources);
    check(initialized.outputs.size()==1 && initialized.outputs[0].includes==1,"Uncalled initializer include was lost");
    auto ordinary=fixture({{99,0}});sources[2].bytes=ordinary;
    check(script_initialization_includes::resolve(sources).outputs.empty(),"Unrelated include without initialization was retained");
    auto through=fixture({{55,0}},{"scripts/test/child"});sources[2].bytes=through;
    sources.push_back({"scripts/test/child.csc","indigo",2,automatic,true});
    check(script_initialization_includes::resolve(sources).outputs.size()==1,"Transitive initializer include was lost");
    auto cycle=script_dependencies::merge(automatic,{"scripts/test/main"});sources[3].bytes=cycle;
    check(script_initialization_includes::resolve(sources).outputs.size()==1,"Native-supported include cycle lost initialization");
    auto binding_caller=fixture({{1,0,{{99,0,2}}}},{"scripts/test/bound"});sources[0].bytes=binding_caller;sources[2].bytes=automatic;sources.pop_back();
    sources.push_back({"scripts/test/bound.csc","amber",0,ordinary,true});
    const auto ordered_initialization=script_initialization_includes::resolve(sources);
    check(ordered_initialization.diagnostics.size()==1 &&
        ordered_initialization.diagnostics[0].find("follow the winner's")!=std::string::npos && ordered_initialization.outputs.size()==1 &&
        Script(ordered_initialization.outputs[0].bytes).includes==std::vector<std::string>{"scripts/test/bound","scripts/test/service"},
        "Appended initializer include displaced an earlier native callback binding");
    // Without a competing export, the displaced provider's initializer include
    // goes first, so the winner's own includes initialize after it.
    auto unrelated=fixture({{98,0}});sources.back().bytes=unrelated;
    const auto front_initialization=script_initialization_includes::resolve(sources);
    check(front_initialization.diagnostics.empty() && front_initialization.outputs.size()==1 &&
        Script(front_initialization.outputs[0].bytes).includes==std::vector<std::string>{"scripts/test/service","scripts/test/bound"},
        "Displaced initializer include did not initialize before the winner's includes");
    std::cout<<"Generic empty engine lifecycle hooks preserve contributions, ownership, scope and refusal semantics.\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
