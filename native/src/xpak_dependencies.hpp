#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include "stack_logic.hpp"

namespace xpak_dependencies {

inline constexpr int zone_info_asset_type=55; // 0x37
inline constexpr int32_t max_zone_kv_entries=4096;
inline constexpr size_t native_name_buffer=64;

struct KeyValueEntry {
    uint32_t key_hash;
    uint32_t padding;
    const char* value;
};
static_assert(sizeof(KeyValueEntry)==0x10);

struct ZoneKeyValues {
    const char* name;
    int32_t count;
    int32_t padding;
    const KeyValueEntry* entries;
};
static_assert(offsetof(ZoneKeyValues,count)==0x08 && offsetof(ZoneKeyValues,entries)==0x10);
static_assert(sizeof(ZoneKeyValues)==0x18);

// Exact BO3 Com_HashString(str, 64) at 0x2251080.
inline constexpr uint32_t com_hash_string(std::string_view text,size_t limit=64) noexcept {
    uint32_t acc=0;
    int32_t mult=0x77;
    for(size_t i=0;i<text.size() && i<limit && text[i]!='\0';++i,++mult) {
        acc+=static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(text[i]))*mult);
    }
    const auto sar10=[](uint32_t v) noexcept -> uint32_t {
        return static_cast<uint32_t>(static_cast<int32_t>(v)>>10);
    };
    uint32_t h=sar10(acc)^acc;
    h=sar10(h)^acc;
    return h;
}
inline constexpr uint32_t xpak_read_hash=com_hash_string("xpak_read",64);
static_assert(xpak_read_hash==0x0001c4d6u);

inline bool is_unaliased_routable_zone(std::string_view zone) {
    if(stack_logic::routable_mod_zone(zone))return true;
    if(zone.size()>3 && zone[2]=='_' && stack_logic::is_language_code(zone.substr(0,2)))
        return stack_logic::routable_mod_zone(zone.substr(3));
    return false;
}

enum class Handled : uint8_t {
    passthrough=0, // Stock/map zone or non-xpak_read query: call native zone_dependency.
    yielded=1,     // Wrote next owned XPAK name to *cursor: return true from dependency_hook.
    exhausted=2,   // Set *cursor = nullptr (done or overflow): return false from dependency_hook.
};

class Registry {
    struct CursorState {
        std::string provider;
        std::string resource_zone;
        size_t next_index;
    };
    using ZoneKey=std::pair<std::string,std::string>;
    using TokenKey=std::tuple<std::string,std::string,size_t,std::string>;

    mutable std::mutex mutex_;
    // (provider, resource_zone) -> ordered, deduplicated xpak_read stems (may be empty []).
    std::map<ZoneKey,std::vector<std::string>> entries_;
    // Unaliased zone name (e.g. "zm_mod", "en_zm_mod") -> most recent owning provider.
    std::map<std::string,std::string,std::less<>> unaliased_owners_;
    // Stable storage for unique cursor pointers; std::deque preserves every string address.
    std::deque<std::string> cursor_storage_;
    std::map<TokenKey,const char*> token_by_key_;
    std::map<const char*,CursorState> cursor_positions_;

    const char* intern_cursor_locked(const std::string& provider,const std::string& resource_zone,
        size_t next_index,const std::string& yielded) {
        const TokenKey key{provider,resource_zone,next_index,yielded};
        if(const auto found=token_by_key_.find(key);found!=token_by_key_.end())
            return found->second;
        cursor_storage_.push_back(yielded);
        const char* ptr=cursor_storage_.back().c_str();
        token_by_key_.emplace(key,ptr);
        cursor_positions_[ptr]=CursorState{provider,resource_zone,next_index};
        return ptr;
    }

public:
    void clear() {
        std::lock_guard lock(mutex_);
        entries_.clear();
        unaliased_owners_.clear();
    }

    // Captures AssetType 55 (0x37) xpak_read entries for (provider, loading_zone)
    // before priority linking can discard lower-ranked mods' headers.
    bool capture_zone_info(std::string_view provider,std::string_view loading_zone,const void* header) {
        if(provider.empty()) {
            if(!loading_zone.empty()) {
                std::lock_guard lock(mutex_);
                unaliased_owners_.erase(std::string(loading_zone));
            }
            return false;
        }
        if(!stack_logic::valid_id(provider) || loading_zone.empty() || !header)return false;
        const auto* zone_kv=static_cast<const ZoneKeyValues*>(header);
        if(!zone_kv->name)return false;
        const size_t kv_name_len=strnlen_s(zone_kv->name,native_name_buffer);
        if(kv_name_len==0 || kv_name_len>=native_name_buffer)return false;
        if(zone_kv->count<0 || zone_kv->count>max_zone_kv_entries)return false;
        if(zone_kv->count>0 && !zone_kv->entries)return false;

        std::vector<std::string> paks;
        for(int32_t i=0;i<zone_kv->count;++i) {
            const auto& row=zone_kv->entries[i];
            if(row.key_hash!=xpak_read_hash || !row.value)continue;
            const size_t len=strnlen_s(row.value,native_name_buffer);
            if(len==0 || len>=native_name_buffer)continue;
            const std::string_view val(row.value,len);
            if(!stack_logic::safe_resource(val) || val.find_first_of("/\\")!=std::string_view::npos)continue;
            if(std::find(paks.begin(),paks.end(),val)==paks.end())paks.emplace_back(val);
        }

        const std::string provider_str(provider);
        const std::vector<std::string> single_provider{provider_str};
        const auto alias=stack_logic::parse_alias(loading_zone,single_provider);
        const std::string kv_name(zone_kv->name,kv_name_len);

        std::lock_guard lock(mutex_);
        if(alias) {
            entries_[{provider_str,alias->resource}]=std::move(paks);
        } else {
            const std::string load_str(loading_zone);
            entries_[{provider_str,load_str}]=paks;
            if(is_unaliased_routable_zone(loading_zone))
                unaliased_owners_[load_str]=provider_str;
            if(kv_name!=load_str && stack_logic::safe_resource(kv_name) &&
               kv_name.find_first_of("/\\")==std::string::npos &&
               !entries_.contains({provider_str,kv_name})) {
                entries_[{provider_str,kv_name}]=std::move(paks);
            }
        }
        return true;
    }

