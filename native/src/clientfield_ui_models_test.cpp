#include "clientfield_ui_models.hpp"
#include <stdexcept>

using namespace clientfield_ui_models;
void check(bool value) {if(!value)throw std::runtime_error("Clientfield UI model regression");}
Field field(uint32_t name,uint32_t bits=3,uint32_t version=1) {
    Field result{};result.name=name;result.bank=bank;result.bits=bits;result.version=version;result.type=2;
    return result;
}
int main() {
    // Only server fields the client lacks are declared, in server order.
    const std::vector server{field(10),field(11),field(12,7),field(13)};
    auto added=missing(server,{11,13});
    check(added.size()==2 && added[0].name==10 && added[1].name==12 && added[1].bits==7 && added[1].type==2);
    check(missing(server,{10,11,12,13}).empty());
    check(client_only(server,{10,99,98})==2);
    check(client_only(server,{})==0);
    // Client-only declarations are dropped; the rest keep their order.
    check(without_client_only(server,{10,99,13,98})==std::vector<bool>{true,false,true,false});
    check(without_client_only(server,{}).empty());
    // Other banks: client-only declarations are dropped and missing server
    // definitions declared, only when that makes the bank's names exactly
    // the server's.
    auto script=[](uint32_t name,uint8_t server_bank=0){auto result=field(name);result.bank=server_bank;result.type=0;return result;};
    auto dropped=reconcile({script(1),script(2),script(3)},{4,1,2,5,3},0);
    check(dropped && dropped->kept==std::vector<bool>{false,true,true,false,true} && dropped->added.empty());
    check(!reconcile({script(1),script(2),script(3)},{1,2,3},0));
    // Basic 18-player Mod + More Team Bots: the server registered slots the
    // client never declared; both kinds of difference in one bank.
    auto grown=reconcile({script(1),script(8),script(2),script(9)},{1,2,7},0);
    check(grown && grown->kept==std::vector<bool>{true,true,false} && grown->added.size()==2 &&
        grown->added[0].name==8 && grown->added[1].name==9 && grown->added[0].bank==0);
    check(reconcile({},{7},0)->kept==std::vector<bool>{false});
    // Player banks are numbered differently by the two registries.
    auto player=reconcile({script(5,4)},{},3);
    check(player && player->added.size()==1 && player->added[0].name==5);
    check(!reconcile({script(5,3)},{},3));
    // Duplicates or a missing record the registrar would refuse: untouched.
    check(!reconcile({script(1),script(2)},{1,1,2,4},0));
    check(!reconcile({script(1),script(1)},{},0));
    auto handled=script(6);handled.callback=0x1000;
    check(!reconcile({script(1),handled},{1,4},0));
    check(!reconcile({script(1),script(7,0)},{1},2));
    check(server_bank(3)==4 && server_bank(4)==3 && server_bank(0)==0 && server_bank(8)==8);
    // A repeated server name is declared once.
    check(missing({field(20),field(20)},{}).size()==1);
    // Records the native registrar would refuse are never offered.
    auto other=field(30);other.bank=6;
    auto empty=field(0);
    auto wide=field(31,33);
    auto none=field(32,0);
    auto callback=field(33);callback.callback=0x1000;
    auto huge=field(34,1,0x80000000u);
    check(missing({other,empty,wide,none,callback,huge},{}).empty());
    // Versions keep their sign.
    auto negative=field(40,1,5);negative.negative_version=1;
    check(signed_version(negative)==-5 && signed_version(field(41,1,5))==5);

    // Unified full-field bank reconciliation (Workshop Report #1).
    check(received_highest_version_rva==0x56ba9b4 && registry_highest_version==0x3815c);
    auto make_field=[](uint32_t name,uint8_t bnk,uint32_t bits,uint8_t type=0,uint32_t ver=1,
        uintptr_t cb=0,uint8_t host=0,uint8_t zero=0,uint8_t neg=0) {
        Field f{};
        f.name=name;f.bank=bnk;f.bits=bits;f.type=type;f.version=ver;
        f.callback=cb;f.host=host;f.zero_on_new=zero;f.negative_version=neg;
        if(cb) {f.pending=0x2000;f.auxiliary=0x3000;}
        return f;
    };
    // 1. 1-bit HarryBo21 server vs 2-bit stock/mod client on allplayers (server bank 4, client bank 3):
    //    preserves .csc callback, host, pending, auxiliary, zero_on_new.
    {
        const std::vector srv{make_field(100,4,1,0,1)};
        const std::vector cli{make_field(100,3,2,0,1000,0xdeadbeef,1,1)};
        const auto plan=reconcile_bank(srv,cli,3);
        check(plan && plan->kept==std::vector<bool>{true} && plan->added.empty() && plan->updated.size()==1);
        const auto& u=plan->updated[0];
        check(u.index==0 && u.callback_kept && u.patched.bank==3 && u.patched.bits==1 && u.patched.type==0 &&
            u.patched.version==1 && u.patched.negative_version==0 && u.patched.callback==0xdeadbeef &&
            u.patched.pending==0x2000 && u.patched.auxiliary==0x3000 && u.patched.host==1 && u.patched.zero_on_new==1);
    }
    // 2. Type mismatch (int vs float) clears callback, pending, auxiliary, host, and zero_on_new.
    {
        const std::vector srv{make_field(101,0,4,1,1)};
        const std::vector cli{make_field(101,0,4,0,1,0xdeadbeef,1,1)};
        const auto plan=reconcile_bank(srv,cli,0);
        check(plan && plan->updated.size()==1 && !plan->updated[0].callback_kept);
        const auto& p=plan->updated[0].patched;
        check(p.type==1 && p.bits==4 && p.callback==0 && p.pending==0 && p.auxiliary==0 && p.host==0 && p.zero_on_new==0);
    }
    // 3. Client negative_version == 1 trap: would be stripped by Step 1 of finalize unless cleared, and callback must clear.
    {
        const std::vector srv{make_field(102,0,2,0,1)};
        const std::vector cli{make_field(102,0,2,0,1,0x1234,1,1,1)};
        const auto plan=reconcile_bank(srv,cli,0);
        check(plan && plan->updated.size()==1 && !plan->updated[0].callback_kept);
        const auto& p=plan->updated[0].patched;
        check(p.negative_version==0 && p.callback==0 && p.pending==0 && p.auxiliary==0 && p.host==0 && p.zero_on_new==0);
    }
    // 4. Bank 7 (clientuimodel) bit-width mismatch (e.g. 2-bit server vs 1-bit client Lua, callback == 0).
    {
        const std::vector srv{make_field(103,7,2,0,1),make_field(104,7,3,2,1)};
        const std::vector cli{make_field(103,7,1,0,1,0,0,1),make_field(999,7,5,0,1)};
        const auto plan=reconcile_bank(srv,cli,7);
        check(plan && plan->kept==std::vector<bool>{true,false} && plan->updated.size()==1 && plan->added.size()==1);
        check(!plan->updated[0].callback_kept && plan->updated[0].patched.bits==2 && plan->updated[0].patched.zero_on_new==1);
        // Added type==2 (counter) enforces zero_on_new == 0.
        check(plan->added[0].name==104 && plan->added[0].bank==7 && plan->added[0].type==2 && plan->added[0].zero_on_new==0);
    }
    // 5. Bank 8 and type==2 enforce zero_on_new == 0 even when preserving a compatible callback on bit-width update.
    {
        const std::vector srv8{make_field(105,8,3,0,1),make_field(106,8,2,0,1,0,0,1)};
        const std::vector cli8{make_field(105,8,1,0,1,0x5555,0,1)};
        const auto plan8=reconcile_bank(srv8,cli8,8);
        check(plan8 && plan8->updated.size()==1 && plan8->updated[0].callback_kept &&
            plan8->updated[0].patched.callback==0x5555 && plan8->updated[0].patched.zero_on_new==0);
        check(plan8->added.size()==1 && plan8->added[0].name==106 && plan8->added[0].bank==8 && plan8->added[0].zero_on_new==0);

        const std::vector srv_cnt{make_field(107,0,4,2,1)};
        const std::vector cli_cnt{make_field(107,0,2,2,1,0x6666,0,1)};
        const auto plan_cnt=reconcile_bank(srv_cnt,cli_cnt,0);
        check(plan_cnt && plan_cnt->updated.size()==1 && plan_cnt->updated[0].callback_kept &&
            plan_cnt->updated[0].patched.zero_on_new==0);
    }
    // 6. max_bits budget check runs AFTER dropping client-only and duplicate client fields.
    {
        const std::vector srv{make_field(110,0,20,0,1),make_field(111,0,12,0,1)};
        // Client currently has 8 + 28 (client-only) + 8 (duplicate 110) = 44 bits, but post-reconcile is 20 + 12 = 32 bits.
        const std::vector cli{make_field(110,0,8,0,1,0x7777),make_field(998,0,28,0,1),make_field(110,0,8,0,1)};
        const auto fits=reconcile_bank(srv,cli,0,32);
        check(fits && fits->kept==std::vector<bool>{true,false,false} && fits->updated.size()==1 &&
            fits->updated[0].callback_kept && fits->added.size()==1 && fits->added[0].name==111);
        check(!reconcile_bank(srv,cli,0,31));
    }
    // 7. Identical bank or invalid server invariants return nullopt.
    {
        const std::vector same_srv{make_field(120,4,2,0,1)};
        const std::vector same_cli{make_field(120,3,2,0,1,0x9999)};
        check(!reconcile_bank(same_srv,same_cli,3));
        check(!reconcile_bank({make_field(120,0,2,0,1),make_field(120,0,2,0,1)},{},0));
        check(!reconcile_bank({make_field(120,0,2,0,1,0,0,0,1)},{},0));
        check(!reconcile_bank(same_srv,same_cli,14));
        check(!reconcile_bank({make_field(121,0,2,0,0x80000000u)},{},0));
    }

    for(const auto& profile:profiles)for(const auto& range:profile.ranges)check(range.size && range.sha256.size()==64);
}
