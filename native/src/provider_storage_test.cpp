#include "provider_storage.hpp"
#include <iostream>
#include <map>
#include <stdexcept>

void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}

// Sparse process memory for the DDL reader.
struct Memory {
    std::map<uint64_t,std::vector<uint8_t>> regions;
    void put(uint64_t address,std::vector<uint8_t> bytes){regions[address]=std::move(bytes);}
    void text(uint64_t address,std::string_view value) {
        std::vector<uint8_t> bytes(value.begin(),value.end());bytes.resize(value.size()+64,0);put(address,std::move(bytes));
    }
    bool read(uint64_t address,void* out,size_t size) const {
        auto it=regions.upper_bound(address);
        if(it==regions.begin())return false;
        --it;
        if(address<it->first || address-it->first+size>it->second.size())return false;
        std::memcpy(out,it->second.data()+(address-it->first),size);
        return true;
    }
};
template<class T> void store(std::vector<uint8_t>& bytes,size_t at,T value){std::memcpy(bytes.data()+at,&value,sizeof(T));}
struct Field {const char* name;uint32_t bits,offset,type,external;};

constexpr uint32_t buffer_size=64,header=13,version=8,checksum=0xc14b0dd1;
// root: loadoutversion (32 bits) then the loadout list. The list holds
// game data (gobblegum packs, equipped pack) around class data.
const std::vector<Field> root_fields{{"loadoutversion",32,0,3,0},{"cacloadouts",152,32,8,1}};
const std::vector<Field> list_fields{{"heroweapon",8,0,0,0},{"killstreak1",8,8,0,0},{"bubblegumpack",64,16,8,2},
    {"customclass",64,80,8,2},{"equippedbubblegumpack",8,144,3,0}};

Memory ddl(const std::vector<Field>& list=list_fields,std::string_view name=provider_storage::ddl_name,uint32_t header_bits=header*8) {
    Memory memory;
    uint64_t strings=0x9000;
    const auto string=[&](std::string_view value){const auto at=strings;memory.text(at,value);strings+=0x100;return at;};
    const auto members=[&](uint64_t at,const std::vector<Field>& fields) {
        std::vector<uint8_t> raw(fields.size()*0x48);
        for(size_t i=0;i<fields.size();++i) {
            store<uint64_t>(raw,i*0x48,string(fields[i].name));
            store<uint32_t>(raw,i*0x48+0x18,fields[i].bits);store<uint32_t>(raw,i*0x48+0x20,fields[i].offset);
            store<uint32_t>(raw,i*0x48+0x24,fields[i].type);store<uint32_t>(raw,i*0x48+0x28,fields[i].external);
        }
        memory.put(at,std::move(raw));
    };
    members(0x3000,root_fields);members(0x4000,list);members(0x5000,{{"primary",8,0,0,0},{"secondary",24,8,0,0}});
    std::vector<uint8_t> structs(3*0x38);
    const std::array<std::tuple<const char*,uint32_t,uint32_t,uint64_t>,3> table{{
        {"root",184,static_cast<uint32_t>(root_fields.size()),0x3000},{"cacloadoutlistzm_s",152,static_cast<uint32_t>(list.size()),0x4000},
        {"cacloadout_s",32,2,0x5000}}};
    for(size_t i=0;i<table.size();++i) {
        const auto& [label,bits,count,at]=table[i];
        store<uint64_t>(structs,i*0x38,string(label));store<uint32_t>(structs,i*0x38+8,bits);
        store<uint32_t>(structs,i*0x38+0xc,count);store<uint64_t>(structs,i*0x38+0x10,at);
    }
    memory.put(0x2000,std::move(structs));
    std::vector<uint8_t> def(0x50);
    store<uint64_t>(def,0,string(name));store<uint32_t>(def,8,version);store<uint32_t>(def,0xc,checksum);
    store<uint32_t>(def,0x18,header+23);store<uint64_t>(def,0x20,0x2000);store<uint32_t>(def,0x28,3);
    store<uint32_t>(def,0x48,header_bits);store<uint32_t>(def,0x4c,header);
    memory.put(0x1000,std::move(def));
    return memory;
}
std::optional<provider_storage::Layout> parse(const Memory& memory,std::string& reason) {
    return provider_storage::layout([&](uint64_t a,void* o,size_t s){return memory.read(a,o,s);},0x1000,buffer_size,reason);
}
std::vector<uint8_t> save(uint8_t fill) {
    std::vector<uint8_t> bytes(buffer_size,fill);
    store<uint32_t>(bytes,0,version);store<uint32_t>(bytes,header-4,checksum);
    return bytes;
}
// Byte offsets inside the save (header 13 bytes, list at root bit 32).
constexpr size_t hero=17,killstreak=18,gobblegum=19,customclass=27,equipped=35;

