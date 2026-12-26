#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Co-op stack sharing. A host publishes its applied stack as Steam rich
// presence (visible to friends only); a joining friend reads it and applies
// the same stack before loading the lobby's mod. Pure logic only: no Steam,
// engine or Lua access, so every rule here is unit-tested.
//
// BO3 disconnects a client whose BG-cache checksum differs from the server's
// ("Client/Server Index Mismatch"). That checksum covers every precached
// asset name and the config-string string tables, so host and client need
// the same mods in the same order, the same revisions of those mods, and the
// same Workshop Stack network layout (its weapon encoding differs from stock
// BO3).
namespace stack_share {
inline constexpr std::string_view header_key="bo3stack";
inline constexpr size_t chunk_size=240;        // Steam limits values to 255 bytes.
inline constexpr size_t max_chunks=8;          // Steam allows 30 keys per player.
inline constexpr std::string_view format="S2";
inline constexpr std::string_view format_v1="S1";// 1.2.0 and 1.2.1: no layout or fingerprints

struct Profile {
    std::string stack_version;   // Workshop Stack version string
    std::string build;           // supported Steam build of the executable
    std::string settings;        // settings-context mod (the lobby's advertised mod)
    std::vector<std::string> ids;// load order, item 1 wins
    std::string ranking;         // component_ranking encoding
    // Workshop Stack expansions that change what host and client exchange:
    // 'w' weapon encoding, "-" none. Other letters are reserved for later
    // expansions and compared as text. Empty only in an S1 profile, which
    // did not publish it.
    std::string layout;
    // fingerprint() of each mod in `ids`, in order; empty in an S1 profile.
    std::vector<std::string> fingerprints;
    bool operator==(const Profile&) const=default;
};

inline bool valid_id(std::string_view id) {
    return !id.empty() && id.size()<32 && std::all_of(id.begin(),id.end(),[](char c){return c>='0' && c<='9';});
}
inline bool plain_field(std::string_view value) {
    // '|' separates fields; control characters do not survive rich presence.
    return value.size()<1024 && std::all_of(value.begin(),value.end(),[](char c){
        return static_cast<unsigned char>(c)>=32 && c!='|' && c!=127;});
}
inline bool valid_layout(std::string_view layout) {
    if(layout=="-")return true;
    return !layout.empty() && layout.size()<=8 && std::all_of(layout.begin(),layout.end(),[](char c){return c>='a' && c<='z';});
}
inline bool valid_fingerprint(std::string_view value) {
    return value.size()==8 && std::all_of(value.begin(),value.end(),[](char c){return (c>='0' && c<='9') || (c>='a' && c<='f');});
}

inline uint32_t fnv1a(std::string_view text) {
    uint32_t hash=2166136261u;
    for(const auto c:text){hash^=static_cast<unsigned char>(c);hash*=16777619u;}
    return hash;
}
inline std::string hex32(uint32_t value) {
    static constexpr char digits[]="0123456789abcdef";
    std::string out(8,'0');
    for(int i=7;i>=0;--i){out[i]=digits[value&15];value>>=4;}
    return out;
}
// A mod's installed revision: the names and sizes of its fastfiles. Players
// with the same Workshop revision of a mod get the same value; a different
// revision almost always changes a fastfile size.
inline std::string fingerprint(std::vector<std::pair<std::string,uint64_t>> files) {
    for(auto& file:files)std::transform(file.first.begin(),file.first.end(),file.first.begin(),
        [](unsigned char c){return static_cast<char>(c>='A' && c<='Z'?c+32:c);});
    std::sort(files.begin(),files.end());
    std::string text;
    for(const auto& [name,size]:files)text+=name+":"+std::to_string(size)+";";
    return hex32(fnv1a(text));
}

namespace detail {
inline bool valid_stack(const Profile& profile) {
    if(profile.ids.empty() || !valid_id(profile.settings))return false;
    if(std::find(profile.ids.begin(),profile.ids.end(),profile.settings)==profile.ids.end())return false;
    if(!plain_field(profile.stack_version) || !plain_field(profile.build) || !plain_field(profile.ranking))return false;
    for(size_t i=0;i<profile.ids.size();++i) {
        if(!valid_id(profile.ids[i]))return false;
        for(size_t j=0;j<i;++j)if(profile.ids[j]==profile.ids[i])return false;
    }
    return true;
}
inline std::string join(const std::vector<std::string>& values) {
    std::string out;
    for(size_t i=0;i<values.size();++i)out+=(i?",":"")+values[i];
    return out;
}
inline std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    while(!text.empty()) {
        const auto comma=text.find(',');
        out.emplace_back(text.substr(0,comma));
        text=comma==text.npos?std::string_view():text.substr(comma+1);
    }
    return out;
}
}

