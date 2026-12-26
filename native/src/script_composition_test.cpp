#include "script_composition.hpp"
#include "script_arity.hpp"
#include "script_asset_lookup.hpp"
#include "script_vm_pairing.hpp"
#include "script_system_startup.hpp"
#include "script_initialization_includes.hpp"
#include "script_lifecycle.hpp"
#include "script_residency.hpp"
#include "script_callback_registry.hpp"
#include <fstream>
#include <iostream>
#include <filesystem>
#include <sstream>
using namespace script_composition;
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
struct Function { uint32_t name;uint8_t params=0;std::vector<std::tuple<uint32_t,uint8_t,uint8_t>> calls;bool text=false; };
Bytes fixture(std::vector<Function> functions,std::vector<std::string> includes={}) {
    Bytes b(0x100);const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(b.data(),magic,8);
    struct E { uint32_t name,at;uint8_t params; };std::vector<E> exports;
    struct I {uint32_t name,ref;uint8_t params,flags;};std::vector<I> imports;
    std::vector<uint32_t> strings;
    auto op=[&](uint16_t n){const auto at=b.size();b.resize(at+2);put16(b,at,n);};
    for(const auto& f:functions) {
        b.resize(aligned(b.size(),16));exports.push_back({f.name,offset(b.size()),f.params});
        op(0xd); // CheckClearParams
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
int main(int argc,char** argv)try {
    if(argc==3 || argc==4) {
        // TSV supplied by private capture tooling: active, rank, provider, name, path.
        std::ifstream rows(argv[1]);check(bool(rows),"Cannot read manifest");std::vector<Bytes> bytes;std::vector<Source> sources;std::string row;
        while(std::getline(rows,row)) {
            std::istringstream line(row);std::string active,rank,provider,name,path;
            std::getline(line,active,'\t');std::getline(line,rank,'\t');std::getline(line,provider,'\t');std::getline(line,name,'\t');std::getline(line,path);
            bytes.push_back(read_file(path));sources.push_back({name,provider,std::stoull(rank),{},active!="0",active=="2"});
        }
        for(size_t i=0;i<sources.size();++i)sources[i].bytes=bytes[i];
        Result startup,initialization,lifecycle;
        if(argc==4 && std::string_view(argv[3])=="callbacks") {
            const auto callbacks=script_callback_registry::resolve(sources);
            std::filesystem::create_directories(argv[2]);
            for(const auto& diagnostic:callbacks.diagnostics)std::cout<<diagnostic<<'\n';
            for(const auto& output:callbacks.outputs) {
                auto path=std::filesystem::path(argv[2])/output.name;std::filesystem::create_directories(path.parent_path());
                std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(output.bytes.data()),static_cast<std::streamsize>(output.bytes.size()));
                std::cout<<output.name<<" "<<output.bytes.size()<<'\n';
            }
            return callbacks.outputs.empty()?2:0;
        }
        if(argc==4) {
            check(std::string_view(argv[3])=="pipeline","Unknown capture mode");
            startup=script_system_startup::resolve(sources);
            for(const auto& output:startup.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
            initialization=script_initialization_includes::resolve(sources);
            for(const auto& output:initialization.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
            lifecycle=script_lifecycle::restore_empty(sources);
            for(const auto& output:lifecycle.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
        }
        const auto arity=script_arity::resolve(sources);
        for(const auto& output:arity.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
        auto result=resolve(sources);
        for(const auto prior:std::initializer_list<const Result*>{&arity,&lifecycle,&initialization,&startup}) {
            for(const auto& output:prior->outputs)if(std::none_of(result.outputs.begin(),result.outputs.end(),[&](const auto& x){return x.name==output.name;}))result.outputs.push_back(output);
            result.diagnostics.insert(result.diagnostics.end(),prior->diagnostics.begin(),prior->diagnostics.end());
        }
        if(argc==4) {
            for(const auto& output:result.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
            auto callbacks=script_callback_registry::resolve(sources);
            for(auto& output:callbacks.outputs) {
                const auto found=std::find_if(result.outputs.begin(),result.outputs.end(),[&](const auto& x){return x.name==output.name;});
                if(found==result.outputs.end())result.outputs.push_back(std::move(output));
                else *found=std::move(output);
            }
            result.diagnostics.insert(result.diagnostics.end(),callbacks.diagnostics.begin(),callbacks.diagnostics.end());
            for(const auto& output:result.outputs)for(auto& source:sources)if(source.active && source.name==output.name)source.bytes=output.bytes;
            auto pairing=script_vm_pairing::resolve(sources);
            for(auto& output:pairing.outputs) {
                const auto found=std::find_if(result.outputs.begin(),result.outputs.end(),[&](const auto& x){return x.name==output.name;});
                if(found==result.outputs.end())result.outputs.push_back(std::move(output));
                else *found=std::move(output);
            }
            result.diagnostics.insert(result.diagnostics.end(),pairing.diagnostics.begin(),pairing.diagnostics.end());
        }
        std::filesystem::create_directories(argv[2]);
        for(const auto& x:result.outputs) {
            auto path=std::filesystem::path(argv[2])/(argc==4?std::filesystem::path(x.name):std::filesystem::path(x.name).filename());
            std::filesystem::create_directories(path.parent_path());std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(x.bytes.data()),x.bytes.size());
            std::cout<<"COMPOSED "<<x.name<<" functions="<<x.functions<<" includes="<<x.includes<<" bytes="<<x.bytes.size()<<"\n";
        }
        for(const auto& message:result.diagnostics)std::cout<<"REFUSED "<<message<<"\n";
        std::cout<<"OUTPUTS "<<result.outputs.size()<<"\n";return 0;
    }
    {
        // Reproduce a verified adapter followed by an include-only planner.
        // The native linker subsequently mutates each published allocation.
        // Re-running the planner must preserve the adapter's extra function
        // and use its immutable pre-composition bytes on every package pass.
        const auto original=fixture({{1,4}});
        const auto adapted=fixture({{1,4,{},true},{71,2}});
        const auto donor=fixture({{1,4}}, {"scripts/test/registration"});
        auto initializer=fixture({{9,0}});
        initializer[Script(initializer).exports.begin()->second.record+17]=2;
        script_residency::Store resident;
        script_residency::Lineage lineage;
        auto active=std::make_shared<Bytes>(adapted);
        const auto basis=std::make_shared<const script_residency::Basis>(script_residency::Basis{
            "scripts/test/protocol.csc","red","original-source-digest",original.data(),adapted});
        resident.retain(active);lineage.record({{active,basis}});
        for(unsigned pass=0;pass<3;++pass) {
            const auto selected=lineage.find(active->data(),basis->name,basis->provider);
            check(bool(selected),"Published transform lost its source checkpoint");
            std::vector<Source> inputs{{basis->name,"red",0,selected->bytes,true},
                {basis->name,"blue",1,donor,false},{"scripts/test/registration.csc","blue",1,initializer,true}};
            const auto result=script_initialization_includes::resolve(inputs);
            check(result.outputs.size()==1,"Later initializer pass did not exercise an include change");
            const Script script(result.outputs.front().bytes);
            check(script.exports.contains({123,71}) && script.includes.size()==1 &&
                std::equal(adapted.begin()+0x100,adapted.begin()+Script(adapted).code_end,
                    result.outputs.front().bytes.begin()+0x100),"Later planner discarded verified adapter code");
            active=std::make_shared<Bytes>(result.outputs.front().bytes);
            resident.retain(active);lineage.record({{active,selected}});
            // Export linkage flag plus a VM-local operand fixup.
            (*active)[script.exports.begin()->second.record+17]|=1;(*active)[0x104]=0xff;
        }
    }
    auto winner=fixture({{1,4}});
    auto donor=fixture({{1,4},{42,2,{{77,0,34}},true},{77,0,{{42,1,34}}}});
    auto caller=fixture({{99,0,{{42,2,2}}}},{"scripts/test/library"});
    std::vector<Source> sources{{"scripts/test/library.gsc","red",0,winner,true},{"scripts/test/library.gsc","blue",1,donor,false},{"scripts/test/caller.gsc","green",2,caller,true}};
    auto result=resolve(sources);check(result.outputs.size()==1,"Generic dependency closure did not compose");
    const Script merged(result.outputs[0].bytes),original(winner),other(donor);
    check(merged.exports.size()==3 && result.outputs[0].functions==2,"Recursive cyclic helpers lost");
    check(merged.exports.at({123,1}).begin==original.exports.at({123,1}).begin,"Winning function relocated");
    check(std::equal(winner.begin()+0x100,winner.begin()+original.code_end,result.outputs[0].bytes.begin()+0x100),"Winning bytecode changed");
    for(const auto name:{42u,77u}) {
        const auto& e=merged.exports.at({123,name});const auto body=inspect_body(merged,e);
        check(body.calls.size()==1,"Relocated recursive call lost");
        check((e.begin&15)==(other.exports.at({123,name}).begin&15),"Operand alignment changed");
    }
    check(merged.strings.size()==1 && merged.strings[0].text=="hello","String content lost");
    sources[0].bytes=result.outputs[0].bytes;check(resolve(sources).outputs.empty(),"Repeated composition is not idempotent");sources[0].bytes=winner;
    auto bad=donor;put16(bad,other.exports.at({123,77}).begin,0xffff);sources[1].bytes=bad;
    result=resolve(sources);check(result.outputs.empty() && !result.diagnostics.empty(),"Unsupported nested opcode did not roll back root");
    sources[1].bytes=donor;sources.push_back({"scripts/test/library.gsc","ambiguous",1,donor,false});
    check(resolve(sources).outputs.empty(),"Equal-rank donor ambiguity accepted");sources.pop_back();
    auto conflicting=fixture({{1,4},{42,1}});sources[0].bytes=conflicting;
    check(resolve(sources).outputs.empty(),"Winning argument mismatch overwritten");sources[0].bytes=winner;
    bad=donor;bad[other.exports.at({123,42}).record+17]=2;sources[1].bytes=bad;
    check(resolve(sources).outputs.empty(),"Initializer imported");
    bad=donor;bad[other.exports.at({123,42}).record+17]=1;sources[1].bytes=bad;
    check(resolve(sources).outputs.empty(),"Linked source reused");sources[1].bytes=donor;
    auto missing=fixture({{42,2,{{800,0,2}}}});sources[1].bytes=missing;
    check(resolve(sources).outputs.empty(),"Incomplete external closure committed");sources[1].bytes=donor;
    auto included=fixture({{42,2,{{800,0,2}}}},{"scripts/test/foreign"});
    auto foreign=fixture({{800,0}});sources[1].bytes=included;sources.push_back({"scripts/test/foreign.gsc","other",3,foreign,true});
    auto expanded=resolve(sources);check(expanded.outputs.size()==1 && expanded.outputs[0].includes==1,"Required donor include not preserved");
    check(Script(expanded.outputs[0].bytes).includes==std::vector<std::string>{"scripts/test/foreign"},"Unrelated donor includes copied");
    // The extension starts after stock scripts have linked. Stable metadata
    // must still satisfy a copied provider function's declared dependency.
    // Engine bytecode is neither a donor nor a writable target.
    {
        auto linked=foreign;
        linked[Script(linked).exports.at({123,800}).record+17]|=1;
        const auto untouched=linked;
        auto engine_sources=sources;
        engine_sources.back()={"scripts/test/foreign.gsc","",9,linked,true,true};
        auto completed=resolve(engine_sources);
        check(completed.diagnostics.empty() && completed.outputs.size()==1 &&
            completed.outputs[0].name=="scripts/test/library.gsc",
            "Linked engine metadata did not satisfy a donor dependency");
        check(Script(completed.outputs[0].bytes).exports.contains({123,42}) && linked==untouched,
            "Engine bytecode changed during metadata binding");
        engine_sources[0].metadata_only=true;
        check(resolve(engine_sources).outputs.empty(),"Metadata-only target received copied bytecode");
        engine_sources[0].metadata_only=false;engine_sources[1].metadata_only=true;
        check(resolve(engine_sources).outputs.empty(),"Metadata-only source supplied copied bytecode");
        engine_sources[1].metadata_only=false;
        auto private_engine=linked;private_engine[Script(linked).exports.at({123,800}).record+17]|=4;
        engine_sources.back().bytes=private_engine;
        check(resolve(engine_sources).outputs.empty(),"Private engine metadata satisfied an external import");
        auto short_engine=linked;short_engine.resize(40);engine_sources.back().bytes=short_engine;
        check(resolve(engine_sources).outputs.empty(),"Truncated engine metadata satisfied a dependency");
    }
    auto collision=fixture({{800,0},{1,4}});sources.back().bytes=collision;
    auto bound=fixture({{99,0,{{42,2,2},{1,2,2}}}},{"scripts/test/library"});sources[2].bytes=bound;
    check(resolve(sources).outputs.size()==1,"Indirect include changed unrelated caller scope");
    auto direct_binding=fixture({{1,4,{{1,2,2}}}});sources[0].bytes=direct_binding;
    check(resolve(sources).outputs.size()==1,"Later include incorrectly displaced the caller's own export");
    sources.pop_back();sources[0].bytes=winner;sources[1].bytes=donor;sources[2].bytes=caller;
    // Loading a dependency through another file does not expose its exports.
    auto transitive=fixture({{1,4}},{"scripts/test/intermediate"});
    auto intermediate=fixture({{700,0}},{"scripts/test/foreign"});
    sources[0].bytes=transitive;sources[1].bytes=included;
    sources.push_back({"scripts/test/intermediate.gsc","middle",5,intermediate,true});
    sources.push_back({"scripts/test/foreign.gsc","far",6,foreign,true});
    auto direct=resolve(sources);check(direct.outputs.size()==1 && direct.outputs[0].includes==1,"Transitive include incorrectly satisfied direct import");
    check(Script(direct.outputs[0].bytes).includes==std::vector<std::string>{"scripts/test/intermediate","scripts/test/foreign"},"Required direct declaration absent");
    sources.pop_back();sources.pop_back();sources[0].bytes=winner;sources[1].bytes=donor;
    // Include order, not source enumeration order, decides duplicate exports.
    // Missing closure dependencies must follow that same native selection.
    {
        auto empty=fixture({{1,0}});
        auto provided=fixture({{42,0,{{800,2,2}}}}, {"scripts/order/first","scripts/order/second"});
        auto consumer=fixture({{2,0,{{42,0,2}}}}, {"scripts/order/library"});
        auto first=fixture({{800,4}}),second=fixture({{800,4}});
        std::vector<Source> ordered{{"scripts/order/library.gsc","a",0,empty,true},
            {"scripts/order/library.gsc","b",1,provided,false},
            {"scripts/order/consumer.gsc","c",2,consumer,true},
            {"scripts/order/second.gsc","d",3,second,true},
            {"scripts/order/first.gsc","e",4,first,true}};
        auto composed=resolve(ordered);
        check(composed.diagnostics.empty() && composed.outputs.size()==1 &&
            Script(composed.outputs.front().bytes).includes==std::vector<std::string>{"scripts/order/first"},
            "Duplicate export did not retain donor include order");
        first=fixture({{800,1}});ordered[4].bytes=first;
        composed=resolve(ordered);
        check(composed.outputs.size()==1 && Script(composed.outputs.front().bytes).includes==std::vector<std::string>{"scripts/order/second"},
            "Incompatible first export concealed a later compatible export");
        first[Script(first).exports.at({123,800}).record+17]=0x20;
        composed=resolve(ordered);
        check(composed.outputs.size()==1 && Script(composed.outputs.front().bytes).includes==std::vector<std::string>{"scripts/order/first"},
            "Variadic export was rejected by fixed argument count");
        first[Script(first).exports.at({123,800}).record+17]=4;
        composed=resolve(ordered);
        check(composed.outputs.size()==1 && Script(composed.outputs.front().bytes).includes==std::vector<std::string>{"scripts/order/second"},
            "Private include export hid the next native binding");
        auto duplicate_scope=fixture({{1,0}}, {"scripts/order/first","scripts/order/second"});
        ordered[0].bytes=duplicate_scope;
        first=fixture({{800,4}});ordered[4].bytes=first;
        composed=resolve(ordered);
        check(composed.diagnostics.empty() && composed.outputs.size()==1 && composed.outputs.front().includes==0,
            "Already-visible duplicate exports refused a valid dependency closure");
    }
    // Adding an export to an earlier include must not shadow the binding of
    // another surviving consumer. Reject the complete root transaction.
    {
        auto empty=fixture({{1,0}}),late=fixture({{77,0}});
        auto provided=fixture({{42,0,{{77,0,0x22}}},{77,0}});
        auto consumer=fixture({{2,0,{{42,0,2},{77,0,2}}}}, {"scripts/shadow/early","scripts/shadow/late"});
        std::vector<Source> guarded{{"scripts/shadow/early.gsc","a",0,empty,true},
            {"scripts/shadow/early.gsc","b",1,provided,false},
            {"scripts/shadow/late.gsc","c",2,late,true},
            {"scripts/shadow/consumer.gsc","d",3,consumer,true}};
        const auto rejected=resolve(guarded);
        check(rejected.outputs.empty() && !rejected.diagnostics.empty(),"Copied export redirected an existing ordered binding");
    }
    // Only real outgoing server dependencies may introduce client siblings.
    // An unpaired initializer can bridge the root to a registration owner;
    // the owner's common helper must never become its parent.
    {
        const auto load_server=fixture({{1,0}}),load_client=fixture({{2,0}});
        auto character_server=fixture({{3,0,{{script_lifecycle::identifier("register"),5,2}}}},
            {"scripts/test/load","scripts/shared/clientfield_shared"});
        put32(character_server,read32(character_server,36)+4,script_lifecycle::identifier("clientfield"));
        const auto character_client=fixture({{4,0}},
            {"scripts/test/load"});
        const auto clientfield_server=fixture({{5,0}}),clientfield_client=fixture({{6,0}});
        const auto root_server=fixture({{7,0}}, {"scripts/test/initializer"}),root_client=fixture({{8,0}});
        const auto initializer=fixture({{9,0}}, {"scripts/test/characters"});
        std::vector<Source> paired_sources{
            {"scripts/test/load.gsc","",0,load_server,true},
            {"scripts/test/load.csc","",0,load_client,true},
            {"scripts/test/characters.gsc","mod",1,character_server,true},
            {"scripts/test/characters.csc","mod",1,character_client,true},
            {"scripts/shared/clientfield_shared.gsc","",0,clientfield_server,true},
            {"scripts/shared/clientfield_shared.csc","",0,clientfield_client,true},
            {"scripts/test/root.gsc","",0,root_server,true},
            {"scripts/test/root.csc","",0,root_client,true},
            {"scripts/test/initializer.gsc","mod",1,initializer,true}};
        const auto paired_result=script_vm_pairing::resolve(paired_sources);
        check(paired_result.diagnostics.empty() && paired_result.outputs.size()==1,
            "Client VM pairing did not repair an engine loader closure");
        check(paired_result.outputs[0].name=="scripts/test/root.csc" &&
            Script(paired_result.outputs[0].bytes).includes==std::vector<std::string>{"scripts/test/characters"},
            "Client VM pairing inverted the server dependency edge");
        {
            // A sibling that already includes the target would close a cycle
            // and run its autoexec before the target's.
            auto cyclic=paired_sources;
            const auto reaching=fixture({{4,0}}, {"scripts/test/load","scripts/test/root"});
            cyclic[3].bytes=reaching;
            const auto refused=script_vm_pairing::resolve(cyclic);
            check(refused.outputs.empty() && refused.diagnostics.size()==1 &&
                refused.diagnostics[0].find("cycle not added")!=std::string::npos,"Client VM pairing closed an include cycle");
        }
        {
            // A cycle closed only through includes this pairing added itself
            // is not a script's own include cycle. Nothing else loads that
            // sibling, so it is still added (GitHub #25: Kino's
            // _zm_lightning_chain.csc under _zm_aat_dead_wire.csc).
            const auto registering=[&](std::vector<std::string> includes) {
                auto bytes=fixture({{3,0,{{script_lifecycle::identifier("register"),5,2}}}},std::move(includes));
                put32(bytes,read32(bytes,36)+4,script_lifecycle::identifier("clientfield"));
                return bytes;
            };
            std::vector<Source> chained{
                {"scripts/chain/x.gsc","",0,fixture({{1,0}}, {"scripts/chain/y"}),true},
                {"scripts/chain/x.csc","",0,fixture({{2,0}}),true},
                {"scripts/chain/y.gsc","",0,registering({"scripts/chain/z"}),true},
                {"scripts/chain/y.csc","",0,fixture({{4,0}}),true},
                {"scripts/chain/z.gsc","",0,registering({}),true},
                {"scripts/chain/z.csc","",0,fixture({{6,0}}, {"scripts/chain/x"}),true}};
            const auto added=script_vm_pairing::resolve(chained);
            const auto includes_of=[&](const std::string& name) {
                for(const auto& output:added.outputs)if(output.name==name)return Script(output.bytes).includes;
                return std::vector<std::string>{};
            };
            check(added.diagnostics.empty() && includes_of("scripts/chain/x.csc")==std::vector<std::string>{"scripts/chain/y"} &&
                includes_of("scripts/chain/y.csc")==std::vector<std::string>{"scripts/chain/z"},
                "Client VM pairing skipped a sibling that only pairing additions connect back to the target");
        }
        paired_sources[7].bytes=paired_result.outputs[0].bytes;
        check(script_vm_pairing::resolve(paired_sources).outputs.empty(),"Client pairing repeated an existing dependency");
        paired_sources.resize(6);
        check(script_vm_pairing::resolve(paired_sources).outputs.empty(),"Available registration asset became a globally loaded root");
        paired_sources.push_back({"scripts/test/root.gsc","",0,root_server,true});
        paired_sources.push_back({"scripts/test/root.csc","",0,root_client,true});
        paired_sources.push_back({"scripts/test/initializer.gsc","mod",1,initializer,true});
        auto unrelated_client=fixture({{4,0}}, {"scripts/test/not_installed"});
        paired_sources[3].bytes=unrelated_client;
        const auto incomplete=script_vm_pairing::resolve(paired_sources);
        check(incomplete.outputs.empty() && !incomplete.diagnostics.empty(),"Incomplete client sibling introduced a native linking failure");
        paired_sources[3].bytes=character_client;
        auto include_only=fixture({{3,0}}, {"scripts/test/load","scripts/shared/clientfield_shared"});
        paired_sources[2].bytes=include_only;
        check(script_vm_pairing::resolve(paired_sources).outputs.empty(),"Importing the clientfield API was mistaken for registration");
        paired_sources[2].bytes=character_server;paired_sources[3].provider="different";
        check(script_vm_pairing::resolve(paired_sources).outputs.empty(),"Cross-provider client sibling was paired");
    }
    // A conditional branch must validate both the fall-through and destination.
    bad=donor;const auto begin=other.exports.at({123,77}).begin;put16(bad,begin,0x96);put16(bad,begin+2,1);sources[1].bytes=bad;
    check(resolve(sources).outputs.empty(),"Branch into operand accepted");
    // Unrelated names, symbol hashes and provider labels use exactly the same path.
    winner=fixture({{501,0}});donor=fixture({{9001,0}});caller=fixture({{10,0,{{9001,0,2}}}},{"scripts/alternate/service"});
    sources={{"scripts/alternate/service.gsc","alpha",7,winner,true},{"scripts/alternate/service.gsc","beta",2,donor,false},{"scripts/alternate/main.gsc","gamma",4,caller,true}};
    check(resolve(sources).outputs.size()==1,"Provider-independent composition failed");
    sources.push_back(sources.front());check(resolve(sources).outputs.empty(),"Ambiguous active ownership accepted");
    {
        auto library=fixture({{1,0}}),provider=fixture({{42,0,{},true}});
        auto user=fixture({{2,0,{{42,0,2}}}},{"scripts/dev/library"});
        const auto table=read32(provider,24),ref=read32(provider,table+8);
        put32(provider,28,table);put16(provider,66,1);put16(provider,56,0);
        provider[table+5]=2;put32(provider,table,0x7fffffff);put32(provider,ref,0x7fffffff);
        std::vector<Source> dev_sources{{"scripts/dev/library.gsc","first",0,library,true},
            {"scripts/dev/library.gsc","second",1,provider,false},{"scripts/dev/user.gsc","third",2,user,true}};
        auto dev_result=resolve(dev_sources);check(dev_result.outputs.size()==1,"Developer-string donor refused");
        const Script copied(dev_result.outputs[0].bytes);
        check(copied.strings.empty() && copied.developer_strings.size()==1,"Developer record mistaken for a string pointer");
        const auto& dev=copied.developer_strings.front();
        check(read32(copied.bytes,dev.record)==0x7fffffff && copied.bytes[dev.record+5]==2,"Opaque developer record changed");
        const auto delta=copied.exports.at({123,42}).begin-Script(provider).exports.at({123,42}).begin;
        check(dev.refs==std::vector<uint32_t>{offset(ref+delta)} && inspect_body(copied,copied.exports.at({123,42})).strings.contains(dev.refs[0]),"Developer reference was not relocated");
        for(int mutation=0;mutation<3;++mutation) {
            auto corrupt=provider;
            if(mutation==0)corrupt[table+5]=3;
            if(mutation==1)put32(corrupt,table+8,ref+1);
            if(mutation==2)put32(corrupt,table+8,0xfffffffc);
            dev_sources[1].bytes=corrupt;check(resolve(dev_sources).outputs.empty(),"Malformed developer metadata accepted");
        }
    }
    // Incompatible argument contracts use a distinct export. The first-priority
    // function and every call it can serve retain their exact code and binding.
    {
        auto seven=fixture({{42,7}}),nine=fixture({{42,9,{{77,0,34}},true},{77,0,{{42,8,34}}}});
        auto requests=fixture({{100,0,{{42,7,2},{42,8,2},{42,9,2}}}},{"scripts/arity/service"});
        std::vector<Source> arity_sources{{"scripts/arity/service.gsc","first",0,seven,true},
            {"scripts/arity/service.gsc","second",1,nine,false},{"scripts/arity/user.gsc","third",2,requests,true}};
        auto adapted=script_arity::resolve(arity_sources);
        check(adapted.diagnostics.empty() && adapted.outputs.size()==2,"Compatible argument adapter failed");
        const auto output=[&](const char* name)->const Bytes& {
            for(const auto& x:adapted.outputs)if(x.name==name)return x.bytes;
            throw std::runtime_error("Missing argument adapter output");
        };
        const Script library(output("scripts/arity/service.gsc")),user(output("scripts/arity/user.gsc")),before(seven);
        const auto alias=user.imports[1].symbol;
        check(alias!=Symbol{123,42} && user.imports[2].symbol==alias && user.imports[0].symbol==Symbol{123,42},"Compatible call redirected or adapter duplicated");
        check(library.exports.at({123,42}).params==7 && library.exports.at(alias).params==9,"Export arity was falsified");
        check(library.exports.size()==3,"Recursive dependency not retained exactly once");
        check(std::equal(seven.begin()+before.code_begin,seven.begin()+before.code_end,output("scripts/arity/service.gsc").begin()+before.code_begin),"Winning function code changed");
        check(std::all_of(library.imports.begin(),library.imports.end(),[&](const auto& x){return x.symbol.second!=42;}),"Donor recursion called incompatible public export");
        for(const auto& x:adapted.outputs)for(auto& s:arity_sources)if(s.active && s.name==x.name)s.bytes=x.bytes;
        check(script_arity::resolve(arity_sources).outputs.empty(),"Argument adapter is not idempotent");
        arity_sources[0].bytes=seven;arity_sources[2].bytes=requests;
        auto invalid=nine;put16(invalid,Script(nine).exports.at({123,77}).begin,0xffff);arity_sources[1].bytes=invalid;
        check(script_arity::resolve(arity_sources).outputs.empty(),"Broken nested adapter partially redirected caller");
        arity_sources[1].bytes=nine;arity_sources.push_back({"scripts/arity/service.gsc","same_rank",1,nine,false});
        check(script_arity::resolve(arity_sources).outputs.empty(),"Ambiguous adapter source selected");arity_sources.pop_back();
        auto linked=seven;linked[Script(linked).exports.begin()->second.record+17]|=1;arity_sources[0].bytes=linked;
        check(script_arity::resolve(arity_sources).outputs.empty(),"Already linked target adapted");arity_sources[0].bytes=seven;
        auto too_many=fixture({{100,0,{{42,10,2}}}},{"scripts/arity/service"});arity_sources[2].bytes=too_many;
        check(script_arity::resolve(arity_sources).outputs.empty(),"Unsupported argument contract silently widened");
        auto two_public=fixture({{42,7},{43,7}}),two_provider=fixture({{42,9,{{77,0,34}}},{43,9,{{77,0,34}}},{77,0}});
        auto two_calls=fixture({{100,0,{{42,8,2},{43,8,2}}}},{"scripts/arity/service"});
        arity_sources[0].bytes=two_public;arity_sources[1].bytes=two_provider;arity_sources[2].bytes=two_calls;
        const auto shared=script_arity::resolve(arity_sources);
        check(shared.diagnostics.empty() && shared.outputs.size()==2,"Shared private helper prevented a second argument adapter");
        for(const auto& x:shared.outputs)if(x.name=="scripts/arity/service.gsc")check(Script(x.bytes).exports.size()==5,"Shared private helper duplicated");
        // A later native-compatible include (or a variadic first export)
        // needs no adapter, regardless of source vector order.
        arity_sources[0].bytes=seven;arity_sources[1].bytes=nine;
        auto ordered_calls=fixture({{100,0,{{42,8,2}}}}, {"scripts/arity/service","scripts/arity/fallback"});
        arity_sources[2].bytes=ordered_calls;
        arity_sources.push_back({"scripts/arity/fallback.gsc","fourth",3,nine,true});
        auto native_bound=script_arity::resolve(arity_sources);
        check(native_bound.outputs.empty() && native_bound.diagnostics.empty(),"Later compatible native export unnecessarily adapted");
        arity_sources.pop_back();
        auto variadic=seven;variadic[Script(variadic).exports.at({123,42}).record+17]=0x20;
        arity_sources[0].bytes=variadic;
        native_bound=script_arity::resolve(arity_sources);
        check(native_bound.outputs.empty() && native_bound.diagnostics.empty(),"Native variadic export unnecessarily adapted");
    }
    // Two providers ship one custom script path. A caller whose own provider's
    // function (or a local helper it reaches) differs from the winning one uses
    // a private copy of its own; stock names, identical functions, the winner's
    // own provider and callers without their own copy keep native binding.
    size_t provider_copies=0;
    {
        const std::string library_name="scripts/shared_custom/savedata.gsc",user_name="scripts/shared_custom/user.gsc";
        auto stub=fixture({{42,1},{77,1}});
        auto own=fixture({{42,1,{{77,1,34}},true},{77,1,{},true}});
        auto user=fixture({{100,0,{{42,1,2},{42,0,1}}}},{"scripts/shared_custom/savedata"});
        std::vector<Source> copy_sources{{library_name,"first",0,stub,true},{library_name,"third",2,own,false},{user_name,"third",2,user,true}};
        const std::set<std::string> no_stock,stock{library_name};
        auto adapted=script_arity::resolve(copy_sources,&no_stock);
        check(adapted.outputs.size()==2,"Own provider copy not created");
        check(std::count_if(adapted.diagnostics.begin(),adapted.diagnostics.end(),[](const auto& x){
            return x.find(" provider copy: ")!=std::string::npos && x.find("uses provider third")!=std::string::npos;})==2,
            "Provider copy not reported for the call and the reference");
        const auto output=[&](const std::string& wanted)->const Bytes& {
            for(const auto& x:adapted.outputs)if(x.name==wanted)return x.bytes;
            throw std::runtime_error("Missing provider copy output");
        };
        const Script library(output(library_name)),caller(output(user_name)),before(stub);
        const auto alias=caller.imports[0].symbol;
        check(alias!=Symbol{123,42} && caller.imports[1].symbol==alias,"Call and reference not bound to one private copy");
        check(library.exports.size()==4 && library.exports.contains({123,42}) && library.exports.contains({123,77}) && library.exports.contains(alias),
            "Winning exports changed or private copies missing");
        check(std::equal(stub.begin()+before.code_begin,stub.begin()+before.code_end,output(library_name).begin()+before.code_begin),"Winning function code changed");
        const auto body=inspect_body(library,library.exports.at(alias));
        bool helper_private=false;
        for(const auto& x:library.imports)if(std::any_of(x.refs.begin(),x.refs.end(),[&](auto ref){return body.calls.contains(ref);}))
            helper_private=x.symbol!=Symbol{123,77} && library.exports.contains(x.symbol);
        check(helper_private,"Private copy calls the winner's helper");
        for(const auto& x:adapted.outputs)for(auto& s:copy_sources)if(s.active && s.name==x.name)s.bytes=x.bytes;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Provider copy is not idempotent");
        copy_sources[0].bytes=stub;copy_sources[2].bytes=user;
        check(script_arity::resolve(copy_sources,&stock).outputs.empty(),"Stock script replacement bypassed");
        check(script_arity::resolve(copy_sources).outputs.empty(),"Provider copy without stock knowledge");
        copy_sources[2].provider="first";
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Winner's own provider redirected");
        copy_sources[2].provider="fourth";
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Caller without its own copy redirected");
        copy_sources[2].provider="third";
        // The same functions at other offsets, with masked string relocations.
        const auto moved=fixture({{5,0},{42,1,{{77,1,34}},true},{77,1,{},true}});
        const auto other_helper=fixture({{42,1,{{77,1,34}},true},{77,1}});
        const auto other_callee=fixture({{42,1,{{78,1,34}},true},{77,1,{},true},{78,1,{},true}});
        copy_sources[0].bytes=moved;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Identical relocated function treated as different");
        copy_sources[0].bytes=own;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Byte-identical function treated as different");
        // A different reachable helper, or a different callee, is a conflict.
        copy_sources[0].bytes=other_helper;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.size()==2,"Different helper behind the same public function not detected");
        copy_sources[0].bytes=other_callee;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.size()==2,"Different callee not detected");
        auto linked=stub;linked[Script(linked).exports.begin()->second.record+17]|=1;copy_sources[0].bytes=linked;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Linked winner received a provider copy");
        // A script with an initializer in either copy is a system: its live
        // state belongs to the winner, so every caller keeps native binding.
        auto system_winner=stub;system_winner[Script(system_winner).exports.at({123,77}).record+17]=2;
        copy_sources[0].bytes=system_winner;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Winning system initializer bypassed");
        auto system_own=own;system_own[Script(system_own).exports.at({123,77}).record+17]=2;
        copy_sources[0].bytes=stub;copy_sources[1].bytes=system_own;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.empty(),"Provider system copied without its initializer");
        copy_sources[1].bytes=own;
        check(script_arity::resolve(copy_sources,&no_stock).outputs.size()==2,"Provider copy refused after system cases");
        provider_copies=14;
    }
    // Native lookup follows hash links, not stash links, and rejects cycles or
    // indices outside verified entry storage. Read-only stock includes use it.
    Bytes memory(0x99000);const std::string name="scripts/alternate/service.gsc";
    put32(memory,script_asset_lookup::bucket(name)*4,1);
    put32(memory,0x98000+32,54);const uint64_t header=0x98200,text=0x98300;
    memcpy(memory.data()+0x98000+32+8,&header,8);memcpy(memory.data()+header,&text,8);memcpy(memory.data()+text,name.c_str(),name.size()+1);
    auto read=[&](uintptr_t at,void* out,size_t n){if(at>memory.size() || n>memory.size()-at)return false;memcpy(out,memory.data()+at,n);return true;};
    auto address=[](uint32_t i)->uintptr_t{return i>0 && i<4?0x98000+i*32:0;};
    check(script_asset_lookup::find(name,0,read,address)==0x98020,"Native active lookup failed");
    put32(memory,0x98020,47);put32(memory,0x98020+20,1);
    check(script_asset_lookup::find(name,0,read,address)==0,"Cyclic native chain accepted");
    std::cout<<"Generic script composition tests passed, including "<<provider_copies<<" shared custom script cases\n";return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
