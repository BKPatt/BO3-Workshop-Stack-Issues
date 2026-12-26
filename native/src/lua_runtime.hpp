#pragma once
#include "lua_bindings.hpp"
#include "game_build.hpp"
#include <string_view>

// These entry points and layouts were verified on the supported Steam build.
// Call only on the thread currently executing this VM.
namespace lua_runtime {
using Object=lua_bindings::Object;
inline Object*& top(void* vm){return *reinterpret_cast<Object**>(static_cast<char*>(vm)+0x48);}
inline Object*& frame(void* vm){return *reinterpret_cast<Object**>(static_cast<char*>(vm)+0x50);}
inline Object* begin(void* vm){return *reinterpret_cast<Object**>(static_cast<char*>(vm)+0x60);}
inline Object global(void* vm,const char* key){
    return lua_bindings::lookup(reinterpret_cast<Object*>(static_cast<char*>(vm)+0x70)->value,key);
}
inline const char* argument(uintptr_t image,void* vm){
    if(frame(vm)>=top(vm))return nullptr;
    return reinterpret_cast<const char*(*)(void*,Object*,size_t*)>(image+game_build::addresses.lua_to_string)(vm,frame(vm),nullptr);
}
// package.loaded[name] is set (the engine's require caches it there).
inline bool module_loaded(void* vm,const char* name){
    const auto package=global(vm,"package");
    if((package.type&15)!=5)return false;
    const auto loaded=lua_bindings::lookup(package.value,"loaded");
    if((loaded.type&15)!=5)return false;
    const auto value=lua_bindings::lookup(loaded.value,name);
    return (value.type&15)!=0 && !((value.type&15)==1 && !lua_bindings::boolean_true(value));
}
// argument, if given, is passed as the chunk's one vararg. keep_result leaves
// the chunk's first result (nil when it returns none) on the stack above the
// caller's top; nothing is left when it fails.
inline bool execute(uintptr_t image,void* vm,std::string_view bytes,const char* name,std::string& error,Object environment={},
                    const Object* argument=nullptr,bool keep_result=false){
    const auto saved_top=top(vm)-begin(vm),saved_frame=frame(vm)-begin(vm);
    const Object value=argument?*argument:Object{};
    const auto global=*reinterpret_cast<char**>(static_cast<char*>(vm)+0x10);
    auto& mode=*reinterpret_cast<int64_t*>(global+0x1d8);
    const auto saved_mode=mode;
    mode=1;
    alignas(8) unsigned char options[32]{};
    auto result=reinterpret_cast<int(*)(void*,const void*,const char*,size_t,const char*)>(image+game_build::addresses.lua_load_buffer)(vm,options,bytes.data(),bytes.size(),name);
    mode=saved_mode;
    if(result==0 && (environment.type&15)==5) {
        const auto limit=*reinterpret_cast<Object**>(static_cast<char*>(vm)+0x58);
        if(limit-top(vm)<3) {
            error="Insufficient Lua stack for provider environment";
            top(vm)=begin(vm)+saved_top;frame(vm)=begin(vm)+saved_frame;return false;
        }
        const auto function=*(top(vm)-1);
        *top(vm)++=lua_runtime::global(vm,"setfenv");*top(vm)++=function;*top(vm)++=environment;
        result=reinterpret_cast<int(*)(void*,int,int,int)>(image+game_build::addresses.lua_pcall)(vm,2,0,0);
    }
    if(result==0 && argument) {
        const auto limit=*reinterpret_cast<Object**>(static_cast<char*>(vm)+0x58);
        if(limit-top(vm)<2) {
            error="Insufficient Lua stack for the chunk argument";
            top(vm)=begin(vm)+saved_top;frame(vm)=begin(vm)+saved_frame;return false;
        }
        *top(vm)++=value;
    }
    if(result==0)result=reinterpret_cast<int(*)(void*,int,int,int)>(image+game_build::addresses.lua_pcall)(vm,argument?1:0,keep_result?1:0,0);
    if(result!=0 && top(vm)>begin(vm)){
        const auto text=reinterpret_cast<const char*(*)(void*,Object*,size_t*)>(image+game_build::addresses.lua_to_string)(vm,top(vm)-1,nullptr);
        error=text?text:"Unknown Lua error";
    }
    const auto kept=result==0 && keep_result && top(vm)>begin(vm)+saved_top?*(top(vm)-1):Object{};
    top(vm)=begin(vm)+saved_top;frame(vm)=begin(vm)+saved_frame;
    if(result==0 && keep_result)*top(vm)++=kept;
    return result==0;
}
}