// "S2|<version>|<build>|<layout>|<settings>|<id,...>|<ranking>|<fingerprint,...>".
// An empty stack has no profile; nullopt also means a field cannot be represented.
inline std::optional<std::string> serialize(const Profile& profile) {
    if(!detail::valid_stack(profile) || !valid_layout(profile.layout) || profile.fingerprints.size()!=profile.ids.size() ||
       !std::all_of(profile.fingerprints.begin(),profile.fingerprints.end(),[](const auto& value){return valid_fingerprint(value);}))
        return std::nullopt;
    return std::string(format)+"|"+profile.stack_version+"|"+profile.build+"|"+profile.layout+"|"+profile.settings+"|"+
        detail::join(profile.ids)+"|"+profile.ranking+"|"+detail::join(profile.fingerprints);
}
// Also reads the S1 profiles of Workshop Stack 1.2.0/1.2.1, so a joiner can
// name the host's older version instead of reporting an unreadable profile.
inline std::optional<Profile> deserialize(std::string_view text) {
    std::vector<std::string_view> fields;
    while(true) {
        const auto bar=text.find('|');
        fields.push_back(text.substr(0,bar));
        if(bar==text.npos)break;
        text.remove_prefix(bar+1);
    }
    if(fields.size()==6 && fields[0]==format_v1) {
        Profile result{std::string(fields[1]),std::string(fields[2]),std::string(fields[3]),detail::split(fields[4]),std::string(fields[5]),{},{}};
        if(!detail::valid_stack(result))return std::nullopt;
        return result;
    }
    if(fields.size()!=8 || fields[0]!=format)return std::nullopt;
    Profile result{std::string(fields[1]),std::string(fields[2]),std::string(fields[4]),detail::split(fields[5]),std::string(fields[6]),
        std::string(fields[3]),detail::split(fields[7])};
    // Re-serializing validates every rule, including duplicates and settings.
    if(!serialize(result))return std::nullopt;
    return result;
}

// Rich presence keys and values to publish. An empty map clears the profile.
using Presence=std::map<std::string,std::string>;
inline Presence publish(const std::optional<Profile>& profile) {
    Presence out;
    const auto text=profile?serialize(*profile):std::nullopt;
    if(!text)return out;
    const auto chunks=(text->size()+chunk_size-1)/chunk_size;
    if(chunks>max_chunks)return out;
    out[std::string(header_key)]=std::to_string(chunks)+":"+hex32(fnv1a(*text));
    for(size_t i=0;i<chunks;++i)out[std::string(header_key)+std::to_string(i)]=text->substr(i*chunk_size,chunk_size);
    return out;
}
// All keys this feature may own, so stale chunks of a longer profile are cleared.
inline std::vector<std::string> owned_keys() {
    std::vector<std::string> keys{std::string(header_key)};
    for(size_t i=0;i<max_chunks;++i)keys.push_back(std::string(header_key)+std::to_string(i));
    return keys;
}
// Reads a published profile through a key lookup. A missing header means the
// player publishes no stack; a torn or corrupt read (chunks updated between
// lookups) is reported separately so the caller can retry later.
enum class Read {none,profile,unreadable};
template<class Lookup> Read read(Lookup&& lookup,Profile& output) {
    const std::string header=lookup(std::string(header_key));
    if(header.empty())return Read::none;
    const auto colon=header.find(':');
    if(colon==header.npos || colon==0 || colon>1 || header.size()!=colon+9)return Read::unreadable;
    const auto chunks=static_cast<size_t>(header[0]-'0');
    if(header[0]<'1' || chunks>max_chunks)return Read::unreadable;
    std::string text;
    for(size_t i=0;i<chunks;++i) {
        const auto part=lookup(std::string(header_key)+std::to_string(i));
        if(part.empty() || part.size()>chunk_size || (i+1<chunks && part.size()!=chunk_size))return Read::unreadable;
        text+=part;
    }
    if(hex32(fnv1a(text))!=header.substr(colon+1))return Read::unreadable;
    const auto profile=deserialize(text);
    if(!profile)return Read::unreadable;
    output=*profile;
    return Read::profile;
}

