#pragma once
#include "build_identity.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// A replacement Lua file also replaces its require list. Preserve unconditional
// prerequisite imports from fresh selected providers, using the ordinary loader
// for each dependency so its public asset priority and package cache still apply.
// Do not execute discarded module bodies or guess conditional/dynamic imports;
// a list root's field-test guards are kept, never dropped or evaluated here.
namespace lua_require_dependencies {
inline std::optional<std::string> module_name(std::string_view text) {
    if(text.ends_with(".lua"))text.remove_suffix(4);
    if(text.empty() || text.size()>239)return {};
    std::string result;
    for(unsigned char c:text) {
        if(c=='.' || c=='\\')c='/';
        if(c>='A' && c<='Z')c+=32;
        if(!((c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='/'))return {};
        result+=static_cast<char>(c);
    }
    if(result.starts_with('/') || result.ends_with('/') || result.find("//")!=std::string::npos)return {};
    return result;
}
struct Reader {
    std::string_view data;size_t at{};
    std::string_view take(size_t n) {
        if(at>data.size() || n>data.size()-at)throw std::runtime_error("Truncated Lua metadata");
        auto out=data.substr(at,n);at+=n;return out;
    }
    uint8_t byte(){return static_cast<uint8_t>(take(1)[0]);}
    uint32_t word(){uint32_t value{};auto bytes=take(4);memcpy(&value,bytes.data(),4);return value;}
};
struct Instruction {
    unsigned op,a,b,c,bx;
    explicit Instruction(uint32_t value):op(value>>25),a(value&255),b((value>>17)&255),c((value>>8)&511),bx((value>>8)&0x1ffff){}
};
// A require in a list root, with the global field test that guards it (e.g.
// "CoD.isPC" for the stock `if CoD.isPC then ... end` block), or none.
struct Import {
    std::string name,guard;
    bool operator==(const Import&) const=default;
};
// The literal require prefix, and whether it is the whole main chunk (a
// require-list root such as core_frontend_patch_require or codutilityrequire:
// nothing but literal requires, optionally inside `if <global>.<field> then`
// blocks, followed by the final return). sequence holds a list root's
// requires in chunk order; it is empty for any other module.
struct Prefix {std::vector<std::string> imports;bool list{};std::vector<Import> sequence;};
inline bool identifier(const std::optional<std::string>& text) {
    if(!text || text->empty() || text->size()>64 || ((*text)[0]>='0' && (*text)[0]<='9'))return false;
    return std::all_of(text->begin(),text->end(),[](char c){return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';});
}
inline std::optional<Prefix> scan(std::string_view data) {
    try {
        Reader r{data};
        // Pinned HKS/T7 serialized format; numeric/endianness variants are not
        // interchangeable. These are format fields, not a mod fingerprint.
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        auto actual=r.take(sizeof(header));
        if(memcmp(actual.data(),header,sizeof(header)))return {};
        auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();auto size=r.word();if(size>128)return {};r.take(size);}
        if(r.word()!=0 || r.word()!=0)return {}; // Main chunk has no captures/parameters.
        r.byte();auto registers=r.word(),count=r.word();r.word();
        if(registers>256 || count>65536)return {};
        r.take((4-r.at%4)%4);
        std::vector<Instruction> instructions;
        for(uint32_t n=0;n<count;++n)instructions.emplace_back(r.word());
        auto constants=r.word();if(constants>65536)return {};
        std::vector<std::optional<std::string>> strings(constants);
        for(uint32_t n=0;n<constants;++n) {
            switch(r.byte()) {
            case 0:break;
            case 1:r.take(1);break;
            case 3:r.take(4);break;
            case 11:case 13:r.take(8);break;
            case 4:{
                auto size=r.word();if(r.word()!=0 || size==0 || size>1024*1024)return {};
                auto text=r.take(size);if(text.back()!=0)return {};
                strings[n]=std::string(text.substr(0,size-1));break;
            }
            default:return {};
            }
        }
        Prefix result;
        const auto constant=[&](unsigned n)->const std::optional<std::string>& {
            static const std::optional<std::string> none;
            return n<strings.size()?strings[n]:none;
        };
        // A literal require call: GETGLOBAL require, LOADK name, CALL 1 -> 0.
        bool invalid=false;
        const auto require_at=[&](size_t pc)->std::optional<std::string> {
            if(pc+2>=instructions.size())return {};
            const auto f=instructions[pc],arg=instructions[pc+1],call=instructions[pc+2];
            if(f.op!=6 || constant(f.bx)!="require")return {};
            if(arg.op!=25 || arg.a!=f.a+1 || !constant(arg.bx))return {};
            if((call.op!=2 && call.op!=77) || call.a!=f.a || call.b!=2 || call.c!=1)return {};
            if(f.a+1>=registers){invalid=true;return {};}
            return module_name(*constant(arg.bx));
        };
        // Only the straight-line prefix of literal require calls is eligible.
        // A branch, closure, assignment, native call, or unknown instruction
        // ends the prefix. Later strings are never treated as executable imports.
        size_t pc=0;
        for(;;pc+=3) {
            auto name=require_at(pc);
            if(invalid)return {};
            if(!name)break;
            if(result.imports.size()==512)return {};
            result.sequence.push_back({*name,{}});
            if(std::find(result.imports.begin(),result.imports.end(),*name)==result.imports.end())result.imports.push_back(std::move(*name));
        }
        // The rest of a list root: more literal requires and unnested
        // `if <global>.<field>... then <requires> end` blocks. The compiler emits
        // GETGLOBAL, cached GETFIELDs (two zero cache words each), TEST c=0 and a
        // forward JMP over the block. Anything else means a module body.
        std::string guard;size_t block_end{};
        const auto guard_at=[&](size_t at)->size_t {
            const auto& code=instructions;
            if(at>=code.size() || code[at].op!=6 || code[at].a>=registers || !identifier(constant(code[at].bx)))return 0;
            const auto reg=code[at].a;std::string text=*constant(code[at].bx);
            size_t p=at+1;
            for(unsigned depth=0;p+2<code.size() && (code[p].op==0 || code[p].op==81);++depth,p+=3) {
                if(depth==8 || code[p].a!=reg || code[p].b!=reg || !identifier(constant(code[p].c)))return 0;
                for(size_t w=p+1;w<p+3;++w)if(code[w].op!=84 || code[w].a || code[w].b || code[w].c)return 0;
                text+="."+*constant(code[p].c);
            }
            if(p+1>=code.size() || code[p].op!=79 || code[p].a!=reg || code[p].b || code[p].c)return 0;
            const auto jump=code[p+1];
            if(jump.op!=28 || jump.a || jump.bx<=65535)return 0;
            const size_t length=jump.bx-65535,begin=p+2;
            // The block holds whole require calls and ends at or before the return.
            if(length%3 || begin+length>=code.size())return 0;
            guard=std::move(text);block_end=begin+length;
            return begin;
        };
        while(pc<instructions.size()) {
            if(!guard.empty() && pc==block_end)guard.clear();
            if(auto name=require_at(pc)) {
                if(result.sequence.size()==1024)return {};
                result.sequence.push_back({std::move(*name),guard});
                pc+=3;continue;
            }
            if(invalid)return {};
            if(guard.empty())if(const auto begin=guard_at(pc)){pc=begin;continue;}
            break;
        }
        result.list=!result.sequence.empty() && guard.empty() && pc+1==instructions.size() &&
            instructions[pc].op==9 && instructions[pc].b==1 && instructions[pc].c==0;
        if(!result.list)result.sequence.clear();
        return result;
    } catch(const std::exception&) {return {};}
}
inline std::optional<std::vector<std::string>> prefix(std::string_view data) {
    auto result=scan(data);
    if(!result)return {};
    return std::move(result->imports);
}
struct Source {std::string provider,digest;std::vector<std::string> imports;bool list{};std::vector<Import> sequence;};
// lists: every selected version, the winner included, is a require-list root.
// Its imports stay empty: after holds the displaced versions' other requires,
// guards kept, to load once the winning list has run.
struct Plan {std::string digest;std::vector<std::string> imports;bool lists{};std::vector<Import> after;};
class Storage {
    std::mutex mutex_;
    std::map<std::pair<std::string,std::string>,Source> sources_;
    std::map<std::string,std::string> active_;
    bool failed_{};
public:
    void clear(){std::lock_guard lock(mutex_);sources_.clear();active_.clear();failed_=false;}
    void capture(std::string_view provider,std::string_view name,std::string_view bytes,bool active=false) {
        if((!active && provider.empty()) || !name.ends_with(".lua") || bytes.empty() || bytes.size()>4*1024*1024)return;
        auto path=module_name(name);
        if(!path || (!path->starts_with("ui/") && !path->starts_with("ui_mp/")))return;
        auto imports=scan(bytes);
        const auto digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()));
        std::lock_guard lock(mutex_);
        if(active){active_[*path]=digest;return;}
        const auto key=std::pair(std::string(provider),*path);
        // A new unsupported version invalidates an older parsed source too.
        sources_.erase(key);
        if(!imports)return;
        if(sources_.size()>=16384){sources_.clear();failed_=true;return;}
        sources_[key]={std::string(provider),digest,std::move(imports->imports),imports->list,std::move(imports->sequence)};
    }
    std::optional<Plan> plan(std::string_view name,const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);
        if(failed_)return {};
        const auto current=active_.find(std::string(name));if(current==active_.end())return {};
        std::vector<const Source*> selected;const Source* winner{};
        for(const auto& provider:order) {
            const auto it=sources_.find({provider,std::string(name)});
            if(it==sources_.end())continue;
            selected.push_back(&it->second);
            if(it->second.digest==current->second)winner=&it->second;
        }
        if(!winner || selected.size()<2)return {};
        std::set<std::string> seen(winner->imports.begin(),winner->imports.end());
        seen.insert(std::string(name));
        Plan result;std::string identity=current->second;
        result.lists=std::all_of(selected.begin(),selected.end(),[](const Source* source){return source->list;});
        // A list root has no body to protect, and a mod appends its own
        // requires after the stock ones (ZShare's settings hook needs the
        // lobby menus loaded). So a displaced list's requires load after the
        // winning list, in that version's order with its guards; those the
        // winner already makes, unconditionally or under the same guard, are
        // skipped. Otherwise initialize displaced dependencies first: the
        // winning module runs last and keeps its definitions and order.
        const auto covered=[&](const Import& item) {
            return std::any_of(winner->sequence.begin(),winner->sequence.end(),[&](const Import& own) {
                return own.name==item.name && (own.guard.empty() || own.guard==item.guard);
            });
        };
        for(auto it=selected.rbegin();it!=selected.rend();++it) {
            const auto& source=**it;identity+=source.provider+":"+source.digest;
            if(source.digest==current->second)continue;
            if(result.lists) {
                for(const auto& item:source.sequence)
                    if(item.name!=name && !covered(item) && std::find(result.after.begin(),result.after.end(),item)==result.after.end())
                        result.after.push_back(item);
            } else for(const auto& imported:source.imports)if(seen.insert(imported).second)result.imports.push_back(imported);
        }
        if(result.imports.empty() && result.after.empty())return {};
        // Adding a prerequisite must not turn a valid public require graph
        // into a loader cycle. Unknown/dynamic paths remain the engine's job.
        std::vector<std::string> pending=result.imports;
        for(const auto& item:result.after)pending.push_back(item.name);
        std::set<std::string> visited;
        while(!pending.empty()) {
            auto dependency=std::move(pending.back());pending.pop_back();
            if(dependency==name)return {};
            if(!visited.insert(dependency).second)continue;
            if(visited.size()>4096 || pending.size()>65536)return {};
            for(const auto& provider:order) {
                const auto it=sources_.find({provider,dependency});
                if(it==sources_.end())continue;
                pending.insert(pending.end(),it->second.imports.begin(),it->second.imports.end());
                for(const auto& item:it->second.sequence)pending.push_back(item.name);
            }
        }
        result.digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
        return result;
    }
};
}