void run() {
    {
        std::vector<unsigned char> code(provider_storage::pattern_size(provider_storage::lookup_pattern));
        const auto pattern=provider_storage::lookup_pattern;
        for(size_t i=0;i<code.size();++i) {
            const auto token=pattern.substr(i*3,2);
            code[i]=token=="??"?0:static_cast<unsigned char>(std::stoi(std::string(token),nullptr,16));
        }
        const int32_t call=0x3620-0x1e,table=0x15674452;
        std::memcpy(code.data()+provider_storage::lookup_call,&call,4);std::memcpy(code.data()+provider_storage::lookup_table,&table,4);
        const auto targets=provider_storage::lookup_targets(code.data(),0x140000000);
        check(targets && targets->available==0x140000000+0x1a+4+call && targets->table==0x140000000+0x2a+4+table,
            "The lookup's call and table targets are decoded from the verified code");
        code[0x40]^=1;
        check(!provider_storage::lookup_targets(code.data(),0x140000000),"Changed lookup code is refused");
    }
    std::string reason;
    const auto layout=parse(ddl(),reason);
    check(layout && layout->header==header && layout->version==version && layout->checksum==checksum,"The loadout DDL is read");
    check(layout->private_bits==8+8+64,"Hero, killstreak and custom-class fields are class data");
    for(size_t byte=0;byte<buffer_size;++byte) {
        const bool own=byte==hero || byte==killstreak || (byte>=customclass && byte<customclass+8);
        check(layout->mask[byte]==(own?0xff:0),"Only class-data bytes are private; header, gobblegum and equipped-pack bytes are game data");
    }
    check(!parse(ddl(list_fields,"gamedata/ddl/other.ddl"),reason),"Another DDL is refused");
    check(!parse(ddl(list_fields,provider_storage::ddl_name,96),reason),"A changed header is refused");
    check(!parse(ddl({{"heroweapon",8,0,0,0},{"bubblegumpack",64,16,8,2}}),reason) && reason=="DDL custom classes missing",
        "A list without custom classes is refused");
    check(!parse(ddl({{"customclass",64,80,8,2},{"bubblegumpack",32,100,8,2}}),reason) && reason=="DDL class data overlaps game data",
        "Class data sharing bits with game data is refused");
    check(!parse(ddl({{"customclass",200,80,8,2}}),reason),"A field past its struct is refused");

    auto live=save(0x11);
    check(provider_storage::valid_file(live,*layout),"A save with the DDL's version and checksum is accepted");
    {
        auto wrong=live;wrong[header-1]^=1;
        check(!provider_storage::valid_file(wrong,*layout),"A different checksum is refused");
        check(!provider_storage::valid_file(std::span<const uint8_t>(live).first(buffer_size-1),*layout),"A different size is refused");
    }
    // The mod's own file: its class data 0x22, its own game data 0x33.
    auto own=save(0x33);
    own[hero]=0x22;own[killstreak]=0x22;for(size_t i=0;i<8;++i)own[customclass+i]=0x22;
    provider_storage::Entry entry;
    provider_storage::seed(entry,live,own,*layout);
    check(entry.buffer[customclass]==0x22 && entry.buffer[hero]==0x22,"The copy takes the mod's class data from its file");
    check(entry.buffer[gobblegum]==0x11 && entry.buffer[equipped]==0x11,"The copy takes game data from the live save");

    // A class-data write stays private.
    entry.buffer[customclass+1]=0x44;
    check(!provider_storage::exchange(entry,live.data(),*layout) && live[customclass+1]==0x11,"Class data never reach the live save");
    // A game-data write through the copy reaches the live save.
    entry.buffer[gobblegum]=0x55;
    check(provider_storage::exchange(entry,live.data(),*layout) && live[gobblegum]==0x55,"Game data written through the copy reach the live save");
    // A live game-data change reaches the copy; class data stay the mod's.
    live[equipped]=0x66;live[customclass]=0x77;
    check(!provider_storage::exchange(entry,live.data(),*layout),"A live change alone leaves the live save untouched");
    check(entry.buffer[equipped]==0x66 && entry.buffer[customclass]==0x22,"Live game data reach the copy; its class data stay");
    // Different bits of one byte, changed on both sides, both survive.
    entry.buffer[gobblegum]=0x57;live[gobblegum]=0xd5;
    provider_storage::exchange(entry,live.data(),*layout);
    check(live[gobblegum]==0xd7 && entry.buffer[gobblegum]==0xd7,"Bit-level changes on both sides merge");

    const auto file=provider_storage::compose(entry,*layout);
    check(file[customclass+1]==0x44 && file[customclass]==0x22,"The saved file holds the mod's current class data");
    check(file[gobblegum]==0x33 && file[equipped]==0x33 && file[0]==version,"The saved file keeps the mod's own game data and header");

    {
        const std::filesystem::path players="C:/Game/players";
        check(provider_storage::folder(players,"C:\\Steam\\steamapps\\workshop\\content\\311210\\2602139181","2602139181")==players/"311210"/"2602139181",
            "A Workshop item saves under players/311210/<id>");
        check(provider_storage::folder(players,"C:/Game/mods/my_mod/","my_mod")==players/"mods"/"my_mod","A local mod saves under players/mods/<folder>");
        check(provider_storage::folder(players,"C:/Steam/steamapps/workshop/content/311210/123","456").empty(),"A mismatched id is refused");
        check(provider_storage::folder(players,"C:/elsewhere/thing","thing").empty(),"An unknown content folder is refused");
        check(provider_storage::folder(players,"C:/Game/mods/..","..").empty(),"Dot folders are refused");
    }
    {
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH,temp);
        const auto folder=std::filesystem::path(temp)/("bo3_storage_test_"+std::to_string(GetCurrentProcessId()));
        const auto path=folder/"311210"/"1"/provider_storage::file_name(0);
        check(path.filename()=="loadouts_zm_offline_0.cgp","Save files follow BO3's names");
        check(provider_storage::write_file(path,file),"A save is written, creating its folder");
        const auto back=provider_storage::read_file(path,buffer_size);
        check(back && *back==file,"A written save reads back");
        check(!provider_storage::read_file(path,buffer_size+1),"A save of another size is not read");
        auto changed=file;changed[customclass]=0x99;
        check(provider_storage::write_file(path,changed) && provider_storage::read_file(path,buffer_size)==changed,"A save is replaced");
        size_t files=0;
        for(const auto& item:std::filesystem::directory_iterator(path.parent_path())){(void)item;++files;}
        check(files==1,"No temporary file is left behind");
        std::error_code ec;
        std::filesystem::remove_all(folder,ec);
    }
    check(provider_storage::uses_storage("..SetClassItem..") && provider_storage::uses_storage("saveLoadout") &&
        provider_storage::uses_storage("StorageGetBuffer") && !provider_storage::uses_storage("GetObjectiveName"),
        "Modules naming a storage call are recognized");
}

int main() {
    try {run();}
    catch(const std::exception& error){std::cerr<<"FAILED: "<<error.what()<<"\n";return 1;}
    std::cout<<"provider storage tests passed\n";
    return 0;
}
