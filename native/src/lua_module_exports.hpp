#pragma once
#include "lua_require_dependencies.hpp"
#include <array>
#include <memory>

namespace lua_module_exports {
using lua_require_dependencies::Reader;
using lua_require_dependencies::Instruction;
using Key=std::pair<std::string,std::string>;
struct Definition {std::set<Key> exports;std::vector<std::string> imports;};
inline std::string marker(std::string_view digest,std::string_view path) {
    const auto identity=std::string(digest)+":"+std::string(path);
    // Native table lookup reads at most 95 key characters. Hash both fields
    // so aliases remain distinct without creating an unreadable once marker.
    return "BO3StackLuaExports_"+build_identity::sha256(std::span<const unsigned char>(
        reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
}

struct Function {
    uint32_t upvalues{},parameters{},registers{};
    std::vector<Instruction> code;
    std::vector<std::optional<std::string>> strings;
    std::vector<Function> children;
};
inline Function read_function(Reader& r,size_t& remaining,unsigned depth=0) {
    if(!remaining-- || depth>64)throw std::runtime_error("Lua function budget");
    Function f;f.upvalues=r.word();f.parameters=r.word();
    const auto vararg=r.byte();f.registers=r.word();const auto count=r.word();r.word();
    // Vararg flags: has-arg 1, is-vararg 2, needs-arg 4 (old-style `arg`).
    if(f.upvalues>256 || f.parameters>f.registers || vararg>7 || !f.registers ||
       f.registers>256 || !count || count>65536)throw std::runtime_error("Lua function bounds");
    r.take((4-r.at%4)%4);
    for(uint32_t n=0;n<count;++n)f.code.emplace_back(r.word());
    const auto constants=r.word();if(constants>65536)throw std::runtime_error("Lua constants budget");
    f.strings.resize(constants);
    for(uint32_t n=0;n<constants;++n)switch(r.byte()) {
    case 0:break;case 1:r.take(1);break;case 3:r.take(4);break;case 11:case 13:r.take(8);break;
    case 4:{auto size=r.word();if(r.word()!=0 || !size || size>1024*1024)throw std::runtime_error("Lua string bounds");
        auto text=r.take(size);if(text.back()!=0)throw std::runtime_error("Lua string terminator");
        f.strings[n]=std::string(text.substr(0,size-1));break;}
    default:throw std::runtime_error("Lua constant type");
    }
    r.word();r.word();const auto children=r.word();
    if(children>remaining)throw std::runtime_error("Lua child budget");
    for(uint32_t n=0;n<children;++n)f.children.push_back(read_function(r,remaining,depth+1));
    return f;
}

// Only declarative widget modules are replayable. Interpret their main chunk,
// not their deferred function bodies: no branches, engine calls, arbitrary
// initializers, or writes through borrowed tables may run during restoration.
inline std::optional<Definition> inspect(std::string_view bytes) {
    try {
        Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(memcmp(r.take(sizeof(header)).data(),header,sizeof(header)))return {};
        auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;const auto main=read_function(r,remaining);
        if(main.upvalues || main.parameters || r.at!=bytes.size())return {};
        const auto& code=main.code;const auto& strings=main.strings;const auto registers=main.registers;
        enum class Kind {none,literal,boolean,closure,root,borrowed,factory,owned};
        struct Value {Kind kind{};std::string text;};
        std::array<Value,256> values{};std::map<Key,Value> fields;Definition result;
        const auto str=[&](unsigned n)->std::string {if(n>=strings.size() || !strings[n])throw std::runtime_error("Nonliteral field");return *strings[n];};
        const auto reg=[&](unsigned n)->Value& {if(n>=registers)throw std::runtime_error("Register overflow");return values[n];};
        size_t cache_words=0,captures=0;bool returned=false;
        for(size_t pc=0;pc<code.size();++pc) {
            const auto i=code[pc];
            if(cache_words) {if(i.op!=84 || i.a || i.b || i.c)return {};--cache_words;continue;}
            if(i.op==84) {
                // Closure capture words refer only to initialized locals in a
                // zero-upvalue main chunk; field-cache words are handled above.
                if(!captures || i.a!=1 || i.b || reg(i.c).kind==Kind::none)return {};
                --captures;
                continue;
            }
            if(captures)return {};
            switch(i.op) {
            case 6:{
                const auto name=str(i.bx);
                if(name=="CoD" || name=="DataSources" || name=="LUI")reg(i.a)={Kind::root,name};
                else if(name=="require" || name=="InheritFrom" || name=="ListHelper_SetupDataSource" || name=="EnableGlobals")
                    reg(i.a)={Kind::factory,name};
                else return {};
                break;
            }
            case 25:reg(i.a)={Kind::literal,str(i.bx)};break;
            case 13:if(i.b>1 || i.c)return {};reg(i.a)={Kind::boolean,{}};break;
            case 7:if(i.c || reg(i.b).kind==Kind::none)return {};reg(i.a)=reg(i.b);break;
            case 74:if(i.bx>=main.children.size())return {};
                reg(i.a)={Kind::closure,{}};captures=main.children[i.bx].upvalues;break;
            case 0:case 81:{
                const auto parent=reg(i.b);const auto name=str(i.c);
                if(parent.kind!=Kind::root)return {};
                const auto own=fields.find({parent.text,name});
                reg(i.a)=own==fields.end()?Value{Kind::borrowed,parent.text+"."+name}:own->second;
                cache_words=2;
                break;
            }
            case 2:case 77:{
                const auto function=reg(i.a);if(function.kind!=Kind::factory)return {};
                if(function.text=="require") {
                    if(i.b!=2 || i.c!=1 || reg(i.a+1).kind!=Kind::literal ||
                       !lua_require_dependencies::module_name(reg(i.a+1).text))return {};
                    const auto name=*lua_require_dependencies::module_name(reg(i.a+1).text);
                    if(std::find(result.imports.begin(),result.imports.end(),name)==result.imports.end())result.imports.push_back(name);
                    reg(i.a)={};
                } else if(function.text=="EnableGlobals") {
                    // A utility module's own permission to define globals.
                    if(i.b!=1 || i.c!=1)return {};
                    reg(i.a)={};
                } else if(function.text=="InheritFrom") {
                    if(i.b!=2 || i.c!=2 || reg(i.a+1).kind!=Kind::borrowed ||
                       reg(i.a+1).text!="LUI.UIElement")return {};
                    reg(i.a)={Kind::owned,"class"};
                } else {
                    if(i.b!=4 || i.c!=2 || reg(i.a+1).kind!=Kind::literal ||
                       reg(i.a+2).kind!=Kind::closure || reg(i.a+3).kind!=Kind::boolean)return {};
                    reg(i.a)={Kind::owned,"data"};
                }
                // CALL results invalidate the consumed scratch arguments.
                for(unsigned n=1;n<i.b;++n)reg(i.a+n)={};
                break;
            }
            case 15:case 82:{
                const auto parent=reg(i.a),value=reg(i.c);const auto name=str(i.b);
                if(name.empty() || name.size()>200 || name.find('\0')!=std::string::npos)return {};
                if(parent.kind==Kind::root &&
                   ((parent.text=="CoD" && ((value.kind==Kind::owned && value.text=="class") || value.kind==Kind::closure)) ||
                    (parent.text=="DataSources" && value.kind==Kind::owned && value.text=="data"))) {
                    const Key key{parent.text,name};if(fields.contains(key))return {};
                    fields[key]=value;result.exports.insert(key);
                } else if(parent.kind!=Kind::owned || parent.text!="class" || name!="new" || value.kind!=Kind::closure)return {};
                break;
            }
            case 27:{
                // A utility module's global function (`function Name(...)`),
                // published under the root "_G".
                const auto name=str(i.bx);
                if(reg(i.a).kind!=Kind::closure || name.empty() || name.size()>200 || name.find('\0')!=std::string::npos)return {};
                const Key key{"_G",name};if(fields.contains(key))return {};
                fields[key]=reg(i.a);result.exports.insert(key);
                break;
            }
            case 9:if(i.a>=registers || i.b!=1 || i.c || pc+1!=code.size())return {};returned=true;break;
            default:return {};
            }
        }
        if(!returned || cache_words || captures || result.exports.empty())return {};
        return result;
    } catch(const std::exception&) {return {};}
}

struct Source {std::string provider,digest;Definition definition;std::shared_ptr<const std::string> bytes;};
struct Contribution {Source source;std::set<Key> missing;};
class Storage {
    std::mutex mutex_;
    std::map<std::pair<std::string,std::string>,Source> sources_;
    std::map<std::pair<std::string,std::string>,std::string> provider_digests_;
    std::map<std::string,std::string> active_;
    std::map<std::string,Definition> declarative_;
    size_t bytes_{};bool failed_{};
public:
    void clear(){std::lock_guard lock(mutex_);sources_.clear();provider_digests_.clear();active_.clear();declarative_.clear();bytes_=0;failed_=false;}
    void capture(std::string_view provider,std::string_view name,std::string_view bytes,bool active) {
        const auto path=lua_require_dependencies::module_name(name);if(!path)return;
        // Widget modules, and other UI modules that only define global
        // functions (such as subscription helpers several mods ship).
        const bool widget=path->starts_with("ui/uieditor/widgets/");
        if((provider.empty() && !active) || !(path->starts_with("ui/") || path->starts_with("ui_mp/")))return;
        if(bytes.empty() || bytes.size()>4*1024*1024) {
            std::lock_guard lock(mutex_);
            if(active){active_.erase(*path);declarative_.erase(*path);}
            else {
                const auto key=std::pair(std::string(provider),*path);
                provider_digests_.erase(key);
                if(const auto old=sources_.find(key);old!=sources_.end()) {
                    bytes_-=old->second.bytes->size();sources_.erase(old);
                }
            }
            return;
        }
        const auto digest=build_identity::sha256(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()));
        auto definition=inspect(bytes);
        if(!widget && definition && (!definition->imports.empty() ||
           std::any_of(definition->exports.begin(),definition->exports.end(),[](const Key& key){return key.first!="_G";})))
            definition.reset();
        std::lock_guard lock(mutex_);
        if(active){
            active_[*path]=digest;
            declarative_.erase(*path);
            // Only widget trees qualify as replayable prerequisites.
            if(definition && widget)declarative_[*path]=*definition;
            return;
        }
        const auto key=std::pair(std::string(provider),*path);
        if(const auto old=sources_.find(key);old!=sources_.end()){bytes_-=old->second.bytes->size();sources_.erase(old);}
        if(failed_)return;
        if(provider_digests_.size()>=32768){sources_.clear();provider_digests_.clear();bytes_=0;failed_=true;return;}
        provider_digests_[key]=digest;
        if(!definition)return;
        if(sources_.size()>=16384 || bytes_+bytes.size()>256*1024*1024){sources_.clear();provider_digests_.clear();bytes_=0;failed_=true;return;}
        bytes_+=bytes.size();sources_[key]={std::string(provider),digest,*definition,std::make_shared<const std::string>(bytes)};
    }
    std::vector<Contribution> plan(std::string_view name,const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);std::vector<Contribution> result;if(failed_)return result;
        const auto active=active_.find(std::string(name));if(active==active_.end())return result;
        const Source* winner=nullptr;std::vector<const Source*> selected;
        bool selected_winner=false;
        for(const auto& provider:order) {
            const auto key=std::pair(provider,std::string(name));
            if(const auto digest=provider_digests_.find(key);digest!=provider_digests_.end() && digest->second==active->second)
                selected_winner=true;
            if(const auto found=sources_.find(key);found!=sources_.end()) {
                selected.push_back(&found->second);if(found->second.digest==active->second)winner=&found->second;
            }
        }
        if(!selected_winner)return result;
        std::set<Key> present;
        if(winner)present=winner->definition.exports;
        for(const auto* source:selected)if(source->digest!=active->second) {
            Contribution item{*source,{}};
            for(const auto& key:source->definition.exports)if(present.insert(key).second)item.missing.insert(key);
            if(!item.missing.empty())result.push_back(std::move(item));
        }
        return result;
    }
    // UI loader roots remain stateful and cannot be replayed. A widget's
    // displaced literal prerequisites are safe only when its selected source
    // and the entire active prerequisite tree contain declarative definitions.
    // This admits classes and deferred constructor aliases, never engine calls,
    // native bootstrap, conditional initialization, or borrowed-table writes.
    bool safe_prerequisites(std::string_view name,const std::vector<std::string>& imports,const std::vector<std::string>& order) {
        std::lock_guard lock(mutex_);
        if(failed_ || imports.empty() || !declarative_.contains(std::string(name)))return false;
        const auto current=active_.find(std::string(name));
        if(current==active_.end())return false;
        bool winner=false;std::set<std::string> declared;
        for(const auto& provider:order)if(const auto source=sources_.find({provider,std::string(name)});source!=sources_.end()) {
            winner|=source->second.digest==current->second;
            declared.insert(source->second.definition.imports.begin(),source->second.definition.imports.end());
        }
        if(!winner)return false;
        for(const auto& dependency:imports)if(!declared.contains(dependency))return false;
        std::vector<std::string> pending=imports;std::set<std::string> visited;
        while(!pending.empty()) {
            auto dependency=std::move(pending.back());pending.pop_back();
            if(dependency==name)return false;
            if(!visited.insert(dependency).second)continue;
            if(visited.size()>4096 || pending.size()>65536)return false;
            const auto source=declarative_.find(dependency);
            if(source==declarative_.end())return false;
            pending.insert(pending.end(),source->second.imports.begin(),source->second.imports.end());
        }
        return true;
    }
};

// Missing classes keep their donor's local callbacks and class definitions.
// Public roots remain live fallbacks, so deferred callbacks see current state.
// Publication is all-or-nothing and never replaces a public winner.
inline constexpr std::string_view environment_source=R"lua(
local s=BO3StackModuleExportRequest
assert(type(s)=="table" and type(CoD)=="table" and type(DataSources)=="table")
local e=setmetatable({}, {__index=_G})
e._G=e
e.CoD=setmetatable({}, {__index=CoD})
e.DataSources=setmetatable({}, {__index=DataSources})
s.environment=e
)lua";
inline constexpr std::string_view publish_source=R"lua(
local s=BO3StackModuleExportRequest
local pending={}
for _, key in ipairs(s.keys) do
    local source=key[1]=="_G" and s.environment or rawget(s.environment,key[1])
    local value=source and rawget(source,key[2])
    assert(type(value)=="table" or type(value)=="function", "Missing declarative UI export")
    local target=key[1]=="_G" and _G or rawget(_G,key[1])
    assert(type(target)=="table", "Missing public UI root")
    if rawget(target,key[2])==nil then table.insert(pending,{target,key[2],value}) end
end
for _, item in ipairs(pending) do rawset(item[1],item[2],item[3]) end
)lua";
}
