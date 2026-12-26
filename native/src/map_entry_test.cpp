#include "map_entry.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
void put(std::vector<unsigned char>& bytes,size_t at,uint32_t value) {memcpy(bytes.data()+at,&value,4);}
int main(int argc,char** argv) {
    try {
        const std::string name="scripts/zm/zm_castle.gsc";
        std::vector<unsigned char> bytes(73+name.size());
        const unsigned char magic[]{0x80,'G','S','C',13,10,0,0x1c};memcpy(bytes.data(),magic,8);
        for(size_t at=12;at<=44;at+=4)put(bytes,at,static_cast<uint32_t>(bytes.size()));
        put(bytes,52,72);put(bytes,68,0x20000);memcpy(bytes.data()+72,name.data(),name.size());
        check(map_entry::empty(bytes,name) && !map_entry::executable(bytes),"Empty compiled map source was not recognized");
        for(size_t i=0;i<bytes.size();++i) {
            auto changed=bytes;changed[i]^=1;check(!map_entry::empty(changed,name),"Changed source was treated as an empty map");
        }
        auto code=bytes;put(code,48,2);put(code,56,0x10000);
        check(!map_entry::empty(code,name) && map_entry::executable(code),"Executable no-op override was discarded");
        check(map_entry::shared_script("scripts/zm/_zm.gsc") &&
            map_entry::shared_script("scripts/zm/gametypes/zclassic.csc") &&
            !map_entry::shared_script("scripts/shared/ai/zombie.gsc") &&
            !map_entry::shared_script("scripts/zm/_zm_weapons.gsh"),
            "Zombie framework scope classification changed");
        check(map_entry::provider_scope("scripts/zm/_zm.gsc","map-provider","map-provider") &&
            !map_entry::provider_scope("scripts/zm/_zm.gsc","map-provider","other") &&
            !map_entry::provider_scope("scripts/shared/ui.gsc","map-provider","map-provider"),
            "Map provider scope accepted an unrelated provider or script namespace");
        check(map_entry::matching_map("zm_castle","en_zm_castle_patch",name) &&
            map_entry::matching_map("zm_future","zm_future","scripts/zm/zm_future.csc"),"Map recognition depends on a particular mod or map");
        for(const auto zone:{"zm_common","core_mod","mm123_zm_mod","zm_other"})
            check(!map_entry::matching_map("zm_castle",zone,name),"Unrelated zone received map precedence");
        check(!map_entry::matching_map("zm_castle","zm_castle","scripts/zm/_zm_system.gsc") &&
            !map_entry::matching_map("zm_mod","zm_mod","scripts/zm/zm_mod.gsc") &&
            !map_entry::matching_map("","zm_castle",name),"Disabled system or unselected map was restored");
        if(argc>1) {
            const auto read=[](const std::filesystem::path& path) {std::ifstream f(path,std::ios::binary);return std::vector<unsigned char>((std::istreambuf_iterator<char>(f)),{});};
            const auto root=std::filesystem::path(argv[1]);
            check(read(root/"mm3596966808_zm_mod.bin")==bytes,"Captured empty source differs from validated layout");
            const auto stock=read(root/"zm_castle_patch.bin");
            check(!map_entry::empty(stock,name) && map_entry::executable(stock),"Captured executable map source rejected");
        }
        std::cout<<"Empty map entry recognition, all-byte mutations, native map ownership and real script preservation passed\n";return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
