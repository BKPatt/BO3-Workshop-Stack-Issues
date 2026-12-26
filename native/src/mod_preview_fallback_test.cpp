#include "mod_preview_fallback.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::vector<unsigned char> bytes(std::string_view hex) {
    std::vector<unsigned char> out;
    for(size_t i=0;i+1<hex.size();i+=2)out.push_back(static_cast<unsigned char>(std::stoi(std::string(hex.substr(i,2)),nullptr,16)));
    return out;
}
// The first 0x14f bytes of the engine function, captured from each build.
constexpr std::string_view legacy_code=
    "4889742420574881ec70010000488b051c3752014833c448898424600100004183c9ff488bf9488d157346ef00418d490a41b001e8d75b35ff"
    "488bf04885c00f840a01000048899c24880100004889ac24900100004885ff743d803f00743833db391db99266147e2e488d2d3c9366144863d3"
    "488bcf4869d2c80400004803d5e8bb171b0085c00f84e3000000ffc33b1d8b9266147cd9e824d017004c8d05b544ef00488d4c24504c8bc8488d"
    "05d245ef00ba040100004889442440488d05f545ef004889442438488d05cd92e4004889442430488d055d43ef0048897c24284889442420e8f6"
    "101b00488d4c2450e8ccf9ffff488b8ea800000033d2488bd8e8bbbbc0ff488b8ea8000000488b11ff5210488bac24900100004885db7521488b"
    "058a85390d33d2488b98a8000000488bcbe889b3c0ff488b03488bcbff500848899ea8000000";
constexpr std::string_view current_code=
    "4889742420574881ec70010000488b05dc3d52014833c448898424600100004183c9ff488bf9488d15434cef00418d490a41b001e8976235ff"
    "488bf04885c00f840a01000048899c24880100004889ac24900100004885ff743d803f00743833dbe85a55a220907e2e488b2d6855a2204863d3"
    "488bcf4869d2c80400004803d5e8bb171b0085c00f84e3000000ffc3e84c55a220907cd9e824d017004c8d05854aef00488d4c24504c8bc8488d"
    "05a24bef00ba040100004889442440488d05c54bef004889442438488d058d99e4004889442430488d052d49ef0048897c24284889442420e8f6"
    "101b00488d4c2450e8ccf9ffff488b8ea800000033d2488bd8e87bc2c0ff488b8ea8000000488b11ff5210488bac24900100004885db7521488b"
    "054a8c390d33d2488b98a8000000488bcbe849bac0ff488b03488bcbff500848899ea8000000";
int main() try {
    using namespace mod_preview_fallback;
    for(const bool legacy:{true,false}) {
        auto code=bytes(legacy?legacy_code:current_code);
        const auto function=function_rva(legacy);
        check(code.size()>fallback_offset+fallback_pattern.size(),"Captured code is too short");
        check(std::equal(entry_signature,entry_signature+entry_size,reinterpret_cast<const char*>(code.data())),"Entry signature differs");
        check(fallback_verified(code.data()+fallback_offset,function),"Captured fallback site is not recognized");
        // The other build's address loads a different slot.
        check(!fallback_verified(code.data()+fallback_offset,function_rva(!legacy)),"Wrong build address accepted");
        auto moved=code;++moved[fallback_offset+displacement_at];
        check(!fallback_verified(moved.data()+fallback_offset,function),"Different slot accepted");
        auto offset=code;offset[fallback_offset+17]=0xb0;
        check(!fallback_verified(offset.data()+fallback_offset,function),"Different texture field accepted");
        auto branch=code;branch[fallback_offset+3]=0x74;
        check(!fallback_verified(branch.data()+fallback_offset,function),"Different branch accepted");
    }
    std::cout<<"mod preview fallback: both builds verified\n";
    return 0;
} catch(const std::exception& e){std::cerr<<"FAILED "<<e.what()<<"\n";return 1;}
