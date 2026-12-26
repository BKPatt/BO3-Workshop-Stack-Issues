#include "scriptmover_capacity.hpp"
#include <iostream>
#include <map>
#include <stdexcept>

using namespace scriptmover_capacity;
namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::map<uint64_t,std::string> names;
uint64_t named(const std::string& text){const auto id=names.size()+1;names[id]=text;return id;}
std::string name_of(uint64_t id){const auto found=names.find(id);return found==names.end()?std::string():found->second;}
// The inspected layouts: scriptmover sends words 0..3 among 120 fields, the
// actor table sends word 4.
std::vector<NetField> scriptmover() {
    std::vector<NetField> table;
    for(int i=0;i<116;++i)table.push_back({named("field"+std::to_string(i)),0x10+i*4 < 0xc4?0x10+i*4:0x100+i*4,4,16,0});
    for(int i=0;i<4;++i)table.insert(table.begin()+42+i,NetField{named(field_name(i)),state_offsets[size_t(i)],4,32,0});
    return table;
}
std::vector<NetField> actor() {
    auto table=scriptmover();
    table.insert(table.begin()+46,NetField{named(field_name(4)),state_offsets[4],4,32,0});
    return table;
}
}
int main() try {
    const auto base=scriptmover(),actors=actor();
    const auto grown=extended(base,actors,name_of);
    check(grown && grown->size()==121 && std::equal(base.begin(),base.end(),grown->begin(),
        [](const NetField& a,const NetField& b){return a.name==b.name && a.offset==b.offset && a.bits==b.bits;}),
        "Native scriptmover fields were not kept in order");
    check(name_of(grown->back().name)==field_name(4) && grown->back().offset==0xd4 && grown->back().bits==32,"Fifth word was not appended");
    // Refusals: a scriptmover field over the fifth word, a missing or renamed
    // native word, a duplicate or absent actor entry.
    auto overlap=base;overlap.push_back({named("lerp.u.mover.extra"),0xd2,4,32,0});
    check(!extended(overlap,actors,name_of),"Overlapping scriptmover field accepted");
    auto missing=base;missing.erase(missing.begin()+43);
    check(!extended(missing,actors,name_of),"Missing native word accepted");
    auto renamed=base;renamed[44].name=named("lerp.clientFields[9]");
    check(!extended(renamed,actors,name_of),"Renamed native word accepted");
    auto duplicate=actors;duplicate.push_back(duplicate[46]);
    check(!extended(base,duplicate,name_of),"Duplicate actor word accepted");
    check(!extended(base,base,name_of),"Actor table without the fifth word accepted");
    auto narrow=actors;narrow[46].bits=16;
    check(!extended(base,narrow,name_of),"Narrow fifth word accepted");
    // Registry: only an untouched four-word native set is widened.
    std::array<Word,native_words> native{};
    for(uint32_t i=0;i<native_words;++i)native[i]={0,word_offsets[i]};
    check(native_set(4,native),"Native set refused");
    check(!native_set(5,native),"Already widened set accepted");
    auto used=native;used[2].used=3;
    check(!native_set(4,used),"Set with registered fields accepted");
    auto moved=native;moved[1].offset=0xd0;
    check(!native_set(4,moved),"Changed word offsets accepted");
    const auto wide=widened();
    check(wide[4].offset==0xcc && wide[4].used==0 && wide[3].offset==native[3].offset,"Widened set is wrong");
    for(uint32_t i=0;i<words;++i)check(state_offsets[i]-int32_t(word_offsets[i])==8,"Word and state offsets disagree");
    std::vector<std::pair<std::string,int32_t>> lookup;
    for(uint32_t i=0;i<words;++i)lookup.emplace_back("clientFields["+std::to_string(i)+"]",int32_t(word_offsets[i]));
    check(word_table(lookup),"Native word table refused");
    lookup[4].second=0xd0;check(!word_table(lookup),"Changed word table accepted");
    lookup.pop_back();check(!word_table(lookup),"Short word table accepted");
    std::cout<<"Scriptmover clientfields grow to 160 bits only over the inspected native tables.\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
