#include "zone_info_table.hpp"
#include <iostream>
#include <map>
#include <string>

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
using Table=std::array<uintptr_t,zone_info::slots>;
size_t used(const Table& table) {return static_cast<size_t>(std::count_if(table.begin(),table.end(),[](uintptr_t v){return v!=0;}));}
size_t occurrences(const Table& table,uintptr_t value) {return static_cast<size_t>(std::count(table.begin(),table.end(),value));}

// Zone-info headers as the database stores them: a name pointer first.
struct Header {const char* name;uintptr_t count,items;};
uintptr_t address(Header& header) {return reinterpret_cast<uintptr_t>(&header);}

// The database links the first header of each name; later same-named loads
// are stored in their own pool slot as displaced entries. Unloading the linked
// zone first promotes a displaced entry into the linked header without a
// callback for the displaced slot (BO3's unload of an entry with a stash).
size_t ledger_sequences() {
    using zone_info::Ledger;
    using zone_info::header_name;
    size_t cases{};
    std::array<Header,16> pool{};
    const char* names[]{"core_mod","core_mod","core_mod","zm_mod","zm_mod","stock","zm_prototype"};
    for(size_t i=0;i<7;++i)pool[i].name=names[i];
    const auto core=address(pool[0]),core_b=address(pool[1]),core_c=address(pool[2]),zm=address(pool[3]),zm_b=address(pool[4]),
        stock=address(pool[5]),map=address(pool[6]);
    auto name=[](uintptr_t header){return header_name(header);};
    {   // Repeated stack loads and unloads in both unload orders never grow the table.
        Table table{};table[0]=stock;Ledger ledger;ledger.seed(table.data(),name);
        for(int round=0;round<40;++round) {
            check(ledger.added(table.data(),core,"core_mod")==Ledger::Added::inserted,"First core info inserted");
            check(ledger.added(table.data(),core,"core_mod")==Ledger::Added::shared,"Duplicate core info shared");
            check(ledger.added(table.data(),core,"core_mod")==Ledger::Added::shared,"Third core info shared");
            check(ledger.added(table.data(),zm,"zm_mod")==Ledger::Added::inserted && ledger.added(table.data(),zm,"zm_mod")==Ledger::Added::shared,"Zombies infos");
            check(used(table)==3 && occurrences(table,core)==1 && ledger.holders(core)==3,"One slot per linked info");
            if(round%2) {
                // Displaced duplicates freed with their own pool headers, then the linked headers.
                ledger.removed(table.data(),core_c,name(core_c));ledger.removed(table.data(),core_b,name(core_b));
                check(occurrences(table,core)==1 && ledger.holders(core)==1,"Displaced duplicates release their hold by name");
                ledger.removed(table.data(),core,name(core));ledger.removed(table.data(),zm_b,name(zm_b));ledger.removed(table.data(),zm,name(zm));
            } else {
                // Linked header first: each promotion keeps it loaded until the last holder.
                ledger.removed(table.data(),core,name(core));
                check(occurrences(table,core)==1,"Promoted duplicate keeps the linked info in the table");
                ledger.removed(table.data(),core,name(core));
                check(occurrences(table,core)==1,"Second promotion keeps the linked info");
                ledger.removed(table.data(),core,name(core));
                ledger.removed(table.data(),zm,name(zm));ledger.removed(table.data(),zm,name(zm));
            }
            check(used(table)==1 && table[0]==stock && !ledger.holders(core) && !ledger.holders(zm) && ledger.names()==1,"Unload clears every info slot");
            ++cases;
        }
        check(ledger.added(table.data(),map,"zm_prototype")==Ledger::Added::inserted && occurrences(table,map)==1,"Map info inserted");
        ledger.removed(table.data(),map,name(map));check(!occurrences(table,map),"Map info removed");
        ++cases;
    }
    {   // Mixed order: a displaced duplicate freed after a promotion still releases one hold.
        Table table{};Ledger ledger;
        for(int i=0;i<3;++i)ledger.added(table.data(),core,"core_mod");
        ledger.removed(table.data(),core,name(core));     // linked zone unloads, core_b promoted
        ledger.removed(table.data(),core_c,name(core_c)); // displaced core_c unloads
        check(occurrences(table,core)==1 && ledger.holders(core)==1,"Mixed order keeps the remaining holder");
        ledger.removed(table.data(),core,name(core));     // promoted core_b unloads
        check(!used(table) && !ledger.names(),"Mixed order clears the slot");
        ++cases;
    }
    {   // Seeded duplicates (loaded before activation) are counted and cleared together.
        Table table{};table[0]=stock;table[1]=core;table[2]=core;Ledger ledger;ledger.seed(table.data(),name);
        check(ledger.holders(core)==2,"Seed counts existing duplicate slots");
        check(ledger.added(table.data(),core,"core_mod")==Ledger::Added::shared && ledger.holders(core)==3,"Seeded info shared");
        ledger.removed(table.data(),core_b,name(core_b));ledger.removed(table.data(),core,name(core));
        check(occurrences(table,core)==2,"Held seeded info stays");
        ledger.removed(table.data(),core_c,name(core_c));
        check(!occurrences(table,core) && used(table)==1,"Last holder clears seeded duplicates");
        ledger.removed(table.data(),0x9999,{});check(used(table)==1,"Unknown header removes nothing");
        Table native=table;native[5]=0x7777;native[9]=0x7777;
        ledger.removed(native.data(),0x7777,{});check(!native[5] && native[9]==0x7777,"Untracked header keeps native first-match removal");
        cases+=2;
    }
    {   // A full table keeps the native drop; a present info is still shared.
        Table table{};std::array<Header,zone_info::slots> full{};std::array<std::string,zone_info::slots> labels{};
        for(size_t i=0;i<table.size();++i){labels[i]="zone"+std::to_string(i);full[i].name=labels[i].c_str();table[i]=address(full[i]);}
        Ledger ledger;ledger.seed(table.data(),name);
        check(ledger.added(table.data(),map,"zm_prototype")==Ledger::Added::full && !ledger.holders(map),"Full table drops a new info");
        Header dup{labels[3].c_str()};
        check(ledger.added(table.data(),table[3],labels[3])==Ledger::Added::shared && ledger.holders(table[3])==2,"Full table still shares a present info");
        ledger.removed(table.data(),map,name(map));check(used(table)==zone_info::slots,"Dropped info removal changes nothing");
        const auto third=table[3];
        ledger.removed(table.data(),address(dup),name(address(dup)));ledger.removed(table.data(),third,name(third));
        check(!table[3] && used(table)==zone_info::slots-1,"Shared info removed with its last holder");
        cases+=2;
    }
    return cases;
}

