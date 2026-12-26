#include "empty_image_requests.hpp"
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
// Executable thunks: int f(void* rcx,void* rdx,void* r8) returning ZF after
// either the native comparison or a call to its bridge. RAX and R9 receive
// RCX and R8, so every site's header register holds the fixture header.
struct Thunks {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    size_t used{};
    ~Thunks(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
    using Fn=int(*)(void*,void*,void*);
    Fn add(std::vector<unsigned char> body) {
        std::vector<unsigned char> code{0x48,0x83,0xec,0x28,0x48,0x89,0xc8,0x4d,0x89,0xc1};
        code.insert(code.end(),body.begin(),body.end());
        code.insert(code.end(),{0x0f,0x94,0xc0,0x0f,0xb6,0xc0,0x48,0x83,0xc4,0x28,0xc3});
        auto* at=memory+used;memcpy(at,code.data(),code.size());used+=(code.size()+15)&~size_t{15};
        FlushInstructionCache(GetCurrentProcess(),at,code.size());
        return reinterpret_cast<Fn>(at);
    }
    Fn original(const empty_image::Site& site) {return add({site.bytes.begin(),site.bytes.begin()+site.size});}
    Fn bridge(uintptr_t target) {
        std::vector<unsigned char> body{0x49,0xbb}; // mov r11,target ; call r11
        for(int i=0;i<8;++i)body.push_back(static_cast<unsigned char>(target>>(8*i)));
        body.insert(body.end(),{0x41,0xff,0xd3});
        return add(body);
    }
};
}
int main() try {
    using namespace empty_image;
    size_t guards_checked{},refusals{},rollbacks{},foreign{},executions{};
    for(bool legacy:{false,true}) {
        auto* page=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        check(page!=nullptr,"Reserve fixture base");
        const auto base=reinterpret_cast<uintptr_t>(page);
        {
            State state;
            check(state.prepare(base,legacy) && state.edits.size()==sites.size(),"Prepare empty-image component");
            check(!state.prepare(base,legacy),"Second preparation accepted");
            Memory memory;
            const auto& guards=legacy?profile::guards_21201493:profile::guards_24784313;
            const auto& bytes=legacy?profile::guard_bytes_21201493:profile::guard_bytes_24784313;
            for(const auto& guard:guards)memory.rows[guard.rva]={bytes.begin()+guard.offset,bytes.begin()+guard.offset+guard.size};
            for(const auto& site:sites)check(memory.at(site.rva,site.size) && !memcmp(memory.at(site.rva,site.size),site.bytes.data(),site.size),
                "Site lies inside its guarded native function");
            const auto baseline=memory.rows;
            auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
            auto write=[&](uint32_t rva,const void* in,size_t size){return memory.write(rva,in,size);};
            auto absolute=[&](uintptr_t at,void* out,size_t size){return at>=base && at-base<=UINT32_MAX && read(static_cast<uint32_t>(at-base),out,size);};
            check(state.validate_guards(absolute),"Original native functions refused");
            for(const auto& guard:guards)for(uint32_t offset=0;offset<guard.size;++offset) {
                auto* byte=memory.at(guard.rva+offset,1);*byte^=0x80;
                check(!state.validate_guards(absolute) && state.failed_guard==guard.rva,"Changed native function accepted");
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
                        "Partial empty-image patch did not roll back");++rollbacks;
                }
                weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Apply manifest");
                *memory.at(rva,1)^=0x80;const auto changed=*memory.at(rva,1);
                check(!transaction.restore(state.edits,read,write) && *memory.at(rva,1)==changed,"Rollback overwrote a foreign owner");
                memory.rows=baseline;++foreign;
            }
            check(state.apply(absolute,read,write) && state.active.load(),"Activate empty-image component");
            check(!state.apply(absolute,read,write),"Second activation accepted");
            check(state.restore(read,write) && !state.active.load() && memory.rows==baseline,"Startup rollback failed");

            // Execute every bridge against the native comparison it replaces.
            Thunks thunks;check(thunks.memory!=nullptr,"Allocate thunks");
            for(size_t i=0;i<sites.size();++i) {
                const auto& site=sites[i];const auto& edit=state.edits[i];
                int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);
                const auto target=base+site.rva+5+static_cast<intptr_t>(delta);
                const auto native=thunks.original(site),patched=thunks.bridge(target);
                for(unsigned parts:{0u,1u,2u,4u})for(unsigned d2:{0u,1u,2u,3u})for(unsigned bd:{0u,1u}) {
                    alignas(16) std::array<unsigned char,0x100> header{};
                    header[part_count_offset]=static_cast<unsigned char>(parts);header[0xd2]=static_cast<unsigned char>(d2);
                    header[0xbd]=static_cast<unsigned char>(bd);header[0xa1]=0x5c;
                    const auto before=header;
                    const int expected=parts?native(header.data(),header.data(),header.data()):site.empty_equal;
                    check(patched(header.data(),header.data(),header.data())==expected,
                        parts?"Nonempty image changed the native decision":"Empty image did not take the native rejection branch");
                    check(header==before,"Bridge wrote an image header");++executions;
                }
            }
        }
        VirtualFree(page,0,MEM_RELEASE);
    }
    std::cout<<guards_checked<<" full-function guard mutations, "<<refusals<<" refusals, "<<rollbacks<<" rollbacks, "<<foreign
        <<" foreign-owner cases and "<<executions<<" native/bridge decisions passed.\n";
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
