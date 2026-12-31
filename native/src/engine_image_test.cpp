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
    const auto nt_section=engine_image::query_section_nt_path(reinterpret_cast<uintptr_t>(view));
    check(nt_section.has_value() && !nt_section->empty(),"NtQueryVirtualMemory section path query failed");
    const auto nt_converted=engine_image::dos_path(*nt_section);
    check(nt_converted.has_value() && std::filesystem::equivalent(*nt_converted,self),
        "NtQueryVirtualMemory section path did not resolve to backing file");
    UnmapViewOfFile(view);CloseHandle(section);CloseHandle(file);

    // Wine NT DOS-device paths (\??\Z:\... and \??\c:\... and \\?\D:\...).
    const auto deck=engine_image::dos_path(
        L"\\??\\Z:\\home\\deck\\.local\\share\\Steam\\steamapps\\common\\Call of Duty Black Ops III\\BlackOps3.exe");
    check(deck==std::optional<std::wstring>(
        L"Z:\\home\\deck\\.local\\share\\Steam\\steamapps\\common\\Call of Duty Black Ops III\\BlackOps3.exe"),
        "Wine Steam Deck Z: section path failed conversion");
    const auto deck_slashes=engine_image::dos_path(
        L"\\??\\Z:/home/deck/.local/share/Steam/steamapps/common/Call of Duty Black Ops III/BlackOps3.exe");
    check(deck_slashes==deck,"Wine forward-slash Z: section path failed normalization");
    const auto lower_drive=engine_image::dos_path(L"\\??\\c:\\games\\BlackOps3.exe");
    check(lower_drive==std::optional<std::wstring>(L"c:\\games\\BlackOps3.exe"),
        "Lowercase drive Wine NT section path failed conversion");
    const auto win32_ext=engine_image::dos_path(L"\\\\?\\D:\\Games/BO3\\BlackOps3.exe");
    check(win32_ext==std::optional<std::wstring>(L"D:\\Games\\BO3\\BlackOps3.exe"),
        "Extended \\\\?\\ drive path failed conversion");

    // Simulated QueryDosDeviceW table: trailing slashes, root slash on Wine Z:,
    // and case-insensitive NT device names (\device\harddiskvolume3\...).
    auto mock_drives=[]() -> std::vector<std::wstring> {
        return {L"C:",L"E:",L"Z:"};
    };
    auto mock_dos_device=[](const std::wstring& letter) -> std::wstring {
        if(letter==L"C:")return L"\\Device\\HarddiskVolume3\\";
        if(letter==L"E:")return L"\\??\\unix/";
        if(letter==L"Z:")return L"/";
        return {};
    };
    const auto trailing_and_case=engine_image::dos_path_with(
        L"\\device\\harddiskvolume3\\SteamLibrary/steamapps/common/BlackOps3.exe",
        mock_drives,mock_dos_device);
    check(trailing_and_case==std::optional<std::wstring>(
        L"C:\\SteamLibrary\\steamapps\\common\\BlackOps3.exe"),
        "Case-insensitive or trailing-backslash QueryDosDeviceW prefix failed");
    const auto unix_prefix=engine_image::dos_path_with(
        L"\\??\\unix/home/deck/BlackOps3.exe",mock_drives,mock_dos_device);
    check(unix_prefix==std::optional<std::wstring>(L"E:\\home\\deck\\BlackOps3.exe"),
        "Trailing-slash unix QueryDosDeviceW prefix failed");
    check(!engine_image::dos_path_with(L"\\Device\\HarddiskVolume30\\BlackOps3.exe",mock_drives,mock_dos_device),
        "Prefix boundary check falsely matched HarddiskVolume30 as HarddiskVolume3");
    check(!engine_image::dos_path_with(L"\\Device\\NoSuchDevice\\x.exe",mock_drives,mock_dos_device),
        "Root-slash Z: QueryDosDeviceW falsely matched unknown NT device");

    // Unknown device paths are refused, not guessed.
    check(!engine_image::dos_path(L"\\Device\\NoSuchDevice\\x.exe"),"Unknown device path converted");
    std::cout<<"Engine image passed loader-listed, manually mapped, NtQueryVirtualMemory, and Wine NT path resolution.\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<"\n";return 1;}
