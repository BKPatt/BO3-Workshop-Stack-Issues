#pragma once
#include "stack_logic.hpp"
#include "component_ranking.hpp"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>

// Saved stacks: load order, per-component rankings and the settings-profile
// mod. Stored in the game's players folder so Workshop updates never erase it.
// Files written by 1.1.2-1.1.4 (formats 1 and 2) are read; format 3 is written.
namespace presets {
struct Mod {std::string id,title;};
struct Preset {std::string id,name;std::vector<Mod> mods;std::string settings,ranking="v2";};
struct Result {
    bool ok{};
    std::string message,selected;
    std::vector<Preset> items;
};
inline constexpr std::string_view header="BO3STACK_PRESETS 3\n";
inline constexpr std::string_view header_v2="BO3STACK_PRESETS 2\n";
inline constexpr std::string_view header_v1="BO3STACK_PRESETS 1\n";
inline constexpr size_t max_presets=64;

inline std::string hex(std::string_view value) {
    constexpr char digits[]="0123456789abcdef";
    std::string out;
    for(const unsigned char c:value){out+=digits[c>>4];out+=digits[c&15];}
    return out;
}
inline std::optional<std::string> unhex(std::string_view value) {
    if(value.size()%2)return std::nullopt;
    const auto digit=[](char c)->int {
        if(c>='0' && c<='9')return c-'0';
        if(c>='a' && c<='f')return c-'a'+10;
        return -1;
    };
    std::string out;
    for(size_t i=0;i<value.size();i+=2) {
        const auto a=digit(value[i]),b=digit(value[i+1]);
        if(a<0 || b<0)return std::nullopt;
        out+=static_cast<char>(a*16+b);
    }
    return out;
}
inline bool valid_text(std::string_view value,size_t limit) {
    return !value.empty() && value.size()<=limit &&
        std::none_of(value.begin(),value.end(),[](unsigned char c){return c<32 || c==127;});
}
inline bool valid_name(std::string_view name) {return valid_text(name,48) && name.front()!=' ' && name.back()!=' ';}
inline std::vector<std::string> ids(const std::vector<Mod>& mods) {
    std::vector<std::string> out;for(const auto& mod:mods)out.push_back(mod.id);return out;
}
inline bool valid_mods(const std::vector<Mod>& mods) {
    std::set<std::string> seen;
    for(const auto& mod:mods)
        if(!stack_logic::valid_id(mod.id) || !valid_text(mod.title,256) || !seen.insert(mod.id).second)return false;
    return true;
}
// A ranking must decode and name only this preset's mods.
inline bool valid_ranking(std::string_view ranking,const std::vector<Mod>& mods) {
    const auto decoded=component_ranking::decode(ranking);
    if(!decoded)return false;
    const auto stack=ids(mods);
    for(const auto& [_,order]:decoded->groups)for(const auto& id:order)
        if(std::find(stack.begin(),stack.end(),id)==stack.end())return false;
    return true;
}
inline bool valid_settings(std::string_view settings,const std::vector<Mod>& mods) {
    return settings.empty() || std::any_of(mods.begin(),mods.end(),[&](const auto& mod){return mod.id==settings;});
}
inline std::string encode(const std::vector<Preset>& items) {
    std::string out(header);
    for(const auto& item:items) {
        out+=item.id+'\t'+hex(item.name)+'\t';
        for(size_t i=0;i<item.mods.size();++i) {
            if(i)out+=',';
            out+=item.mods[i].id+':'+hex(item.mods[i].title);
        }
        out+='\t'+item.settings+'\t'+item.ranking+'\n';
    }
    return out;
}
inline std::optional<std::vector<Preset>> decode(std::string_view data) {
    int version=0;
    if(data.starts_with(header)){version=3;data.remove_prefix(header.size());}
    else if(data.starts_with(header_v2)){version=2;data.remove_prefix(header_v2.size());}
    else if(data.starts_with(header_v1)){version=1;data.remove_prefix(header_v1.size());}
    else return std::nullopt;
    std::vector<Preset> items;
    std::set<std::string> seen_ids,names;
    while(!data.empty()) {
        const auto end=data.find('\n');
        if(end==data.npos)return std::nullopt;
        auto line=data.substr(0,end);
        data.remove_prefix(end+1);
        std::vector<std::string_view> fields;
        while(true) {
            const auto tab=line.find('\t');
            fields.push_back(line.substr(0,tab));
            if(tab==line.npos)break;
            line.remove_prefix(tab+1);
        }
        const size_t expected=version==3?5:version==2?4:3;
        if(fields.size()!=expected)return std::nullopt;
        Preset item;item.id=fields[0];
        if(!stack_logic::valid_id(item.id) || !seen_ids.insert(item.id).second)return std::nullopt;
        const auto name=unhex(fields[1]);
        if(!name || !valid_name(*name) || !names.insert(*name).second)return std::nullopt;
        item.name=*name;
        auto list=fields[2];
        while(!list.empty()) {
            const auto comma=list.find(',');
            const auto entry=list.substr(0,comma);
            const auto colon=entry.find(':');
            if(colon==entry.npos)return std::nullopt;
            const auto title=unhex(entry.substr(colon+1));
            if(!title)return std::nullopt;
            item.mods.push_back({std::string(entry.substr(0,colon)),*title});
            if(comma==list.npos)break;
            list.remove_prefix(comma+1);
            if(list.empty())return std::nullopt;
        }
        if(!valid_mods(item.mods))return std::nullopt;
        if(version==3){item.settings=fields[3];item.ranking=fields[4];}
        else if(version==2)item.ranking=fields[3];
        // Older component rules could also name individual assets; keep the
        // group rankings, which still decode, and re-encode in the new form.
        const auto ranking=component_ranking::decode(item.ranking);
        if(!ranking || !valid_ranking(item.ranking,item.mods) || !valid_settings(item.settings,item.mods))return std::nullopt;
        item.ranking=component_ranking::encode(component_ranking::prune(*ranking,ids(item.mods)));
        items.push_back(std::move(item));
    }
    return items;
}

struct Handle {
    HANDLE value{INVALID_HANDLE_VALUE};
    ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    explicit Handle(HANDLE handle):value(handle){}
};

class Store {
    std::filesystem::path path_;
    Result read() const {
        std::error_code ec;
        const auto exists=std::filesystem::exists(path_,ec);
        if(ec)return {false,"Could not read presets. Check the players folder permissions."};
        if(!exists)return {true,{}};
        const auto size=std::filesystem::file_size(path_,ec);
        if(ec || size>16*1024*1024)return {false,"The preset file is too large or unreadable. It was left unchanged."};
        std::ifstream input(path_,std::ios::binary);
        std::string data(static_cast<size_t>(size),'\0');
        if(size && !input.read(data.data(),static_cast<std::streamsize>(size)))return {false,"Could not read presets. The file was left unchanged."};
        const auto parsed=decode(data);
        if(!parsed)return {false,"The preset file is damaged or from a newer version. It was left unchanged."};
        return {true,{},{},*parsed};
    }
    bool write(const std::vector<Preset>& items) const {
        const auto data=encode(items);
        // Exclusive creation avoids clobbering a leftover temp file. Flush and
        // same-directory replacement keep the previous file on any failure.
        auto temporary=path_;temporary+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".tmp";
        bool complete=false;
        {
            Handle file(CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
            if(file.value==INVALID_HANDLE_VALUE)return false;
            DWORD written{};
            complete=WriteFile(file.value,data.data(),static_cast<DWORD>(data.size()),&written,nullptr) &&
                written==data.size() && FlushFileBuffers(file.value);
        }
        if(complete && MoveFileExW(temporary.c_str(),path_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
        DeleteFileW(temporary.c_str());
        return false;
    }
public:
    explicit Store(std::filesystem::path path):path_(std::move(path)){}
    Result list() const {return read();}
    // action: save (key=name), replace/rename/delete (key=preset id).
    Result change(std::string_view action,std::string_view key,const Preset& draft={}) const {
        if(action!="save" && action!="replace" && action!="rename" && action!="delete")return {false,"Unknown preset action."};
        if((action=="save" || action=="rename") && !valid_name(action=="save"?key:draft.name))
            return {false,"Use a name of 1-48 characters."};
        if((action=="save" || action=="replace") && (!valid_mods(draft.mods) || !valid_ranking(draft.ranking,draft.mods) ||
           !valid_settings(draft.settings,draft.mods)))
            return {false,"The current draft could not be saved. Reopen the editor and try again."};
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(),ec);
        if(ec)return {false,"Could not create the presets folder. Check the players folder permissions."};
        auto lock_path=path_;lock_path+=L".lock";
        Handle lock(CreateFileW(lock_path.c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(lock.value==INVALID_HANDLE_VALUE)return {false,"Presets are busy or read-only. Try again."};
        auto result=read();
        if(!result.ok)return result;
        const auto fail=[&](const char* message){result.ok=false;result.message=message;return result;};
        auto next=result.items;
        const auto found=std::find_if(next.begin(),next.end(),[&](const auto& p){return p.id==key;});
        if(action=="save") {
            if(next.size()>=max_presets)return fail("You have reached the limit of 64 presets. Delete one first.");
            if(std::any_of(next.begin(),next.end(),[&](const auto& p){return p.name==key;}))
                return fail("That name is already used. Choose another name, or select that preset and Replace it.");
            size_t number=1;
            while(std::any_of(next.begin(),next.end(),[&](const auto& p){return p.id==std::to_string(number);}))++number;
            result.selected=std::to_string(number);
            auto item=draft;item.id=result.selected;item.name=std::string(key);
            next.push_back(std::move(item));
            result.message="Saved preset: "+std::string(key)+".";
        } else {
            if(found==next.end())return fail("That preset no longer exists. Reopen Presets and try again.");
            result.selected=found->id;
            if(action=="replace") {
                found->mods=draft.mods;found->settings=draft.settings;found->ranking=draft.ranking;
                result.message="Replaced "+found->name+" with the current draft.";
            } else if(action=="rename") {
                if(std::any_of(next.begin(),next.end(),[&](const auto& p){return p.name==draft.name && p.id!=found->id;}))
                    return fail("That name is already used.");
                found->name=draft.name;result.message="Renamed to "+draft.name+".";
            } else {
                result.message="Deleted "+found->name+".";
                next.erase(found);result.selected.clear();
            }
        }
        if(!write(next))return fail("Could not write presets. Existing presets were preserved.");
        result.items=std::move(next);
        return result;
    }
};
}
