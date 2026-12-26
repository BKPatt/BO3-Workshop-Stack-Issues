#pragma once
#include <windows.h>
#include <psapi.h>
#include <array>
#include <filesystem>
#include <optional>
#include <string>

// The game image the process runs, independent of the launcher that started
// it. Steam runs BlackOps3.exe directly. Community clients (t7x, BOIII
// family) start their own launcher and then map BlackOps3.exe, pointing the
// PEB image base (GetModuleHandle(NULL)) at it while GetModuleFileName(NULL)
// still names the launcher. Identify the build from the file behind the
// mapped engine image, so every supported Steam build is recognized under
// any client that runs that exact, unmodified executable.
namespace engine_image {
// "\Device\HarddiskVolume3\Games\BlackOps3.exe" -> "C:\Games\BlackOps3.exe".
inline std::optional<std::wstring> dos_path(std::wstring_view device) {
    std::array<wchar_t,512> drives{};
    const auto length=GetLogicalDriveStringsW(static_cast<DWORD>(drives.size()),drives.data());
    if(!length || length>=drives.size())return {};
    for(const wchar_t* drive=drives.data();*drive;drive+=wcslen(drive)+1) {
        const std::wstring letter(drive,2); // "C:"
        std::array<wchar_t,MAX_PATH> target{};
        if(!QueryDosDeviceW(letter.c_str(),target.data(),static_cast<DWORD>(target.size())))continue;
        const std::wstring_view prefix(target.data());
        if(!prefix.empty() && device.size()>prefix.size() && device.starts_with(prefix) && device[prefix.size()]==L'\\')
            return letter+std::wstring(device.substr(prefix.size()));
    }
    return {};
}
inline std::filesystem::path path(uintptr_t image) {
    std::wstring buffer(32768,L'\0');
    auto length=GetModuleFileNameW(reinterpret_cast<HMODULE>(image),buffer.data(),static_cast<DWORD>(buffer.size()));
    if(length && length<buffer.size()){buffer.resize(length);return buffer;}
    // A manually mapped image is not in the loader list; its section still
    // names the backing file.
    length=GetMappedFileNameW(GetCurrentProcess(),reinterpret_cast<void*>(image),buffer.data(),static_cast<DWORD>(buffer.size()));
    if(!length || length>=buffer.size())return {};
    buffer.resize(length);
    if(const auto converted=dos_path(buffer))return *converted;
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
