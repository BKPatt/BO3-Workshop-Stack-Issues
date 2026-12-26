#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace native_info {
struct Pair {
    std::string_view key;
    std::string_view value;
    size_t begin{},end{};
};

// A pair ends at the next separator or the terminator. A trailing key without
// a separator has no value, matching the native lookup's missing-key result.
inline std::optional<Pair> next(std::string_view text,size_t& cursor,bool trailing_key=false) noexcept {
    if(cursor>=text.size())return {};
    const auto begin=cursor;
    if(text[cursor]=='\\')++cursor;
    const auto split=text.find('\\',cursor);
    if(split==std::string_view::npos) {
        const auto key=text.substr(cursor);cursor=text.size();
        if(trailing_key)return Pair{key,{},begin,cursor};
        return {};
    }
    const auto end=text.find('\\',split+1);
    const auto stop=end==std::string_view::npos?text.size():end;
    Pair pair{text.substr(cursor,split-cursor),text.substr(split+1,stop-split-1),begin,stop};
    cursor=stop;
    return pair;
}

class Builder {
    std::string text;
public:
    const std::string& value() const noexcept {return text;}
    std::string take() noexcept {return std::move(text);}
    bool set(std::string_view key,std::string_view value) {
        if(key.find_first_of("\\;\"")!=std::string_view::npos)return false;
        std::string clean;
        clean.reserve(value.size());
        for(const auto ch:value)if(ch!='\\' && ch!=';' && ch!='\"')clean.push_back(ch);
        size_t cursor=0,begin=text.size(),end=text.size();
        while(const auto pair=next(text,cursor)) {
            if(pair->key==key){begin=pair->begin;end=pair->end;break;}
        }
        // Inputs may refer to this builder. Construct everything before replacing
        // owned text; a failed allocation leaves the previous value unchanged.
        std::string staged(text,0,begin);
        staged.append(text,end,std::string::npos);
        if(!clean.empty()) {
            staged.push_back('\\');staged.append(key);
            staged.push_back('\\');staged.append(clean);
        }
        text.swap(staged);
        return true;
    }
};

struct Lookup {
    std::array<std::string,2> slots;
    size_t sequence{};

    // Use the native name hash, including its explicit hexadecimal-name syntax.
    // The owning caller supplies thread-local storage, retaining two results.
    template<class Hash> const char* find(const char* input,const char* key,Hash hash) {
        if(!input || !key)return nullptr;
        const auto wanted=hash(key);
        const std::string_view text(input);
        size_t cursor=0;
        while(const auto pair=next(text,cursor)) {
            const std::string terminated_key(pair->key);
            if(hash(terminated_key.c_str())!=wanted)continue;
            std::string staged(pair->value);
            auto& slot=slots[sequence%slots.size()];
            slot.swap(staged);
            ++sequence;
            return slot.c_str();
        }
        // Missing lookups also consume the native two-call lifetime, without
        // changing an earlier result until that slot is next successfully used.
        ++sequence;
        return nullptr;
    }
};
}
