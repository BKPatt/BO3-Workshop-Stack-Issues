#include "foreign_detour.hpp"
#include <iostream>
#include <stdexcept>
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() {
    // A fake "image" and an outside handler within rel32 reach of each other.
    auto image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x30000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    check(image,"allocation failed");
    const auto begin=reinterpret_cast<uintptr_t>(image),end=begin+0x20000;
    const auto handler=end+0x100;
    image[0x20100]=0xc3;
    // E9 straight out of the image.
    image[0]=0xe9;int32_t rel=static_cast<int32_t>(handler-(begin+5));memcpy(image+1,&rel,4);
    auto d=foreign_detour::inspect(begin,begin,end);
    check(d.recognized && d.target==handler,"E9 detour not recognized");
    // FF 25 relay inside the image that leaves through an absolute cell.
    image[0x100]=0xff;image[0x101]=0x25;memset(image+0x102,0,4);memcpy(image+0x106,&handler,8);
    d=foreign_detour::inspect(begin+0x100,begin,end);
    check(d.recognized && d.target==handler,"FF25 detour not recognized");
    // E9 to an internal relay, then out.
    image[0x200]=0xe9;rel=static_cast<int32_t>((begin+0x100)-(begin+0x205));memcpy(image+0x201,&rel,4);
    check(foreign_detour::inspect(begin+0x200,begin,end).recognized,"relay chain not followed");
    // A jump that stays inside the image or ordinary code is not a detour.
    image[0x300]=0xe9;rel=0x10;memcpy(image+0x301,&rel,4);
    check(!foreign_detour::inspect(begin+0x300,begin,end).recognized,"internal jump accepted");
    image[0x400]=0x48;image[0x401]=0x89;
    check(!foreign_detour::inspect(begin+0x400,begin,end).recognized,"plain code accepted");
    // Destination must be executable.
    auto data=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    const auto data_target=reinterpret_cast<uintptr_t>(data);
    image[0x500]=0xff;image[0x501]=0x25;memset(image+0x502,0,4);memcpy(image+0x506,&data_target,8);
    check(!foreign_detour::inspect(begin+0x500,begin,end).recognized,"non-executable target accepted");
    std::cout<<"Foreign detour recognition passed.\n";
}
