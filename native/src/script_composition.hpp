#pragma once
#include "script_dependencies.hpp"
#include "script_opcode_layout.hpp"
#include <map>
#include <set>
#include <functional>
#include <tuple>

// Additive T7 script composition. Source identity and native DB lifetime are
// owned by the caller. This module has no provider IDs or script fingerprints.
namespace script_composition {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
using script_dependencies::read16;
using script_dependencies::read32;
using Symbol = std::pair<uint32_t,uint32_t>; // namespace, function
inline size_t aligned(size_t n,size_t a) { return (n+a-1)&~(a-1); }
inline void require(bool ok,const char* reason) { if(!ok)throw std::runtime_error(reason); }
inline void bounds(View b,size_t at,size_t size) { require(at<=b.size() && size<=b.size()-at,"Truncated script data"); }
inline void put16(Bytes& b,size_t at,uint16_t n) { bounds(b,at,2);memcpy(b.data()+at,&n,2); }
inline void put32(Bytes& b,size_t at,uint32_t n) { bounds(b,at,4);memcpy(b.data()+at,&n,4); }
inline uint32_t offset(size_t n) { require(n<UINT32_MAX,"Script size overflow");return static_cast<uint32_t>(n); }
inline void append32(Bytes& b,uint32_t n) { const auto at=b.size();b.resize(at+4);put32(b,at,n); }
inline std::string string_at(View b,size_t at) {
    bounds(b,at,1);const auto end=std::find(b.begin()+at,b.end(),0);
    require(end!=b.end(),"Unterminated script string");return {b.begin()+at,end};
}
struct Export { Symbol symbol;size_t record,begin,end;uint8_t params,flags; };
struct Import { Symbol symbol;size_t record;uint8_t params,flags;std::vector<uint32_t> refs; };
// Native 0x12cc770 on both Steam profiles selects the first compatible export:
// self, then direct includes in declaration order. References ignore arity;
// variadic exports accept calls beyond their fixed parameter count.
inline bool accepts(const Export& function,const Import& call) {
    return (call.flags&15)==1 || (function.flags&0x20) || function.params>=call.params;
}
struct String { size_t record;std::string text;std::vector<uint32_t> refs; };
struct DeveloperString { size_t record;std::vector<uint32_t> refs; };
struct Script {
    View bytes;
    std::vector<std::string> includes;
    std::map<Symbol,Export> exports;
    std::vector<Import> imports;
    std::vector<String> strings;
    std::vector<DeveloperString> developer_strings;
    size_t imports_end{},strings_end{},developer_strings_end{},code_begin{},code_end{};
    explicit Script(View b):bytes(b),includes(script_dependencies::includes(b)) {
        code_begin=read32(b,20);const auto size=read32(b,48);
        bounds(b,code_begin,size);code_end=code_begin+size;
        const auto table=read32(b,32);bounds(b,table,size_t(read16(b,58))*20);
        std::set<size_t> starts;
        for(size_t i=0;i<read16(b,58);++i) {
            const auto at=table+i*20,begin=size_t(read32(b,at+4));
            require(begin>=code_begin && begin<code_end && !(begin&1),"Invalid export address");
            Export e{{read32(b,at+12),read32(b,at+8)},at,begin,0,b[at+16],b[at+17]};
            require(exports.emplace(e.symbol,e).second && starts.insert(begin).second,"Ambiguous script exports");
        }
        for(auto& [_,e]:exports) { const auto next=starts.upper_bound(e.begin);e.end=next==starts.end()?code_end:*next; }
        auto at=size_t(read32(b,36));std::set<uint32_t> import_refs,string_refs;
        for(size_t i=0;i<read16(b,60);++i) {
            bounds(b,at,12);Import x{{read32(b,at+4),read32(b,at)},at,b[at+10],b[at+11],{}};
            const auto count=read16(b,at+8);bounds(b,at+12,size_t(count)*4);
            for(size_t j=0;j<count;++j) {
                const auto ref=read32(b,at+12+j*4);
                require(ref>=code_begin && ref<code_end && !(ref&1) && import_refs.insert(ref).second,"Invalid import reference");
                x.refs.push_back(ref);
            }
            imports.push_back(std::move(x));at+=12+size_t(count)*4;
        }
        imports_end=at;at=read32(b,24);
        for(size_t i=0;i<read16(b,56);++i) {
            bounds(b,at,8);const auto count=b[at+4];
            require(b[at+5]==0,"Unsupported string fixup type");bounds(b,at+8,size_t(count)*4);
            String x{at,string_at(b,read32(b,at)),{}};
            for(size_t j=0;j<count;++j) {
                const auto ref=read32(b,at+8+j*4);
                require(ref>=code_begin && ref<=code_end && code_end-ref>=4 && !(ref&3) && string_refs.insert(ref).second,"Invalid string reference");
                x.refs.push_back(ref);
            }
            strings.push_back(std::move(x));at+=8+size_t(count)*4;
        }
        strings_end=at;
        at=read32(b,28);
        for(size_t i=0;i<read16(b,66);++i) {
            bounds(b,at,8);const auto count=b[at+4];
            require(b[at+5]==2,"Unsupported developer fixup type");bounds(b,at+8,size_t(count)*4);
            DeveloperString x{at,{}};
            for(size_t j=0;j<count;++j) {
                const auto ref=read32(b,at+8+j*4);
                require(ref>=code_begin && ref<=code_end && code_end-ref>=4 && !(ref&3) && string_refs.insert(ref).second,"Invalid developer string reference");
                x.refs.push_back(ref);
            }
            developer_strings.push_back(std::move(x));at+=8+size_t(count)*4;
        }
        developer_strings_end=at;
    }
    void unlinked() const { for(const auto& [_,e]:exports)require(!(e.flags&1),"Script already linked"); }
};
// Includes added for a displaced provider initialize first when they precede
// the script's own (script_dependencies::merge `front`), so the winning
// provider's initializers run last and keep their settings. That placement is
// allowed only if every call in `self` binds exactly as with the additions
// appended. `find` takes an include name without its extension.
inline bool same_bindings_in_front(const Script& self,const std::vector<std::string>& additions,
    const std::function<const Script*(const std::string&)>& find) {
    std::vector<std::string> appended=self.includes,front;
    for(const auto& name:additions)if(std::find(appended.begin(),appended.end(),name)==appended.end()) {
        appended.push_back(name);front.push_back(name);
    }
    front.insert(front.end(),self.includes.begin(),self.includes.end());
    const auto binding=[&](const std::vector<std::string>& scope,const Import& call)->std::string {
        if(const auto e=self.exports.find(call.symbol);e!=self.exports.end() && accepts(e->second,call))return {};
        if(call.flags&0x20)return {};
        for(const auto& name:scope)if(const auto script=find(name)) {
            const auto e=script->exports.find(call.symbol);
            if(e!=script->exports.end() && !(e->second.flags&4) && accepts(e->second,call))return name;
        }
        return {};
    };
    for(const auto& call:self.imports)if(binding(appended,call)!=binding(front,call))return false;
    return true;
}
struct Body { std::set<uint32_t> calls,strings,instructions,targets; };
// Follow all reachable control-flow edges. Early returns and padding are common;
// a linear decoder that stops at the first End would miss live import fixups.
inline Body inspect_body(const Script& script,const Export& e,bool capture_instructions=false) {
    const auto b=script.bytes;script.unlinked();
    require(!(e.flags&2),"Donor initializer cannot be transplanted");
    require(!b[69] && !read16(b,62) && !read16(b,64),"Unsupported donor auxiliary fixups");
    Body body;std::map<size_t,size_t> spans,tables;std::vector<size_t> pending{e.begin};
    const auto switch_table=[&](size_t table) {
        require(table>=e.begin && table+4<=e.end && !(table&3),"Invalid switch table");
        const auto count=read32(b,table);
        require(count<=(e.end-table-4)/8,"Truncated switch cases");
        const auto end=table+4+size_t(count)*8;
        if(const auto same=tables.find(table);same!=tables.end())require(same->second==end,"Changed switch table");
        else {
            const auto next=tables.lower_bound(table);
            require(next==tables.end() || end<=next->first,"Overlapping switch tables");
            require(next==tables.begin() || std::prev(next)->second<=table,"Overlapping switch tables");
            tables.emplace(table,end);
        }
        for(size_t i=0;i<count;++i) {
            const auto key=table+4+i*8;
            const auto target=int64_t(key+8)+static_cast<int32_t>(read32(b,key+4));
            require(target>=int64_t(e.begin) && target<int64_t(e.end),"Switch case escapes donor function");
            pending.push_back(aligned(size_t(target),2));body.targets.insert(offset(aligned(size_t(target),2)));
            for(const auto& value:script.strings)if(std::find(value.refs.begin(),value.refs.end(),key)!=value.refs.end())
                body.strings.insert(offset(key));
            for(const auto& value:script.developer_strings)if(std::find(value.refs.begin(),value.refs.end(),key)!=value.refs.end())
                body.strings.insert(offset(key));
        }
        return end;
    };
    while(!pending.empty()) {
        const auto at=pending.back();pending.pop_back();
        if(at<e.begin || at>=e.end || (at&1))throw std::runtime_error("Branch escapes donor function: target="+std::to_string(at)+" begin="+std::to_string(e.begin)+" end="+std::to_string(e.end));
        if(spans.contains(at))continue;
        for(const auto& [begin,end]:tables)require(at<begin || at>=end,"Branch enters switch data");
        auto p=at+2;require(p<=e.end,"Truncated opcode");const auto op=opcode(read16(b,at));
        require(op!=Op::invalid,"Unsupported donor opcode");
        size_t branch=0,instruction_end=0;bool has_branch=false;
        switch(op) {
        case Op::byte:p+=1;break;
        case Op::word:p=aligned(p,2)+2;break;
        case Op::dword:p=aligned(p,4)+4;break;
        case Op::string:body.strings.insert(offset(aligned(p,4)));p=aligned(p,4)+4;break;
        case Op::vector:p=aligned(p,4)+12;break;
        case Op::locals: {
            require(p<e.end,"Truncated locals");const auto count=b[p++];
            for(unsigned i=0;i<count;++i)p=aligned(p,4)+5;
            ++p;break;
        }
        case Op::call:p=aligned(p+1,8)+8;body.calls.insert(offset(at));break;
        case Op::function_ref:p=aligned(p,8)+8;body.calls.insert(offset(at));break;
        case Op::switch_table: {
            p=aligned(p,4);require(p+4<=e.end,"Truncated switch operand");
            const auto table=int64_t(p+4)+static_cast<int32_t>(read32(b,p));p+=4;
            require(table>=0,"Invalid switch displacement");
            pending.push_back(switch_table(size_t(table)));break;
        }
        case Op::switch_end:
            p=aligned(p,4);instruction_end=p;p=switch_table(p);break;
        case Op::jump:case Op::condition: {
            p=aligned(p,2);require(p+2<=e.end,"Truncated branch");
            const auto delta=static_cast<int16_t>(read16(b,p));p+=2;
            const auto target=static_cast<int64_t>(p)+delta;
            // The VM aligns its instruction cursor before reading the next
            // opcode; compilers may target the preceding padding byte.
            require(target>=0,"Invalid branch target");branch=aligned(static_cast<size_t>(target),2);has_branch=true;break;
        }
        default:break;
        }
        p=aligned(p,2);require(p<=e.end,"Operand escapes donor function");
        const auto end=instruction_end?instruction_end:p;
        const auto after=spans.lower_bound(at);
        require(after==spans.end() || end<=after->first,"Overlapping donor instructions");
        require(after==spans.begin() || std::prev(after)->second<=at,"Branch into operand");
        spans.emplace(at,end);
        if(has_branch) { pending.push_back(branch);body.targets.insert(offset(branch)); }
        if(op!=Op::finish && op!=Op::jump && op!=Op::switch_table)pending.push_back(p);
    }
    for(const auto& [begin,end]:tables)for(const auto& [instruction,next]:spans)
        require(next<=begin || instruction>=end,"Switch table overlaps bytecode");
    std::set<uint32_t> calls,strings;
    for(const auto& x:script.imports)for(const auto ref:x.refs)if(body.calls.contains(ref)) {
        require((x.flags&15)>=1 && (x.flags&15)<=5 && !(x.flags&0xc0),"Unsupported import flags");
        const auto kind=opcode(read16(b,ref));
        require(((x.flags&15)==1)==(kind==Op::function_ref),"Import opcode disagrees with metadata");
        // Unlinked compilers leave the argument byte zero; the linker fills it
        // from this import record together with the function address.
        calls.insert(ref);
    }
    for(const auto& x:script.strings)for(const auto ref:x.refs)if(body.strings.contains(ref))strings.insert(ref);
    for(const auto& x:script.developer_strings)for(const auto ref:x.refs)if(body.strings.contains(ref))strings.insert(ref);
    require(calls==body.calls && strings==body.strings,"Missing donor relocation metadata");
    // A reachable relocation must not overlap another operand or instruction.
    for(const auto& x:script.imports)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end && !body.calls.contains(ref))
        for(const auto& [begin,end]:spans)require(ref<begin || ref>=end,"Unexpected import inside live instruction");
    for(const auto& x:script.strings)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end && !body.strings.contains(ref))
        for(const auto& [begin,end]:spans)require(ref+4<=begin || ref>=end,"Unexpected string inside live instruction");
    for(const auto& x:script.developer_strings)for(const auto ref:x.refs)if(ref>=e.begin && ref<e.end && !body.strings.contains(ref))
        for(const auto& [begin,end]:spans)require(ref+4<=begin || ref>=end,"Unexpected developer string inside live instruction");
    if(capture_instructions)for(const auto& [begin,end]:spans)body.instructions.insert(offset(begin));
    return body;
}
struct Addition { const Script* donor;Export function;Body body; };
inline Bytes append(const Script& winner,const std::vector<Addition>& additions) {
    winner.unlinked();Bytes out(winner.bytes.begin(),winner.bytes.end());
    require(additions.size()+winner.exports.size()<=UINT16_MAX,"Export count overflow");
    struct Relocation { const Addition* addition;uint32_t begin;int64_t delta; };
    std::vector<Relocation> relocations;std::set<Symbol> symbols;
    for(const auto& a:additions) {
        require(!winner.exports.contains(a.function.symbol) && symbols.insert(a.function.symbol).second,"Would replace winning export");
        // Preserve every operand's alignment, including 8-byte import slots.
        const auto begin=aligned(out.size(),16)+(a.function.begin&15);out.resize(begin);
        out.insert(out.end(),a.donor->bytes.begin()+a.function.begin,a.donor->bytes.begin()+a.function.end);
        relocations.push_back({&a,offset(begin),int64_t(begin)-int64_t(a.function.begin)});
    }
    const auto end=offset(out.size());
    out.resize(aligned(out.size(),4));const auto exports=offset(out.size());
    const auto old_exports=read32(winner.bytes,32);
    out.insert(out.end(),winner.bytes.begin()+old_exports,winner.bytes.begin()+old_exports+winner.exports.size()*20);
    for(const auto& r:relocations) {
        const auto at=out.size(),record=r.addition->function.record;
        out.insert(out.end(),r.addition->donor->bytes.begin()+record,r.addition->donor->bytes.begin()+record+20);
        put32(out,at+4,r.begin);
    }
    const auto imports=offset(out.size());size_t ni=winner.imports.size();
    out.insert(out.end(),winner.bytes.begin()+read32(winner.bytes,36),winner.bytes.begin()+winner.imports_end);
    for(const auto& r:relocations)for(const auto& x:r.addition->donor->imports) {
        std::vector<uint32_t> refs;for(const auto ref:x.refs)if(r.addition->body.calls.contains(ref))refs.push_back(offset(size_t(int64_t(ref)+r.delta)));
        if(refs.empty())continue;
        require(++ni<=UINT16_MAX && refs.size()<=UINT16_MAX,"Import count overflow");const auto at=out.size();
        out.insert(out.end(),r.addition->donor->bytes.begin()+x.record,r.addition->donor->bytes.begin()+x.record+12);
        put16(out,at+8,static_cast<uint16_t>(refs.size()));for(const auto ref:refs)append32(out,ref);
    }
    struct NewString { uint32_t text;std::vector<uint32_t> refs; };std::vector<NewString> new_strings;
    for(const auto& r:relocations)for(const auto& x:r.addition->donor->strings) {
        NewString s{offset(out.size()),{}};
        for(const auto ref:x.refs)if(r.addition->body.strings.contains(ref))s.refs.push_back(offset(size_t(int64_t(ref)+r.delta)));
        if(s.refs.empty())continue;
        out.insert(out.end(),x.text.begin(),x.text.end());out.push_back(0);
        for(const auto ref:s.refs)put32(out,ref,s.text);
        new_strings.push_back(std::move(s));
    }
    require(winner.strings.size()+new_strings.size()<=UINT16_MAX,"String count overflow");
    out.resize(aligned(out.size(),4));const auto strings=offset(out.size());
    out.insert(out.end(),winner.bytes.begin()+read32(winner.bytes,24),winner.bytes.begin()+winner.strings_end);
    for(const auto& s:new_strings) { append32(out,s.text);append32(out,offset(s.refs.size()));for(const auto ref:s.refs)append32(out,ref); }
    // Retail BO3's developer-string pass (0x12ca200 on both Steam profiles)
    // writes its shared placeholder to each listed operand. Preserve the opaque
    // record, including its non-pointer first word, and relocate only the refs.
    const auto developer_strings=offset(out.size());size_t nd=winner.developer_strings.size();
    out.insert(out.end(),winner.bytes.begin()+read32(winner.bytes,28),winner.bytes.begin()+winner.developer_strings_end);
    for(const auto& r:relocations)for(const auto& x:r.addition->donor->developer_strings) {
        std::vector<uint32_t> refs;
        for(const auto ref:x.refs)if(r.addition->body.strings.contains(ref))refs.push_back(offset(size_t(int64_t(ref)+r.delta)));
        if(refs.empty())continue;
        require(++nd<=UINT16_MAX && refs.size()<=UINT8_MAX,"Developer string fixup count overflow");
        const auto at=out.size();out.insert(out.end(),r.addition->donor->bytes.begin()+x.record,r.addition->donor->bytes.begin()+x.record+8);
        out[at+4]=static_cast<unsigned char>(refs.size());for(const auto ref:refs)append32(out,ref);
    }
    put32(out,32,exports);put16(out,58,static_cast<uint16_t>(winner.exports.size()+additions.size()));
    put32(out,36,imports);put16(out,60,static_cast<uint16_t>(ni));
    put32(out,24,strings);put16(out,56,static_cast<uint16_t>(winner.strings.size()+new_strings.size()));
    put32(out,28,developer_strings);put16(out,66,static_cast<uint16_t>(nd));
    put32(out,48,end-offset(winner.code_begin));
    (void)Script(out);return out;
}

