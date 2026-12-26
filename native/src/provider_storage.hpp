#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// BO3 keeps an offline Zombies loadout save for each mod
// (players/311210/<id>/loadouts_zm_offline_<n>.cgp), but a stack loads only
// the settings mod's. TF's Zombie Options, the character mods built on it and
// ZShare keep their own options in that save's custom-class fields, so in a
// stack every mod read and overwrote the settings mod's copy: one mod's
// options changed another's, and a mod other than the settings mod read
// values it never saved.
//
// Storage calls made by a mod's own code get a private copy of the save. Its
// custom-class data (the fields mods keep options in, unused by Zombies
// gameplay) come from and are saved to that mod's own file. Every other field
// (gobblegum packs, characters, weapon variants) mirrors the live save, which
// the game itself uses, so changes there still reach the game and its file.
namespace provider_storage {
inline constexpr std::string_view slot_name="loadouts_zm_offline";
inline constexpr std::string_view ddl_name="gamedata/ddl/loadouts/zm_loadouts_offline.ddl";
inline constexpr size_t slot_size=0x220,context_offset=0x18;
// Class data a mod's options live in: the custom classes and the list-level
// class items Engine.SetClassItem also addresses (killstreaks, hero and
// cybercom slots). customclass is required; the others are taken if present.
inline constexpr std::array<std::string_view,14> private_members{
    "customclass","customclassname","killstreak1","killstreak2","killstreak3","killstreak4","killstreak5","killstreak6",
    "heroweapon","herogadget","cybercore","cybercom_ability1","cybercom_ability2","cybercom_ability3"};

// The native storage-context lookup (controller, type, index), identical on
// both supported Steam builds apart from its call and table displacements.
inline constexpr std::string_view lookup_pattern=
    "48 89 5c 24 08 48 89 74 24 10 57 48 83 ec 20 48 63 f1 41 8b d8 8b fa 8b ce e8 ?? ?? ?? ?? 84 c0 74 3f 83 fe 02 "
    "7d 3a 48 8d 0d ?? ?? ?? ?? 48 8b c6 48 69 c0 58 89 00 00 48 03 c1 33 c9 48 83 c0 10 48 8b 10 48 85 d2 74 09 39 3a "
    "75 05 39 58 08 74 21 48 ff c1 48 05 20 02 00 00 48 83 f9 40 7c e0 33 c0 48 8b 5c 24 30 48 8b 74 24 38 48 83 c4 20 "
    "5f c3 48 8b 5c 24 30 48 8b 74 24 38 48 83 c0 18 48 83 c4 20 5f c3";
inline constexpr size_t lookup_call=0x1a,lookup_table=0x2a;
inline size_t pattern_size(std::string_view pattern) {return (pattern.size()+1)/3;}
inline bool matches(const unsigned char* code,std::string_view pattern) {
    const auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
    for(size_t i=0;i<pattern_size(pattern);++i) {
        const auto token=pattern.substr(i*3,2);
        if(token!="??" && code[i]!=static_cast<unsigned char>(digit(token[0])*16+digit(token[1])))return false;
    }
    return true;
}
struct LookupTargets {uint64_t available{},table{};};
// The availability check it calls and the slot table it scans.
inline std::optional<LookupTargets> lookup_targets(const unsigned char* code,uint64_t address) {
    if(!matches(code,lookup_pattern))return {};
    const auto relative=[&](size_t at) {
        int32_t value{};std::memcpy(&value,code+at,4);
        return address+at+4+static_cast<int64_t>(value);
    };
    return LookupTargets{relative(lookup_call),relative(lookup_table)};
}

using Read=std::function<bool(uint64_t,void*,size_t)>;
struct Layout {
    uint64_t def{};
    uint32_t size{},header{},version{},checksum{};
    // Per buffer byte, the bits that hold a mod's own class data.
    std::vector<uint8_t> mask;
    size_t private_bits{};
};
namespace detail {
inline bool text(const Read& read,uint64_t address,std::string& out,size_t limit=128) {
    out.clear();
    if(!address)return false;
    char chunk[32];
    while(out.size()<limit) {
        if(!read(address+out.size(),chunk,sizeof(chunk)))return false;
        for(const char c:chunk) {
            if(!c)return true;
            out.push_back(c);
        }
    }
    return false;
}
template<class T> T field(const unsigned char* raw,size_t at){T value{};std::memcpy(&value,raw+at,sizeof(T));return value;}
struct Member {std::string name;uint32_t bits{},offset{},type{},external{};};
struct Struct {std::string name;uint32_t bits{},count{};uint64_t members{};};
inline constexpr size_t struct_stride=0x38,member_stride=0x48;
inline constexpr uint32_t struct_type=8;
inline bool members(const Read& read,const Struct& owner,std::vector<Member>& out) {
    if(owner.count==0 || owner.count>4096)return false;
    std::vector<unsigned char> raw(owner.count*member_stride);
    if(!read(owner.members,raw.data(),raw.size()))return false;
    for(size_t i=0;i<owner.count;++i) {
        const auto at=raw.data()+i*member_stride;
        Member member{{},field<uint32_t>(at,0x18),field<uint32_t>(at,0x20),field<uint32_t>(at,0x24),field<uint32_t>(at,0x28)};
        if(!text(read,field<uint64_t>(at,0),member.name,64) || !member.bits ||
           member.offset>owner.bits || member.bits>owner.bits-member.offset)return false;
        out.push_back(std::move(member));
    }
    return true;
}
}
// Reads the loadout DDL and marks its class-data bits. Refuses any layout it
// does not fully recognize; callers then keep the engine's single save.
inline std::optional<Layout> layout(const Read& read,uint64_t def,uint32_t size,std::string& reason) {
    using namespace detail;
    const auto refuse=[&](const char* why){reason=why;return std::nullopt;};
    unsigned char raw[0x50]{};
    if(!def || !read(def,raw,sizeof(raw)))return refuse("DDL unreadable");
    std::string name;
    if(!text(read,field<uint64_t>(raw,0),name) || name!=ddl_name)return refuse("DDL name differs");
    Layout result{def,size,field<uint32_t>(raw,0x4c),field<uint32_t>(raw,8),field<uint32_t>(raw,0xc)};
    const auto bytes=field<uint32_t>(raw,0x18),count=field<uint32_t>(raw,0x28),header_bits=field<uint32_t>(raw,0x48);
    if(result.header<8 || result.header>64 || header_bits!=result.header*8 || bytes<=result.header || bytes>size)
        return refuse("DDL header differs");
    if(count==0 || count>256)return refuse("DDL struct count differs");
    std::vector<unsigned char> table(count*struct_stride);
    if(!read(field<uint64_t>(raw,0x20),table.data(),table.size()))return refuse("DDL structs unreadable");
    std::vector<Struct> structs(count);
    for(size_t i=0;i<count;++i) {
        const auto at=table.data()+i*struct_stride;
        structs[i]={{},field<uint32_t>(at,8),field<uint32_t>(at,0xc),field<uint64_t>(at,0x10)};
        if(!text(read,field<uint64_t>(at,0),structs[i].name,64))return refuse("DDL struct name unreadable");
    }
    if(structs[0].name!="root" || bytes*8ull<header_bits+uint64_t(structs[0].bits))return refuse("DDL root differs");
    std::vector<Member> root;
    if(!members(read,structs[0],root))return refuse("DDL root members differ");
    const auto list=std::find_if(root.begin(),root.end(),[](const Member& m){return m.name=="cacloadouts";});
    if(list==root.end() || list->type!=struct_type || list->external>=count || structs[list->external].name!="cacloadoutlistzm_s" ||
       structs[list->external].bits!=list->bits)return refuse("DDL loadout list differs");
    std::vector<Member> fields;
    if(!members(read,structs[list->external],fields))return refuse("DDL loadout fields differ");
    const auto is_private=[](std::string_view member) {
        return std::find(private_members.begin(),private_members.end(),member)!=private_members.end();
    };
    if(std::none_of(fields.begin(),fields.end(),[](const Member& m){return m.name=="customclass";}))return refuse("DDL custom classes missing");
    // Class data must not share a bit with a field the game uses.
    for(const auto& own:fields) {
        if(!is_private(own.name))continue;
        for(const auto& other:fields)
            if(!is_private(other.name) && own.offset<other.offset+other.bits && other.offset<own.offset+own.bits)
                return refuse("DDL class data overlaps game data");
    }
    result.mask.assign(size,0);
    const uint64_t origin=header_bits+uint64_t(list->offset);
    for(const auto& own:fields) {
        if(!is_private(own.name))continue;
        for(uint64_t bit=origin+own.offset;bit<origin+own.offset+own.bits;++bit)result.mask[bit/8]|=static_cast<uint8_t>(1u<<(bit%8));
        result.private_bits+=own.bits;
    }
    return result;
}
// A save BO3 wrote for this DDL: its size, version and checksum (the header's
// last four bytes) match.
inline bool valid_file(std::span<const uint8_t> file,const Layout& layout) {
    if(file.size()!=layout.size || layout.header<8)return false;
    uint32_t version{},checksum{};
    std::memcpy(&version,file.data(),4);std::memcpy(&checksum,file.data()+layout.header-4,4);
    return version==layout.version && checksum==layout.checksum;
}

// One mod's private copy for one controller. The fake slot mirrors the live
// storage slot except for its buffer, so engine code given its context sees a
// complete slot. Entries are never freed: Lua may keep a context pointer.
struct Entry {
    std::string provider;
    int controller{};
    std::filesystem::path path;
    std::vector<uint8_t> image,buffer,snapshot;
    alignas(16) std::array<uint8_t,slot_size> slot{};
    uint64_t generation{};
    const char* source{};
};
// buffer = live save with the mod's class data from its file (or seed).
inline void seed(Entry& entry,std::span<const uint8_t> live,std::span<const uint8_t> image,const Layout& layout) {
    entry.image.assign(image.begin(),image.end());
    entry.buffer.assign(live.begin(),live.end());
    entry.snapshot.assign(live.begin(),live.end());
    for(size_t i=0;i<entry.buffer.size();++i)
        entry.buffer[i]=static_cast<uint8_t>((entry.buffer[i]&~layout.mask[i])|(image[i]&layout.mask[i]));
}
// Three-way exchange of the game-data bits since the last exchange: a change
// made through the private copy goes to the live save, a live change comes
// into the copy. Class-data bits never cross. Returns true if live changed.
inline bool exchange(Entry& entry,uint8_t* live,const Layout& layout) {
    bool changed=false;
    for(size_t i=0;i<layout.size;++i) {
        const uint8_t own=layout.mask[i],shared=static_cast<uint8_t>(~own);
        const uint8_t written=static_cast<uint8_t>((entry.buffer[i]^entry.snapshot[i])&shared);
        const uint8_t merged=static_cast<uint8_t>(((live[i]&~written)|(entry.buffer[i]&written))&shared);
        if((live[i]&shared)!=merged){live[i]=static_cast<uint8_t>((live[i]&own)|merged);changed=true;}
        entry.buffer[i]=static_cast<uint8_t>((entry.buffer[i]&own)|merged);
        entry.snapshot[i]=static_cast<uint8_t>((entry.snapshot[i]&own)|merged);
    }
    return changed;
}
// The mod's file with its current class data; its own game data are kept.
inline std::vector<uint8_t> compose(const Entry& entry,const Layout& layout) {
    auto result=entry.image;
    for(size_t i=0;i<result.size();++i)
        result[i]=static_cast<uint8_t>((result[i]&~layout.mask[i])|(entry.buffer[i]&layout.mask[i]));
    return result;
}
inline std::optional<std::vector<uint8_t>> read_file(const std::filesystem::path& path,size_t size) {
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec) || std::filesystem::file_size(path,ec)!=size || ec)return {};
    std::ifstream input(path,std::ios::binary);
    std::vector<uint8_t> data(size);
    if(!input.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(size)))return {};
    return data;
}
// Same-directory replacement: the previous file stays on any failure.
inline bool write_file(const std::filesystem::path& path,std::span<const uint8_t> data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(),ec);
    auto temporary=path;temporary+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".tmp";
    bool complete=false;
    if(const auto file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);file!=INVALID_HANDLE_VALUE) {
        DWORD written{};
        complete=WriteFile(file,data.data(),static_cast<DWORD>(data.size()),&written,nullptr) && written==data.size() && FlushFileBuffers(file);
        CloseHandle(file);
    } else return false;
    if(complete && MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    DeleteFileW(temporary.c_str());
    return false;
}
// players/311210/<id> for a Workshop item, players/mods/<folder> for a local
// mod, as BO3 names them; empty when the content folder is neither.
inline std::filesystem::path folder(const std::filesystem::path& players,std::string_view content,std::string_view id) {
    std::string path(content);
    std::replace(path.begin(),path.end(),'\\','/');
    while(!path.empty() && path.back()=='/')path.pop_back();
    std::string lower=path;
    for(auto& c:lower)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto slash=path.rfind('/');
    const auto leaf=slash==std::string::npos?path:path.substr(slash+1);
    const auto safe=[](std::string_view name) {
        return !name.empty() && name.size()<=64 && name!="." && name!=".." &&
            std::all_of(name.begin(),name.end(),[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_' || c=='-' || c=='.';});
    };
    if(lower.find("/workshop/content/311210/")!=std::string::npos && leaf==id && safe(id) &&
       std::all_of(id.begin(),id.end(),[](char c){return c>='0' && c<='9';}))return players/"311210"/std::string(id);
    const auto parent=slash==std::string::npos?std::string():lower.substr(0,slash);
    if((parent.ends_with("/mods") || parent=="mods") && safe(leaf))return players/"mods"/leaf;
    return {};
}
inline std::string file_name(int controller) {return std::string(slot_name)+"_"+std::to_string(controller)+".cgp";}

// Engine functions that reach loadout storage. A mod's own modules see these
// through a scoped Engine; the native lookup then serves that mod's copy.
inline constexpr std::string_view engine_source=R"lua(
if not rawget(_G, "BO3StackStorageEngine") then
    local function pack(...) return {n = select("#", ...), ...} end
    -- Re-raise unchanged; a mod may replace the global error().
    local function rethrow(reason)
        error(reason, 0)
        assert(false, reason)
        local unwind = nil
        unwind(reason)
    end
    local function storage(name)
        return string.find(name, "^Storage") or string.find(name, "ClassItem", 1, true) or
            string.find(name, "CustomClass", 1, true) or string.find(name, "BubbleGum", 1, true) or
            name == "GetCACRoot" or name == "GetDefaultClassName"
    end
    -- A scoped Engine stands in for the real one, so metatable, raw and
    -- iteration access to it reach the real Engine. Stock codbase installs
    -- Engine's missing-function handler with setmetatable(Engine, ...); done
    -- to the scoped table, it replaced the forwarding and every Engine call
    -- in that module returned nothing.
    local engines = setmetatable({}, {__mode = "k"})
    local find = rawget
    local function global(name) return find(_G, name) end
    rawset(_G, "BO3StackStorageGlobals", {
        setmetatable = function(t, mt)
            local engine = engines[t]
            if engine == nil then return global("setmetatable")(t, mt) end
            global("setmetatable")(engine, mt)
            return t
        end,
        getmetatable = function(t) return global("getmetatable")(engines[t] or t) end,
        rawget = function(t, k) return global("rawget")(engines[t] or t, k) end,
        rawset = function(t, k, v)
            local engine = engines[t]
            if engine == nil then return global("rawset")(t, k, v) end
            global("rawset")(engine, k, v)
            return t
        end,
        next = function(t, k) return global("next")(engines[t] or t, k) end,
        pairs = function(t) return global("pairs")(engines[t] or t) end})
    rawset(_G, "BO3StackStorageEngine", function(provider, base)
        local engine = base or rawget(_G, "Engine")
        local wrappers = {}
        local function wrap(name, original)
            local cached = wrappers[name]
            if cached and cached.original == original then return cached.wrapped end
            local wrapped
            if name == "Exec" then
                -- saveLoadout runs later, on the live save; the mod's own file
                -- is written now.
                wrapped = function(controller, command, ...)
                    local result = pack(original(controller, command, ...))
                    if type(command) == "string" and string.find(string.lower(command), "^%s*saveloadout") then
                        require("bo3stack/storage/save/" .. tostring(controller) .. "/" .. provider)
                    end
                    return unpack(result, 1, result.n)
                end
            else
                wrapped = function(...)
                    require("bo3stack/storage/begin/" .. provider)
                    local result = pack(pcall(original, ...))
                    require("bo3stack/storage/end")
                    if not result[1] then rethrow(result[2]) end
                    if name == "StorageWrite" then
                        require("bo3stack/storage/save/" .. tostring((...)) .. "/" .. provider)
                    end
                    return unpack(result, 2, result.n)
                end
            end
            wrappers[name] = {original = original, wrapped = wrapped}
            return wrapped
        end
        local scoped = setmetatable({}, {
            __index = function(_, name)
                local value = engine[name]
                if type(value) == "function" and type(name) == "string" and (name == "Exec" or storage(name)) then
                    return wrap(name, value)
                end
                return value
            end,
            __newindex = function(_, name, value) engine[name] = value end})
        engines[scoped] = engine
        return scoped
    end)
end
)lua";
// The environment a mod's storage module runs in: the scoped Engine, all
// else from the parent (the globals, or another scope's environment).
inline constexpr std::string_view environment_source=R"lua(
local request = rawget(_G, "BO3StackStorageScopeRequest")
rawset(_G, "BO3StackStorageScopeRequest", nil)
assert(type(request) == "table" and type(request.provider) == "string" and type(request.key) == "string", "Invalid storage scope request")
local parent = request.parent and rawget(_G, request.parent) or _G
assert(type(parent) == "table", "Storage scope parent is missing")
local engine = BO3StackStorageEngine(request.provider, parent.Engine)
local environment = {Engine = engine}
for name, value in pairs(BO3StackStorageGlobals) do environment[name] = value end
rawset(_G, request.key, setmetatable(environment, {__index = parent, __newindex = _G}))
)lua";
// Modules whose code names a storage call.
inline bool uses_storage(std::string_view bytes) {
    for(const auto marker:{"StorageGetBuffer","StorageWrite","StorageReset","ClassItem","CustomClass","BubbleGum","GetCACRoot","saveLoadout"})
        if(bytes.find(marker)!=bytes.npos)return true;
    return false;
}
}
