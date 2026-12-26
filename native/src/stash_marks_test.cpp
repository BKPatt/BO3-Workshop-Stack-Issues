#include "stash_marks.hpp"
#include <iostream>
#include <map>
#include <vector>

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

// Database entries as BO3 lays them out (32 bytes; index 0 is "none").
struct Entry {
    uint32_t type;uint32_t pad;uintptr_t header;
    uint8_t zone,in_use,flag12,orphan;uint32_t next,previous,stash;
};
static_assert(sizeof(Entry)==stash_marks::stride);
std::vector<Entry>* pool{};
uintptr_t marking_slot{};
std::vector<uintptr_t> visited;
void __fastcall fake_mark_asset() {visited.push_back(marking_slot);}
uintptr_t at(uint32_t index) {return reinterpret_cast<uintptr_t>(&pool->at(index));}
std::vector<uintptr_t> expect(std::initializer_list<uint32_t> indexes) {
    std::vector<uintptr_t> out;for(auto index:indexes)out.push_back(at(index));return out;
}
}

int main() try {
    size_t guards_checked{},refusals{},rollbacks{},foreign{},executions{};
    for(bool legacy:{false,true}) {
        auto* page=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        check(page!=nullptr,"Reserve fixture base");
        const auto base=reinterpret_cast<uintptr_t>(page);
        {
            stash_marks::State state;
            check(state.prepare(base,legacy) && state.edits.size()==1,"Prepare stash-mark component");
            check(!state.prepare(base,legacy),"Second preparation accepted");
            Memory memory;
            const auto& guards=legacy?stash_marks::profile::guards_21201493:stash_marks::profile::guards_24784313;
            const auto& bytes=legacy?stash_marks::profile::guard_bytes_21201493:stash_marks::profile::guard_bytes_24784313;
            for(const auto& guard:guards)memory.rows[guard.rva]={bytes.begin()+guard.offset,bytes.begin()+guard.offset+guard.size};
            const auto& edit=state.edits[0];
            check(edit.rva==stash_marks::edit_rva && memory.at(edit.rva,edit.size) &&
                !memcmp(memory.at(edit.rva,edit.size),edit.original.data(),edit.size),"Edit lies inside the guarded collector");
            // The replaced bytes are exactly the collector's orphan filter and the
            // marked-entry store; Mark_XAsset follows them.
            const unsigned char filter[]{0x80,0x7f,0x13,0x00,0x75,0x0c,0x48,0x89,0x3d};
            check(!memcmp(edit.original.data(),filter,sizeof(filter)),"Collector filter bytes");
            const auto* collector=bytes.data()+guards[0].offset;
            const auto at_rva=[&](uint32_t rva){return collector+(rva-stash_marks::collector_rva);};
            int32_t to_mark{};memcpy(&to_mark,at_rva(0x1421656)+1,4);
            check(*at_rva(0x1421656)==0xe8 && 0x142165b+to_mark==stash_marks::mark_rva,"Collector calls Mark_XAsset");
            int32_t to_global{};memcpy(&to_global,at_rva(0x142164f)+3,4);
            check(0x1421656+to_global==stash_marks::marking_rva,"Collector stores the marked entry global");
            int32_t to_entries{};memcpy(&to_entries,at_rva(0x1421626)+3,4);
            check(0x142162d+to_entries==stash_marks::entries_rva,"Collector indexes the entry pool");
            const unsigned char stash_link[]{0x8b,0x47,0x1c};
            check(!memcmp(at_rva(stash_marks::resume_rva),stash_link,sizeof(stash_link)),"Resume reads the stash link");
            check(edit.size==13 && stash_marks::edit_rva+edit.size==0x1421656,"Edit ends on the Mark_XAsset call");
            check(edit.replacement[8]==0xeb && stash_marks::edit_rva+10+edit.replacement[9]==stash_marks::resume_rva,"Bridge resumes at the stash step");
            const auto baseline=memory.rows;
            auto read=[&](uint32_t rva,void* out,size_t size){return memory.read(rva,out,size);};
            auto write=[&](uint32_t rva,const void* in,size_t size){return memory.write(rva,in,size);};
            auto absolute=[&](uintptr_t address,void* out,size_t size){return address>=base && address-base<=UINT32_MAX && read(static_cast<uint32_t>(address-base),out,size);};
            check(state.validate_guards(absolute),"Original native functions refused");
            for(const auto& guard:guards)for(uint32_t offset=0;offset<guard.size;++offset) {
                auto* byte=memory.at(guard.rva+offset,1);*byte^=0x80;
                check(!state.validate_guards(absolute) && state.failed_guard==guard.rva,"Changed native function accepted");
                *byte^=0x80;++guards_checked;
            }
            {
                *memory.at(edit.rva,1)^=1;size_t writes{};weapon_patch::Transaction refused;
                auto count_write=[&](uint32_t address,const void* in,size_t size){++writes;return write(address,in,size);};
                check(!refused.apply(state.edits,read,count_write) && !writes,"Changed site activated");
                memory.rows=baseline;++refusals;
                for(bool after:{false,true}) {
                    bool injected=false;weapon_patch::Transaction transaction;
                    auto fail=[&](uint32_t address,const void* in,size_t size) {
                        if(!injected){injected=true;if(after)write(address,in,size);return false;}
                        return write(address,in,size);
                    };
                    check(!transaction.apply(state.edits,read,fail) && transaction.rollback_ok && memory.rows==baseline,
                        "Failed stash-mark patch did not roll back");++rollbacks;
                }
                weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Apply manifest");
                *memory.at(edit.rva,1)^=0x80;const auto changed=*memory.at(edit.rva,1);
                check(!transaction.restore(state.edits,read,write) && *memory.at(edit.rva,1)==changed,"Rollback overwrote a foreign owner");
                memory.rows=baseline;++foreign;
            }

            // Run the bridge the way the collector calls it, over a fake entry pool.
            std::vector<Entry> entries(16);pool=&entries;
            state.entries=reinterpret_cast<uintptr_t>(entries.data());
            state.marking=&marking_slot;state.mark_asset=&fake_mark_asset;
            check(state.apply(absolute,read,write) && state.active.load(),"Activate stash-mark component");
            check(!state.apply(absolute,read,write),"Second activation accepted");
            int32_t delta{};memcpy(&delta,edit.replacement.data()+4,4);
            check(edit.replacement[0]==0x48 && edit.replacement[1]==0x8b && edit.replacement[2]==0xcf && edit.replacement[3]==0xe8,"mov rcx,rdi; call");
            const auto bridge=reinterpret_cast<void(__fastcall*)(uintptr_t)>(base+edit.rva+8+static_cast<intptr_t>(delta));
            auto run=[&](uint32_t index,uintptr_t before) {
                visited.clear();marking_slot=before;bridge(at(index));++executions;
            };
            auto live=[&](uint32_t index,uint8_t zone,uint8_t orphan,uint32_t stash) {
                entries[index]=Entry{};entries[index].zone=zone;entries[index].orphan=orphan;entries[index].stash=stash;
            };
            // Active entry without a stash: the native mark only.
            live(1,3,0,0);run(1,0x1234);
            check(visited==expect({1}) && marking_slot==at(1),"Active entry marked like the native collector");
            live(2,0,0,0);run(2,0x1234);check(visited==expect({2}),"Collector ignores the zone index");
            // Orphans are not marked.
            live(3,4,1,0);run(3,0x1234);check(visited.empty() && marking_slot==0x1234,"Orphan active entry skipped");
            // A stash chain: each non-orphan stashed revision is marked, in chain order.
            live(4,9,0,5);live(5,2,0,6);live(6,0,0,7);live(7,1,1,8);live(8,1,0,0);
            const auto before=state.stashed.load();run(4,0);
            check(visited==expect({4,5,6,8}) && marking_slot==at(4) && state.stashed.load()==before+3,"Stashed revisions marked with the native filter");
            // Stashed revisions are marked even when the active entry is an orphan.
            live(9,1,1,10);live(10,5,0,0);run(9,0x5678);
            check(visited==expect({10}) && marking_slot==0x5678,"Stash of an orphan marked; global kept");
            // A damaged (cyclic) chain stops at the limit.
            live(11,1,0,12);live(12,1,0,13);live(13,1,0,12);
            const auto cut=state.truncated.load();run(11,0);
            check(state.truncated.load()==cut+1 && visited.size()==1+stash_marks::chain_limit && visited.front()==at(11),"Cyclic chain bounded");
            check(state.restore(read,write) && !state.active.load() && memory.rows==baseline,"Startup rollback failed");
            stash_marks::current.store(nullptr);
        }
        VirtualFree(page,0,MEM_RELEASE);
    }
    std::cout<<guards_checked<<" guard mutations, "<<refusals<<" refusals, "<<rollbacks<<" rollbacks, "<<foreign
        <<" foreign-owner cases and "<<executions<<" bridged collector calls passed.\n";
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