// Executable view of the two bridged handlers. Post-load passes the zone's
// stream copy (one reused buffer); the fake database copies it into a pool
// slot and links the first slot of each name.
struct Database {
    std::array<Header,64> pool{};size_t next{};
    std::map<std::string,uintptr_t,std::less<>> linked;
};
Database* database{};
void* __fastcall fake_add_asset(int type,void* stream) {
    check(type==zone_info::asset_type,"Native add receives the zone-info asset type");
    auto& slot=database->pool.at(database->next++);
    slot=*static_cast<Header*>(stream);
    auto& linked=database->linked[slot.name];
    if(!linked)linked=address(slot);
    return reinterpret_cast<void*>(linked);
}
}

int main() try {
    const auto sequences=ledger_sequences();
    size_t guards_checked{},refusals{},rollbacks{},foreign{},executions{};
    for(bool legacy:{false,true}) {
        auto* page=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        check(page!=nullptr,"Reserve fixture base");
        const auto base=reinterpret_cast<uintptr_t>(page);
        {
            zone_info::State state;
            check(state.prepare(base,legacy) && state.edits.size()==2,"Prepare zone-info component");
            check(!state.prepare(base,legacy),"Second preparation accepted");
            Memory memory;
            const auto& guards=legacy?zone_info::profile::guards_21201493:zone_info::profile::guards_24784313;
            const auto& bytes=legacy?zone_info::profile::guard_bytes_21201493:zone_info::profile::guard_bytes_24784313;
            for(const auto& guard:guards)memory.rows[guard.rva]={bytes.begin()+guard.offset,bytes.begin()+guard.offset+guard.size};
            for(const auto& edit:state.edits)check(memory.at(edit.rva,edit.size) && !memcmp(memory.at(edit.rva,edit.size),edit.original.data(),edit.size),
                "Edit lies inside its guarded native function");
            check(bytes[guards[0].offset+12]==0xb9 && bytes[guards[0].offset+13]==zone_info::asset_type,"Post-load routine adds the zone-info type");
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
                        "Partial zone-info patch did not roll back");++rollbacks;
                }
                weapon_patch::Transaction transaction;check(transaction.apply(state.edits,read,write),"Apply manifest");
                *memory.at(rva,1)^=0x80;const auto changed=*memory.at(rva,1);
                check(!transaction.restore(state.edits,read,write) && *memory.at(rva,1)==changed,"Rollback overwrote a foreign owner");
                memory.rows=baseline;++foreign;
            }

            // Activation seeds from the live table; run both bridges.
            Header stock{"stock"};Table table{};table[0]=address(stock);
            state.table=table.data();state.add_asset=&fake_add_asset;
            check(state.apply(absolute,read,write) && state.active.load(),"Activate zone-info component");
            check(!state.apply(absolute,read,write),"Second activation accepted");
            const auto target=[&](const weapon_patch::Edit& edit){int32_t delta{};memcpy(&delta,edit.replacement.data()+1,4);return base+edit.rva+5+static_cast<intptr_t>(delta);};
            const auto& release=state.edits[0];const auto& entry=state.edits[1];
            check(release.rva==zone_info::free_call_rva && entry.rva==zone_info::post_load_rva,"Edits in address order");
            check(entry.replacement[0]==0xe9 && entry.replacement[5]==0x90 && release.replacement[0]==0xe8,"Edit shapes");
            const auto post_load=reinterpret_cast<void(*)(uintptr_t*)>(target(entry));
            const auto free_callback=reinterpret_cast<void(*)(uintptr_t)>(target(release));
            const char* stack[]{"en_core_mod","core_mod","en_core_mod","core_mod","en_core_mod","core_mod","en_zm_mod","zm_mod"};
            for(int round=0;round<30;++round) {
                Database fresh;database=&fresh;
                Header stream{};uintptr_t slot{};
                for(const char* name:stack) {
                    stream.name=name;slot=reinterpret_cast<uintptr_t>(&stream);
                    post_load(&slot);
                    check(slot==fresh.linked[name],"Post-load stores the linked header");
                    ++executions;
                }
                check(used(table)==5,"Eight same-named infos occupy four slots");
                // Unload in load order: each zone frees its own pool slot.
                for(size_t i=0;i<fresh.next;++i){free_callback(address(fresh.pool[i]));++executions;}
                check(used(table)==1 && table[0]==address(stock),"Unload clears every shared slot");
            }
            check(state.restore(read,write) && !state.active.load() && memory.rows==baseline,"Startup rollback failed");
            zone_info::current.store(nullptr);
        }
        VirtualFree(page,0,MEM_RELEASE);
    }
    std::cout<<sequences<<" ledger sequences, "<<guards_checked<<" full-function guard mutations, "<<refusals<<" refusals, "<<rollbacks
        <<" rollbacks, "<<foreign<<" foreign-owner cases and "<<executions<<" bridged calls passed.\n";
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
