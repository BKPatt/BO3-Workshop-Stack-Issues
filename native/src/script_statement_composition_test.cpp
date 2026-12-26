#include "script_statement_composition.hpp"
#include "script_system_startup.hpp"
#include "script_arity.hpp"
#include "script_pipeline.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

// Private captured fixtures: stock scripts/zm/_load.gsc/.csc (zm_patch) and
// two Workshop providers' same-named replacements. No bytecode is bundled.
namespace {
using namespace script_composition;
namespace ssc=script_statement_composition;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
Bytes load(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);check(file.good(),"Missing fixture");
    return Bytes((std::istreambuf_iterator<char>(file)),{});
}
// Minimal unlinked script exporting stub functions, as binding targets.
Bytes library(std::string_view name,const std::vector<std::pair<Symbol,uint8_t>>& functions) {
    Bytes out(0x200);
    const unsigned char magic[]{0x80,'G','S','C',0x0d,0x0a,0,0x1c};std::memcpy(out.data(),magic,8);
    put32(out,12,0x1f0);put32(out,20,0x80);put32(out,24,0x1f0);put32(out,28,0x1f0);put32(out,32,0x100);put32(out,36,0x1f0);
    for(size_t i=0;i<functions.size();++i) {
        put16(out,0x80+i*16,0x200d);put16(out,0x82+i*16,0x2010);
        const auto at=0x100+i*20;put32(out,at+4,offset(0x80+i*16));put32(out,at+8,functions[i].first.second);
        put32(out,at+12,functions[i].first.first);out[at+16]=functions[i].second;
    }
    put32(out,48,offset(functions.size()*16));put16(out,58,static_cast<uint16_t>(functions.size()));
    put32(out,52,0x1a0);std::memcpy(out.data()+0x1a0,name.data(),name.size());
    return out;
}
std::vector<std::string> keys(const Script& script,const Export& function) {
    const auto decoded=ssc::decode(script,function);
    std::vector<std::string> result;
    for(const auto i:decoded.live) {
        const auto& x=decoded.all[i];
        // Alignment pads: a Jump over fewer than sixteen bytes of padding.
        if(x.code==script_callback_registry::Code::Jump && x.raw_target>=int64_t(x.at+4) && x.raw_target<int64_t(x.at+4+16))continue;
        result.push_back(x.key);
    }
    return result;
}
std::vector<std::string> stock_keys(const Script& script,const Export& function) {return keys(script,function);}
// The statements a function runs, with each `self thread run()` stub of a
// composed provider run replaced by that run's statements.
size_t started_runs{};
std::vector<std::string> expanded(const Script& script,const Export& function) {
    using script_callback_registry::Code;
    const auto decoded=ssc::decode(script,function);
    std::vector<const ssc::Instruction*> code;
    for(const auto i:decoded.live) {
        const auto& x=decoded.all[i];
        if(x.code==Code::Jump && x.raw_target>=int64_t(x.at+4) && x.raw_target<int64_t(x.at+4+16))continue;
        code.push_back(&x);
    }
    std::vector<std::string> result;
    for(size_t i=0;i<code.size();++i) {
        if(code[i]->code==Code::PreScriptCall && i+3<code.size() && code[i+1]->code==Code::GetSelf && code[i+2]->call &&
           code[i+2]->call->flags==0x25 && code[i+3]->code==Code::DecTop) {
            const auto run=script.exports.find(code[i+2]->call->symbol);
            check(run!=script.exports.end() && !run->second.params,"Thread stub does not start a local run function");
            const auto body=keys(script,run->second);
            check(body.size()>=2 && body.front().starts_with("2c") && body.back().starts_with("3c"),"Run function is not CheckClearParams ... End");
            result.insert(result.end(),body.begin()+1,body.end()-1);i+=3;++started_runs;continue;
        }
        result.push_back(code[i]->key);
    }
    return result;
}
const Symbol main_symbol{0xd7916d65,0xd290ebfa};
}
int wmain(int argc,wchar_t** argv) {
    try {
        check(argc==2,"Supply the captured _load fixture directory");
        const std::filesystem::path root(argv[1]);
        const auto stock_gsc=load(root/L"stock__scripts_zm__load.gsc"),stock_csc=load(root/L"stock__scripts_zm__load.csc");
        const auto sphynx_gsc=load(root/L"sphynx__scripts_zm__load.gsc"),sphynx_csc=load(root/L"sphynx__scripts_zm__load.csc");
        const auto bo2_gsc=load(root/L"bo2__scripts_zm__load.gsc"),bo2_csc=load(root/L"bo2__scripts_zm__load.csc");
        const auto callbacks=library("scripts/shared/callbacks_shared.gsc",{{{0xdabbe128,0x356a4ee1},1}});
        const auto utility=library("scripts/shared/util_shared.gsc",{{{0x33d4b538,0xb1f17a3b},5},{{0xad23e503,0x1ab5ebec},1}});
        for(const auto* bytes:{&stock_gsc,&stock_csc,&sphynx_gsc,&sphynx_csc,&bo2_gsc,&bo2_csc,&callbacks,&utility})Script(*bytes).unlinked();
        const std::string gsc="scripts/zm/_load.gsc",csc="scripts/zm/_load.csc";
        size_t cases=0;
        // Sphynx wins; BO2's callback registration before load_main_complete
        // is carried over with its callbacks_shared dependency.
        {
            const std::vector<Source> sources{{gsc,"2860310766",0,sphynx_gsc,true},{gsc,"1814901007",1,bo2_gsc,false},
                {"scripts/shared/callbacks_shared.gsc","",2,callbacks,true,true},{"scripts/shared/util_shared.gsc","",2,utility,true,true}};
            const auto result=ssc::resolve(sources,{{gsc,{View(stock_gsc)}}});
            check(result.outputs.size()==1 && result.outputs[0].functions==1 && result.outputs[0].includes==1,"BO2 statement not composed into Sphynx");
            check(result.donors.size()==1 && result.donors.at(gsc)==std::set<std::string>{"1814901007"},"Composed donor provider not recorded");
            check(Script(result.outputs[0].bytes).exports.contains({0xd7916d65,0xd8fc5d79}),"BO2 callback helper was not transplanted");
            const Script out(result.outputs[0].bytes);
            check(std::find(out.includes.begin(),out.includes.end(),"scripts/shared/callbacks_shared")!=out.includes.end(),"Dependency include missing");
            const Script winner(sphynx_gsc),donor(bo2_gsc);
            auto expected=keys(winner,winner.exports.at(main_symbol));
            const auto donor_keys=keys(donor,donor.exports.at(main_symbol));
            // The registration is the two donor statements before the notify.
            const auto notify=std::find_if(expected.begin(),expected.end(),[](const auto& k){return k.find("sload_main_complete")!=std::string::npos;});
            check(notify!=expected.end(),"Fixture notify missing");
            const auto donor_notify=std::find_if(donor_keys.begin(),donor_keys.end(),[](const auto& k){return k.find("sload_main_complete")!=std::string::npos;});
            expected.insert(notify-1,donor_notify-5,donor_notify-1);
            check(expanded(out,out.exports.at(main_symbol))==expected,"Composed Sphynx main differs from expected statement order");
            const auto displaced=out.exports.find({main_symbol.first,script_lifecycle::identifier("bo3stack_displaced_"+std::to_string(main_symbol.second))});
            check(displaced!=out.exports.end() && displaced->second.begin==winner.exports.at(main_symbol).begin,"Original winner main not retained");
            ++cases;
        }
        // BO2 wins; Sphynx's startup statements (dvar, version, command
        // thread) are carried over at their stock anchors.
        {
            const std::vector<Source> sources{{gsc,"1814901007",0,bo2_gsc,true},{gsc,"2860310766",1,sphynx_gsc,false}};
            const auto result=ssc::resolve(sources,{{gsc,{View(stock_gsc)}}});
            check(result.outputs.size()==1 && result.outputs[0].functions==2 && !result.outputs[0].includes,"Sphynx statements not composed into BO2");
            const Script out(result.outputs[0].bytes),winner(bo2_gsc),donor(sphynx_gsc);
            const auto composed=expanded(out,out.exports.at(main_symbol)),original=keys(winner,winner.exports.at(main_symbol));
            const auto donor_keys=keys(donor,donor.exports.at(main_symbol));
            std::vector<std::string> expected=original;
            // Donor: [params][dvar x5][version x5][stock call x3][thread x4]...
            expected.insert(expected.begin()+1,donor_keys.begin()+1,donor_keys.begin()+11);
            expected.insert(expected.begin()+14,donor_keys.begin()+14,donor_keys.begin()+18);
            check(composed==expected,"Composed BO2 main differs from expected statement order");
            check(started_runs>=3,"Provider statements were not started as threads");
            ++cases;
        }
        // Client scripts: BO2 wins; Sphynx's pause-menu UI load is carried over.
        {
            const std::vector<Source> sources{{csc,"1814901007",0,bo2_csc,true},{csc,"2860310766",1,sphynx_csc,false}};
            const auto result=ssc::resolve(sources,{{csc,{View(stock_csc)}}});
            check(result.outputs.size()==1 && result.outputs[0].functions>=1,"Sphynx client statements not composed into BO2");
            const Script out(result.outputs[0].bytes);
            bool loads=false;for(const auto& value:out.strings)loads=loads||value.text=="ui.StartMenu_DeveloperCommands_ZM";
            check(loads,"Composed client main lacks the Sphynx UI load");
            ++cases;
        }
        // Three donors into one winning client main (BO2 first, then Sphynx,
        // UEM and T6MOD). UEM's main has a switch on the map name; its leading
        // statements (the leveling data UI load) are carried over and each
        // later donor composes into the already composed function.
        if(std::filesystem::exists(root/L"uem__scripts_zm__load.csc")) {
            const auto uem_csc=load(root/L"uem__scripts_zm__load.csc"),t6_csc=load(root/L"t6__scripts_zm__load.csc");
            const Script uem(uem_csc);
            const auto decoded=ssc::decode(uem,uem.exports.at(main_symbol));
            const auto switches=std::count_if(decoded.all.begin(),decoded.all.end(),[](const auto& x){return x.kind==Op::switch_end;});
            check(switches>=1 && std::all_of(decoded.all.begin(),decoded.all.end(),[](const auto& x){
                return x.kind!=Op::switch_end || !x.cases.empty();}),"Switch statement was not decoded");
            // Stock libraries UEM's transplanted helpers call.
            const auto shared=library("scripts/shared/util_shared.csc",{{{0xad23e503,0x1ab5ebec},1},{{0x14b42b8a,0x9b7fda5e},2}});
            const auto weapons=library("scripts/zm/_zm_weapons.csc",{{{869578040u,3100334792u},2}});
            const std::vector<Source> sources{{csc,"1814901007",0,bo2_csc,true},{csc,"2860310766",1,sphynx_csc,false},
                {csc,"2942053577",2,uem_csc,false},{csc,"3040109907",3,t6_csc,false},
                {"scripts/shared/util_shared.csc","",9,shared,true,true},{"scripts/zm/_zm_weapons.csc","",9,weapons,true,true}};
            const auto result=ssc::resolve(sources,{{csc,{View(stock_csc)}}});
            for(const auto& d:result.diagnostics)check(d.find("Displaced function name collision")==std::string::npos,"Later donor refused by a displaced name collision");
            check(result.outputs.size()==1,"Client main was not composed");
            const Script out(result.outputs[0].bytes);
            bool leveling=false,sphynx_ui=false,map_case=false;
            for(const auto& value:out.strings) {
                leveling=leveling||value.text=="ui.LevelingSystemSaveData";sphynx_ui=sphynx_ui||value.text=="ui.StartMenu_DeveloperCommands_ZM";
                map_case=map_case||value.text=="zm_leviathan";
            }
            check(sphynx_ui && leveling,"Composed client main lacks a donor's UI load");
            check(map_case,"UEM's switch statement was not carried over");
            // The carried switch keeps its table and cases inside its run.
            size_t copied_switches=0;
            for(const auto& [symbol,function]:out.exports) {
                if(function.flags&2)continue;
                const auto code=ssc::decode(out,function);
                for(const auto& x:code.all) {
                    if(x.switch_jump)check(x.switch_table>int64_t(x.at) && x.switch_table<int64_t(function.end),"Switch table escapes its function");
                    for(const auto& [_,target]:x.cases)check(target>=int64_t(function.begin) && target<int64_t(function.end),"Switch case escapes its function");
                    if(x.kind==Op::switch_end && symbol!=main_symbol)++copied_switches;
                }
            }
            check(copied_switches>=1,"No composed run carries the switch");
            ++cases;
            // UEM wins: its own switch is relocated around Sphynx's insertions.
            const std::vector<Source> reverse{{csc,"2942053577",0,uem_csc,true},{csc,"2860310766",1,sphynx_csc,false},
                {"scripts/shared/util_shared.csc","",9,shared,true,true},{"scripts/zm/_zm_weapons.csc","",9,weapons,true,true}};
            const auto winner=ssc::resolve(reverse,{{csc,{View(stock_csc)}}});
            check(winner.outputs.size()==1,"Sphynx statements not composed into UEM's switch-containing main");
            const Script composed(winner.outputs[0].bytes);
            const auto before=keys(uem,uem.exports.at(main_symbol));
            auto after=expanded(composed,composed.exports.at(main_symbol));
            // Removing the composed statements leaves UEM's own main, switch included.
            check(after.size()>before.size(),"No statements were inserted");
            std::vector<std::string> own;
            {
                // Keep only keys that occur in UEM's main, in order.
                size_t j=0;for(const auto& k:after)if(j<before.size() && k==before[j]){own.push_back(k);++j;}
            }
            check(own==before,"UEM's own main (with its switch) changed under composition");
            // Every relocated case and switch table still reaches the same code.
            const auto case_landings=[](const Script& script,const Export& function) {
                using script_callback_registry::Code;
                const auto code=ssc::decode(script,function);
                const auto key_at=[&](int64_t address) {
                    for(size_t hops=0;hops<4;++hops) {
                        const auto found=std::find_if(code.all.begin(),code.all.end(),[&](const auto& x){return int64_t(x.at)==((address+1)&~int64_t(1));});
                        check(found!=code.all.end(),"Case lands outside an instruction");
                        // Skip alignment pads and the thread stubs of composed runs.
                        if(found->code==Code::Jump && found->raw_target>=int64_t(found->at+4) && found->raw_target<int64_t(found->at+4+16)){address=found->raw_target;continue;}
                        if(found->code==Code::PreScriptCall && found+1!=code.all.end() && (found+1)->code==Code::GetSelf){address=int64_t((found+3)->end);continue;}
                        return found->key;
                    }
                    throw std::runtime_error("Case landing chain too long");
                };
                std::vector<std::string> result;
                for(const auto& x:code.all) {
                    if(x.switch_jump) {
                        const auto table=std::find_if(code.all.begin(),code.all.end(),[&](const auto& y){
                            return y.kind==Op::switch_end && int64_t(y.at)<x.switch_table && x.switch_table<int64_t(y.end);});
                        check(table!=code.all.end(),"Switch does not reach its table");
                        result.push_back("table:"+table->key);
                    }
                    for(const auto& [_,target]:x.cases)result.push_back(key_at(target));
                }
                return result;
            };
            check(case_landings(composed,composed.exports.at(main_symbol))==case_landings(uem,uem.exports.at(main_symbol)),
                "A relocated switch case reaches different code");
            ++cases;
        }
        // Several stock revisions: the best-aligned revision is the base.
        {
            const std::vector<Source> sources{{gsc,"1814901007",0,bo2_gsc,true},{gsc,"2860310766",1,sphynx_gsc,false}};
            const auto single=ssc::resolve(sources,{{gsc,{View(stock_gsc)}}});
            const auto several=ssc::resolve(sources,{{gsc,{View(stock_csc),View(stock_gsc)}}});
            check(several.outputs.size()==1 && single.outputs.size()==1 && several.outputs[0].bytes==single.outputs[0].bytes,
                "Best stock revision was not selected");
            ++cases;
        }
        // A function an earlier pass rewrote keeps that pass's ownership.
        {
            auto rewritten=bo2_gsc;
            const Script parsed(rewritten);
            const auto& main=parsed.exports.at(main_symbol);
            // Change one live operand, as an earlier pass's rewrite would.
            const auto decoded=ssc::decode(parsed,main);
            const auto byte=std::find_if(decoded.all.begin(),decoded.all.end(),[](const auto& x){return x.kind==Op::byte;});
            check(byte!=decoded.all.end(),"Fixture main lacks a byte operand");
            rewritten[byte->at+2]^=3;
            const std::vector<Source> sources{{gsc,"1814901007",0,rewritten,true},{gsc,"2860310766",1,sphynx_gsc,false}};
            const auto result=ssc::resolve(sources,{{gsc,{View(stock_gsc)}}},{{gsc,View(bo2_gsc)}});
            check(result.outputs.empty() && std::any_of(result.diagnostics.begin(),result.diagnostics.end(),[](const auto& d){
                return d.find("rewritten by an earlier composition pass")!=std::string::npos;}),"Composed a function an earlier pass rewrote");
            ++cases;
        }
        // No stock base or an unchanged donor composes nothing.
        {
            const std::vector<Source> sources{{gsc,"1814901007",0,bo2_gsc,true},{gsc,"2860310766",1,sphynx_gsc,false}};
            check(ssc::resolve(sources,{}).outputs.empty(),"Composed without a stock base");
            const std::vector<Source> same{{gsc,"1814901007",0,bo2_gsc,true},{gsc,"2860310766",1,bo2_gsc,false}};
            check(ssc::resolve(same,{{gsc,{View(stock_gsc)}}}).outputs.empty(),"Identical provider copy composed statements");
            ++cases;
        }
        // A donor that modified a stock statement is refused at that anchor.
        {
            auto changed=sphynx_gsc;
            const Script parsed(changed);
            for(const auto& value:parsed.strings)if(value.text=="all")changed[read32(changed,value.record)+2]='x';
            const std::vector<Source> sources{{gsc,"1814901007",0,bo2_gsc,true},{gsc,"2860310766",1,changed,false}};
            const auto result=ssc::resolve(sources,{{gsc,{View(stock_gsc)}}});
            check(std::any_of(result.diagnostics.begin(),result.diagnostics.end(),[](const auto& d){return d.find("changed or removed a stock statement")!=std::string::npos;}),
                "Modified stock statement was not refused");
            check(result.outputs.size()==1 && result.outputs[0].functions==2,"Unrelated insertions were lost with the refused modification");
            ++cases;
        }
        // _clientids: the startup pass already registers a lower-priority
        // provider's initializer (`waw_characters::init();`) as its own system.
        // Statement composition must not also call it from the winner's
        // __init__, which registered its clientfields twice. Without that
        // registration the call is still carried over.
        if(std::filesystem::exists(root/L"stock__scripts_zm_gametypes__clientids.gsc")) {
            const std::string ids="scripts/zm/gametypes/_clientids.gsc";
            const auto stock_ids=load(root/L"stock__scripts_zm_gametypes__clientids.gsc");
            const auto nacht=load(root/L"nacht__scripts_zm_gametypes__clientids.gsc"),ultimis=load(root/L"ultimis__scripts_zm_gametypes__clientids.gsc");
            const Symbol character_init{0x616c194f,0xc35e6aab},ids_init{0x8c2d92de,0x8c87d8eb};
            const auto characters=library("scripts/zm/waw_characters.gsc",{{character_init,0}});
            const auto references=[&](const Bytes& bytes) {
                size_t count=0;for(const auto& call:Script(bytes).imports)if(call.symbol==character_init)count+=call.refs.size();
                return count;
            };
            const auto run=[&](const Bytes& winner,const char* winner_id,const Bytes& donor,const char* donor_id,bool registers) {
                std::vector<Source> sources{{ids,winner_id,0,winner,true},{ids,donor_id,1,donor,false},
                    {"scripts/zm/waw_characters.gsc","3543204459",1,characters,true}};
                std::map<std::string,View> pristine{{ids,View(winner)}};
                const auto startup=script_system_startup::resolve(sources);
                // Only a lower-priority provider's initializer is registered; a
                // winner's own initializer stays in its __init__.
                check(startup.outputs.size()==(registers?1u:0u),"Startup pass registered the wrong initializers");
                Bytes staged=registers?startup.outputs[0].bytes:winner;sources[0].bytes=staged;
                const auto statements=ssc::resolve(sources,{{ids,{View(stock_ids)}}},pristine);
                const auto final=statements.outputs.empty()?staged:statements.outputs[0].bytes;
                const Script out(final);
                check(out.exports.contains(ids_init) && references(final)==1,"Provider initializer is not wired exactly once");
                return statements;
            };
            const auto nacht_first=run(nacht,"3596966808",ultimis,"3543204459",true);
            check(std::any_of(nacht_first.diagnostics.begin(),nacht_first.diagnostics.end(),[](const auto& d){return d.find("is already wired")!=std::string::npos;}),
                "Already registered initializer was not recognized");
            (void)run(ultimis,"3543204459",nacht,"3596966808",false);
            // Without an earlier registration, the statement is carried over once.
            const std::vector<Source> plain{{ids,"3596966808",0,nacht,true},{ids,"3543204459",1,ultimis,false},
                {"scripts/zm/waw_characters.gsc","3543204459",1,characters,true}};
            const auto composed=ssc::resolve(plain,{{ids,{View(stock_ids)}}});
            check(composed.outputs.size()==1 && references(composed.outputs[0].bytes)==1,"Unwired initializer statement was not composed once");
            cases+=3;
        }
        // Two providers hook the client through scripts/zm/_zm_ffotd.csc and
        // each calls zm_mod::init in its own custom scripts/zm/_zm_mod.csc.
        // WaW's ffotd wins and TF's statements are composed into it; TF's
        // _zm_mod.csc wins. WaW's call gets a provider copy of WaW's init, but
        // TF's composed call must keep binding TF's init (it registers the
        // client half of a server clientfield). Merging both calls into one
        // import record sent both to WaW's copy: Clientfield Mismatch.
        if(std::filesystem::exists(root/L"tf__scripts_zm__zm_ffotd.csc")) {
            const std::string ffotd="scripts/zm/_zm_ffotd.csc",mod="scripts/zm/_zm_mod.csc";
            const auto stock_ffotd=load(root/L"stock__scripts_zm__zm_ffotd.csc");
            const auto waw_ffotd=load(root/L"waw__scripts_zm__zm_ffotd.csc"),tf_ffotd=load(root/L"tf__scripts_zm__zm_ffotd.csc");
            const auto waw_mod=load(root/L"waw__scripts_zm__zm_mod.csc"),tf_mod=load(root/L"tf__scripts_zm__zm_mod.csc");
            const Symbol mod_init{347866603u,3532712954u};
            // WaW's init calls two zm_weapons functions; stub their library.
            const auto weapons=library("scripts/zm/_zm_weapons.csc",{{{869578040u,3893420642u},4},{{869578040u,4165019681u},5}});
            std::vector<Source> sources{{ffotd,"3450780956",4,waw_ffotd,true},{ffotd,"2602139181",0,tf_ffotd,false},
                {mod,"2602139181",0,tf_mod,true},{mod,"3450780956",4,waw_mod,false},{"scripts/zm/_zm_weapons.csc","",9,weapons,true},
                {csc,"1814901007",1,bo2_csc,false}}; // A loaded client script with `self thread` calls.
            const auto statements=ssc::resolve(sources,{{ffotd,{View(stock_ffotd)}}});
            check(statements.outputs.size()==1 && statements.outputs[0].name==ffotd,"TF client hook statements were not composed");
            {
                // WaW's init waits (level waittill) before its setup; TF's init
                // registers its clientfield before its own wait. TF's statements
                // must start before WaW's call, as a thread, or the registration
                // misses the client's registration window.
                const Script composed(statements.outputs[0].bytes);
                const auto main=keys(composed,composed.exports.at({1258967012u,2320725491u}));
                const auto stub=std::find_if(main.begin(),main.end(),[](const auto& k){return k.ends_with("/0/37");});
                const auto waw_call=std::find(main.begin(),main.end(),"17c347866603:3532712954/0/2");
                check(stub!=main.end() && waw_call!=main.end() && stub<waw_call,"TF's statements do not start before WaW's waiting initializer");
                const auto run=expanded(composed,composed.exports.at({1258967012u,2320725491u}));
                check(std::count(run.begin(),run.end(),"17c347866603:3532712954/0/2")==2,"Both providers' init calls must run");
            }
            const auto& tags=statements.outputs[0].call_providers;
            size_t tf_records=0,waw_records=0;
            for(const auto& call:Script(statements.outputs[0].bytes).imports)if(call.symbol==mod_init) {
                const auto tagged=std::count_if(call.refs.begin(),call.refs.end(),[&](auto ref){const auto t=tags.find(ref);return t!=tags.end() && t->second=="2602139181";});
                check(tagged==0 || tagged==static_cast<std::ptrdiff_t>(call.refs.size()),"Provider calls share one import record");
                (tagged?tf_records:waw_records)++;
            }
            check(tf_records==1 && waw_records==1,"Composed init calls lost their providers");
            sources[0].bytes=statements.outputs[0].bytes;sources[0].call_providers=tags;
            const std::set<std::string> stock_names{ffotd};
            const auto adapted=script_arity::resolve(sources,&stock_names);
            Bytes final_ffotd(sources[0].bytes.begin(),sources[0].bytes.end()),final_mod=tf_mod;
            for(const auto& output:adapted.outputs){if(output.name==ffotd)final_ffotd=output.bytes;if(output.name==mod)final_mod=output.bytes;}
            const Script caller(final_ffotd),library_out(final_mod);
            size_t own=0,copied=0;
            for(const auto& call:caller.imports) {
                const bool tf=std::all_of(call.refs.begin(),call.refs.end(),[&](auto ref){return tags.contains(ref);});
                if(call.symbol==mod_init){check(tf,"WaW's own init call was not given its provider copy");++own;}
                else if(call.symbol.first==0xb035a817u && library_out.exports.contains(call.symbol)){check(!tf,"TF's init call was redirected to WaW's copy");++copied;}
            }
            check(own==1 && copied==1 && library_out.exports.contains(mod_init),"Each provider's init call must bind its own provider's function");
            cases+=1;
            // Same hook, but TF's custom _zm_mod.csc loses too. TF's composed
            // call may run TF's own init only while TF's server _zm_mod.gsc is
            // the live one: otherwise the client alone registers TF's field.
            const auto server_mod=library("scripts/zm/_zm_mod.gsc",{{mod_init,0}});
            const auto clientfield=library("scripts/shared/clientfield_shared.csc",{{{1911147396u,1357996390u},8},{{1911147396u,2032281131u},1}});
            for(const bool tf_server:{false,true}) {
                auto lost=sources;lost[2].active=false;lost[3].active=true;
                lost[0].bytes=statements.outputs[0].bytes;lost[0].call_providers=tags;
                lost.push_back({"scripts/zm/_zm_mod.gsc","2602139181",0,server_mod,tf_server});
                lost.push_back({"scripts/zm/_zm_mod.gsc","3450780956",4,server_mod,!tf_server});
                // TF's init registers a clientfield; stub the shared library.
                lost.push_back({"scripts/shared/clientfield_shared.csc","",9,clientfield,true});
                const auto result=script_arity::resolve(lost,&stock_names);
                size_t tf_copies=0;
                for(const auto& output:result.outputs)if(output.name==ffotd)
                    for(const auto& call:Script(output.bytes).imports)if(call.symbol.first==0xb035a817u &&
                        std::all_of(call.refs.begin(),call.refs.end(),[&](auto ref){return tags.contains(ref);}))++tf_copies;
                const bool refused=std::any_of(result.diagnostics.begin(),result.diagnostics.end(),
                    [](const auto& d){return d.find("does not run scripts/zm/_zm_mod.gsc")!=std::string::npos;});
                check(tf_server?(tf_copies==1 && !refused):(tf_copies==0 && refused),
                    tf_server?"TF's composed call lost its provider while TF's server script is live":
                              "TF's composed call ran TF's client init without TF's server init");
                ++cases;
            }
            // TF loses both halves, but TF's composed server call (in WaW's
            // _clientids.gsc) runs TF's own server init: then TF's client call
            // runs TF's client init too. If TF's server copy matches WaW's (no
            // copy is made), the client call still binds the winner.
            if(std::filesystem::exists(root/L"waw__scripts_zm_gametypes__clientids.gsc")) {
                const std::string ids="scripts/zm/gametypes/_clientids.gsc";
                const auto waw_ids=load(root/L"waw__scripts_zm_gametypes__clientids.gsc");
                const Symbol server_init{347866603u,3277744811u};
                CallProviders server_tags;
                for(const auto& call:Script(waw_ids).imports)if(call.symbol==server_init)for(const auto ref:call.refs)server_tags[ref]="2602139181";
                check(!server_tags.empty(),"WaW _clientids fixture has no zm_mod init call");
                const auto waw_server=library("scripts/zm/_zm_mod.gsc",{{server_init,0}});
                for(const bool differs:{true,false}) {
                    const auto tf_server=library("scripts/zm/_zm_mod.gsc",{{server_init,differs?1:0}});
                    auto lost=sources;lost[2].active=false;lost[3].active=true;
                    lost[0].bytes=statements.outputs[0].bytes;lost[0].call_providers=tags;
                    lost.push_back({"scripts/zm/_zm_mod.gsc","2602139181",0,tf_server,false});
                    lost.push_back({"scripts/zm/_zm_mod.gsc","3450780956",4,waw_server,true});
                    lost.push_back({"scripts/shared/clientfield_shared.csc","",9,clientfield,true});
                    lost.push_back({ids,"3450780956",4,waw_ids,true,false,server_tags});
                    const auto names=std::set<std::string>{ffotd,ids};
                    const auto result=script_arity::resolve(lost,&names);
                    size_t client_copies=0,server_copies=0;
                    for(const auto& output:result.outputs)for(const auto& call:Script(output.bytes).imports)if(call.symbol.first==0xb035a817u) {
                        if(output.name==ffotd && std::all_of(call.refs.begin(),call.refs.end(),[&](auto ref){return tags.contains(ref);}))++client_copies;
                        if(output.name==ids && std::all_of(call.refs.begin(),call.refs.end(),[&](auto ref){return server_tags.contains(ref);}))++server_copies;
                    }
                    const bool refused=std::any_of(result.diagnostics.begin(),result.diagnostics.end(),
                        [](const auto& d){return d.find("does not run scripts/zm/_zm_mod.gsc")!=std::string::npos;});
                    check(differs?(client_copies==1 && server_copies==1 && !refused):(client_copies==0 && server_copies==0 && refused),
                        differs?"TF's own init did not run on both VMs":"TF's client init ran without TF's own server init");
                    ++cases;
                }
            }
        }
        // _clientids.gsc: WaW (first) and TF ship the same template. Both
        // __init__ functions insert `zm_mod::init();` and
        // `callback::on_spawned(&on_player_spawned)` at the same anchors, but
        // each mod's zm_mod (custom, not stock) and on_player_spawned differ.
        // With the stock script names known, TF's statements are TF's own:
        // composed, tagged with TF, with a private copy of TF's callback.
        if(std::filesystem::exists(root/L"tf__scripts_zm_gametypes__clientids.gsc")) {
            const std::string ids="scripts/zm/gametypes/_clientids.gsc",mod="scripts/zm/_zm_mod.gsc";
            const auto stock_ids=load(root/L"stock__scripts_zm_gametypes__clientids.gsc");
            const auto waw_ids=load(root/L"waw__scripts_zm_gametypes__clientids.gsc"),tf_ids=load(root/L"tf__scripts_zm_gametypes__clientids.gsc");
            const auto waw_mod=load(root/L"waw__scripts_zm__zm_mod.gsc"),tf_mod=load(root/L"tf__scripts_zm__zm_mod.gsc");
            const Symbol server_init{347866603u,3277744811u},spawn_options{347866603u,156712701u},spawned{0x8c2d92deu,0xaebcf025u};
            const std::vector<Source> sources{{ids,"3450780956",0,waw_ids,true},{ids,"2602139181",1,tf_ids,false},
                {mod,"3450780956",0,waw_mod,true},{mod,"2602139181",1,tf_mod,false},
                {"scripts/shared/callbacks_shared.gsc","",9,callbacks,true,true}};
            const std::map<std::string,View> pristine{{ids,View(waw_ids)}};
            // Without the stock names, the matching statements stay the winner's.
            const auto plain=ssc::resolve(sources,{{ids,{View(stock_ids)}}},pristine);
            check(std::none_of(plain.diagnostics.begin(),plain.diagnostics.end(),[](const auto& d){return d.starts_with("composed ");}),
                "Matching statements were composed without the stock names");
            const std::set<std::string> stock_names{ids,"scripts/shared/callbacks_shared.gsc"};
            const auto result=ssc::resolve(sources,{{ids,{View(stock_ids)}}},pristine,&stock_names);
            check(result.outputs.size()==1 && result.outputs[0].name==ids && result.outputs[0].functions==2,"TF's _clientids statements were not composed");
            const Script out(result.outputs[0].bytes);
            const auto& tags=result.outputs[0].call_providers;
            const auto tf=[&](const Import& call){return !call.refs.empty() && std::all_of(call.refs.begin(),call.refs.end(),
                [&](auto ref){const auto t=tags.find(ref);return t!=tags.end() && t->second=="2602139181";});};
            size_t tf_init=0,waw_init=0;
            for(const auto& call:out.imports)if(call.symbol==server_init)++(tf(call)?tf_init:waw_init);
            check(tf_init==1 && waw_init==1,"Each provider's zm_mod init call must keep its own import record");
            // TF's callback is a private copy; WaW's keeps its name and code.
            const Symbol private_spawned{spawned.first,script_lifecycle::identifier("bo3stack_private_2602139181_"+std::to_string(spawned.second))};
            check(out.exports.contains(spawned) && out.exports.contains(private_spawned),"TF's on_player_spawned was not given a private copy");
            const auto waw_keys=keys(Script(waw_ids),Script(waw_ids).exports.at(spawned));
            check(keys(out,out.exports.at(spawned))==waw_keys,"WaW's on_player_spawned changed");
            const auto& copy=out.exports.at(private_spawned);
            size_t tagged_options=0,references=0;
            for(const auto& call:out.imports) {
                const bool inside=std::any_of(call.refs.begin(),call.refs.end(),[&](auto ref){return ref>=copy.begin && ref<copy.end;});
                if(inside && call.symbol==spawn_options){check(tf(call),"TF's private callback does not call as TF");++tagged_options;}
                if(call.symbol==private_spawned)references+=call.refs.size();
            }
            check(tagged_options==1 && references==1,"TF's callback registration must reference its private copy");
            cases+=2;
        }
        // Girls' Frontline's scripts/zm/_zm_ffotd.gsc wins over ZM Bots'; ZM
        // Bots' main_start call to zombiebots::init is composed in and needs
        // the zombiebots include. ZM Bots has no initializer there, so the
        // include is appended: placed first, it linked zombiebots' stock
        // dependencies before GFL's own includes and the bots idled (1.2.2).
        // A dependency that brings its provider's initializer still goes first.
        if(std::filesystem::exists(root/L"zmbots__scripts_zm__zombiebots.gsc")) {
            const std::string ffotd="scripts/zm/_zm_ffotd.gsc",bots="scripts/zm/zombiebots.gsc";
            const auto stock_ffotd=load(root/L"stock__scripts_zm__zm_ffotd.gsc");
            const auto gfl=load(root/L"gfl__scripts_zm__zm_ffotd.gsc"),zmbots=load(root/L"zmbots__scripts_zm__zm_ffotd.gsc");
            const auto zombiebots=load(root/L"zmbots__scripts_zm__zombiebots.gsc");
            const auto compose=[&](const Bytes& library_bytes) {
                const std::vector<Source> sources{{ffotd,"3019676071",0,gfl,true},{ffotd,"2113146805",1,zmbots,false},
                    {bots,"2113146805",1,library_bytes,true}};
                const auto result=ssc::resolve(sources,{{ffotd,{View(stock_ffotd)}}});
                check(result.outputs.size()==1 && result.outputs[0].name==ffotd && result.outputs[0].functions==1,"ZM Bots' main_start statements were not composed");
                return Script(result.outputs[0].bytes).includes;
            };
            auto expected=Script(gfl).includes;expected.push_back("scripts/zm/zombiebots");
            check(compose(zombiebots)==expected,"A dependency without initializers must follow the winner's includes");
            auto initializing=zombiebots;
            initializing[std::prev(Script(initializing).exports.end())->second.record+17]|=2; // flags; not the called init
            expected.pop_back();expected.insert(expected.begin(),"scripts/zm/zombiebots");
            check(compose(initializing)==expected,"A dependency with its provider's initializer must precede the winner's includes");
            cases+=2;
        }
        // The Definitive BO1 and BO2 Character Mods ship byte-identical
        // _clientids.gsc files calling ultimatecharactermod::init, and
        // different ultimatecharactermod.gsc/.csc. Another provider's
        // _clientids wins and BO1's character scripts win. BO2's composed call
        // cannot run BO2's own server init (BO2's client half is not live), so
        // it binds BO1's init, which the composed script already runs: the
        // second run registered ult_send_exert_id twice (fatal). The pipeline
        // must initialize BO1's characters exactly once.
        if(std::filesystem::exists(root/L"bo2char__scripts_zm__ultimatecharactermod.csc")) {
            const std::string ids="scripts/zm/gametypes/_clientids.gsc",gsc_name="scripts/zm/ultimatecharactermod.gsc",csc_name="scripts/zm/ultimatecharactermod.csc";
            const auto stock_ids=load(root/L"stock__scripts_zm_gametypes__clientids.gsc");
            const auto bo1_ids=load(root/L"bo1char__scripts_zm_gametypes__clientids.gsc"),bo2_ids=load(root/L"bo2char__scripts_zm_gametypes__clientids.gsc");
            const auto bo1_gsc=load(root/L"bo1char__scripts_zm__ultimatecharactermod.gsc"),bo2_gsc=load(root/L"bo2char__scripts_zm__ultimatecharactermod.gsc");
            const auto bo1_csc=load(root/L"bo1char__scripts_zm__ultimatecharactermod.csc"),bo2_csc=load(root/L"bo2char__scripts_zm__ultimatecharactermod.csc");
            const Symbol character_init{3954170743u,3277744811u};
            const std::vector<Source> sources{{ids,"2987931258",0,stock_ids,true},{ids,"3734916081",1,bo1_ids,false},{ids,"3751165475",2,bo2_ids,false},
                {gsc_name,"3734916081",1,bo1_gsc,true},{gsc_name,"3751165475",2,bo2_gsc,false},
                {csc_name,"3734916081",1,bo1_csc,true},{csc_name,"3751165475",2,bo2_csc,false},
                {"scripts/shared/callbacks_shared.gsc","",9,callbacks,true,true}};
            const std::set<std::string> stock_names{ids};
            const std::map<std::string,std::vector<View>> stock{{ids,{View(stock_ids)}}};
            // Runs of a character init (its own symbol or a provider copy).
            const auto runs=[&](const Result& result) {
                size_t count=0;
                for(const auto& output:result.outputs)if(output.name==ids)for(const auto& call:Script(output.bytes).imports)
                    if(call.symbol==character_init || (call.symbol.first==0xb035a817u && call.symbol.second))count+=call.refs.size();
                return count;
            };
            // The passes without the winner-bound recomposition reproduce the defect.
            size_t before=0;
            {
                auto inputs=sources;
                std::map<std::string,View> pristine;
                for(const auto& input:inputs)if(input.active && !input.metadata_only)pristine.emplace(input.name,input.bytes);
                const auto startup=script_system_startup::resolve(inputs);script_pipeline::adopt(inputs,startup);
                const auto statements=ssc::resolve(inputs,stock,pristine,&stock_names);script_pipeline::adopt(inputs,statements);
                const auto arity=script_arity::resolve(inputs,&stock_names);script_pipeline::adopt(inputs,arity);
                for(const auto& input:inputs)if(input.active && input.name==ids)
                    for(const auto& call:Script(input.bytes).imports)if(call.symbol==character_init || call.symbol.first==0xb035a817u)before+=call.refs.size();
            }
            const auto result=script_pipeline::run(sources,stock,&stock_names);
            const auto after=runs(result);
            std::cout<<"character init calls: separate passes "<<before<<", pipeline "<<after<<'\n';
            check(before>=2,"Fixture no longer reproduces the doubled character init");
            check(after==1,"Character init is not run exactly once");
            check(std::any_of(result.diagnostics.begin(),result.diagnostics.end(),[](const auto& d){
                return d.find("3751165475 function")!=std::string::npos && d.find("is already wired")!=std::string::npos;}),
                "BO2's call was not recognized as the winner's wired init");
            ++cases;
        }
        std::cout<<"Same-named script statement composition passed "<<cases<<" cases on captured _load server/client fixtures\n";
        return 0;
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
