#include "presets.hpp"
#include <iostream>
#include <stdexcept>

using namespace presets;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() try {
    const auto root=std::filesystem::temp_directory_path()/("bo3stack_presets_test_"+std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(root);
    const auto path=root/"players"/"bo3_workshop_stack"/"presets.txt";
    Store store(path);
    check(store.list().ok && store.list().items.empty(),"Missing file is not an empty list");
    Preset draft;draft.mods={{"111","Weapons A"},{"222","Perks\tB"}};
    draft.mods[1].title="Perks B";
    draft.settings="222";draft.ranking="v2;weapons,222+111";
    auto saved=store.change("save","My Stack",draft);
    check(saved.ok && saved.selected=="1" && saved.items.size()==1,"Save failed");
    check(!store.change("save","My Stack",draft).ok,"Duplicate name accepted");
    auto reread=store.list();
    check(reread.ok && reread.items[0].name=="My Stack" && reread.items[0].settings=="222" &&
        reread.items[0].ranking=="v2;weapons,222+111" && reread.items[0].mods[1].title=="Perks B","Round trip lost data");
    // Invalid drafts are refused before any write.
    Preset bad=draft;bad.ranking="v2;weapons,999";
    check(!store.change("save","Other",bad).ok,"Ranking naming an absent mod accepted");
    bad=draft;bad.settings="999";
    check(!store.change("save","Other",bad).ok,"Settings mod outside the stack accepted");
    // Replace, rename, delete.
    Preset second=draft;second.mods={{"333","Map Pack"}};second.settings.clear();second.ranking="v2";
    check(store.change("replace","1",second).ok && store.list().items[0].mods.size()==1,"Replace failed");
    Preset renamed;renamed.name="Renamed";
    check(store.change("rename","1",renamed).ok && store.list().items[0].name=="Renamed","Rename failed");
    check(store.change("delete","1").ok && store.list().items.empty(),"Delete failed");
    check(!store.change("delete","1").ok,"Deleting a missing preset succeeded");
    // Older formats are read; their single-winner rules become rankings.
    const std::string v2=std::string(header_v2)+"4\t"+hex("Old")+"\t111:"+hex("A")+",222:"+hex("B")+"\tv1;c,weapons,222;a,23,61,111\n";
    const auto decoded=decode(v2);
    check(decoded && decoded->size()==1 && (*decoded)[0].ranking=="v2;weapons,222" && (*decoded)[0].settings.empty(),"Format 2 not read");
    const std::string v1=std::string(header_v1)+"2\t"+hex("Older")+"\t111:"+hex("A")+"\n";
    check(decode(v1) && decode(v1)->at(0).mods.size()==1,"Format 1 not read");
    // A damaged file is reported and preserved.
    {std::ofstream damaged(path,std::ios::binary);damaged<<"BO3STACK_PRESETS 3\nbroken";}
    check(!store.list().ok && !store.change("save","New",draft).ok,"Damaged file accepted");
    std::ifstream kept(path,std::ios::binary);std::string text((std::istreambuf_iterator<char>(kept)),{});
    check(text=="BO3STACK_PRESETS 3\nbroken","Damaged file was overwritten");
    kept.close();
    std::filesystem::remove_all(root);
    std::cout<<"Presets passed save/replace/rename/delete, validation, format 1-2 migration and damaged-file preservation.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
