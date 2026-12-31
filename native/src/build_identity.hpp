#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <algorithm>
#include <filesystem>
#include <string>
#include <span>
#include <vector>
#include "game_build.hpp"
#include "win_paths.hpp"

namespace build_identity {
inline std::string sha256(std::span<const unsigned char> bytes) {
    BCRYPT_ALG_HANDLE algorithm{};BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(algorithm,0);return {};}
    bool ok=true;
    while(!bytes.empty()) {
        const auto count=static_cast<ULONG>(std::min<size_t>(bytes.size(),MAXDWORD));
        if(BCryptHashData(hash,const_cast<PUCHAR>(bytes.data()),count,0)<0){ok=false;break;}
        bytes=bytes.subspan(count);
    }
    std::array<UCHAR,32> digest{};
    ok=ok && BCryptFinishHash(hash,digest.data(),32,0)>=0;
    BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(algorithm,0);
    if(!ok)return {};
    constexpr char digits[]="0123456789abcdef";std::string result;
    for(const auto byte:digest){result+=digits[byte>>4];result+=digits[byte&15];}
    return result;
}
inline std::string sha256(const std::filesystem::path& path) {
    const auto extended=win_paths::extended_wpath(path.native());
    if(extended.empty())return {};
    const HANDLE file=CreateFileW(extended.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file==INVALID_HANDLE_VALUE)return {};
    struct HandleGuard {
        HANDLE handle;
        ~HandleGuard() noexcept {if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);}
    } close_guard{file};
    BCRYPT_ALG_HANDLE algorithm{}; BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    if(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)<0){BCryptCloseAlgorithmProvider(algorithm,0);return {};}
    std::vector<unsigned char> buf(65536);
    bool ok=true;
    while(true) {
        DWORD read_bytes=0;
        if(!ReadFile(file,buf.data(),static_cast<DWORD>(buf.size()),&read_bytes,nullptr)){ok=false;break;}
        if(read_bytes==0)break;
        if(BCryptHashData(hash,buf.data(),read_bytes,0)<0){ok=false;break;}
    }
    std::array<UCHAR,32> digest{};
    ok=ok && BCryptFinishHash(hash,digest.data(),32,0)>=0;
    BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(algorithm,0);
    if(!ok)return {};
    constexpr char digits[]="0123456789abcdef"; std::string result;
    for(auto b:digest){result+=digits[b>>4];result+=digits[b&15];}
    return result;
}
}