// Linked engine assets still expose stable include/export/import metadata.
// They may satisfy bindings, but must never supply or receive copied bytecode.
// Call provenance: import references (code offsets) that a composition pass
// copied from another provider's statements, mapped to that provider. Passes
// that only append keep these offsets valid; untagged references belong to
// the script's own provider.
using CallProviders=std::map<uint32_t,std::string>;
struct Source { std::string name,provider;size_t rank;View bytes;bool active;bool metadata_only=false;CallProviders call_providers{}; };
struct Output { std::string name;Bytes bytes;size_t functions;size_t includes;CallProviders call_providers{}; };
// `donors`: per output name, the providers whose statements were composed in.
struct Result { std::vector<Output> outputs;std::vector<std::string> diagnostics;std::map<std::string,std::set<std::string>> donors{}; };
// Each root is planned transactionally. A failed recursive dependency leaves no
// partial additions. Existing exports always win, including private helpers.
inline Result resolve(const std::vector<Source>& sources,
    const std::map<std::string,std::vector<Symbol>>& roots = {},bool scan_imports=true) {
    Result result;std::map<size_t,Script> parsed;std::map<std::string,size_t> active;std::set<std::string> ambiguous;
    std::map<std::string,std::vector<size_t>> donors;
    for(size_t i=0;i<sources.size();++i)try {
        parsed.emplace(i,Script(sources[i].bytes));
        if(sources[i].active) {
            if(!active.emplace(sources[i].name,i).second) {ambiguous.insert(sources[i].name);throw std::runtime_error("Multiple active script owners");}
        }
        else if(!sources[i].metadata_only && !sources[i].provider.empty())donors[sources[i].name].push_back(i);
    } catch(const std::exception& e) { parsed.erase(i);result.diagnostics.push_back(sources[i].name+": "+e.what()); }
    for(const auto& name:ambiguous)active.erase(name);
    using Key=std::pair<size_t,Symbol>;
    struct Plan {
        std::map<Key,Addition> functions;
        std::map<size_t,std::vector<size_t>> includes,scope;
    } planned;
    auto visible=[&](size_t caller,const Plan& plan) {
        std::vector<size_t> seen{caller};
        const auto add=[&](size_t i){if(std::find(seen.begin(),seen.end(),i)==seen.end())seen.push_back(i);};
        const auto suffix=sources[caller].name.ends_with(".csc")?".csc":".gsc";
        // Includes load their own dependencies, but do not re-export them to
        // this script's linker scope. A caller needs its direct declaration.
        for(auto name:parsed.at(caller).includes) {
            if(!name.ends_with(".gsc") && !name.ends_with(".csc"))name+=suffix;
            if(const auto found=active.find(name);found!=active.end())add(found->second);
        }
        if(const auto extra=plan.includes.find(caller);extra!=plan.includes.end())
            for(const auto i:extra->second)add(i);
        return seen;
    };
    for(const auto& [_,i]:active)planned.scope[i]=visible(i,planned);
    auto candidates=[&](size_t caller,const Import& call,bool local,const Plan& plan) {
        std::vector<std::pair<size_t,size_t>> found;
        for(const auto target:plan.scope.at(caller)) {
            if(sources[target].metadata_only)continue;
            if(local && target!=caller)continue;
            if(parsed.at(target).exports.contains(call.symbol) || plan.functions.contains({target,call.symbol}))continue;
            const auto group=donors.find(sources[target].name);if(group==donors.end())continue;
            for(const auto donor:group->second) {
                const auto e=parsed.at(donor).exports.find(call.symbol);
                if(e!=parsed.at(donor).exports.end() && !(e->second.flags&(target==caller?2:6)) && accepts(e->second,call))found.emplace_back(target,donor);
            }
        }
        std::sort(found.begin(),found.end(),[&](const auto& a,const auto& b){return std::tie(sources[a.second].rank,a)<std::tie(sources[b.second].rank,b);});
        return found;
    };
    auto binding=[&](size_t caller,const Import& call,bool local,const Plan& plan) {
        for(const auto target:plan.scope.at(caller)) {
            if(local && target!=caller)continue;
            const auto& exports=parsed.at(target).exports;const auto e=exports.find(call.symbol);
            const Export* value=e==exports.end()?nullptr:&e->second;
            if(!value)if(const auto p=plan.functions.find({target,call.symbol});p!=plan.functions.end())value=&p->second.function;
            if(value && (target==caller || !(value->flags&4)) && accepts(*value,call))return target;
        }
        return sources.size();
    };
    auto existing=[&](size_t caller,const Import& call,bool local,const Plan& plan) {
        return binding(caller,call,local,plan)!=sources.size();
    };
    auto include_dependency=[&](size_t target,size_t donor,const Import& call,Plan& plan) {
        // Discover the required file through the donor's declared include graph.
        // Do not search arbitrary namespaces or import all donor initializers.
        size_t owner=sources.size();
        // Prefer the actual native binding. Only if it is absent may an
        // immutable provider supply a missing export in a declared dependency.
        for(int pass=0;pass<2 && owner==sources.size();++pass)for(const auto i:visible(donor,plan)) {
            if(i==donor || sources[i].name==sources[target].name)continue;
            const auto e=parsed.at(i).exports.find(call.symbol);
            bool has=!pass && e!=parsed.at(i).exports.end() && !(e->second.flags&4) && accepts(e->second,call);
            if(pass && e==parsed.at(i).exports.end() && !sources[i].metadata_only)if(const auto group=donors.find(sources[i].name);group!=donors.end())for(const auto candidate:group->second) {
                const auto value=parsed.at(candidate).exports.find(call.symbol);
                if(value!=parsed.at(candidate).exports.end() && !(value->second.flags&6) && accepts(value->second,call))has=true;
            }
            if(has){owner=i;break;}
        }
        if(owner==sources.size())throw std::runtime_error("Transplanted function has unresolved include dependency: "+
            sources[target].name+" from "+sources[donor].name+" provider "+sources[donor].provider+
            " symbol "+std::to_string(call.symbol.first)+":"+std::to_string(call.symbol.second));
        auto& additions=plan.includes[target];
        if(std::find(additions.begin(),additions.end(),owner)==additions.end())additions.push_back(owner);
        for(const auto& [_,i]:active)plan.scope[i]=visible(i,plan);
    };
    auto preserve_bindings=[&](const Plan& before,const Plan& after) {
        // Both added includes and added exports can shadow a surviving call.
        // Compare the native winner, not the unordered set of visible names.
        std::set<Symbol> added_symbols;
        for(const auto& [key,_]:after.functions)if(!before.functions.contains(key))added_symbols.insert(key.second);
        for(const auto& [_,i]:active) {
            const bool changed_scope=before.scope.at(i)!=after.scope.at(i);
            auto validate=[&](const Import& import) {
                if(!changed_scope && !added_symbols.contains(import.symbol))return;
                const auto owner=binding(i,import,false,before);
                require(owner==sources.size() || owner==binding(i,import,false,after),"Composition changes an existing function binding");
            };
            for(const auto& import:parsed.at(i).imports)validate(import);
            for(const auto& [key,a]:before.functions)if(key.first==i)for(const auto& import:a.donor->imports)
                if(std::any_of(import.refs.begin(),import.refs.end(),[&](auto ref){return a.body.calls.contains(ref);}))validate(import);
        }
    };
    std::function<bool(size_t,const Import&,bool,Plan&,size_t)> satisfy;
    satisfy=[&](size_t caller,const Import& call,bool root,Plan& plan,size_t depth) {
        require(depth<128 && plan.functions.size()<4096,"Script dependency closure exceeds composition budget");
        const bool local=(call.flags&0x20)!=0;
        if(existing(caller,call,local,plan))return true;
        const auto choices=candidates(caller,call,local,plan);
        if(choices.empty()) { require(root || local,"Transplanted function has unresolved external dependency");return false; }
        const auto [target,donor]=choices.front();const auto& script=parsed.at(donor);
        // A same-rank source variant is not enough evidence of native patch
        // precedence. Refuse instead of choosing a core/patch copy arbitrarily.
        if(choices.size()>1)require(sources[choices[1].second].rank!=sources[donor].rank,"Ambiguous donor ownership");
        const auto e=script.exports.at(call.symbol);
        require(accepts(e,call),"Donor export has incompatible argument count");
        parsed.at(target).unlinked();const auto body=inspect_body(script,e);
        plan.functions.emplace(Key{target,call.symbol},Addition{&script,e,body});
        // Local calls resolve in the composed winning file. External calls must
        // resolve through the winning graph or a required declared donor include.
        for(const auto& dependency:script.imports) {
            if(std::none_of(dependency.refs.begin(),dependency.refs.end(),[&](auto ref){return body.calls.contains(ref);}))continue;
            if(!(dependency.flags&0x20) && !existing(target,dependency,false,plan) && candidates(target,dependency,false,plan).empty())
                include_dependency(target,donor,dependency,plan);
            (void)satisfy(target,dependency,false,plan,depth+1);
        }
        return true;
    };
    for(const auto& [name,symbols]:roots)if(const auto found=active.find(name);found!=active.end())for(const auto& symbol:symbols) {
        try {
            auto transaction=planned;
            if(satisfy(found->second,Import{symbol,0,0,0x22,{}},true,transaction,0)) {
                preserve_bindings(planned,transaction);planned=std::move(transaction);
            }
        } catch(const std::exception& e) {result.diagnostics.push_back(name+" lifecycle: "+e.what());}
    }
    if(scan_imports)for(const auto& [name,caller]:active)if(!sources[caller].metadata_only)for(const auto& call:parsed.at(caller).imports) {
        if(call.refs.empty())continue;
        try {
            const bool local=(call.flags&0x20)!=0;
            if(candidates(caller,call,local,planned).empty() || existing(caller,call,local,planned))continue;
            auto transaction=planned;if(satisfy(caller,call,true,transaction,0)) {
                preserve_bindings(planned,transaction);planned=std::move(transaction);
            }
        } catch(const std::exception& e) {
            result.diagnostics.push_back(name+" symbol "+std::to_string(call.symbol.first)+":"+std::to_string(call.symbol.second)+": "+e.what());
        }
    }
    // Build all output buffers before returning any mutations to the caller.
    try {
        for(const auto& [name,i]:active) {
            std::vector<Addition> additions;for(const auto& [key,value]:planned.functions)if(key.first==i)additions.push_back(value);
            std::vector<std::string> includes;
            if(const auto found=planned.includes.find(i);found!=planned.includes.end())for(const auto target:found->second) {
                auto dependency=sources[target].name;dependency.resize(dependency.size()-4);includes.push_back(std::move(dependency));
            }
            if(!additions.empty() || !includes.empty()) {
                require(!sources[i].metadata_only,"Cannot rewrite metadata-only engine script");
                parsed.at(i).unlinked();
                auto bytes=additions.empty()?Bytes(parsed.at(i).bytes.begin(),parsed.at(i).bytes.end()):append(parsed.at(i),additions);
                bytes=script_dependencies::merge(bytes,includes);
                result.outputs.push_back({name,std::move(bytes),additions.size(),includes.size()});
            }
        }
    } catch(const std::exception& e) { result.outputs.clear();result.diagnostics.push_back(std::string("Composition transaction refused: ")+e.what()); }
    return result;
}
}
