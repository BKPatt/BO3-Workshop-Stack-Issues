#include "sound_bank_expansion.hpp"
#include <iostream>
#include <map>
#include <filesystem>
#include <fstream>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Memory {
    std::map<uint32_t,std::vector<unsigned char>> regions;
    unsigned char* at(uint32_t rva,size_t size) {
        auto it=regions.upper_bound(rva);
        if(it==regions.begin())return nullptr;
        --it;
        const auto offset=uint64_t{rva}-it->first;
        return offset+size<=it->second.size()?it->second.data()+offset:nullptr;
    }
    template<size_t N> void add(uint32_t rva,const std::array<unsigned char,N>& bytes,size_t size=N) {
        if(auto* existing=at(rva,size))check(!std::memcmp(existing,bytes.data(),size),"Conflicting native guard bytes");
        else regions.emplace(rva,std::vector<unsigned char>(bytes.begin(),bytes.begin()+size));
    }
    bool read(uint32_t rva,void* out,size_t size) {
        auto* source=at(rva,size);if(!source)return false;
        std::memcpy(out,source,size);return true;
    }
    bool write(uint32_t rva,const void* source,size_t size) {
        auto* destination=at(rva,size);if(!destination)return false;
        std::memcpy(destination,source,size);return true;
    }
};
struct Reservation {
    unsigned char* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x40000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    ~Reservation(){if(memory)VirtualFree(memory,0,MEM_RELEASE);}
};
std::string hex(std::span<const unsigned char> bytes) {
    static constexpr char digits[]="0123456789abcdef";
    std::string result;result.reserve(bytes.size()*2);
    for(auto byte:bytes){result.push_back(digits[byte>>4]);result.push_back(digits[byte&15]);}
    return result;
}
void export_state(const std::filesystem::path& directory,const sound_bank_expansion::State& state) {
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(state.legacy?"sound-production-21201493.json":"sound-production-24784313.json"));
    check(out.good(),"Open private sound bridge export");
    out<<"{\"build\":\""<<(state.legacy?"21201493":"24784313")<<"\",\"image\":"<<state.image
        <<",\"original\":"<<reinterpret_cast<uintptr_t>(state.storage.original())
        <<",\"extra\":"<<reinterpret_cast<uintptr_t>(state.storage.extra())
        <<",\"storage_address\":"<<reinterpret_cast<uintptr_t>(&state.storage)
        <<",\"capacity_address\":"<<reinterpret_cast<uintptr_t>(state.storage.capacity_address())
        <<",\"last_address\":"<<reinterpret_cast<uintptr_t>(state.storage.last_address())
        <<",\"capacity\":"<<state.storage.capacity()<<",\"ensure_callback\":"<<state.image+0x1000
        <<",\"sort_callback\":"<<state.image+0x2000<<",\"bind_callback\":"<<state.image+0x3000
        <<",\"error_jump_callback\":"<<state.image+0x4000
        <<",\"refresh_callback\":"<<state.image+0x5000
        <<",\"original_refresh\":"<<state.original_refresh
        <<",\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(state.code.data())<<",\"bytes\":\""
        <<hex({state.code.data(),state.code.size()})<<"\"},\"edits\":[";
    bool comma=false;
    for(const auto& edit:state.edits) {
        if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
            <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";check(out.good(),"Write private sound bridge export");
}
}
int main(int argc,char** argv) try {
    using namespace sound_bank_profile;
    size_t guard_cases{},refusals{},rollbacks{},ownership_cases{};
    for(bool legacy:{false,true}) {
        Reservation native;check(native.memory!=nullptr,"Reserve synthetic native sound globals");
        const auto image=reinterpret_cast<uintptr_t>(native.memory)-0x18070000;
        sound_bank_expansion::State state;
        check(state.prepare(image,legacy,{reinterpret_cast<sound_bank_storage::Record*>(native.memory+0x5ee0),32},
            {image+0x1000,image+0x2000,image+0x3000,image+0x4000,image+0x5000}),"Prepare coordinated sound edits");
        check(state.edits.size()==41 && weapon_patch::Transaction::valid(state.edits),"Incomplete or overlapping sound manifest");
        for(size_t offset:{size_t{0},size_t{3},size_t{4},size_t{6},size_t{16}}) {
            DWORD64 arena{};const auto entry=RtlLookupFunctionEntry(state.original_refresh+offset,&arena,nullptr);
            check(entry!=nullptr,"Refresh entry lacks unwind metadata");
            std::array<uintptr_t,8> stack{};stack[5]=0x12121212;stack[6]=0x77777777;stack[7]=0x123456789abcdef0;
            const size_t pushes=offset>=6?2:offset>=4?1:0;
            CONTEXT context{};context.Rip=state.original_refresh+offset;
            context.Rsp=reinterpret_cast<uintptr_t>(&stack[7-pushes]);
            context.Rdi=pushes?0:stack[6];context.R12=pushes==2?0:stack[5];
            void* handler{};DWORD64 frame{};
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,arena,context.Rip,entry,&context,&handler,&frame,nullptr);
            check(context.Rip==stack[7] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[8]) &&
                context.Rdi==stack[6] && context.R12==stack[5],"Refresh entry unwind lost native saved registers or return address");
        }
        Memory memory;
        memory.add(legacy?legacy_add_bank:current_add_bank,legacy?legacy_add_bank_body:current_add_bank_body);
        memory.add(legacy?legacy_update_banks:current_update_banks,legacy?legacy_update_banks_body:current_update_banks_body);
        memory.add(legacy?legacy_refresh:current_refresh,legacy?legacy_refresh_body:current_refresh_body);
        memory.add(legacy?legacy_comparator:current_comparator,comparator_bytes);
        memory.add(legacy?legacy_error_tail:current_error_tail,legacy?legacy_error_tail_body:current_error_tail_body);
        memory.add(legacy?legacy_long_jump:current_long_jump,legacy?legacy_long_jump_body:current_long_jump_body);
        for(const auto& edit:state.edits) {
            memory.add(edit.rva,edit.original,edit.size);
            int32_t delta{};std::memcpy(&delta,edit.replacement.data()+1,4);
            const auto target=image+edit.rva+5+static_cast<intptr_t>(delta);
            const auto expected=edit.rva==(legacy?legacy_refresh:current_refresh)?0xe9:0xe8;
            check(edit.replacement[0]==expected && target>=reinterpret_cast<uintptr_t>(state.code.data()) &&
                target<reinterpret_cast<uintptr_t>(state.code.data())+state.code.size(),"Sound CALL points outside owned code");
        }
        const auto baseline=memory.regions;
        const auto read_absolute=[&](uintptr_t address,void* out,size_t size) {
            return address>=image && address-image<=UINT32_MAX && memory.read(static_cast<uint32_t>(address-image),out,size);
        };
        auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
        auto write=[&](uint32_t rva,const void* source,size_t size){return memory.write(rva,source,size);};
        check(state.validate_guards(read_absolute),"Original complete sound bodies rejected");
        const std::array guards{
            std::pair{legacy?legacy_add_bank:current_add_bank,current_add_bank_body.size()},
            std::pair{legacy?legacy_update_banks:current_update_banks,current_update_banks_body.size()},
            std::pair{legacy?legacy_refresh:current_refresh,current_refresh_body.size()},
            std::pair{legacy?legacy_comparator:current_comparator,comparator_bytes.size()},
            std::pair{legacy?legacy_error_tail:current_error_tail,current_error_tail_body.size()},
            std::pair{legacy?legacy_long_jump:current_long_jump,current_long_jump_body.size()}};
        for(const auto& [rva,size]:guards)for(size_t i=0;i<size;++i) {
            auto* value=memory.at(rva+static_cast<uint32_t>(i),1);*value^=0x80;
            check(!state.validate_guards(read_absolute) && state.failed_guard==rva,"Changed sound routine passed full guard");
            *value^=0x80;++guard_cases;
        }
        for(size_t failure=0;failure<state.edits.size();++failure) {
            auto* value=memory.at(state.edits[failure].rva,1);*value^=1;
            weapon_patch::Transaction refused;size_t writes{};
            auto count_write=[&](uint32_t rva,const void* source,size_t size){++writes;return write(rva,source,size);};
            check(!refused.apply(state.edits,read,count_write) && !writes &&
                refused.error==weapon_patch::Error::changed_bytes,"Sound fragment mismatch allowed a partial activation");
            *value^=1;++refusals;
            for(bool fail_after_write:{false,true}) {
                weapon_patch::Transaction transaction;size_t index{};bool injected=false;
                auto failing_write=[&](uint32_t rva,const void* source,size_t size) {
                    if(!injected && index++==failure) {
                        injected=true;if(fail_after_write)check(write(rva,source,size),"Fault injection write failed");
                        return false;
                    }
                    return write(rva,source,size);
                };
                check(!transaction.apply(state.edits,read,failing_write) && transaction.rollback_ok &&
                    memory.regions==baseline && std::none_of(transaction.owned.begin(),transaction.owned.end(),[](bool v){return v;}),
                    "Sound patch failure retained an incomplete manifest or lost rollback ownership");
                ++rollbacks;
            }
        }
        check(state.validate_guards(read_absolute) && state.transaction.apply(state.edits,read,write),"Complete sound manifest refused");
        check(state.transaction.restore(state.edits,read,write) && memory.regions==baseline,"Sound manifest restore changed original code");
        for(size_t foreign=0;foreign<state.edits.size();++foreign) {
            weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Ownership setup failed");
            auto* value=memory.at(state.edits[foreign].rva,1);*value^=0x80;const auto changed=*value;
            check(!transaction.restore(state.edits,read,write) && transaction.owned[foreign] && *value==changed,
                "Sound rollback overwrote a foreign edit");
            memory.regions=baseline;++ownership_cases;
        }
        if(argc==2) {
            for(uint32_t i=0;i<32;++i)state.storage.at(i)->bank=1;
            check(state.storage.ensure_slots(2),"Grow sound storage before exporting production state");
            export_state(argv[1],state);
        }
    }
    std::cout<<guard_cases<<" full-routine byte guards, "<<refusals<<" fragment refusals, "<<rollbacks
        <<" before/after-write rollbacks and "<<ownership_cases<<" foreign-edit ownership cases passed for both 41-edit sound profiles.\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';return 1;
}
