#include "clientfield_registration.hpp"
#include <memory>
#include <stdexcept>

using namespace clientfield_registration;
void check(bool value) {if(!value)throw std::runtime_error("Clientfield ownership regression");}
int main() {
    auto owned=std::make_unique<Ownership>();
    Field field{};field.name=123;field.bank=12;field.bits=2;field.version=5000;
    Definition definition{12,123,5000,2,0,0,false,false};
    check(!owned->share(12,0,0x1000,22,field,definition,false));
    owned->remember(12,0,0x1000,11,field);
    check(owned->share(12,0,0x1000,22,field,definition,false));
    check(!owned->share(12,0,0x1000,22,field,definition,false));
    check(!owned->share(12,0,0x1000,11,field,definition,false));
    check(!owned->share(12,0,0x1000,0,field,definition,false));
    check(!owned->share(12,0,0x1000,22,field,definition,true));
    check(!owned->share(12,0,0x2000,22,field,definition,false));
    check(!owned->share(11,0,0x1000,22,field,definition,false));
    // Another provider built against a different revision of the field.
    owned->remember(12,1,0x1100,11,field);
    auto revision=definition;revision.version=1;
    check(owned->share(12,1,0x1100,22,field,revision,false));
    for(unsigned part=0;part<9;++part) {
        auto changed=definition;
        switch(part) {
        case 0:++changed.name;break;
        case 1:++changed.bits;break;
        case 2:changed.bits=0;break;
        case 3:changed.version=-changed.version;break;
        case 4:++changed.type;break;
        case 5:changed.callback=0x2000;break;
        case 6:changed.host=true;break;
        case 7:changed.zero_on_new=true;break;
        case 8:changed.version=INT32_MIN;break;
        }
        check(!owned->share(12,0,0x1000,22,field,changed,false));
    }
    // A changed native record is another owner's resource, even when the
    // basic field definition happens to match our earlier observation.
    auto changed=field;changed.pending=0x5000;
    check(!owned->share(12,0,0x1000,22,changed,definition,false));
    owned->remember(12,0,0x1000,0,field);
    check(!owned->share(12,0,0x1000,22,field,definition,false));
    // Map reset may reuse the same allocation, name ID and slot. The new
    // successful registration replaces the old provider before any sharing.
    owned->remember(12,0,0x1000,22,field);
    check(!owned->share(12,0,0x1000,22,field,definition,false));
    check(owned->share(12,0,0x1000,11,field,definition,false));
    for(size_t bank=0;bank<bank_count;++bank)for(size_t slot=0;slot<fields_per_bank;++slot) {
        field.bank=static_cast<uint8_t>(bank);definition.bank=static_cast<uint32_t>(bank);
        owned->remember(bank,slot,0x1000+slot,11,field);
        check(owned->share(bank,slot,0x1000+slot,22,field,definition,false));
    }
    check(!owned->share(bank_count,0,0x1000,22,field,definition,false));
    check(!owned->share(0,fields_per_bank,0x1000,22,field,definition,false));
    owned->clear();
    definition.bank=field.bank=13;
    check(!owned->share(13,fields_per_bank-1,0x1000+fields_per_bank-1,22,field,definition,false));
    // The provider set has a finite budget, and a map reset releases it.
    owned->remember(13,0,0x1000,11,field);
    for(uint64_t provider=100;provider<164;++provider)
        check(owned->share(13,0,0x1000,provider,field,definition,false));
    check(!owned->share(13,0,0x1000,164,field,definition,false));
    owned->remember(13,0,0x1000,11,field);
    check(owned->share(13,0,0x1000,164,field,definition,false));
}
