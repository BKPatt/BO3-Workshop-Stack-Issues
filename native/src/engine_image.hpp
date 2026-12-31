#pragma once
#include <windows.h>
#include <psapi.h>
#include <array>
#include <cwchar>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The game image the process runs, independent of the launcher that started
// it. Steam runs BlackOps3.exe directly. Community clients (t7x, BOIII
// family) start their own launcher and then map BlackOps3.exe, pointing the
// PEB image base (GetModuleHandle(NULL)) at it while GetModuleFileName(NULL)
// still names the launcher. Identify the build from the file behind the
// mapped engine image, so every supported Steam build is recognized under
// any client that runs that exact, unmodified executable.
namespace engine_image {

template<class QueryDrives,class QueryDosDevice>
inline std::optional<std::wstring> dos_path_with(
    std::wstring_view device,
    QueryDrives&& query_drives,
    QueryDosDevice&& query_dos_device) {
    // Wine NT DOS-device paths ("\??\Z:\home\..." or "\\?\C:\Games\...").
    if(device.size()>=7 &&
       (device.starts_with(L"\\??\\") || device.starts_with(L"\\\\?\\")) &&
       ((device[4]>=L'A' && device[4]<=L'Z') || (device[4]>=L'a' && device[4]<=L'z')) &&
       device[5]==L':' && (device[6]==L'\\' || device[6]==L'/')) {
        std::wstring direct(device.substr(4));
        for(auto& ch:direct)if(ch==L'/')ch=L'\\';
        return direct;
    }
    for(const auto& letter:query_drives()) {
        if(letter.size()!=2 || letter[1]!=L':')continue;
        const std::wstring target=query_dos_device(letter);
        std::wstring_view prefix(target);
        while(!prefix.empty() && (prefix.back()==L'\\' || prefix.back()==L'/'))
            prefix.remove_suffix(1);
        if(!prefix.empty() && device.size()>prefix.size() &&
           _wcsnicmp(device.data(),prefix.data(),prefix.size())==0 &&
           (device[prefix.size()]==L'\\' || device[prefix.size()]==L'/')) {
            std::wstring suffix(device.substr(prefix.size()));
            for(auto& ch:suffix)if(ch==L'/')ch=L'\\';
            return letter+suffix;
        }
    }
    return {};
}

// "\Device\HarddiskVolume3\Games\BlackOps3.exe" -> "C:\Games\BlackOps3.exe".
inline std::optional<std::wstring> dos_path(std::wstring_view device) {
    return dos_path_with(
        device,
        []() -> std::vector<std::wstring> {
            std::array<wchar_t,512> drives{};
            const auto length=GetLogicalDriveStringsW(static_cast<DWORD>(drives.size()),drives.data());
            std::vector<std::wstring> result;
            if(!length || length>=drives.size())return result;
            for(const wchar_t* drive=drives.data();*drive;drive+=wcslen(drive)+1) {
                if(wcslen(drive)>=2)result.emplace_back(drive,2);
            }
            return result;
        },
        [](const std::wstring& letter) -> std::wstring {
            std::vector<wchar_t> target(4096,L'\0');
            if(!QueryDosDeviceW(letter.c_str(),target.data(),static_cast<DWORD>(target.size())))return {};
            return std::wstring(target.data());
        });
}

// Queries MemoryMappedFilenameInformation (class 2) directly via ntdll with a
// 64 KiB heap buffer so paths > MAX_PATH succeed even when Wine's internal
// MAX_PATH stack buffer in GetMappedFileNameW overflows and returns 0.
inline std::optional<std::wstring> query_section_nt_path(uintptr_t image) noexcept {
    struct UnicodeString {
        USHORT length;
        USHORT maximum_length;
        PWSTR buffer;
    };
    using NtQueryVirtualMemoryFn=LONG(NTAPI*)(HANDLE,PVOID,ULONG,PVOID,SIZE_T,PSIZE_T);
    static const auto nt_query=[]() noexcept -> NtQueryVirtualMemoryFn {
        const auto ntdll=GetModuleHandleW(L"ntdll.dll");
        return ntdll?reinterpret_cast<NtQueryVirtualMemoryFn>(GetProcAddress(ntdll,"NtQueryVirtualMemory")):nullptr;
    }();
    if(!nt_query)return {};
    try {
        std::vector<unsigned char> raw(65536,0);
        SIZE_T returned=0;
        constexpr ULONG memory_mapped_filename_information=2;
        const LONG status=nt_query(GetCurrentProcess(),reinterpret_cast<PVOID>(image),
            memory_mapped_filename_information,raw.data(),raw.size(),&returned);
        if(status<0)return {};
        const auto* us=reinterpret_cast<const UnicodeString*>(raw.data());
        if(!us->buffer || us->length<sizeof(wchar_t) || (us->length%sizeof(wchar_t))!=0)return {};
        const auto* begin=reinterpret_cast<const unsigned char*>(us->buffer);
        if(begin<raw.data() || begin+us->length>raw.data()+raw.size())return {};
        std::wstring_view view(us->buffer,us->length/sizeof(wchar_t));
        while(!view.empty() && view.back()==L'\0')view.remove_suffix(1);
        if(view.empty())return {};
        return std::wstring(view);
    } catch(...) {
        return {};
    }
}

inline std::filesystem::path path(uintptr_t image) {
    std::wstring buffer(32768,L'\0');
    auto length=GetModuleFileNameW(reinterpret_cast<HMODULE>(image),buffer.data(),static_cast<DWORD>(buffer.size()));
    if(length && length<buffer.size()){buffer.resize(length);return buffer;}
    // A manually mapped image is not in the loader list; its section still
    // names the backing file.
    length=GetMappedFileNameW(GetCurrentProcess(),reinterpret_cast<void*>(image),buffer.data(),static_cast<DWORD>(buffer.size()));
    if(length && length<buffer.size()) {
        buffer.resize(length);
        if(const auto converted=dos_path(buffer))return *converted;
    }
    if(const auto nt_path=query_section_nt_path(image)) {
        if(const auto converted=dos_path(*nt_path))return *converted;
    }
    return {};
}

inline std::filesystem::path launcher() {
    std::wstring buffer(32768,L'\0');
    const auto length=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
    if(!length || length>=buffer.size())return {};
    buffer.resize(length);
    return buffer;
}
}
