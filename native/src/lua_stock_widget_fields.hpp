#pragma once
#include "lua_module_exports.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Replacement widgets and HUD menus may omit child subwidgets that stock UI
// modules guarantee and other mods index unconditionally (for example
// RJoystickbtn on CoD.fe_RightContainerWithoutRightBoxes / fe_RightContainer,
// InventoryWidgetGenesis on T7Hud_zm_genesis, or fullscreenContainer on a
// custom T7Hud_zm_*). Inspect stock HKS bytecode for top-level child element
// fields assigned onto `self` inside CoD.<ClassName>.new and
// LUI.createMenu.<MenuName> constructors so missing stock-guaranteed keys can
// be gap-filled with invisible, inert LUI.UIElement stubs without altering any
// real widget's layout or optional-nil fields.
namespace lua_stock_widget_fields {
using FieldMap=std::map<std::string,std::set<std::string>>;

inline bool excluded_property(std::string_view name) noexcept {
    return name.empty() || name.size()>128 || name=="id" || name=="soundSet" ||
        name=="buttonModel" || name=="anyChildUsesUpdateState" || name=="clipsPerState" ||
        name=="navigation" || name=="m_eventHandlers" || name=="m_inputDisabled" ||
        name=="m_focusable" || name=="m_disableNavigation" || name=="framedWidget" ||
        name=="widgetType" || name=="menu" || name=="controller";
}

inline FieldMap inspect_widget_fields(std::string_view bytes) {
    using lua_module_exports::Function;
    try {
        lua_require_dependencies::Reader r{bytes};
        constexpr unsigned char header[]={0x1b,'L','u','a',0x51,0x0e,1,4,8,4,4,0,0,0};
        if(std::memcmp(r.take(sizeof(header)).data(),header,sizeof(header))!=0)return {};
        const auto types=r.word();if(types>32)return {};
        for(uint32_t n=0;n<types;++n){r.word();const auto size=r.word();if(size>128)return {};r.take(size);}
        size_t remaining=16384;
        const auto main=lua_module_exports::read_function(r,remaining);
        if(r.at!=bytes.size())return {};

        enum class RegKind {none,global_cod,global_lui,cod_class,create_menu,literal,closure};
        struct RegVal {RegKind kind{};std::string text;size_t child{};};
        std::array<RegVal,256> regs{};
        std::vector<std::pair<std::string,size_t>> constructors;
        const auto mstr=[&](unsigned idx)->const std::string* {
            return idx<main.strings.size() && main.strings[idx]?&*main.strings[idx]:nullptr;
        };
        const auto mrk=[&](unsigned rk)->const std::string* {
            if(rk&0x100)return mstr(rk&0xff);
            return rk<256 && regs[rk].kind==RegKind::literal?&regs[rk].text:nullptr;
        };

        for(const auto& i:main.code) {
            if(i.op==84)continue;
            if(i.op==6) {
                const auto* s=mstr(i.bx);
                if(s && *s=="CoD")regs[i.a]={RegKind::global_cod,*s,0};
                else if(s && *s=="LUI")regs[i.a]={RegKind::global_lui,*s,0};
                else regs[i.a]={};
            } else if(i.op==25) {
                if(const auto* s=mstr(i.bx))regs[i.a]={RegKind::literal,*s,0};
                else regs[i.a]={};
            } else if(i.op==0 || i.op==81) {
                const auto* s=mstr(i.c);
                const auto parent=regs[i.b];
                if(parent.kind==RegKind::global_cod && s && !s->empty())regs[i.a]={RegKind::cod_class,"CoD."+*s,0};
                else if(parent.kind==RegKind::global_lui && s && *s=="createMenu")regs[i.a]={RegKind::create_menu,"LUI.createMenu",0};
                else regs[i.a]={};
            } else if(i.op==10) {
                const auto* s=mrk(i.c);
                const auto parent=regs[i.b];
                if(parent.kind==RegKind::global_cod && s && !s->empty())regs[i.a]={RegKind::cod_class,"CoD."+*s,0};
                else if(parent.kind==RegKind::global_lui && s && *s=="createMenu")regs[i.a]={RegKind::create_menu,"LUI.createMenu",0};
                else regs[i.a]={};
            } else if(i.op==7) {
                regs[i.a]=regs[i.b];
            } else if(i.op==74) {
                if(i.bx<main.children.size())regs[i.a]={RegKind::closure,{},i.bx};
                else regs[i.a]={};
            } else if(i.op==15 || i.op==82 || i.op==16) {
                const auto* key=(i.op==16)?mrk(i.b):mstr(i.b);
                const bool val_is_reg=(i.c&0x100)==0 && i.c<256;
                if(key && !key->empty() && val_is_reg) {
                    if(regs[i.a].kind==RegKind::global_cod && regs[i.c].kind!=RegKind::closure) {
                        regs[i.c]={RegKind::cod_class,"CoD."+*key,0};
                    } else if(regs[i.a].kind==RegKind::cod_class && *key=="new" && regs[i.c].kind==RegKind::closure) {
                        constructors.emplace_back(regs[i.a].text,regs[i.c].child);
                    } else if(regs[i.a].kind==RegKind::create_menu && regs[i.c].kind==RegKind::closure) {
                        constructors.emplace_back("LUI.createMenu."+*key,regs[i.c].child);
                    }
                }
            } else if(i.op==2 || i.op==77) {
                const unsigned results=i.c>1?i.c-1:1;
                for(unsigned r_idx=i.a;r_idx<256 && r_idx<i.a+results;++r_idx)regs[r_idx]={};
                for(unsigned r_idx=i.a+results;r_idx<256 && r_idx<i.a+i.b;++r_idx)regs[r_idx]={};
            } else if(i.op!=9 && i.op!=28 && i.op!=79) {
                regs[i.a]={};
            }
        }

        FieldMap result;
        for(const auto& [target,child_idx]:constructors) {
            if(child_idx>=main.children.size())continue;
            const Function& ch=main.children[child_idx];
            std::optional<unsigned> self_reg;
            for(const auto& i:ch.code) {
                if(i.op==84)continue;
                if(i.op==9 && i.b==2 && i.c==0 && i.a>=ch.parameters && i.a<ch.registers)self_reg=i.a;
            }
            if(!self_reg)continue;

            const auto cstr=[&](unsigned idx)->const std::string* {
                return idx<ch.strings.size() && ch.strings[idx]?&*ch.strings[idx]:nullptr;
            };
            std::array<const std::string*,256> literals{};
            std::array<bool,256> child_elem{};
            std::array<bool,256> new_fn{};
            std::optional<unsigned> pending_add_tmp;
            std::optional<unsigned> pending_add_arg;
            std::set<std::string> fields;

            const auto crk=[&](unsigned rk)->const std::string* {
                if(rk&0x100)return cstr(rk&0xff);
                return rk<256?literals[rk]:nullptr;
            };

            size_t conditional_until=0;
            for(size_t pc=0;pc<ch.code.size();++pc) {
                const auto& i=ch.code[pc];
                if(i.op==84)continue;
                if(i.op==28) {
                    if(i.bx>65535) {
                        const size_t jmp_target=pc+1+(i.bx-65535);
                        if(jmp_target<=ch.code.size() && jmp_target>conditional_until)conditional_until=jmp_target;
                    }
                    pending_add_tmp.reset();
                    continue;
                }
                if(i.op==25) {
                    literals[i.a]=cstr(i.bx);
                    child_elem[i.a]=false;
                    new_fn[i.a]=false;
                    pending_add_tmp.reset();
                } else if(i.op==0 || i.op==81 || i.op==10) {
                    const auto* s=(i.op==10)?crk(i.c):cstr(i.c);
                    new_fn[i.a]=(s && (*s=="new" || *s=="NewForUIEditor" || *s=="NewFromState"));
                    literals[i.a]=nullptr;
                    child_elem[i.a]=false;
                    pending_add_tmp.reset();
                } else if(i.op==8) {
                    const auto* mname=crk(i.c);
                    if(i.b==*self_reg && mname && *mname=="addElement") {
                        pending_add_tmp=i.a;
                        pending_add_arg.reset();
                    } else {
                        pending_add_tmp.reset();
                    }
                    new_fn[i.a]=(mname && (*mname=="new" || *mname=="NewForUIEditor" || *mname=="NewFromState"));
                    literals[i.a]=nullptr;
                    child_elem[i.a]=false;
                    if(i.a+1<256) {
                        literals[i.a+1]=nullptr;
                        child_elem[i.a+1]=false;
                        new_fn[i.a+1]=false;
                    }
                } else if(i.op==7) {
                    if(pending_add_tmp && i.a==*pending_add_tmp+2)pending_add_arg=i.b;
                    literals[i.a]=literals[i.b];
                    child_elem[i.a]=child_elem[i.b];
                    new_fn[i.a]=new_fn[i.b];
                } else if(i.op==2 || i.op==77) {
                    if(pending_add_tmp && i.a==*pending_add_tmp && i.b==3 && pending_add_arg && *pending_add_arg<256) {
                        child_elem[*pending_add_arg]=true;
                    }
                    const bool creates_elem=new_fn[i.a] && i.c>=2;
                    pending_add_tmp.reset();
                    pending_add_arg.reset();
                    const unsigned span=std::max(i.b,i.c>1?i.c-1:1u);
                    for(unsigned r_idx=i.a;r_idx<256 && r_idx<i.a+span;++r_idx) {
                        literals[r_idx]=nullptr;
                        child_elem[r_idx]=false;
                        new_fn[r_idx]=false;
                    }
                    if(creates_elem && i.a!=*self_reg)child_elem[i.a]=true;
                } else if(i.op==15 || i.op==82 || i.op==16) {
                    const auto* fname=(i.op==16)?crk(i.b):cstr(i.b);
                    if(pc>=conditional_until && i.a==*self_reg && fname && !excluded_property(*fname) &&
                       fname->find('\0')==std::string::npos && (i.c&0x100)==0 && i.c<256 && child_elem[i.c]) {
                        if(fields.size()<512)fields.insert(*fname);
                    }
                    pending_add_tmp.reset();
                } else {
                    if(i.op!=9 && i.op!=28 && i.op!=79) {
                        literals[i.a]=nullptr;
                        child_elem[i.a]=false;
                        new_fn[i.a]=false;
                    }
                    pending_add_tmp.reset();
                }
            }
            if(!fields.empty())result[target].insert(fields.begin(),fields.end());
        }
        return result;
    } catch(const std::exception&) {
        return {};
    }
}

inline std::string quote_lua(std::string_view text) {
    std::string out="\"";
    out.reserve(text.size()+2);
    for(const unsigned char c:text) {
        if(c=='\\' || c=='"') {out+='\\';out+=static_cast<char>(c);}
        else if(c=='\n')out+="\\n";
        else if(c=='\r')out+="\\r";
        else if(c=='\0')out+="\\000";
        else out+=static_cast<char>(c);
    }
    out+='"';
    return out;
}

// Emits a Lua 5.1 snippet registering `fields` into `_G.BO3StackStockWidgetFields`
// and synchronizing live constructor wrappers if `BO3StackHudLifecycle` is active.
inline std::string register_source(const FieldMap& fields) {
    if(fields.empty())return {};
    std::string out="local reg=rawget(_G,'BO3StackStockWidgetFields')\n"
        "if type(reg)~='table' then reg={} rawset(_G,'BO3StackStockWidgetFields',reg) end\n";
    out+="local function add(target, list)\n"
        " local t=reg[target] if type(t)~='table' then t={} reg[target]=t end\n"
        " local seen={} for i=1,#t do seen[t[i]]=true end\n"
        " for i=1,#list do local f=list[i] if not seen[f] then seen[f]=true t[#t+1]=f end end\n"
        "end\n";
    for(const auto& [target,names]:fields) {
        if(names.empty())continue;
        out+="add("+quote_lua(target)+",{";
        for(const auto& field:names)out+=quote_lua(field)+",";
        out+="})\n";
    }
    out+="local s=rawget(_G,'BO3StackHudLifecycle')\n"
        "if type(s)=='table' and type(s.syncStockFields)=='function' then s.syncStockFields() end\n";
    return out;
}
}
