#include "page_budget.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}

void run() {
    namespace pb=page_budget;
    for(const auto& p:pb::profiles) {
        auto add=std::vector<unsigned char>(p.add_bytes.begin(),p.add_bytes.end());
        auto insert=std::vector<unsigned char>(p.insert_bytes.begin(),p.insert_bytes.end());
        auto index=std::vector<unsigned char>(pb::index_bytes.begin(),pb::index_bytes.end());
        auto commit=std::vector<unsigned char>(p.commit_bytes.begin(),p.commit_bytes.end());
        check(pb::verified(p,add.data(),insert.data(),index.data(),commit.data()),"Captured routines verify and resolve to the page table, counter and lock");
        for(auto* code:{&add,&insert,&index,&commit})
            for(size_t i=0;i<code->size();++i) {
                (*code)[i]^=0x40;
                check(!pb::verified(p,add.data(),insert.data(),index.data(),commit.data()),"Any changed byte is refused");
                (*code)[i]^=0x40;
            }
    }
    // Each build's bytes only verify at that build's addresses.
    const auto& current=pb::profiles[0];const auto& legacy=pb::profiles[1];
    check(!pb::verified(current,legacy.add_bytes.data(),legacy.insert_bytes.data(),pb::index_bytes.data(),legacy.commit_bytes.data()),
        "The other build's routines are refused");
    check(current.commit_bytes[0x31]==0x71 && legacy.commit_bytes[0x31]==0x71,"The commit takes lock 0x71");
    check(pb::lock_rva==0x17dcc700+0x71*40,"The lock is entry 0x71 of BO3's critical-section array");

    constexpr uint64_t plenty=64ull<<30;
    check(pb::pages_to_add(pb::target_free,81920,plenty)==0,"A full margin adds nothing");
    check(pb::pages_to_add(7657,81920,plenty)==28672,"The L1 frontend reload gets the missing pages in whole steps");
    check(pb::pages_to_add(0,pb::table_pages-1000,plenty)==1000,"Never past the table");
    check(pb::pages_to_add(0,pb::table_pages,plenty)==0,"A full table adds nothing");
    check(pb::pages_to_add(0,81920,pb::commit_headroom)==0,"No pages without commit headroom");
    check(pb::pages_to_add(0,81920,pb::commit_headroom+pb::step*pb::page_size*2+1)==pb::step*2,"Only pages the system can commit");
    std::cout<<"Page budget routines verify on both builds; top-ups stay within the table and commit.\n";
}

int main() {
    try {run();return 0;}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
