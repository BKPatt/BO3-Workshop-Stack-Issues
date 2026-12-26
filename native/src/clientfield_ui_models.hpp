#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "clientfield_registration.hpp"

// UI-model clientfields (bank 7) have two halves: server scripts register
// them, and the client declares the same fields from Lua
// (ui/uieditor/clientfieldmodels.lua, Engine.RegisterClientUIModelField).
// With a mixed stack the halves can come from different providers. Example:
// UEM's _zm_score.gsc registers the stock PlayerList score fields, while
// T6MOD's clientfieldmodels.lua (paired with its own _zm_score.gsc) omits
// them; the checksums differ and the client drops with "Clientfield Mismatch".
//
// Before the client finalizes its registry, server bank-7 definitions the
// client lacks are declared through the same native call the Lua binding
// uses. This only runs when the client is connected to the local server
// whose finalized registry produced the checksum the client received. The
// checksum covers each field's name, bits and type, so copying the server's
// own definitions can only remove a difference. Fields the client declares
// but that server never registered are dropped from the unfinalized client
// bank: the server never sends them, so they only shift the client's layout
// (a mod's models declaring hudItems.doublePointsActive while another mod's
// powerup scripts won). Same-named fields with different layouts are left to
// the engine's normal error.
namespace clientfield_ui_models {
using clientfield_registration::Field;
inline constexpr uint32_t bank=7;

inline int32_t signed_version(const Field& field) noexcept {
    return field.negative_version?-static_cast<int32_t>(field.version):static_cast<int32_t>(field.version);
}
inline bool declarable(const Field& field,uint32_t server_bank=bank) noexcept {
    return field.name && field.bank==server_bank && field.bits>=1 && field.bits<=32 &&
        field.version<=0x7fffffffu && !field.callback;
}
// Server definitions the client has not declared, in server order. Each name
// is taken once; records the client could not declare natively are skipped.
inline std::vector<Field> missing(const std::vector<Field>& server,const std::vector<uint32_t>& client) {
    std::unordered_set<uint32_t> seen(client.begin(),client.end());
    std::vector<Field> result;
    for(const auto& field:server)
        if(declarable(field) && seen.insert(field.name).second)result.push_back(field);
    return result;
}
inline size_t client_only(const std::vector<Field>& server,const std::vector<uint32_t>& client) {
    std::unordered_set<uint32_t> names;
    for(const auto& field:server)names.insert(field.name);
    size_t count=0;
    for(const auto name:client)count+=!names.contains(name);
    return count;
}
// For each client declaration, in client order: whether the server has it.
inline std::vector<bool> without_client_only(const std::vector<Field>& server,const std::vector<uint32_t>& client) {
    std::unordered_set<uint32_t> names;
    for(const auto& field:server)names.insert(field.name);
    std::vector<bool> kept;
    for(const auto name:client)kept.push_back(names.contains(name));
    return kept;
}
// Script-registered banks other than UI models have the same problem when a
// script's server half and its client half come from different providers or
// see different state:
// - UEM's server scripts with another provider's _zm_laststand.csc client
//   declarations: the client declares fields this server never sends.
// - A server script's client half never ran (AAE's client-only aae_core.csc
//   takes Reaper's Deadshot callback on Shadows of Evil), or ran with other
//   values: Basic 18-player Mod sizes its per-player fields from
//   com_maxclients, which More Team Bots' _zm_ffotd.gsc changes after the
//   server half registered 18 players, so the client registers 8.
// Client-only declarations are dropped and the server's missing definitions
// declared with no client handler (scripts register such fields with an
// undefined callback too), but only when that makes the client bank's names
// exactly the server bank's. The values still arrive; no client script
// reacts to them. Anything else is left to the engine's normal error.
inline constexpr uint32_t banks=14;
// The two registries order the player banks differently.
inline constexpr uint32_t server_bank(uint32_t client_bank) noexcept {return client_bank==3?4:client_bank==4?3:client_bank;}
struct Reconciled {
    std::vector<bool> kept;   // per client declaration, in client order
    std::vector<Field> added; // server definitions to declare, in server order
};
inline std::optional<Reconciled> reconcile(const std::vector<Field>& server,const std::vector<uint32_t>& client,uint32_t client_bank) {
    std::unordered_set<uint32_t> names,declared;
    for(const auto& field:server)if(!names.insert(field.name).second)return {};
    Reconciled result;
    for(const auto name:client) {
        if(!declared.insert(name).second)return {};
        result.kept.push_back(names.contains(name));
    }
    for(const auto& field:server) {
        if(declared.contains(field.name))continue;
        if(!declarable(field,server_bank(client_bank)))return {};
        result.added.push_back(field);
    }
    if(result.added.empty() && std::find(result.kept.begin(),result.kept.end(),false)==result.kept.end())return {};
    return result;
}

struct FieldUpdate {
    size_t index{};
    Field patched{};
    bool callback_kept{};
};
struct BankPlan {
    std::vector<bool> kept;
    std::vector<FieldUpdate> updated;
    std::vector<Field> added;
};
// Unified full-field reconciliation across all 14 banks (0..13, including UI
// models bank 7). Aligns same-named bit/type/negative-version differences to
// the finalized local server while preserving compatible client script
// callbacks when only bit width differs (e.g. 1-bit vs 2-bit perk FX fields).
inline std::optional<BankPlan> reconcile_bank(const std::vector<Field>& server,const std::vector<Field>& client,
    uint32_t client_bank,uint32_t max_bits=UINT32_MAX) {
    if(client_bank>=banks)return {};
    const uint32_t expected_server_bank=server_bank(client_bank);
    std::unordered_map<uint32_t,const Field*> server_by_name;
    for(const auto& field:server) {
        if(!field.name || field.negative_version!=0 || field.bank!=expected_server_bank ||
           field.bits<1 || field.bits>32 || !server_by_name.emplace(field.name,&field).second)return {};
    }
    BankPlan plan;
    plan.kept.reserve(client.size());
    std::unordered_set<uint32_t> kept_names;
    uint64_t total_bits=0;
    for(size_t i=0;i<client.size();++i) {
        const auto& current=client[i];
        const auto found=server_by_name.find(current.name);
        if(found==server_by_name.end() || !kept_names.insert(current.name).second) {
            plan.kept.push_back(false);
            continue;
        }
        plan.kept.push_back(true);
        const auto& server_field=*found->second;
        total_bits+=server_field.bits;
        if(current.bits!=server_field.bits || current.type!=server_field.type || current.negative_version!=0) {
            Field patched=current;
            patched.bank=static_cast<uint8_t>(client_bank);
            patched.bits=server_field.bits;
            patched.type=server_field.type;
            patched.negative_version=0;
            patched.version=server_field.version;
            bool callback_kept=false;
            if(current.type==server_field.type && current.negative_version==0) {
                if(client_bank==8 || patched.type==2)patched.zero_on_new=0;
                callback_kept=(patched.callback!=0);
            } else {
                patched.callback=0;
                patched.pending=0;
                patched.auxiliary=0;
                patched.host=0;
                patched.zero_on_new=0;
            }
            plan.updated.push_back(FieldUpdate{i,patched,callback_kept});
        }
    }
    for(const auto& server_field:server) {
        if(kept_names.contains(server_field.name))continue;
        if(!declarable(server_field,expected_server_bank))return {};
        Field added=server_field;
        added.bank=static_cast<uint8_t>(client_bank);
        added.negative_version=0;
        added.callback=0;
        added.pending=0;
        added.auxiliary=0;
        if(client_bank==8 || added.type==2)added.zero_on_new=0;
        total_bits+=added.bits;
        plan.added.push_back(added);
    }
    if(total_bits>max_bits)return {};
    if(plan.added.empty() && plan.updated.empty() &&
       std::find(plan.kept.begin(),plan.kept.end(),false)==plan.kept.end())return {};
    return plan;
}

// Same RVAs on both Steam builds: client registry finalize (its error call
// target differs), checksum, string lookup and the string interning used by
// RegisterClientUIModelField. Registration and field lookup are covered by
// clientfield_registration_profile.
struct Range {uint32_t rva,size;std::string_view sha256;};
struct Profile {std::string_view game;std::array<Range,5> ranges;};
inline constexpr uint32_t finalize_rva=0x133a30,convert_string_rva=0x12d7180,get_string_rva=0x12d7b40;
inline constexpr uint32_t server_registry_rva=0xa173a98,server_context_rva=0xa173a90,received_checksum_rva=0x56ba9b0,received_highest_version_rva=0x56ba9b4;
inline constexpr uint32_t registry_checksum=0x38158,registry_highest_version=0x3815c,bank_stride=0x4018;
inline constexpr std::array profiles{
    Profile{"9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5",{{
        Range{finalize_rva,0xa0,"617a9cc90cc20dec37d90c5735475a83f9f870c29804a6f63f8c52b1031fda4f"},
        Range{0x1334b0,0xad,"39542c939e48440b0a16b0b37b37d78f1e77861c102253f6adeb85d977c5421c"},
        Range{convert_string_rva,0x19,"613dfa8bcec79f40d9bb26d6e90e2399b70eb644fdad77a7d61ed974d3808a01"},
        Range{get_string_rva,0x24,"8c9003ecf2f26a1f93c271128c78b108d2b70b23116a5e22a0245ccb00ee82a3"},
        Range{0x12d8830,0x446,"60c9a948c88c46119e09ca5d3ebb6f814e85646338e782e1e278f3f10724d577"},
    }}},
    Profile{"51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323",{{
        Range{finalize_rva,0xa0,"1a397f65c3ec118a5936c16b3196a73f445c26e18322580b425e84a09dd1ac9c"},
        Range{0x1334b0,0xad,"9cfebf9670126f99e1f2867b0dd2cee9343b7cde344501d0b7847782e3abf6b5"},
        Range{convert_string_rva,0x19,"613dfa8bcec79f40d9bb26d6e90e2399b70eb644fdad77a7d61ed974d3808a01"},
        Range{get_string_rva,0x24,"8c9003ecf2f26a1f93c271128c78b108d2b70b23116a5e22a0245ccb00ee82a3"},
        Range{0x12d8830,0x446,"c02d49db98f623d8bc9a065dfd140e935f564cda154e1008e2c2aed522ad5fbf"},
    }}},
};
}
