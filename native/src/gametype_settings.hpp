#pragma once
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Mods configure Zombies through BO3's gametype settings. Each ships
// gamedata/gamesettings/zm/gamesettings_<gametype>.cfg (and sometimes
// gamesettings_default.cfg); the engine runs the default file and then the
// gametype's file, taking each name from whichever mod wins it. Mods also
// reuse unused multiplayer settings as storage for their own options: T6MOD
// keeps each perk's on/off switch in one (disableContracts is Double Tap),
// WaW keeps its mutators in others and writes 0 to the rest. When WaW's file
// wins, T6MOD reads 0 for its perks and skips their systems, so the map's
// stock perks are never registered.
//
// getgametypesetting called from a mod's own script returns the value that
// mod's files give the setting, as if it were loaded alone. Settings the mod's
// files do not define, settings the player changed (the live value differs
// from the defaults the engine loaded) and every other caller keep the
// engine's value.
namespace gametype_settings {
inline constexpr std::string_view prefix="gamedata/gamesettings/zm/gamesettings_",suffix=".cfg",default_type="default";
inline constexpr size_t maximum_text=256*1024,maximum_keys=4096,maximum_name=64;

inline std::string lower(std::string_view text) {
    std::string result(text);
    for(auto& c:result)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
}

// The gametype a Zombies settings file configures ("zclassic", "default"), or
// empty for any other asset.
inline std::string gametype(std::string_view asset) {
    auto name=lower(asset);
    for(auto& c:name)if(c=='\\')c='/';
    if(!name.starts_with(prefix) || !name.ends_with(suffix) || name.size()<=prefix.size()+suffix.size())return {};
    auto type=name.substr(prefix.size(),name.size()-prefix.size()-suffix.size());
    if(type.size()>maximum_name || !std::all_of(type.begin(),type.end(),[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';}))
        return {};
    return type;
}

using Values=std::map<std::string,std::string>;

// "gametype_setting <name> <value>" commands outside // and /* */ comments;
// a later command for the same (case-insensitive) name wins, as in the engine.
inline Values parse(std::string_view text) {
    Values values;
    if(text.size()>maximum_text)return values;
    std::string clean;clean.reserve(text.size());
    for(size_t at=0;at<text.size();) {
        if(text.compare(at,2,"//")==0) {while(at<text.size() && text[at]!='\n')++at;continue;}
        if(text.compare(at,2,"/*")==0) {
            const auto end=text.find("*/",at+2);
            at=end==text.npos?text.size():end+2;clean.push_back('\n');continue;
        }
        clean.push_back(text[at]=='\r' || text[at]==';'?'\n':text[at]);++at;
    }
    for(size_t at=0;at<clean.size();) {
        auto end=clean.find('\n',at);if(end==clean.npos)end=clean.size();
        std::vector<std::string_view> words;
        for(size_t p=at;p<end;) {
            while(p<end && std::isspace(static_cast<unsigned char>(clean[p])))++p;
            const auto start=p;
            while(p<end && !std::isspace(static_cast<unsigned char>(clean[p])))++p;
            if(p>start)words.push_back(std::string_view(clean).substr(start,p-start));
        }
        if(words.size()>=3 && lower(words[0])=="gametype_setting" && words[1].size()<=maximum_name &&
           (values.size()<maximum_keys || values.contains(lower(words[1]))))
            values[lower(words[1])]=std::string(words[2]);
        at=end+1;
    }
    return values;
}

// A value as the engine stores it: settings are 32-bit integers or floats.
inline std::optional<uint32_t> integer(std::string_view text) {
    if(text.empty() || text.size()>24)return {};
    const std::string copy(text);char* end{};
    errno=0;const auto value=std::strtoll(copy.c_str(),&end,10);
    if(errno || end!=copy.c_str()+copy.size() || value<INT32_MIN || value>UINT32_MAX)return {};
    return static_cast<uint32_t>(value);
}
inline std::optional<float> real(std::string_view text) {
    if(text.empty() || text.size()>32)return {};
    const std::string copy(text);char* end{};
    errno=0;const auto value=std::strtof(copy.c_str(),&end);
    if(errno || end!=copy.c_str()+copy.size() || !std::isfinite(value))return {};
    return value;
}

// The natives behind getgametypesetting, identical on both Steam builds apart
// from relative operands (??). Each builtin reads argument 0, looks up the
// setting's type, then pushes its live value as an int or (types 5 and 6) a
// float. The value readers take a flag selecting the copy the engine saved
// right after running the settings files instead of the live values.
inline constexpr std::string_view server_builtin=
    "40 53 48 83 ec 20 33 d2 33 c9 e8 ?? ?? ?? ?? 48 8b c8 48 8b d8 e8 ?? ?? ?? ?? 83 f8 ff 74 34 8d "
    "48 fb 33 d2 83 f9 01 48 8b cb 76 13 e8 ?? ?? ?? ?? 33 c9 8b d0 48 83 c4 20 5b e9 ?? ?? ?? ?? e8 "
    "?? ?? ?? ?? 33 c9 0f 28 c8 48 83 c4 20 5b e9 ?? ?? ?? ?? 48 83 c4 20 5b c3";
inline constexpr std::string_view client_builtin=
    "40 53 48 83 ec 20 33 d2 8d 4a 01 e8 ?? ?? ?? ?? 48 8b c8 48 8b d8 e8 ?? ?? ?? ?? 83 f8 ff 74 3c "
    "8d 50 fb 48 8b cb 83 fa 01 76 18 33 d2 e8 ?? ?? ?? ?? b9 01 00 00 00 8b d0 48 83 c4 20 5b e9 ?? "
    "?? ?? ?? 33 d2 e8 ?? ?? ?? ?? b9 01 00 00 00 0f 28 c8 48 83 c4 20 5b e9 ?? ?? ?? ?? 48 83 c4 20 "
    "5b c3";
inline constexpr std::string_view type_reader=
    "40 53 48 83 ec 40 48 8b 15 ?? ?? ?? ?? 48 8b d9 48 8d 4c 24 20 e8 ?? ?? ?? ?? 4c 8d 0d ?? ?? ?? "
    "?? 48 8d 54 24 20 48 8d 4c 24 20 41 b8 01 00 00 00 e8 ?? ?? ?? ?? 84 c0 75 09 83 c8 ff 48 83 c4 "
    "40 5b c3 48 8d 54 24 20 48 8d 4c 24 20 4c 8b cb 41 b8 01 00 00 00 e8 ?? ?? ?? ?? 84 c0 74 db 48 "
    "8b 44 24 30 48 85 c0 74 d1 8b 40 24 48 83 c4 40 5b c3";
inline constexpr std::string_view integer_reader=
    "48 89 5c 24 08 57 48 83 ec 40 0f b6 fa 48 8b 15 ?? ?? ?? ?? 48 8b d9 48 8d 4c 24 20 e8 ?? ?? ?? "
    "?? 4c 8d 0d ?? ?? ?? ?? 48 8d 54 24 20 48 8d 4c 24 20 41 b8 01 00 00 00 e8 ?? ?? ?? ?? 84 c0 75 "
    "0d 33 c0 48 8b 5c 24 50 48 83 c4 40 5f c3 48 8d 54 24 20 48 8d 4c 24 20 4c 8b cb 41 b8 01 00 00 "
    "00 e8 ?? ?? ?? ?? 84 c0 74 d7 48 8d 05 ?? ?? ?? ?? 40 84 ff 48 8d 15 ?? ?? ?? ?? 48 8d 4c 24 20 "
    "48 0f 45 d0 e8 ?? ?? ?? ?? 48 8b 5c 24 50 48 83 c4 40 5f c3";
inline constexpr std::string_view real_reader=
    "48 89 5c 24 08 57 48 83 ec 40 0f b6 fa 48 8b 15 ?? ?? ?? ?? 48 8b d9 48 8d 4c 24 20 e8 ?? ?? ?? "
    "?? 4c 8d 0d ?? ?? ?? ?? 48 8d 54 24 20 48 8d 4c 24 20 41 b8 01 00 00 00 e8 ?? ?? ?? ?? 84 c0 75 "
    "0e 0f 57 c0 48 8b 5c 24 50 48 83 c4 40 5f c3 48 8d 54 24 20 48 8d 4c 24 20 4c 8b cb 41 b8 01 00 "
    "00 00 e8 ?? ?? ?? ?? 84 c0 74 d6 48 8d 05 ?? ?? ?? ?? 40 84 ff 48 8d 15 ?? ?? ?? ?? 48 8d 4c 24 "
    "20 48 0f 45 d0 e8 ?? ?? ?? ?? 48 8b 5c 24 50 48 83 c4 40 5f c3";
inline constexpr std::string_view argument_reader="48 83 ec 28 e8 ?? ?? ?? ?? 8b c8 48 83 c4 28 e9 ?? ?? ?? ??";
inline constexpr std::string_view integer_pusher="48 89 5c 24 08 48 89 74 24 10 57 48 83 ec 20 48";
inline constexpr std::string_view real_pusher="48 89 5c 24 08 57 48 83 ec 30 48 63 d9";
// The getgametypesetting record in each VM's builtin table.
struct BuiltinRecord {uint32_t hash,minimum,maximum,padding;uint64_t function;uint32_t type,padding2;};
static_assert(sizeof(BuiltinRecord)==32);
inline constexpr uint32_t builtin_hash=0x92a88da3;
inline bool valid(const BuiltinRecord& record) {
    return record.hash==builtin_hash && record.minimum==1 && record.maximum==1 && record.function && !record.type;
}
// The g_gametype dvar: name hash, type (8 is a string) and current string.
inline constexpr uint32_t gametype_dvar_hash=0x3514d684,string_dvar=8;
inline constexpr size_t dvar_type_offset=0x1c,dvar_string_offset=0x28;

inline size_t pattern_size(std::string_view pattern) {return (pattern.size()+1)/3;}
// `code` holds pattern_size(pattern) bytes.
inline bool matches(const unsigned char* code,std::string_view pattern) {
    for(size_t i=0;i<pattern_size(pattern);++i) {
        const auto token=pattern.substr(i*3,2);
        if(token=="??")continue;
        const auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
        if(code[i]!=static_cast<unsigned char>(digit(token[0])*16+digit(token[1])))return false;
    }
    return true;
}
struct Natives {
    uint64_t argument,type,integer,push_integer,real,push_real;
    bool operator==(const Natives&) const=default;
};
// The six call targets of a verified builtin loaded at `address`.
inline std::optional<Natives> builtin_targets(const unsigned char* code,uint64_t address,bool client) {
    if(!matches(code,client?client_builtin:server_builtin))return {};
    static constexpr size_t server_calls[]{0xb,0x16,0x2d,0x3b,0x40,0x4f},client_calls[]{0xc,0x17,0x2e,0x3f,0x46,0x58};
    const auto calls=client?client_calls:server_calls;
    uint64_t targets[6]{};
    for(size_t i=0;i<6;++i) {
        int32_t relative{};
        for(size_t b=0;b<4;++b)relative|=static_cast<int32_t>(static_cast<uint32_t>(code[calls[i]+b])<<(8*b));
        targets[i]=address+calls[i]+4+static_cast<int64_t>(relative);
    }
    return Natives{targets[0],targets[1],targets[2],targets[3],targets[4],targets[5]};
}

class Storage {
    mutable std::mutex mutex_;
    // Provider id (empty for the base game) and gametype -> parsed file.
    std::map<std::pair<std::string,std::string>,Values> files_;
    std::set<std::string> defined_;
    void index() {
        defined_.clear();
        for(const auto& [owner,values]:files_)if(!owner.first.empty())for(const auto& [key,_]:values)defined_.insert(key);
    }
public:
    // Records a settings file; false for any other asset.
    bool capture(std::string_view provider,std::string_view asset,std::string_view text) {
        const auto type=gametype(asset);
        if(type.empty() || text.size()>maximum_text)return false;
        auto values=parse(text);
        std::lock_guard lock(mutex_);
        files_[{std::string(provider),type}]=std::move(values);
        index();
        return true;
    }
    bool stock_known(std::string_view type) const {
        std::lock_guard lock(mutex_);
        return files_.contains({std::string(),lower(type)});
    }
    // Whether any mod's files define the setting (lower-case name).
    bool defined(const std::string& key) const {
        std::lock_guard lock(mutex_);
        return defined_.contains(key);
    }
    // The value a mod loaded alone would have for a setting: its own gametype
    // file, else the base game's, then its own default file, else the base
    // game's. Nothing when the mod ships neither file for this gametype, or
    // when a file the answer depends on was never seen.
    std::optional<std::string> value(const std::string& provider,const std::string& type,const std::string& key) const {
        if(provider.empty() || type.empty() || type==default_type)return {};
        std::lock_guard lock(mutex_);
        const auto own_type=files_.find({provider,type}),own_default=files_.find({provider,std::string(default_type)});
        if(own_type==files_.end() && own_default==files_.end())return {};
        const auto type_file=own_type!=files_.end()?own_type:files_.find({std::string(),type});
        if(type_file==files_.end())return {};
        if(const auto found=type_file->second.find(key);found!=type_file->second.end())return found->second;
        const auto default_file=own_default!=files_.end()?own_default:files_.find({std::string(),std::string(default_type)});
        if(default_file==files_.end())return {};
        if(const auto found=default_file->second.find(key);found!=default_file->second.end())return found->second;
        return {};
    }
    // A new stack reloads every mod's files; the base game's stay.
    void clear_providers() {
        std::lock_guard lock(mutex_);
        std::erase_if(files_,[](const auto& item){return !item.first.first.empty();});
        index();
    }
};
}