    bool has_captured(std::string_view provider,std::string_view resource_zone) const {
        std::lock_guard lock(mutex_);
        return entries_.contains({std::string(provider),std::string(resource_zone)});
    }

    std::optional<std::vector<std::string>> captured_paks(std::string_view provider,std::string_view resource_zone) const {
        std::lock_guard lock(mutex_);
        const auto found=entries_.find({std::string(provider),std::string(resource_zone)});
        if(found==entries_.end())return std::nullopt;
        return found->second;
    }

    template<class Owned>
    Handled next(const char* kind,const char* zone,const char** cursor,
        const std::vector<std::string>& providers,Owned&& owned,bool* out_overflow=nullptr) {
        return next(kind,zone,cursor,providers,std::forward<Owned>(owned),
            [](const std::string&){return std::string{};},out_overflow);
    }

    template<class Owned,class UnaliasedWinner>
    Handled next(const char* kind,const char* zone,const char** cursor,
        const std::vector<std::string>& providers,Owned&& owned,
        UnaliasedWinner&& unaliased_winner,bool* out_overflow=nullptr) {
        if(out_overflow)*out_overflow=false;
        if(!kind || std::strcmp(kind,"xpak_read")!=0 || !zone || !cursor)
            return Handled::passthrough;
        const size_t zone_len=strnlen_s(zone,native_name_buffer);
        if(zone_len==0 || zone_len>=native_name_buffer)
            return Handled::passthrough;
        const std::string zone_str(zone,zone_len);

        const auto alias=stack_logic::parse_alias(zone_str,providers);
        bool is_aliased_zone=false;
        std::string provider;
        std::string resource_zone;
        std::vector<std::string> deps;
        size_t start_index=0;

        if(alias) {
            is_aliased_zone=true;
            provider=alias->provider;
            resource_zone=alias->resource;
            std::lock_guard lock(mutex_);
            if(*cursor!=nullptr) {
                const auto pos=cursor_positions_.find(*cursor);
                if(pos==cursor_positions_.end() || pos->second.provider!=provider || pos->second.resource_zone!=resource_zone) {
                    *cursor=nullptr;
                    return Handled::exhausted;
                }
                start_index=pos->second.next_index;
            }
            if(const auto found=entries_.find({provider,resource_zone});found!=entries_.end()) {
                deps=found->second;
            } else {
                // Fallback when an aliased fastfile had no 0x37 zone_info asset:
                // probe only its own conventional stem, never native #1's 0x37.
                deps.push_back(resource_zone);
            }
        } else if(is_unaliased_routable_zone(zone_str)) {
            const std::string hinted(unaliased_winner(zone_str));
            std::lock_guard lock(mutex_);
            if(!hinted.empty() && entries_.contains({hinted,zone_str})) {
                provider=hinted;
            } else if(const auto owner=unaliased_owners_.find(zone_str);
                      owner!=unaliased_owners_.end() && entries_.contains({owner->second,zone_str})) {
                provider=owner->second;
            } else {
                return Handled::passthrough;
            }
            resource_zone=zone_str;
            if(*cursor!=nullptr) {
                const auto pos=cursor_positions_.find(*cursor);
                if(pos==cursor_positions_.end() || pos->second.provider!=provider || pos->second.resource_zone!=resource_zone) {
                    *cursor=nullptr;
                    return Handled::exhausted;
                }
                start_index=pos->second.next_index;
            }
            deps=entries_.at({provider,resource_zone});
        } else {
            return Handled::passthrough;
        }

        for(size_t i=start_index;i<deps.size();++i) {
            const std::string& pak=deps[i];
            if(!stack_logic::safe_resource(pak))continue;
            // CRITICAL (RC1 Failure 1C): never leak unowned entries unaliased!
            if(!owned(provider,pak))continue;

            const std::string aliased="mm"+provider+"_"+pak;
            std::string yielded;
            if(aliased.size()+3>=native_name_buffer) {
                if(is_aliased_zone) {
                    if(out_overflow)*out_overflow=true;
                    *cursor=nullptr;
                    return Handled::exhausted;
                }
                if(pak.size()+3>=native_name_buffer) {
                    if(out_overflow)*out_overflow=true;
                    *cursor=nullptr;
                    return Handled::exhausted;
                }
                yielded=pak;
            } else {
                yielded=aliased;
            }

            std::lock_guard lock(mutex_);
            *cursor=intern_cursor_locked(provider,resource_zone,i+1,yielded);
            return Handled::yielded;
        }

        *cursor=nullptr;
        return Handled::exhausted;
    }
};

} // namespace xpak_dependencies
