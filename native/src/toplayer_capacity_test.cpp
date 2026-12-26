#include <windows.h>
#include "toplayer_capacity.hpp"
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace toplayer_capacity;
namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::map<uint64_t,std::string> names;
uint64_t named(const std::string& text){const auto id=names.size()+1;names[id]=text;return id;}
std::string name_of(uint64_t id){const auto found=names.find(id);return found==names.end()?std::string():found->second;}
// The inspected playerStateFields: 513 entries; privateClientFields[0..4] at
// 177..181 and clientFields[0..3] at 182..185, nothing at 0x7b8.
std::vector<NetField> player_state() {
    std::vector<NetField> table;
    for(int i=0;i<504;++i)table.push_back({named("field"+std::to_string(i)),i<177?i*4:0x800+i*8,4,16,0});
    for(int i=0;i<5;++i)table.insert(table.begin()+177+i,NetField{named("privateClientFields["+std::to_string(i)+"]"),int32_t(word_offsets[size_t(i)]),4,32,0});
    for(int i=0;i<4;++i)table.insert(table.begin()+182+i,NetField{named("clientFields["+std::to_string(i)+"]"),int32_t(allplayers_offsets[size_t(i)]),4,32,0});
    return table;
}
// Runs the thunk as the change check calls it: r14 = set stride, rcx/rdx =
// old/new state + 0x794, r8 = byte count.
using Wrapper=int(*)(const void*,const void*,size_t,uint64_t);
}
int main() try {
    const auto spare=named("clientFields[4]");
    const auto base=player_state();
    check(base.size()==native_count,"Fixture size");
    const auto grown=extended(base,spare,name_of);
    check(grown && grown->size()==native_count+1 && std::equal(base.begin(),base.end(),grown->begin(),
        [](const NetField& a,const NetField& b){return a.name==b.name && a.offset==b.offset && a.bits==b.bits;}),
        "Native player-state fields were not kept in order");
    check(grown->back().name==spare && grown->back().offset==0x7b8 && grown->back().size==4 && grown->back().bits==32 && !grown->back().hints,
        "Spare word was not appended");
    // Refusals: another count, a field over the spare word, missing, renamed
    // or narrow toplayer/allplayers words, a duplicate, a wrong spare name.
    auto longer=base;longer.push_back({named("extra"),0x9000,4,8,0});
    check(!extended(longer,spare,name_of),"Changed field count accepted");
    auto overlap=base;overlap[10]={named("over"),0x7b6,4,32,0};
    check(!extended(overlap,spare,name_of),"Field over the spare word accepted");
    auto missing=base;missing[179].offset=0x9100;
    check(!extended(missing,spare,name_of),"Missing toplayer word accepted");
    auto renamed=base;renamed[180].name=named("privateClientFields[9]");
    check(!extended(renamed,spare,name_of),"Renamed toplayer word accepted");
    auto narrow=base;narrow[183].bits=16;
    check(!extended(narrow,spare,name_of),"Narrow allplayers word accepted");
    auto duplicate=base;duplicate[20]=duplicate[178];
    check(!extended(duplicate,spare,name_of),"Duplicate toplayer word accepted");
    check(!extended(base,named("clientFields[5]"),name_of) && !extended(base,0,name_of),"Wrong spare name accepted");
    // Registry: only an untouched five-word native set is widened, and owned
    // arrays never sit behind the hunk free's marker.
    std::array<Word,native_words> native{};
    for(uint32_t i=0;i<native_words;++i)native[i]={0,word_offsets[i]};
    check(native_set(5,native),"Native set refused");
    check(!native_set(6,native),"Already widened set accepted");
    auto used=native;used[1].used=9;
    check(!native_set(5,used),"Set with registered fields accepted");
    const auto wide=widened();
    check(wide[5].offset==0x7b8 && !wide[5].used && wide[4].offset==0x7a4,"Widened set is wrong");
    scriptmover_capacity::OwnedWords<words> owned;owned.reset(wide);
    check(owned.header && *reinterpret_cast<const uint32_t*>(owned.header)!=0xdeadbeef &&
          reinterpret_cast<const unsigned char*>(owned.words.data())-reinterpret_cast<const unsigned char*>(&owned)==8,"Owned words header is wrong");
    // Both builds: memcmp displacement only.
    check(memcmp_rva(check_bytes(true))==0x2bc8990 && memcmp_rva(check_bytes(false))==0x2bc82d0,"Change-check call targets are wrong");
    auto bytes=check_bytes(true);
    check(!std::equal(bytes.begin(),bytes.end(),check_bytes(false).begin()) &&
          std::equal(bytes.begin(),bytes.begin()+call_offset+1,check_bytes(false).begin()),"Builds differ outside the call");
    // Execute the thunk with the CRT memcmp.
    const auto thunk=check_thunk(reinterpret_cast<uint64_t>(&std::memcmp));
    auto* code=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1000,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    check(code!=nullptr,"No executable test memory");
    std::memcpy(code+0x100,thunk.data(),thunk.size());
    const unsigned char wrapper[]{0x41,0x56, 0x4d,0x8b,0xf1, 0x48,0xb8,0,0,0,0,0,0,0,0, 0xff,0xd0, 0x41,0x5e, 0xc3};
    std::memcpy(code,wrapper,sizeof(wrapper));
    const auto target=reinterpret_cast<uint64_t>(code+0x100);std::memcpy(code+7,&target,8);
    FlushInstructionCache(GetCurrentProcess(),code,0x1000);
    const auto run=reinterpret_cast<Wrapper>(code);
    std::array<unsigned char,0x800> before{},after{};
    const auto call=[&](uint64_t stride){return run(before.data()+0x794,after.data()+0x794,words*4,stride);};
    constexpr uint64_t toplayer=uint64_t{bank}*0x4018,other=8*0x4018;
    check(call(toplayer)==0,"Equal toplayer words reported changed");
    after[0x7b9]=1;
    check(call(toplayer)!=0,"Changed spare word not reported");
    check(call(other)==0,"Spare word compared for another set");
    after[0x7b9]=0;after[0x79c]=4;
    check(call(toplayer)!=0 && call(other)!=0,"Changed native word not reported");
    // Actor set: the spare union word is compared, and only the five
    // adjacent words reach memcmp even when the registry reports six.
    after[0x79c]=0;
    constexpr uint64_t actor=uint64_t{actor_capacity::bank}*0x4018;
    std::array<unsigned char,0x200> old_state{},new_state{};
    const auto actor_call=[&](uint64_t stride){return run(old_state.data()+0xbc,new_state.data()+0xbc,actor_capacity::words*4,stride);};
    check(actor_call(actor)==0,"Equal actor words reported changed");
    new_state[0x99]=1;
    check(actor_call(actor)!=0,"Changed actor spare word not reported");
    check(actor_call(other)==0,"Actor spare word compared for another set");
    new_state[0x99]=0;new_state[0xd1]=1;
    check(actor_call(actor)==0 && actor_call(other)!=0,"Actor comparison read past its five adjacent words");
    new_state[0xd1]=0;new_state[0xcd]=1;
    check(actor_call(actor)!=0,"Changed native actor word not reported");
    {
        using scriptmover_capacity::NetField;
        const auto name_of_actor=[](uint64_t id)->std::string {
            if(id>=1 && id<=5)return scriptmover_capacity::field_name(int(id-1));
            return id==18?"lerp.u.anonymous.data[18]":id==19?"lerp.u.anonymous.data[19]":"other";
        };
        std::vector<NetField> table{{1,0xc4,4,32,0},{2,0xc8,4,32,0},{3,0xcc,4,32,0},{4,0xd0,4,32,0},{5,0xd4,4,32,0},{18,0xa0,4,32,1},{19,0xa4,4,32,1},{99,0x95,1,8,0}};
        check(actor_capacity::sends_spare(table,name_of_actor),"Inspected actor table refused");
        auto changed=table;changed[5].name=19;check(!actor_capacity::sends_spare(changed,name_of_actor),"Named actor spare word accepted");
        changed=table;changed[5].bits=16;check(!actor_capacity::sends_spare(changed,name_of_actor),"Narrow actor spare word accepted");
        changed=table;changed.erase(changed.begin()+5);check(!actor_capacity::sends_spare(changed,name_of_actor),"Unsent actor spare word accepted");
        changed=table;changed.push_back({99,0xa2,2,16,0});check(!actor_capacity::sends_spare(changed,name_of_actor),"Overlapped actor spare word accepted");
        changed=table;changed.erase(changed.begin()+4);check(!actor_capacity::sends_spare(changed,name_of_actor),"Missing actor word accepted");
        const auto wide_actor=actor_capacity::widened();
        std::array<scriptmover_capacity::Word,5> native{};for(uint32_t i=0;i<5;++i)native[i]={0,actor_capacity::word_offsets[i]};
        check(wide_actor[5].offset==0x98 && actor_capacity::native_set(5,native) && !actor_capacity::native_set(4,native),"Actor set shape is wrong");
        native[2].used=1;check(!actor_capacity::native_set(5,native),"Used actor set accepted");
    }
    VirtualFree(code,0,MEM_RELEASE);
    std::cout<<"Toplayer clientfields grow to 192 bits only over the inspected native tables; the change check sees the spare word.\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