// BO3's HKS tostring prints a 64-bit XUID as "x64:<hex>" (seen live); decimal
// and 0x-prefixed hex are accepted too. Only a public individual Steam
// account (universe 1, type 1) is accepted.
inline std::optional<uint64_t> parse_xuid(std::string_view text) {
    while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
    uint64_t value=0;
    const size_t hex=text.starts_with("x64:")?4:text.size()>2 && text[0]=='0' && (text[1]=='x' || text[1]=='X')?2:0;
    if(hex) {
        text.remove_prefix(hex);
        if(text.empty() || text.size()>16)return std::nullopt;
        for(const auto c:text) {
            const int digit=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;
            if(digit<0)return std::nullopt;
            value=value<<4|static_cast<uint64_t>(digit);
        }
    } else {
        if(text.empty() || text.size()>20)return std::nullopt;
        for(const auto c:text) {
            if(c<'0' || c>'9')return std::nullopt;
            const auto digit=static_cast<uint64_t>(c-'0');
            if(value>(UINT64_MAX-digit)/10)return std::nullopt;
            value=value*10+digit;
        }
    }
    if((value>>56)!=1 || ((value>>52)&15)!=1 || !(value&0xffffffffull))return std::nullopt;
    return value;
}
// A comma-separated XUID list (lobby members); unparsable entries are skipped.
inline std::vector<uint64_t> parse_xuids(std::string_view text) {
    std::vector<uint64_t> out;
    for(const auto& item:detail::split(text))
        if(const auto xuid=parse_xuid(item);xuid && std::find(out.begin(),out.end(),*xuid)==out.end())out.push_back(*xuid);
    return out;
}

inline constexpr std::string_view mismatch_error="\"Client/Server Index Mismatch\"";
inline std::string describe_layout(std::string_view layout) {
    if(layout.empty() || layout=="-")return "no expansions";
    std::vector<std::string_view> names;
    for(const char letter:layout) {
        switch(letter) {
        case 'w':names.push_back("weapon");break;
        case 's':names.push_back("scriptmover clientfield");break;
        case 'f':names.push_back("fx");break;
        case 't':names.push_back("toplayer clientfield");break;
        default:return "expansions "+std::string(layout);
        }
    }
    if(names.size()==1)return std::string(names[0])+" expansion";
    std::string text;
    for(size_t i=0;i<names.size();++i) {
        if(i)text+=i+1==names.size()?" and ":", ";
        text+=names[i];
    }
    return text+" expansions";
}

// What a joining player must do to match the host.
enum class Decision {
    matched,          // already running the host's stack
    apply,            // every host mod is installed: apply the host's stack
    missing_mods,     // subscribe to `missing` first
    version_mismatch, // Workshop Stack versions differ
    build_mismatch,   // the game executables differ; BO3 itself refuses the join
    layout_mismatch   // a network-table expansion is active on only one PC
};
struct Plan {
    Decision decision{};
    std::vector<std::string> missing;   // host mods this player has not installed
    std::vector<std::string> differing; // installed, but a different revision than the host's
};
// The joining player: its own identity, and its applied stack if any.
struct Local {
    std::string stack_version,build,layout;
    std::optional<Profile> applied;
};
// `installed(id)` reports whether a mod is installed and `fingerprint(id)`
// gives its local fingerprint (empty when unknown).
template<class Installed,class Fingerprint>
Plan plan(const Profile& host,const Local& local,Installed&& installed,Fingerprint&& fingerprint) {
    if(host.build!=local.build)return {Decision::build_mismatch,{},{}};
    if(host.stack_version!=local.stack_version)return {Decision::version_mismatch,{},{}};
    if(!host.layout.empty() && host.layout!=local.layout)return {Decision::layout_mismatch,{},{}};
    Plan result{Decision::apply,{},{}};
    for(size_t i=0;i<host.ids.size();++i) {
        if(!installed(host.ids[i])){result.missing.push_back(host.ids[i]);continue;}
        if(i<host.fingerprints.size()) {
            const std::string mine=fingerprint(host.ids[i]);
            if(!mine.empty() && mine!=host.fingerprints[i])result.differing.push_back(host.ids[i]);
        }
    }
    if(!result.missing.empty()) {
        result.decision=Decision::missing_mods;
        result.differing.clear();
        return result;
    }
    const auto& applied=local.applied;
    if(applied && applied->ids==host.ids && applied->settings==host.settings && applied->ranking==host.ranking)
        result.decision=Decision::matched;
    return result;
}

