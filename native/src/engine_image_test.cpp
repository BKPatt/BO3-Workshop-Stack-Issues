#include "engine_image.hpp"
#include <iostream>
#include <stdexcept>

void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main() try {
    // The process image resolves to this test executable through either path.
    const auto self=engine_image::launcher();
    check(!self.empty() && std::filesystem::equivalent(engine_image::path(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))),self),
        "Loader-listed image did not resolve to its file");
    // A mapped (not loader-listed) image resolves through its section.
    const auto file=CreateFileW(self.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    check(file!=INVALID_HANDLE_VALUE,"Cannot open test image");
    const auto section=CreateFileMappingW(file,nullptr,PAGE_READONLY|SEC_IMAGE,0,0,nullptr);
    check(section!=nullptr,"Cannot create image section");
    const auto view=MapViewOfFile(section,FILE_MAP_READ,0,0,0);
    check(view!=nullptr,"Cannot map image view");
    const auto mapped=engine_image::path(reinterpret_cast<uintptr_t>(view));
    check(!mapped.empty() && std::filesystem::equivalent(mapped,self),"Mapped image did not resolve to its backing file");
    UnmapViewOfFile(view);CloseHandle(section);CloseHandle(file);
    // Unknown device paths are refused, not guessed.
    check(!engine_image::dos_path(L"\\Device\\NoSuchDevice\\x.exe"),"Unknown device path converted");
    std::cout<<"Engine image passed loader-listed and manually mapped identity resolution.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
