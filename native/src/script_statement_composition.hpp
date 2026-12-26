#pragma once
#include "script_composition.hpp"
#include "script_arity.hpp"
#include "script_callback_opcodes.hpp"
#include "script_lifecycle.hpp"
#include <functional>
#include <map>
#include <optional>

// Same-named replacements of one stock script. Each provider compiled the
// stock source plus its own statements; only the numbered winner's copy is
// loaded, so a lower-priority provider's additions to shared functions (for
// example its startup calls in scripts/zm/_load.gsc main) never run.
//
// For a function that the stock script, the winner and a lower-priority
// provider all define, align the provider's instruction stream with the stock
// stream: developer blocks are ignored (retail and mod compilers differ there)
// and opcode aliases compare by native handler semantics. Carry over only
// statement insertions: runs the stock stream lacks, that begin after a stock
// statement boundary where no stock instruction was removed, and that end a
// statement. Each run is inserted, byte-for-byte, into a rebuilt copy of the
// winner's function before the same next stock statement; the winner's own
// code and changes are preserved. Alignment pads (jumps over padding) keep
// every copied instruction at its original 16-byte phase, so operand layout
// never changes. The original function stays in place under a displaced name.
//
// Refused: modified or removed stock statements, runs that use locals, leave
// the run or return, switches whose table or cases leave the run; autoexec functions; functions an earlier pass
// rewrote; and calls whose native binding would differ from the provider's
// own script. A bare initializer call the composed script already makes or
// registers is skipped, so the feature is not initialized twice. Missing script helpers are supplied through the general
// missing-export resolver in the same transaction, or the provider is refused.
namespace script_statement_composition {
using namespace script_composition;
using script_callback_registry::Code;

struct Instruction {
    size_t at{},end{};
    uint16_t op{};Op kind{};Code code{};
    std::string key;
    bool branch{};size_t operand{};int64_t raw_target{};
    const Import* call{};
    std::optional<std::string> text; // String operand contents.
    size_t text_operand{};
    bool developer{};                // Developer-string operand.
    bool switch_jump{};int64_t switch_table{};        // Switch: 32-bit operand at `operand`, its case table.
    std::vector<std::pair<size_t,int64_t>> cases;     // EndSwitch: case target fields and raw targets.
    std::vector<std::pair<size_t,std::string>> case_texts; // EndSwitch: string case keys.
};
struct Decoded {std::vector<Instruction> all;std::vector<size_t> live;};

inline const Import* import_at(const Script& script,size_t at) {
    for(const auto& call:script.imports)if(std::find(call.refs.begin(),call.refs.end(),offset(at))!=call.refs.end())return &call;
    return nullptr;
}
inline std::string symbol_key(const Import& call) {
    return std::to_string(call.symbol.first)+":"+std::to_string(call.symbol.second)+"/"+std::to_string(call.params)+"/"+std::to_string(call.flags&0x3f);
}
inline Decoded decode(const Script& script,const Export& e) {
    const auto b=script.bytes;
    const auto body=inspect_body(script,e,true);
    Decoded result;
    for(const auto at:body.instructions) {
        Instruction x;x.at=at;x.op=read16(b,at);x.kind=opcode(x.op);x.code=script_callback_registry::code(x.op);
        size_t p=size_t{at}+2;
        std::string operands;
        const auto string_operand=[&](size_t position) {
            x.text_operand=position;
            for(const auto& value:script.strings)if(std::find(value.refs.begin(),value.refs.end(),offset(position))!=value.refs.end())x.text=value.text;
            for(const auto& value:script.developer_strings)if(std::find(value.refs.begin(),value.refs.end(),offset(position))!=value.refs.end())x.developer=true;
        };
        switch(x.kind) {
        case Op::byte:operands=std::to_string(b[p]);p+=1;break;
        case Op::word:p=aligned(p,2);operands=std::to_string(static_cast<int16_t>(read16(b,p)));p+=2;break;
        case Op::dword:p=aligned(p,4);operands=std::to_string(read32(b,p));p+=4;break;
        case Op::string:p=aligned(p,4);string_operand(p);operands=x.text?"s"+*x.text:"d";p+=4;break;
        case Op::vector:p=aligned(p,4);for(int i=0;i<3;++i)operands+=std::to_string(read32(b,p+i*4))+",";p+=12;break;
        case Op::locals: {
            const auto count=b[p++];operands=std::to_string(count);
            for(unsigned i=0;i<count;++i){p=aligned(p,4);operands+=","+std::to_string(read32(b,p));p+=5;}
            ++p;break;
        }
        case Op::call:x.call=import_at(script,at);require(x.call,"Call without import relocation");
            operands=symbol_key(*x.call);p=aligned(p+1,8)+8;break;
        case Op::function_ref:x.call=import_at(script,at);require(x.call,"Function reference without import relocation");
            operands=symbol_key(*x.call);p=aligned(p,8)+8;break;
        case Op::jump:case Op::condition: {
            p=aligned(p,2);x.operand=p;
            const auto delta=static_cast<int16_t>(read16(b,p));p+=2;
            x.branch=true;x.raw_target=static_cast<int64_t>(p)+delta;break;
        }
        case Op::switch_table: {
            // The displacement depends on code layout, so it is not part of the key.
            p=aligned(p,4);x.operand=p;x.switch_jump=true;
            x.switch_table=static_cast<int64_t>(p+4)+static_cast<int32_t>(read32(b,p));p+=4;break;
        }
        case Op::switch_end: {
            // The case table follows the opcode: count, then (key, relative target) pairs.
            p=aligned(p,4);const auto count=read32(b,p);operands=std::to_string(count);
            for(size_t i=0;i<count;++i) {
                const auto key=p+4+i*8;
                std::optional<std::string> text;
                for(const auto& value:script.strings)if(std::find(value.refs.begin(),value.refs.end(),offset(key))!=value.refs.end())text=value.text;
                for(const auto& value:script.developer_strings)if(std::find(value.refs.begin(),value.refs.end(),offset(key))!=value.refs.end())x.developer=true;
                if(text)x.case_texts.emplace_back(key,*text);
                operands+=","+(text?"s"+*text:std::to_string(read32(b,key)));
                x.cases.emplace_back(key+4,static_cast<int64_t>(key+8)+static_cast<int32_t>(read32(b,key+4)));
            }
            p+=4+size_t(count)*8;break;
        }
        default:break;
        }
        x.end=aligned(p,2);
        x.key=(x.code!=Code::unknown?std::to_string(static_cast<int>(x.code))+"c":std::to_string(static_cast<int>(x.kind))+"k")+operands;
        result.all.push_back(std::move(x));
    }
    // Retail and mod compilers differ on developer blocks, which never run in
    // this build. Compare only live code.
    std::vector<std::pair<int64_t,int64_t>> skipped;
    for(const auto& x:result.all)if(x.code==Code::DevblockBegin && x.branch)skipped.emplace_back(static_cast<int64_t>(x.at),aligned(static_cast<size_t>(x.raw_target),2));
    for(size_t i=0;i<result.all.size();++i) {
        const auto at=static_cast<int64_t>(result.all[i].at);
        if(std::none_of(skipped.begin(),skipped.end(),[&](const auto& range){return at>=range.first && at<range.second;}))result.live.push_back(i);
    }
    return result;
}
// Longest common subsequence on instruction keys. Returns matched pairs.
inline std::vector<std::pair<size_t,size_t>> align(const Decoded& a,const Decoded& b) {
    const auto n=a.live.size(),m=b.live.size();
    require(n<=2048 && m<=2048,"Function too large for statement composition");
    std::vector<uint16_t> table((n+1)*(m+1));
    const auto cell=[&](size_t i,size_t j)->uint16_t&{return table[i*(m+1)+j];};
    for(size_t i=n;i-->0;)for(size_t j=m;j-->0;)
        cell(i,j)=a.all[a.live[i]].key==b.all[b.live[j]].key?static_cast<uint16_t>(cell(i+1,j+1)+1):std::max(cell(i+1,j),cell(i,j+1));
    std::vector<std::pair<size_t,size_t>> pairs;
    for(size_t i=0,j=0;i<n && j<m;) {
        if(a.all[a.live[i]].key==b.all[b.live[j]].key){pairs.emplace_back(i,j);++i;++j;}
        else if(cell(i+1,j)>=cell(i,j+1))++i;else ++j;
    }
    return pairs;
}
inline bool statement_end(const Instruction& x) {return x.code==Code::DecTop || x.code==Code::SetVariableField || x.kind==Op::switch_end;}
// LCS tie-breaking can place an unmatched run one instruction off a statement
// boundary when neighbouring keys are equal (e.g. PreScriptCall/DecTop). Slide
// each run across equal keys, as diff tools do, to a statement-aligned place.
inline void slide(const Decoded& code,std::vector<std::optional<size_t>>& mapping) {
    const auto key=[&](size_t i)->const std::string&{return code.all[code.live[i]].key;};
    const auto at=[&](size_t i)->const Instruction&{return code.all[code.live[i]];};
    const auto aligned_run=[&](size_t first,size_t last) {
        return first && (statement_end(at(first-1)) || at(first-1).code==Code::CheckClearParams) && statement_end(at(last-1));
    };
    for(size_t i=0;i<mapping.size();) {
        if(mapping[i]){++i;continue;}
        size_t first=i,last=i;while(last<mapping.size() && !mapping[last])++last;
        i=last;
        if(aligned_run(first,last))continue;
        // Try every equal-key shift to the left, then to the right.
        auto a=first,b=last;auto m=mapping;bool found=false;
        while(a>0 && m[a-1] && key(a-1)==key(b-1)) {
            m[b-1]=m[a-1];m[a-1].reset();--a;--b;
            if(aligned_run(a,b)){found=true;break;}
        }
        if(!found){a=first;b=last;m=mapping;
            while(b<m.size() && m[b] && key(a)==key(b)) {
                m[a]=m[b];m[b].reset();++a;++b;
                if(aligned_run(a,b)){found=true;break;}
            }
        }
        if(found){mapping=std::move(m);i=b;}
    }
}

struct Run {
    size_t begin{},end{};        // Donor byte range.
    size_t before{};             // Winner instruction address the run precedes.
    std::vector<const Instruction*> instructions;
    size_t first{};              // Winner address right after the preceding stock statement.
};
struct Insertions {std::vector<Run> runs;std::vector<std::string> refusals;};

// Plan the donor's statement insertions for one function. A run that matches
// one the winner inserted at the same anchor is the winner's own statement,
// unless an instruction in it is `distinct`: it reaches different code.
inline Insertions plan(const Decoded& stock,const Decoded& winner,const Decoded& donor,
    const std::function<bool(const Instruction&)>& distinct={}) {
    Insertions result;
    const auto donor_stock=align(donor,stock),winner_stock=align(winner,stock);
    std::vector<std::optional<size_t>> donor_to_stock(donor.live.size()),stock_to_winner(stock.live.size());
    for(const auto& [d,s]:donor_stock)donor_to_stock[d]=s;
    std::vector<std::optional<size_t>> winner_to_stock(winner.live.size());
    for(const auto& [w,s]:winner_stock)winner_to_stock[w]=s;
    slide(donor,donor_to_stock);slide(winner,winner_to_stock);
    for(size_t w=0;w<winner_to_stock.size();++w)if(winner_to_stock[w])stock_to_winner[*winner_to_stock[w]]=w;
    const auto d=[&](size_t i)->const Instruction&{return donor.all[donor.live[i]];};
    const auto w=[&](size_t i)->const Instruction&{return winner.all[winner.live[i]];};
    for(size_t i=0;i<donor.live.size();) {
        if(donor_to_stock[i]){++i;continue;}
        size_t end=i;while(end<donor.live.size() && !donor_to_stock[end])++end;
        const auto refuse=[&](const char* reason){result.refusals.push_back(reason);};
        const auto first=i,last=end;i=end;
        if(!first || last==donor.live.size()){refuse("insertion has no stock anchor");continue;}
        const auto before=*donor_to_stock[first-1],after=*donor_to_stock[last];
        if(after!=before+1){refuse("provider changed or removed a stock statement");continue;}
        const auto& anchor=d(first-1);
        if(!(statement_end(anchor) || anchor.code==Code::CheckClearParams) || !statement_end(d(last-1))) {
            refuse("insertion is not a whole statement");continue;
        }
        const auto run_begin=d(first).at,run_end=d(last-1).end;
        if(d(last).at!=run_end){refuse("insertion is not contiguous");continue;}
        bool valid=true;
        for(size_t k=first;k<last && valid;++k) {
            const auto& x=d(k);
            if(x.kind==Op::finish || x.kind==Op::locals || x.developer || x.code==Code::EvalLocalVariableCached)valid=false;
            if(x.kind==Op::string && !x.text)valid=false;
            if(x.branch && (x.raw_target<static_cast<int64_t>(run_begin) || aligned(static_cast<size_t>(x.raw_target),2)>run_end))valid=false;
            // A copied switch keeps its relative table and case offsets only
            // when the table and every case stay inside the run.
            if(x.switch_jump && (x.switch_table<static_cast<int64_t>(run_begin) || x.switch_table>=static_cast<int64_t>(run_end)))valid=false;
            for(const auto& [_,target]:x.cases)
                if(target<static_cast<int64_t>(run_begin) || aligned(static_cast<size_t>(target),2)>run_end)valid=false;
        }
        // Every donor instruction in the byte range must be live and part of the run.
        for(const auto& x:donor.all)if(x.at>=run_begin && x.at<run_end) {
            const auto position=std::find_if(donor.live.begin()+first,donor.live.begin()+last,[&](size_t index){return donor.all[index].at==x.at;});
            if(position==donor.live.begin()+last)valid=false;
        }
        // A donor branch from outside that lands after the run's first byte
        // makes the run part of that construct, not a top-level statement.
        for(const auto& x:donor.all)if(x.at<run_begin || x.at>=run_end) {
            std::vector<int64_t> targets;
            if(x.branch)targets.push_back(x.raw_target);
            if(x.switch_jump)targets.push_back(x.switch_table);
            for(const auto& [_,target]:x.cases)targets.push_back(target);
            for(const auto raw:targets) {
                const auto target=aligned(static_cast<size_t>(std::max<int64_t>(raw,0)),2);
                if(target>run_begin && target<=run_end)valid=false;
            }
        }
        if(!valid){refuse("insertion uses locals, branches across statements or returns");continue;}
        const auto target=stock_to_winner[after];
        if(!target){refuse("winner removed the following stock statement");continue;}
        // Skip a statement sequence the winner already inserted at this anchor.
        const auto previous=stock_to_winner[before];
        bool own=false;
        if(distinct)for(size_t k=first;k<last && !own;++k)own=distinct(d(k));
        if(previous && !own) {
            std::vector<std::string> existing,wanted;
            for(size_t k=*previous+1;k<*target;++k)if(!winner_to_stock[k])existing.push_back(w(k).key);
            for(size_t k=first;k<last;++k)wanted.push_back(d(k).key);
            if(std::search(existing.begin(),existing.end(),wanted.begin(),wanted.end())!=existing.end())continue;
        }
        Run run{run_begin,run_end,w(*target).at,{},previous?w(*previous+1).at:w(*target).at};
        for(size_t k=first;k<last;++k)run.instructions.push_back(&d(k));
        result.runs.push_back(std::move(run));
    }
    return result;
}

// `renames`: the donor's local functions its statements reach under private
// names (see resolve).
struct Donated {const Script* donor;const Decoded* decoded;Run run;std::string provider{};const std::map<Symbol,Symbol>* renames{};};
// First opcode the dispatch tables give this meaning and operand layout.
inline uint16_t opcode_for(Code wanted,Op layout) {
    for(uint16_t value=0;value<opcode_layout.size();++value)
        if(script_callback_registry::code(value)==wanted && opcode(value)==layout)return value;
    throw std::runtime_error("No opcode for composed thread call");
}
// Rebuild `winner` with a new copy of function `symbol` containing every run.
// Donor calls keep their own import records, tagged in `calls` with the donor
// provider, so a later pass can still bind each call as its provider would.
//
// With `thread_call` (an opcode the loaded scripts use for `self thread f()`),
// each run becomes its own function, started as `self thread run()` right after
// the preceding stock statement. A thread runs until its first wait, so
// statements that do not wait behave exactly as inline, while a statement that
// waits (an initializer that does `level waittill(...)`) no longer delays the
// other provider's statements, and theirs no longer delay it. Each provider's
// statements so run as they did in its own copy of the function.
inline Bytes rebuild(const Script& winner,const Export& function,const Decoded& decoded,const std::vector<Donated>& donations,
    CallProviders* calls=nullptr,uint16_t thread_call=0) {
    winner.unlinked();
    Bytes out(winner.bytes.begin(),winner.bytes.end());
    const auto start=aligned(out.size(),16)+(function.begin&15);out.resize(start);
    const auto jump=[&](size_t phase) {
        // Keep the next byte at `phase` modulo 16 with a Jump over zero padding.
        if(out.size()%16==phase%16)return;
        const auto at=out.size();out.resize(at+4);put16(out,at,0x22);
        auto next=at+4;while(next%16!=phase%16)++next;
        put16(out,at+2,static_cast<uint16_t>(next-(at+4)));out.resize(next);
    };
    const auto emit=[&](uint16_t value){const auto at=out.size();out.resize(at+2);put16(out,at,value);};
    if(thread_call)require(opcode(thread_call)==Op::call,"Composed thread call opcode is not a call");
    std::vector<std::pair<size_t,size_t>> inserted; // winner address, inserted size
    struct Moved {size_t begin,end;int64_t delta;const Donated* donation;};
    std::vector<Moved> moved;
    struct Started {size_t call,function;Symbol symbol;const Donated* donation;};
    std::vector<Started> started;
    const auto at_of=[&](const Donated& d){return thread_call?d.run.first:d.run.before;};
    auto ordered=donations;
    std::stable_sort(ordered.begin(),ordered.end(),[&](const auto& a,const auto& b){return at_of(a)<at_of(b);});
    size_t cursor=function.begin;
    for(const auto& donation:ordered) {
        const auto& run=donation.run;const auto before=at_of(donation);
        require(before>=cursor && before<function.end,"Composed insertion point outside winning function");
        out.insert(out.end(),winner.bytes.begin()+cursor,winner.bytes.begin()+before);
        const auto pad_start=out.size();
        if(thread_call) {
            // self thread run(); -- PreScriptCall, GetSelf, call, DecTop.
            emit(opcode_for(Code::PreScriptCall,Op::pre_call));emit(opcode_for(Code::GetSelf,Op::plain));
            const auto call=out.size();emit(thread_call);out.push_back(0);out.resize(aligned(out.size(),8)+8);
            emit(opcode_for(Code::DecTop,Op::discard));
            started.push_back({call,0,{},&donation});
        } else {
            jump(run.begin);
            const auto copy=out.size();
            out.insert(out.end(),donation.donor->bytes.begin()+run.begin,donation.donor->bytes.begin()+run.end);
            moved.push_back({run.begin,run.end,int64_t(copy)-int64_t(run.begin),&donation});
        }
        jump(before);
        inserted.emplace_back(before,out.size()-pad_start);
        cursor=before;
    }
    out.insert(out.end(),winner.bytes.begin()+cursor,winner.bytes.begin()+function.end);
    // Each started run: CheckClearParams, the provider's statements at their
    // own 16-byte phase, End.
    for(auto& item:started) {
        const auto& donation=*item.donation;const auto& run=donation.run;
        const auto& donor_code=*donation.decoded;
        item.function=out.size();
        emit(donor_code.all[donor_code.live.front()].op);
        jump(run.begin);
        const auto copy=out.size();
        out.insert(out.end(),donation.donor->bytes.begin()+run.begin,donation.donor->bytes.begin()+run.end);
        moved.push_back({run.begin,run.end,int64_t(copy)-int64_t(run.begin),&donation});
        emit(opcode_for(Code::End,Op::finish));
        const auto name=script_lifecycle::identifier("bo3stack_run_"+std::to_string(function.symbol.second)+"_"+donation.provider+"_"+
            std::to_string(run.begin));
        item.symbol={function.symbol.first,name};
        require(!winner.exports.contains(item.symbol) && std::none_of(winner.imports.begin(),winner.imports.end(),
            [&](const Import& call){return call.symbol==item.symbol;}),"Composed run function name collision");
    }
    const auto code_end=offset(out.size());
    const auto shift=[&](size_t address,bool label) {
        int64_t result=int64_t(start)+int64_t(address)-int64_t(function.begin);
        for(const auto& [at,size]:inserted)if(label?at<address:at<=address)result+=int64_t(size);
        return result;
    };
    const auto within=[&](size_t address){return address>=function.begin && address<function.end;};
    // Winner branches crossing an insertion keep their native targets.
    for(const auto& x:decoded.all)if(x.branch) {
        const auto operand=size_t(shift(x.operand,false));
        const auto target=shift(static_cast<size_t>(std::max<int64_t>(x.raw_target,int64_t(function.begin))),true);
        const auto delta=target-int64_t(operand+2);
        require(delta>=INT16_MIN && delta<=INT16_MAX,"Composed branch out of range");
        put16(out,operand,static_cast<uint16_t>(static_cast<int16_t>(delta)));
    }
    // So do the winner's switch tables and case targets (32-bit relative).
    for(const auto& x:decoded.all) {
        if(x.switch_jump) {
            const auto operand=size_t(shift(x.operand,false));
            const auto delta=shift(static_cast<size_t>(x.switch_table),false)-int64_t(operand+4);
            require(delta>=INT32_MIN && delta<=INT32_MAX,"Composed switch out of range");
            put32(out,operand,static_cast<uint32_t>(static_cast<int32_t>(delta)));
        }
        for(const auto& [field,raw]:x.cases) {
            const auto at=size_t(shift(field,false));
            const auto delta=shift(static_cast<size_t>(std::max<int64_t>(raw,int64_t(function.begin))),true)-int64_t(at+4);
            require(delta>=INT32_MIN && delta<=INT32_MAX,"Composed switch case out of range");
            put32(out,at,static_cast<uint32_t>(static_cast<int32_t>(delta)));
        }
    }
    // Relocation tables: winner copies, then donor statements.
    using CallKey=std::pair<std::string,std::string>;              // symbol key, donor provider
    std::map<CallKey,std::vector<uint32_t>> added_calls;
    std::map<CallKey,const Import*> call_records;
    std::map<CallKey,Symbol> call_symbols;
    struct NewString {std::string text;std::vector<uint32_t> refs;};std::vector<NewString> new_strings;
    for(const auto& m:moved)for(const auto* x:m.donation->run.instructions) {
        if(x->call) {
            const CallKey key{symbol_key(*x->call),m.donation->provider};
            call_records.emplace(key,x->call);added_calls[key].push_back(offset(size_t(int64_t(x->at)+m.delta)));
            auto symbol=x->call->symbol;
            if(m.donation->renames)if(const auto renamed=m.donation->renames->find(symbol);renamed!=m.donation->renames->end())symbol=renamed->second;
            const auto [known,added]=call_symbols.emplace(key,symbol);
            require(added || known->second==symbol,"Composed call has two private names");
        }
        const auto add_string=[&](size_t position,const std::string& text) {
            const auto ref=offset(size_t(int64_t(position)+m.delta));
            const auto found=std::find_if(new_strings.begin(),new_strings.end(),[&](const auto& s){return s.text==text;});
            if(found==new_strings.end())new_strings.push_back({text,{ref}});else found->refs.push_back(ref);
        };
        if(x->text)add_string(x->text_operand,*x->text);
        for(const auto& [position,text]:x->case_texts)add_string(position,text);
    }
    const auto old_exports=read32(winner.bytes,32);
    out.resize(aligned(out.size(),4));const auto exports=offset(out.size());
    out.insert(out.end(),winner.bytes.begin()+old_exports,winner.bytes.begin()+old_exports+winner.exports.size()*20);
    // Keep the original bytes under a displaced name; publish the new copy. A
    // later donor composing into an already composed function displaces that
    // copy under the next free name.
    auto displaced=script_lifecycle::identifier("bo3stack_displaced_"+std::to_string(function.symbol.second));
    for(unsigned n=2;winner.exports.contains({function.symbol.first,displaced});++n) {
        require(n<=64,"Displaced function name collision");
        displaced=script_lifecycle::identifier("bo3stack_displaced_"+std::to_string(function.symbol.second)+"_"+std::to_string(n));
    }
    put32(out,exports+(function.record-old_exports)+8,displaced);
    {
        const auto at=out.size();out.insert(out.end(),winner.bytes.begin()+function.record,winner.bytes.begin()+function.record+20);
        put32(out,at+4,offset(start));
    }
    for(const auto& item:started) {
        const auto at=out.size();out.insert(out.end(),winner.bytes.begin()+function.record,winner.bytes.begin()+function.record+20);
        put32(out,at+4,offset(item.function));put32(out,at+8,item.symbol.second);put32(out,at+12,item.symbol.first);
        out[at+16]=0;out[at+17]=0;
    }
    const auto imports=offset(out.size());size_t count=0;
    CallProviders tags=calls?*calls:CallProviders{};
    for(const auto& call:winner.imports) {
        std::vector<uint32_t> refs=call.refs;
        for(const auto ref:call.refs)if(within(ref)) {
            const auto copy=offset(size_t(shift(ref,false)));refs.push_back(copy);
            if(const auto tag=tags.find(ref);tag!=tags.end())tags[copy]=tag->second;
        }
        require(refs.size()<=UINT16_MAX,"Composed import reference overflow");
        const auto at=out.size();out.insert(out.end(),winner.bytes.begin()+call.record,winner.bytes.begin()+call.record+12);
        put16(out,at+8,static_cast<uint16_t>(refs.size()));for(const auto ref:refs)append32(out,ref);++count;
    }
    // A donor call never joins the winner's record for the same symbol: the
    // two may need different bindings when each provider ships its own copy
    // of the called script.
    for(const auto& [key,refs]:added_calls) {
        const auto& call=*call_records.at(key);const auto symbol=call_symbols.at(key);
        require(refs.size()<=UINT16_MAX,"Composed import reference overflow");
        append32(out,symbol.second);append32(out,symbol.first);
        const auto at=out.size();out.resize(at+4);put16(out,at,static_cast<uint16_t>(refs.size()));out[at+2]=call.params;out[at+3]=call.flags;
        for(const auto ref:refs){append32(out,ref);if(!key.second.empty())tags[ref]=key.second;}
        ++count;
    }
    // Local method thread calls of the run functions.
    for(const auto& item:started) {
        append32(out,item.symbol.second);append32(out,item.symbol.first);
        const auto at=out.size();out.resize(at+4);put16(out,at,1);out[at+2]=0;out[at+3]=0x25;
        append32(out,offset(item.call));++count;
    }
    require(count<=UINT16_MAX,"Composed import count overflow");
    // Existing strings gain refs for the copied winner operands.
    std::vector<std::pair<uint32_t,std::vector<uint32_t>>> strings;
    for(const auto& value:winner.strings) {
        auto refs=value.refs;for(const auto ref:value.refs)if(within(ref))refs.push_back(offset(size_t(shift(ref,false))));
        require(refs.size()<=UINT8_MAX,"Composed string reference overflow");
        strings.emplace_back(read32(winner.bytes,value.record),std::move(refs));
    }
    for(const auto& value:new_strings) {
        const auto text=offset(out.size());out.insert(out.end(),value.text.begin(),value.text.end());out.push_back(0);
        for(const auto ref:value.refs)put32(out,ref,text);
        require(value.refs.size()<=UINT8_MAX,"Composed string reference overflow");
        strings.emplace_back(text,value.refs);
    }
    for(const auto& value:winner.strings)for(const auto ref:value.refs)if(within(ref))put32(out,size_t(shift(ref,false)),read32(winner.bytes,value.record));
    require(strings.size()<=UINT16_MAX,"Composed string count overflow");
    out.resize(aligned(out.size(),4));const auto string_table=offset(out.size());
    for(const auto& [text,refs]:strings){append32(out,text);append32(out,offset(refs.size()));for(const auto ref:refs)append32(out,ref);}
    const auto developer=offset(out.size());size_t developer_count=0;
    for(const auto& value:winner.developer_strings) {
        auto refs=value.refs;for(const auto ref:value.refs)if(within(ref))refs.push_back(offset(size_t(shift(ref,false))));
        require(refs.size()<=UINT8_MAX,"Composed developer string overflow");
        const auto at=out.size();out.insert(out.end(),winner.bytes.begin()+value.record,winner.bytes.begin()+value.record+8);
        out[at+4]=static_cast<unsigned char>(refs.size());for(const auto ref:refs)append32(out,ref);++developer_count;
    }
    put32(out,32,exports);put16(out,58,static_cast<uint16_t>(winner.exports.size()+1+started.size()));
    put32(out,36,imports);put16(out,60,static_cast<uint16_t>(count));
    put32(out,24,string_table);put16(out,56,static_cast<uint16_t>(strings.size()));
    put32(out,28,developer);put16(out,66,static_cast<uint16_t>(developer_count));
    put32(out,48,code_end-offset(winner.code_begin));
    // Validate every relocation and control-flow edge of both copies.
    const Script final(out);
    auto published=final.exports.at(function.symbol);
    require(published.begin==start,"Composed export was not published");
    (void)inspect_body(final,published);
    (void)inspect_body(final,final.exports.at({function.symbol.first,displaced}));
    for(const auto& item:started) {
        const auto& run=final.exports.at(item.symbol);
        require(run.begin==item.function && !run.params,"Composed run function was not published");
        (void)inspect_body(final,run);
    }
    if(calls)*calls=std::move(tags);
    return out;
}

// Active winner, lower-priority donors and the stock base of one script name.
// BO3 can load several stock revisions of one script (e.g. zm_common and
// zm_patch). Each function uses the revision that best matches both provider
// copies (the first on equal alignment). `pristine` holds each active script
// as its provider shipped it; a function an earlier composition pass already
// rewrote keeps that pass's ownership and is not composed again.
//
// With `stock_names` (every script name the base game loads), a donor's
// statements that match the winner's own insertions are still the donor's when
// they reach different code: a call into the donor's own, different copy of a
// custom script (script_arity gives that call the donor's copy), or a non-stock
// local function whose closure differs from the winner's same-named one. Two
// mods built from one template ship such statements: each mod alone ran its
// own. Those local functions are added under private names, and every call in
// the donor code added to the winner is tagged with the donor provider.
inline std::vector<std::string> live_keys(const Script& script,const Export& function) {
    const auto decoded=decode(script,function);
    std::vector<std::string> keys;for(const auto i:decoded.live)keys.push_back(decoded.all[i].key);
    return keys;
}
inline Result resolve(const std::vector<Source>& sources,const std::map<std::string,std::vector<View>>& stock,
    const std::map<std::string,View>& pristine={},const std::set<std::string>* stock_names=nullptr,
    const std::set<std::pair<std::string,std::string>>* winner_bound=nullptr) {
    Result result;
    std::map<std::string,std::pair<const Source*,std::vector<const Source*>>> candidates;
    for(const auto& source:sources)if(source.active && !source.metadata_only && !source.provider.empty() && stock.contains(source.name))
        candidates[source.name].first=&source;
    for(const auto& source:sources)if(!source.active && !source.metadata_only && !source.provider.empty())
        if(const auto found=candidates.find(source.name);found!=candidates.end() && found->second.first->provider!=source.provider)
            found->second.second.push_back(&source);
    for(const auto& source:sources)if(source.active && !source.metadata_only && !source.provider.empty() && !stock.contains(source.name) &&
        std::any_of(sources.begin(),sources.end(),[&](const Source& other){return !other.active && other.name==source.name &&
            !other.provider.empty() && other.provider!=source.provider;}))
        result.diagnostics.push_back(source.name+": no captured stock base; same-named provider statements are not composed");
    std::map<std::string,Script> scripts;std::map<std::string,std::string> owners;
    for(const auto& source:sources)if(source.active)try{scripts.emplace(source.name,Script(source.bytes));owners.emplace(source.name,source.provider);}
        catch(const std::exception&){}
    // Whether an added include (or a script of the same provider it includes)
    // has an autoexec of that provider: only then does the include's position
    // order initializers. Linking also places every script first reached
    // through it; an include that brings no initializer of its own keeps the
    // appended position, so other scripts' first-writer order (system names
    // shared with stock, callbacks) stays as without the composition.
    const auto provider_initializers=[&](const std::string& start,const std::string& provider) {
        std::vector<std::string> pending{start};std::set<std::string> seen;
        while(!pending.empty()) {
            auto file=std::move(pending.back());pending.pop_back();
            const auto owner=owners.find(file);const auto script=scripts.find(file);
            if(owner==owners.end() || script==scripts.end() || owner->second!=provider || !seen.insert(file).second)continue;
            require(seen.size()<=4096,"Initializer traversal budget exceeded");
            for(const auto& [_,e]:script->second.exports)if(e.flags&2)return true;
            for(auto include:script->second.includes) {
                if(!include.ends_with(".gsc") && !include.ends_with(".csc"))include+=file.substr(file.size()-4);
                pending.push_back(std::move(include));
            }
        }
        return false;
    };
    // Every source by index, for the provider-copy checks.
    std::map<size_t,Script> parsed;std::map<std::string,size_t> live;
    if(stock_names)for(size_t i=0;i<sources.size();++i)try {
        parsed.emplace(i,Script(sources[i].bytes));
        if(sources[i].active)live.emplace(sources[i].name,i);
    } catch(const std::exception&) {}
    // The opcode the loaded compiled scripts of each VM use for `self thread
    // f()` (import kind 5). Without one, runs are inserted inline.
    std::map<std::string,uint16_t> thread_calls;
    {
        std::map<std::string,std::map<uint16_t,size_t>> seen;
        for(const auto& source:sources)try {
            const Script script(source.bytes);
            const auto vm=source.name.ends_with(".csc")?".csc":".gsc";
            for(const auto& call:script.imports)if((call.flags&15)==5)for(const auto ref:call.refs)
                if(const auto value=read16(source.bytes,ref);opcode(value)==Op::call)++seen[vm][value];
        } catch(const std::exception&) {}
        for(const auto& [vm,counts]:seen)
            thread_calls[vm]=std::max_element(counts.begin(),counts.end(),[](const auto& a,const auto& b){return a.second<b.second;})->first;
    }
    for(auto& [name,candidate]:candidates)try {
        auto& [winner_source,donors]=candidate;
        if(donors.empty())continue;
        std::sort(donors.begin(),donors.end(),[](auto a,auto b){return std::tie(a->rank,a->provider)<std::tie(b->rank,b->provider);});
        std::vector<Script> bases;
        for(const auto& view:stock.at(name))try{bases.emplace_back(view);bases.back().unlinked();}catch(const std::exception&){bases.pop_back();}
        require(!bases.empty(),"No usable stock base");
        Bytes current(winner_source->bytes.begin(),winner_source->bytes.end());
        CallProviders current_calls=winner_source->call_providers;
        size_t composed=0,included=0;
        std::set<std::string> donated;
        const auto suffix=name.ends_with(".csc")?".csc":".gsc";
        const auto thread_call=thread_calls.contains(suffix)?thread_calls.at(suffix):uint16_t{};
        const Script input(winner_source->bytes);
        // Native binding: self first; namespaced calls then direct includes in
        // declaration order. Local calls never leave their own script.
        const auto binding=[&](const Script& self,const std::vector<std::string>& scope,const Import& call)->std::string {
            if(const auto e=self.exports.find(call.symbol);e!=self.exports.end() && accepts(e->second,call))return name;
            if(call.flags&0x20)return {};
            for(auto file:scope) {
                if(!file.ends_with(".gsc") && !file.ends_with(".csc"))file+=suffix;
                const auto target=scripts.find(file);if(target==scripts.end())continue;
                const auto e=target->second.exports.find(call.symbol);
                if(e!=target->second.exports.end() && !(e->second.flags&4) && accepts(e->second,call))return file;
            }
            return {};
        };
        for(const auto* donor_source:donors)try {
            const Script donor(donor_source->bytes);donor.unlinked();
            const Script original(current);original.unlinked();
            auto scope=original.includes;std::vector<std::string> needed;
            Bytes next=current;CallProviders next_calls=current_calls;size_t runs=0;
            std::map<Symbol,Symbol> renames; // Private names of the donor's local functions.
            for(const auto& [symbol,_]:original.exports) {
                const Script stage(next);
                const auto& function=stage.exports.at(symbol);
                if(function.flags&2)continue;
                const auto donor_function=donor.exports.find(symbol);
                if(donor_function==donor.exports.end() || donor_function->second.params!=function.params)continue;
                try {
                    // Compare with this pass's input: earlier donors of this
                    // pass compose into the same function.
                    if(const auto shipped=pristine.find(name);shipped!=pristine.end()) {
                        const Script source(shipped->second);
                        const auto original_function=source.exports.find(symbol);
                        const auto input_function=input.exports.find(symbol);
                        if(original_function==source.exports.end() || input_function==input.exports.end() ||
                           live_keys(source,original_function->second)!=live_keys(input,input_function->second)) {
                            result.diagnostics.push_back(name+" "+donor_source->provider+" function "+std::to_string(symbol.second)+
                                ": rewritten by an earlier composition pass");
                            continue;
                        }
                    }
                    const auto donor_code=decode(donor,donor_function->second);
                    const auto winner_code=decode(stage,function);
                    std::optional<Decoded> best;size_t best_score=0;
                    for(const auto& base:bases) {
                        const auto stock_function=base.exports.find(symbol);
                        if(stock_function==base.exports.end() || stock_function->second.params!=function.params)continue;
                        auto revision=decode(base,stock_function->second);
                        const auto score=align(donor_code,revision).size()+align(winner_code,revision).size();
                        if(!best || score>best_score){best=std::move(revision);best_score=score;}
                    }
                    if(!best)continue;
                    const auto& stock_code=*best;
                    if(donor_code.live.empty() || donor_code.all[donor_code.live.front()].code!=Code::CheckClearParams)continue;
                    const auto stock_function=[&](Symbol s) {
                        return std::any_of(bases.begin(),bases.end(),[&](const Script& base){return base.exports.contains(s);});
                    };
                    // A donor call reaching different code than the winner's same call.
                    const auto distinct=[&](const Instruction& x) {
                        if(!stock_names || !x.call)return false;
                        const auto s=x.call->symbol;
                        if(x.call->flags&0x20)return donor.exports.contains(s) && !stock_function(s) &&
                            stage.exports.contains(s) && !script_arity::same_closure(stage,donor,s);
                        const auto file=binding(donor,donor.includes,*x.call);
                        const auto bound=live.find(file);
                        // The argument pass found that this provider's own copy
                        // cannot run (its other VM half is not live): the call
                        // reaches the winner's code like the winner's own call.
                        if(winner_bound && winner_bound->contains({donor_source->provider,file}))return false;
                        return file!=name && bound!=live.end() &&
                            script_arity::own_copy(sources,parsed,bound->second,donor_source->provider,*x.call,*stock_names)!=sources.size();
                    };
                    auto insertions=plan(stock_code,winner_code,donor_code,distinct);
                    for(const auto& reason:insertions.refusals)
                        result.diagnostics.push_back(name+" "+donor_source->provider+" function "+std::to_string(symbol.second)+": "+reason);
                    // A bare initializer call (`other::init();`) that the composed
                    // script already calls or references elsewhere (the winner's own
                    // call, or an earlier pass's system registration of it) would
                    // initialize that feature twice, e.g. register its clientfields
                    // twice. Leave it to the existing wiring.
                    std::erase_if(insertions.runs,[&](const Run& run) {
                        if(run.instructions.size()!=3 || run.instructions[0]->kind!=Op::pre_call || run.instructions[2]->kind!=Op::discard)return false;
                        const auto* call=run.instructions[1]->call;
                        if(run.instructions[1]->kind!=Op::call || !call || call->params || (call->flags&0x20))return false;
                        if(distinct(*run.instructions[1]))return false;
                        if(std::none_of(stage.imports.begin(),stage.imports.end(),[&](const Import& existing){return existing.symbol==call->symbol;}))return false;
                        result.diagnostics.push_back(name+" "+donor_source->provider+" function "+std::to_string(symbol.second)+
                            ": initializer "+std::to_string(call->symbol.first)+":"+std::to_string(call->symbol.second)+" is already wired");
                        return true;
                    });
                    if(insertions.runs.empty())continue;
                    // The donor's non-stock local functions these statements
                    // reach, whose closure differs from the winner's, get
                    // private names. Missing ones are supplied below as before.
                    auto trial_renames=renames;
                    if(stock_names) {
                        std::vector<Symbol> pending;std::set<Symbol> seen;
                        for(const auto& run:insertions.runs)for(const auto* x:run.instructions)
                            if(x->call && (x->call->flags&0x20))pending.push_back(x->call->symbol);
                        while(!pending.empty()) {
                            const auto s=pending.back();pending.pop_back();
                            if(!donor.exports.contains(s) || stock_function(s) || !seen.insert(s).second)continue;
                            require(seen.size()<=4096,"Private local closure budget exhausted");
                            if(stage.exports.contains(s)) {
                                if(script_arity::same_closure(stage,donor,s))continue;
                                if(!trial_renames.contains(s))for(unsigned n=1;;++n) {
                                    require(n<=64,"Private local function name collision");
                                    const Symbol alias{s.first,script_lifecycle::identifier("bo3stack_private_"+donor_source->provider+"_"+
                                        std::to_string(s.second)+(n>1?"_"+std::to_string(n):""))};
                                    const auto used=[&](const Script& script) {
                                        return script.exports.contains(alias) ||
                                            std::any_of(script.imports.begin(),script.imports.end(),[&](const Import& i){return i.symbol==alias;});
                                    };
                                    if(used(stage) || used(donor) || std::any_of(trial_renames.begin(),trial_renames.end(),
                                        [&](const auto& item){return item.second==alias;}))continue;
                                    trial_renames.emplace(s,alias);break;
                                }
                            }
                            const auto& e=donor.exports.at(s);
                            for(const auto& dependency:donor.imports)if((dependency.flags&0x20) &&
                                std::any_of(dependency.refs.begin(),dependency.refs.end(),[&](auto ref){return ref>=e.begin && ref<e.end;}))
                                pending.push_back(dependency.symbol);
                        }
                    }
                    // Each call must bind to what it binds to in the provider's
                    // own script; add that provider's direct include when needed.
                    auto trial_scope=scope;auto trial_needed=needed;
                    for(const auto& run:insertions.runs)for(const auto* x:run.instructions)if(x->call) {
                        const auto wanted=binding(donor,donor.includes,*x->call);
                        const auto actual=binding(stage,trial_scope,*x->call);
                        if(wanted==name) {
                            // A same-named local helper must be the provider's own
                            // code; missing helpers are supplied transactionally below.
                            if(!stage.exports.contains(x->call->symbol) || trial_renames.contains(x->call->symbol))continue;
                            const auto a=decode(stage,stage.exports.at(x->call->symbol)),b=decode(donor,donor.exports.at(x->call->symbol));
                            require(a.live.size()==b.live.size() && std::equal(a.live.begin(),a.live.end(),b.live.begin(),
                                [&](size_t i,size_t j){return a.all[i].key==b.all[j].key;}),"Local helper differs from the winner's");
                            continue;
                        }
                        if(wanted.empty()) {
                            // Only local calls may resolve to engine functions.
                            require((x->call->flags&0x20)!=0,"Namespaced call has no visible provider binding");
                            require(actual.empty(),"Engine-bound call would bind to a script in the winner");continue;
                        }
                        if(actual==wanted)continue;
                        require(actual.empty(),"Namespaced call binds to a different script in the winner");
                        auto file=wanted;file.resize(file.size()-4);
                        trial_scope.push_back(file);trial_needed.push_back(file);
                        require(binding(stage,trial_scope,*x->call)==wanted,"Namespaced call dependency could not be added");
                    }
                    std::vector<Donated> donations;
                    for(const auto& run:insertions.runs)donations.push_back({&donor,&donor_code,run,donor_source->provider,&trial_renames});
                    auto trial_calls=next_calls;
                    next=rebuild(stage,function,winner_code,donations,&trial_calls,thread_call);
                    next_calls=std::move(trial_calls);renames=std::move(trial_renames);
                    scope=std::move(trial_scope);needed=std::move(trial_needed);runs+=insertions.runs.size();
                    for(const auto& run:insertions.runs)result.diagnostics.push_back("composed "+name+" "+donor_source->provider+
                        " function "+std::to_string(symbol.second)+" statements="+std::to_string(run.instructions.size()));
                } catch(const std::exception& error) {
                    result.diagnostics.push_back(name+" "+donor_source->provider+" function "+std::to_string(symbol.second)+": "+error.what());
                }
            }
            if(!runs)continue;
            // Local helpers the inserted statements call must exist in the
            // composed script. Transplant any missing ones with the general
            // dependency resolver, transactionally, or refuse this provider.
            {
                // The donor's code with its private names (same offsets).
                Bytes private_bytes(donor_source->bytes.begin(),donor_source->bytes.end());
                for(const auto& [from,to]:renames) {
                    const auto& e=donor.exports.at(from);
                    put32(private_bytes,e.record+8,to.second);put32(private_bytes,e.record+12,to.first);
                }
                for(const auto& call:donor.imports)if(call.flags&0x20)if(const auto renamed=renames.find(call.symbol);renamed!=renames.end()) {
                    put32(private_bytes,call.record,renamed->second.second);put32(private_bytes,call.record+4,renamed->second.first);
                }
                const Script private_donor(private_bytes);
                const Script composed_script(next);
                std::vector<Symbol> missing;
                // Unqualified calls the provider's script does not define are
                // engine builtins; only its own script functions are helpers.
                for(const auto& call:composed_script.imports)if((call.flags&0x20) && !composed_script.exports.contains(call.symbol) &&
                    private_donor.exports.contains(call.symbol) &&
                    std::find(missing.begin(),missing.end(),call.symbol)==missing.end())missing.push_back(call.symbol);
                if(!missing.empty()) {
                    auto trial=sources;
                    for(auto& source:trial)if(source.active && source.name==name)source.bytes=next;
                    trial[static_cast<size_t>(donor_source-sources.data())].bytes=private_bytes;
                    auto helpers=script_composition::resolve(trial,{{name,missing}},false);
                    const auto output=std::find_if(helpers.outputs.begin(),helpers.outputs.end(),[&](const auto& item){return item.name==name;});
                    if(output==helpers.outputs.end()) {
                        std::string reason="Inserted statements call a local helper that cannot be supplied:";
                        for(const auto& symbol:missing)reason+=" "+std::to_string(symbol.first)+":"+std::to_string(symbol.second);
                        for(const auto& diagnostic:helpers.diagnostics)reason+="; "+diagnostic;
                        throw std::runtime_error(reason);
                    }
                    const Script supplied(output->bytes);
                    for(const auto& symbol:missing)if(!supplied.exports.contains(symbol)) {
                        std::string reason="Local helper was not supplied: "+std::to_string(symbol.first)+":"+std::to_string(symbol.second)+
                            " functions="+std::to_string(output->functions);
                        for(const auto& diagnostic:helpers.diagnostics)reason+="; "+diagnostic;
                        throw std::runtime_error(reason);
                    }
                    for(const auto& other:helpers.outputs)require(other.name==name,"Local helper would change another script");
                    // The supplied functions are the donor's code: their calls
                    // bind as the donor's own (script_arity).
                    if(stock_names)for(const auto& [symbol,e]:supplied.exports)if(!composed_script.exports.contains(symbol))
                        for(const auto& call:supplied.imports)if(!(call.flags&0x20))
                            for(const auto ref:call.refs)if(ref>=e.begin && ref<e.end)next_calls[ref]=donor_source->provider;
                    next=output->bytes;
                }
            }
            // Added includes must not change any existing winning binding.
            for(const auto& call:original.imports) {
                const auto before=binding(original,original.includes,call);
                require(before.empty() || before==binding(original,scope,call),"Added include changes an existing binding");
            }
            std::vector<std::string> initializing,plain;
            for(const auto& file:needed)
                (provider_initializers(file+suffix,donor_source->provider)?initializing:plain).push_back(file);
            if(!plain.empty())next=script_dependencies::merge(next,plain,false);
            if(!initializing.empty()) {
                const auto front=same_bindings_in_front(Script(next),initializing,[&](const std::string& file)->const Script* {
                    const auto target=scripts.find(file+suffix);return target==scripts.end()?nullptr:&target->second;
                });
                if(!front)result.diagnostics.push_back(name+" "+donor_source->provider+": added includes follow the winner's (a call would bind differently)");
                next=script_dependencies::merge(next,initializing,front);
            }
            (void)Script(next);
            current=std::move(next);current_calls=std::move(next_calls);composed+=runs;included+=needed.size();
            donated.insert(donor_source->provider);
        } catch(const std::exception& error) {
            result.diagnostics.push_back(name+" "+donor_source->provider+": "+error.what());
        }
        if(composed) {
            result.outputs.push_back({name,std::move(current),composed,included,std::move(current_calls)});
            result.donors[name]=std::move(donated);
        }
    } catch(const std::exception& error) {result.diagnostics.push_back(name+": "+error.what());}
    return result;
}
}
