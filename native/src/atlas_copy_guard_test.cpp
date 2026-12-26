#include "atlas_copy_guard.hpp"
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
// 0x1cab100..0x1cab332 (the wrapper, the gap and the copy up to both
// texture reads), captured from each build.
constexpr std::string_view legacy_code=
    "48895c240848896c24104889742418574883ec708b9c24d00000004c8b9424a8000000448b9c24d8000000418bf0488bfa488be985db7515"
    "4585db7510410fb79ac4000000450fb79ac60000008b8c24e000000085c97508410fb78ac80000008b9424b0000000450fb682d000000041"
    "8d40ff3bd00f4dd08b8424e800000085c075110fb687d0000000442bc2413bc0410f4dc0898424e8000000898c24e000000044899c24d800"
    "0000899c24d0000000448bc6488bcd899424b00000004c899424a8000000488bd74c8d5c2470498b5b10498b6b18498b7320498be35fe90d"
    "0000008945a1cdf67f00009086e4253e405556574154415541564157488d6c24f94881ecd000000048c745d7feffffff48899c2410010000"
    "488b05f13794014833c4488945f7458bf944894d87418bf84489458b488bda488955c7488b756f488975b7c7459734000000c6459c008b0d"
    "8ca6b71865488b0425580000004c8b34c84c8975bf41bdb0000000438b8c35d00000008d410143898435d000000085c9750d488d0d971c12"
    "16ff15c5e9db18c6459b0141bc780000004b8b04344889459f488d45974b890434488b0598abe408488945cfe8b741000084c00f85e90100"
    "004885f60f84e00100004885db0f84d70100008b45778bc88b757fd3fe89757f448bb58700000041d3fe4489b587000000448ba597000000"
    "41d3fc4489a597000000448bad9f00000041d3fd4489ad9f000000488b8ba8000000488b01488d55afff5038488b45b7488b88a800000048"
    "8b01";
constexpr std::string_view current_code=
    "48895c240848896c24104889742418574883ec708b9c24d00000004c8b9424a8000000448b9c24d8000000418bf0488bfa488be985db7515"
    "4585db7510410fb79ac4000000450fb79ac60000008b8c24e000000085c97508410fb78ac80000008b9424b0000000450fb682d000000041"
    "8d40ff3bd00f4dd08b8424e800000085c075110fb687d0000000442bc2413bc0410f4dc0898424e8000000898c24e000000044899c24d800"
    "0000899c24d0000000448bc6488bcd899424b00000004c899424a8000000488bd74c8d5c2470498b5b10498b6b18498b7320498be35fe90d"
    "000000ffffffffffffffff9013737276405556574154415541564157488d6c24f94881ecd000000048c745d7feffffff48899c2410010000"
    "488b05f13794014833c4488945f7458bf944894d87418bf84489458b488bda488955c7488b756f488975b7c7459734000000c6459c008b0d"
    "8ca6b71865488b0425580000004c8b34c84c8975bf41bdb0000000438b8c35d00000008d410143898435d000000085c9750d488d0d971c12"
    "16ff15ade9db18c6459b0141bc780000004b8b04344889459f488d45974b890434488b0598abe408488945cfe8b741000084c00f85e90100"
    "004885f60f84e00100004885db0f84d70100008b45778bc88b757fd3fe89757f448bb58700000041d3fe4489b587000000448ba597000000"
    "41d3fc4489a597000000448bad9f00000041d3fd4489ad9f000000488b8ba8000000488b01488d55afff5038488b45b7488b88a800000048"
    "8b01";
int main() try {
    using namespace atlas_copy_guard;
    for(const auto text:{legacy_code,current_code}) {
        const auto code=bytes(text);
        const auto at=[&](uint32_t rva){return code.data()+(rva-function_rva);};
        check(code.size()==reads_rva+reads.size()-function_rva,"Captured code length differs");
        check(std::equal(entry_signature,entry_signature+entry_size,reinterpret_cast<const char*>(code.data())),"Entry signature differs");
        check(tail_verified(at(tail_rva)),"Captured tail jump is not recognized");
        check(reads_verified(at(reads_rva)),"Captured texture reads are not recognized");
        // The wrapper passes the atlas (rdx -> rdi -> rdx) and the source
        // (sixth argument, [rsp+0A8h]) through unchanged.
        check(code[0x1b]==0x4c && code[0x1c]==0x8b && code[0x1d]==0x94 && code[0x1e]==0x24 && code[0x1f]==0xa8,"Source argument load differs");
        auto jump=code;++jump[tail_rva-function_rva+6];
        check(!tail_verified(jump.data()+(tail_rva-function_rva)),"Different jump target accepted");
        auto field=code;field[reads_rva-function_rva+24]=0xb0;
        check(!reads_verified(field.data()+(reads_rva-function_rva)),"Different source texture field accepted");
        auto atlas=code;atlas[reads_rva-function_rva+3]=0xb0;
        check(!reads_verified(atlas.data()+(reads_rva-function_rva)),"Different atlas texture field accepted");
        auto base=code;base[reads_rva-function_rva+20]=0xbf;
        check(!reads_verified(base.data()+(reads_rva-function_rva)),"Different source slot accepted");
    }
    std::cout<<"atlas copy guard: both builds verified, changed jump/fields refused\n";
    return 0;
} catch(const std::exception& e){std::cerr<<"FAILED "<<e.what()<<"\n";return 1;}
