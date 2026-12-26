#include "xpak_candidates.hpp"
#include <iostream>
#include <map>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Memory {
    std::map<uint32_t,std::vector<unsigned char>> rows;
    unsigned char* at(uint32_t rva,size_t size) {
        auto it=rows.upper_bound(rva);if(it==rows.begin())return nullptr;--it;
        const auto offset=uint64_t{rva}-it->first;
        return offset+size<=it->second.size()?it->second.data()+offset:nullptr;
    }
    bool read(uint32_t rva,void* out,size_t size) {auto* p=at(rva,size);if(!p)return false;memcpy(out,p,size);return true;}
    bool write(uint32_t rva,const void* in,size_t size) {auto* p=at(rva,size);if(!p)return false;memcpy(p,in,size);return true;}
};
// thunk(index, value, esi): loads the registers an append site uses, then
// calls its bridge. Kind 1 indexes by RCX with the value in EAX; kinds 2 and
// 3 index by RAX with the value in EDI and EBX.
struct Thunks {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    size_t used{};
    ~Thunks(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
    using Fn=void(*)(uint64_t,uint32_t,uint32_t);
    Fn add(unsigned kind,uintptr_t target) {
        std::vector<unsigned char> code{0x53,0x56,0x57,0x48,0x83,0xec,0x20,0x89,0xd3,0x89,0xd7,0x44,0x89,0xc6};
        if(kind==1)code.insert(code.end(),{0x89,0xd0});else code.insert(code.end(),{0x48,0x89,0xc8});
        code.insert(code.end(),{0x49,0xbb});
        for(int i=0;i<8;++i)code.push_back(static_cast<unsigned char>(target>>(8*i)));
        code.insert(code.end(),{0x41,0xff,0xd3,0x48,0x83,0xc4,0x20,0x5f,0x5e,0x5b,0xc3});
        auto* at=memory+used;memcpy(at,code.data(),code.size());used+=(code.size()+15)&~size_t{15};
        FlushInstructionCache(GetCurrentProcess(),at,code.size());
        return reinterpret_cast<Fn>(at);
    }
};
}
int main() try {
    using namespace xpak_candidates;
    namespace profile=xpak_candidate_profile;
    size_t guards_checked{},refusals{},rollbacks{},foreign{},executions{};
    for(bool legacy:{false,true}) {
        auto* page=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        check(page!=nullptr,"Reserve fixture base");
        const auto base=reinterpret_cast<uintptr_t>(page);
        {
            State state;
            check(state.prepare(base,legacy) && state.edits.size()==profile::sites.size(),"Prepare candidate component");
            check(!state.prepare(base,legacy),"Second preparation accepted");
            Memory memory;
            const auto& guard=legacy?profile::guard_21201493:profile::guard_24784313;
            const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
            memory.rows[guard.rva]={bytes.begin(),bytes.end()};
            uint32_t depth=0;memory.rows[depth_rva]={0,0,0,0};
            for(const auto& edit:state.edits)check(memory.at(edit.rva,edit.size) && !memcmp(memory.at(edit.rva,edit.size),edit.original.data(),edit.size),
                "Site lies inside the guarded reindex");
            const auto baseline=memory.rows;
            auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
            auto write=[&](uint32_t rva,const void* in,size_t size){return memory.write(rva,in,size);};
            auto absolute=[&](uintptr_t at,void* out,size_t size){return at>=base && at-base<=UINT32_MAX && read(static_cast<uint32_t>(at-base),out,size);};
            check(state.validate_guards(absolute),"Original reindex refused");
            check(state.idle(absolute),"Idle reindex refused");
            depth=1;memory.write(depth_rva,&depth,4);
            check(!state.idle(absolute),"Running reindex accepted");
            depth=0;memory.write(depth_rva,&depth,4);
            for(uint32_t offset=0;offset<guard.size;++offset) {
                auto* byte=memory.at(guard.rva+offset,1);*byte^=0x80;
                check(!state.validate_guards(absolute) && state.failed_guard==guard.rva,"Changed reindex accepted");
                *byte^=0x80;++guards_checked;
            }
            for(size_t failure=0;failure<state.edits.size();++failure) {
                const auto rva=state.edits[failure].rva;
                *memory.at(rva,1)^=1;size_t writes{};weapon_patch::Transaction refused;
                auto count_write=[&](uint32_t at,const void* in,size_t size){++writes;return write(at,in,size);};
                check(!refused.apply(state.edits,read,count_write) && !writes,"Changed site partially activated");
                memory.rows=baseline;++refusals;
                for(bool after:{false,true}) {
                    size_t index{};bool injected=false;weapon_patch::Transaction transaction;
                    auto fail=[&](uint32_t at,const void* in,size_t size) {
                        if(!injected && index++==failure){injected=true;if(after)write(at,in,size);return false;}
                        return write(at,in,size);
                    };
                    check(!transaction.apply(state.edits,read,fail) && transaction.rollback_ok && memory.rows==baseline,
                        "Partial candidate patch did not roll back");++rollbacks;
                }
                weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Apply manifest");
                *memory.at(rva,1)^=0x80;const auto changed=*memory.at(rva,1);
                check(!transaction.restore(state.edits,read,write) && *memory.at(rva,1)==changed,"Rollback overwrote a foreign owner");
                memory.rows=baseline;++foreign;
            }
            check(state.apply(absolute,read,write) && state.active.load(),"Activate candidate component");
            check(!state.apply(absolute,read,write),"Second activation accepted");
            check(state.restore(read,write) && !state.active.load() && memory.rows==baseline,"Startup rollback failed");

            // Both list loads become MOV R14,[cell] with the cell holding the owned rows.
            Thunks thunks;check(thunks.memory!=nullptr,"Allocate thunks");
            for(size_t i=0;i<profile::sites.size();++i) {
                const auto& site=profile::sites[i];const auto& edit=state.edits[i];
                if(site.kind==0) {
                    check(edit.replacement[0]==0x4c && edit.replacement[1]==0x8b && edit.replacement[2]==0x35,"List load not rewritten to MOV");
                    int32_t delta{};memcpy(&delta,edit.replacement.data()+3,4);
                    const auto cell=base+edit.rva+7+static_cast<intptr_t>(delta);
                    check(*reinterpret_cast<const uintptr_t*>(cell)==state.address(),"List cell does not hold the owned rows");
                    ++executions;continue;
                }
                check(edit.replacement[0]==0xe8,"Append not rewritten to CALL");
                for(size_t n=5;n<edit.size;++n)check(edit.replacement[n]==0x90,"Append remainder not NOP");
                int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);
                const auto target=base+edit.rva+5+static_cast<intptr_t>(delta);
                const auto thunk=thunks.add(site.kind,target);
                // Rows beyond the native list, including the last owned row.
                for(uint64_t index:{uint64_t{0},uint64_t{original_rows-1},uint64_t{original_rows},uint64_t{maximum_rows-1}}) {
                    state.rows[index]=0;
                    thunk(index,0x12345u+static_cast<uint32_t>(index),site.kind==1?7u:99u);
                    const uint64_t type=site.kind==1?7u:site.kind==2?1u:2u;
                    check(state.rows[index]==((type<<32)|(0x12345u+index)),"Append wrote the wrong owned row");
                    ++executions;
                }
            }
        }
        VirtualFree(page,0,MEM_RELEASE);
    }
    std::cout<<guards_checked<<" full-function guard mutations, "<<refusals<<" refusals, "<<rollbacks<<" rollbacks, "<<foreign
        <<" foreign-owner cases and "<<executions<<" list-site checks passed.\n";
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