// Player-facing explanation; empty when nothing needs to be shown. `title(id)`
// names a mod for the player (the id itself when it is not installed).
template<class Title> std::string message(const Plan& plan,const Profile& host,const Local& local,Title&& title) {
    const auto list=[&](const std::vector<std::string>& ids) {
        std::string out;
        for(const auto& id:ids)out+=(out.empty()?"":", ")+std::string(title(id));
        return out;
    };
    switch(plan.decision) {
    case Decision::build_mismatch:
        return "The host runs BO3 build "+host.build+"; you run "+local.build+
            ". Both players need the same game executable (and the same T7Patch network password, if used).";
    case Decision::version_mismatch:
        return "The host uses Workshop Stack "+host.stack_version+"; you have "+local.stack_version+
            ". Both players need the same Workshop Stack version.";
    case Decision::layout_mismatch:
        return "Workshop Stack started with different network tables on your PC and the host's (host: "+describe_layout(host.layout)+
            "; you: "+describe_layout(local.layout)+"), so BO3 would disconnect you with "+std::string(mismatch_error)+
            ". The player whose bo3_stack.log shows \"EXPANSION unavailable\" should restart BO3 and activate Workshop Stack from the main menu.";
    case Decision::missing_mods:
        return "The host's stack needs Workshop items you do not have: "+list(plan.missing)+
            ". Subscribe to them, restart BO3 after they download, then join again. Until then BO3 loads only the lobby's mod, "
            "and the match disconnects you with "+std::string(mismatch_error)+".";
    default:
        if(plan.differing.empty())return {};
        return "Your copy of "+list(plan.differing)+" differs from the host's. If the match disconnects you with "+
            std::string(mismatch_error)+", both players should close BO3, let Steam finish updating Workshop items, then restart.";
    }
}
// A toast-sized summary of message(); the toast shows about 24 characters.
inline std::string headline(const Plan& plan) {
    switch(plan.decision) {
    case Decision::build_mismatch:return "Game build differs";
    case Decision::version_mismatch:return "Stack version differs";
    case Decision::missing_mods:return "Host's mods missing";
    case Decision::layout_mismatch:return "Network tables differ";
    default:return plan.differing.empty()?std::string():"Mod versions differ";
    }
}

// The host's view of another player in its lobby. A player who joins applies
// the host's stack and publishes it within seconds, so callers wait before
// reporting `no_profile` or `different`.
enum class Member {matched,pending,no_profile,different};
inline Member member_state(Read read,const Profile& member,const Profile& host) {
    if(read==Read::none)return Member::no_profile;
    if(read==Read::unreadable)return Member::pending;
    return member==host?Member::matched:Member::different;
}
// The first difference between a member's profile and the host's.
inline std::string member_difference(const Profile& member,const Profile& host) {
    if(member.stack_version!=host.stack_version)return "Workshop Stack "+member.stack_version+" (you have "+host.stack_version+")";
    if(member.build!=host.build)return "BO3 build "+member.build+" (you run "+host.build+")";
    if(member.layout!=host.layout)return "network tables: "+describe_layout(member.layout)+" (you: "+describe_layout(host.layout)+")";
    if(member.ids!=host.ids || member.settings!=host.settings)return "different mods or order";
    if(member.ranking!=host.ranking)return "different component rankings";
    return "a different revision of one or more mods";
}
inline std::string member_message(Member state,std::string_view name,const Profile& member,const Profile& host) {
    switch(state) {
    case Member::no_profile:
        return std::string(name)+" shows no Workshop Stack status: they are not running Workshop Stack with a stack applied, "
            "or are not your Steam friend (Steam shares this status only between friends). Every player needs Workshop Stack and your stack; "
            "anyone without them is disconnected with "+std::string(mismatch_error)+" when the match starts.";
    case Member::different:
        return std::string(name)+" has "+member_difference(member,host)+". A friend who joins usually matches your stack within seconds; "
            "if this stays, they are disconnected with "+std::string(mismatch_error)+" when the match starts.";
    default:return {};
    }
}
inline std::string member_headline(Member state) {
    switch(state) {
    case Member::no_profile:return "Player not on your stack";
    case Member::different:return "Player's stack differs";
    default:return {};
    }
}
}
