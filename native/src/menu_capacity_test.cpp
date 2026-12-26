#include "menu_capacity.hpp"
#include <cstdio>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}

// Emulated by dev/verify-menu-capacity.py with this image and far storage.
constexpr uintptr_t emit_image=0x140000000;
constexpr uintptr_t emit_storage=0x00007f1200000000;

int main(int argc,char** argv) try {
    if(argc==2 && std::string_view(argv[1])=="--emit") {
        menu_capacity::State state;
        state.storage=reinterpret_cast<unsigned char*>(emit_storage);
        for(const auto& site:menu_capacity::relocations) {
            const auto stub=state.stub(emit_image,site);
            check(stub.has_value(),"Stub not built");
            std::printf("%x %d %x ",site.rva,site.relative?1:0,site.storage_offset);
            for(const auto b:site.original)std::printf("%02x",b);
            std::printf(" ");
            for(const auto b:stub->code)std::printf("%02x",b);
            std::printf("\n");
        }
        state.storage=nullptr;
        return 0;
    }
    const auto image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    menu_capacity::State state;
    check(state.prepare(image,false),state.failure?state.failure:"Prepare failed");
    check(state.edits.size()==menu_capacity::edit_count && menu_capacity::edit_count==22,"Edit count changed");
    check(weapon_patch::Transaction::valid(state.edits),"Overlapping edits");
    size_t calls=0;
    for(const auto& edit:state.edits) if(edit.replacement[0]==0xe8 && edit.size==7) {
        ++calls;
        check(edit.replacement[5]==0x90 && edit.replacement[6]==0x90,"Call site not padded with NOPs");
    }
    check(calls==std::size(menu_capacity::relocations),"Not every row access became a stub call");
    // Storage is far-capable and keeps the instance stride.
    check(state.storage && reinterpret_cast<uintptr_t>(state.rows(1))-reinterpret_cast<uintptr_t>(state.rows(0))==menu_capacity::bank_stride,
        "Instance stride not kept");

    // Fake native memory holding the original bytes at every guarded address.
    std::map<uintptr_t,unsigned char> memory;
    const auto put=[&](uintptr_t rva,const unsigned char* bytes,size_t size){for(size_t i=0;i<size;++i)memory[rva+i]=bytes[i];};
    for(const auto& edit:state.edits)put(edit.rva,edit.original.data(),edit.size);
    constexpr unsigned char getter[]{0x48,0x63,0xc1,0x48,0x63,0xca},count[]{0x41,0xbc,0x80,0,0,0};
    put(0xa7de0,getter,sizeof(getter));put(0xa7209,count,sizeof(count));
    menu_capacity::Row native_rows[2][menu_capacity::original_slots]{};
    std::snprintf(native_rows[0][1].name,sizeof(native_rows[0][1].name),"server_menu");
    std::snprintf(native_rows[1][63].name,sizeof(native_rows[1][63].name),"client_menu");
    native_rows[1][63].references=2;
    auto read=[&](uintptr_t rva,void* out,size_t size) {
        for(unsigned bank=0;bank<2;++bank) {
            const auto start=menu_capacity::original_menus+bank*menu_capacity::bank_stride;
            if(rva==start && size==sizeof(native_rows[bank])){memcpy(out,native_rows[bank],size);return true;}
        }
        for(size_t i=0;i<size;++i) {
            const auto found=memory.find(rva+i);
            if(found==memory.end())return false;
            static_cast<unsigned char*>(out)[i]=found->second;
        }
        return true;
    };
    check(state.supported(read),"Original bytes not accepted");
    memory[0xa7de0]^=0xff;
    check(!state.supported(read),"Changed getter entry accepted");
    memory[0xa7de0]^=0xff;
    memory[0x195f1c6+2]=0x40;
    check(!state.supported(read),"Changed command bound accepted");
    memory[0x195f1c6+2]=0x3f;
    memset(state.rows(0)+100,0x5a,sizeof(menu_capacity::Row));
    check(state.capture(read),"Capture failed");
    check(!strcmp(state.rows(0)[1].name,"server_menu") && !strcmp(state.rows(1)[63].name,"client_menu") &&
        state.rows(1)[63].references==2,"Native rows not migrated");
    check(state.rows(0)[100].name[0]==0,"Stale rows beyond the native prefix kept on retry");
    state.reset(1);
    check(state.rows(1)[63].references==2,"Inactive expansion reset its rows");
    state.active=true;
    state.reset(1);
    check(state.rows(1)[63].references==0 && !strcmp(state.rows(0)[1].name,"server_menu"),"Reset did not clear exactly its instance");

    // The original rows follow the far rows for the native ID range only.
    using menu_capacity::Row;
    std::vector<unsigned char> original(menu_capacity::bank_stride+(menu_capacity::original_slots+1)*sizeof(Row),0xcc);
    state.native_rows=original.data();
    std::snprintf(state.rows(1)[20].name,sizeof(Row::name),"StartMenu_Main");state.rows(1)[20].references=1;
    std::snprintf(state.rows(1)[64].name,sizeof(Row::name),"overflow_menu");
    state.mirror(1);
    const auto* mirrored=reinterpret_cast<const Row*>(original.data()+menu_capacity::bank_stride);
    check(!strcmp(mirrored[20].name,"StartMenu_Main") && mirrored[20].references==1 && mirrored[63].name[0]==0,"Native range not mirrored");
    check(original[menu_capacity::bank_stride+64*sizeof(Row)]==0xcc,"Mirror wrote past the native range");
    check(original[0]==0xcc,"Mirror touched the other instance");
    state.mirror(2);state.mirror(-1);
    state.active=false;state.rows(1)[20].references=7;state.mirror(1);
    check(mirrored[20].references==1,"Inactive expansion mirrored");
    state.native_rows=nullptr;
    std::cout<<"Menu capacity passed 22 coordinated edits, far stubs, guards, migration, per-instance reset and native-range mirroring.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
