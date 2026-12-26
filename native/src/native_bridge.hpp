#pragma once
#include <windows.h>
#include "near_memory.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace native_bridge {
class Code {
    static constexpr size_t capacity=0x10000;
    static constexpr uintptr_t granularity_floor=0x10000;
    static uintptr_t image_size(uintptr_t image) {
        const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        if(!image || dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 || dos->e_lfanew>0x800)return 0;
        const auto pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
        return pe->Signature==IMAGE_NT_SIGNATURE?pe->OptionalHeader.SizeOfImage:0;
    }
    unsigned char* memory_{};
    size_t used_{};
    std::vector<RUNTIME_FUNCTION> functions_;
    bool registered_{};
public:
    struct Unwind {uint8_t offset,operation;};
    Code()=default;
    Code(const Code&)=delete;
    ~Code() {
        if(registered_)RtlDeleteFunctionTable(functions_.data());
        if(memory_)VirtualFree(memory_,0,MEM_RELEASE);
    }
    bool prepare(uintptr_t image,uintptr_t first=0x20000000,uintptr_t last=0x70000000) {
        if(memory_ || first>=last || image>UINTPTR_MAX-last)return false;
        memory_=static_cast<unsigned char*>(near_memory::allocate(image+first,image+last,image+last,capacity));
        // Wine/Proton maps the executable at its preferred base without ASLR
        // and fills the area above it bottom-up. Any address whose whole block
        // stays within rel32 reach of every byte of the image is equally valid
        // for call/jump bridges, so search that complete window too.
        if(!memory_)if(const auto size=image_size(image)) {
            constexpr uintptr_t reach=0x7ff00000;
            if(size<reach) {
                const auto low=image+size>reach?image+size-reach:granularity_floor;
                memory_=static_cast<unsigned char*>(near_memory::allocate(low,image+reach-capacity,image+reach,capacity));
            }
        }
        return memory_!=nullptr;
    }
    uintptr_t put(std::span<const unsigned char> bytes,size_t alignment=16) {
        used_=(used_+alignment-1)&~(alignment-1);
        if(!memory_ || used_>capacity || bytes.size()>capacity-used_)throw std::runtime_error("Native bridge code storage exhausted");
        auto* result=memory_+used_;
        memcpy(result,bytes.data(),bytes.size());used_+=bytes.size();
        return reinterpret_cast<uintptr_t>(result);
    }
    uintptr_t pointer(uintptr_t value) {
        return put({reinterpret_cast<const unsigned char*>(&value),sizeof(value)},8);
    }
    uintptr_t function(const std::vector<unsigned char>& bytes,std::vector<Unwind> unwind={}) {
        const auto start=put(bytes);
        if(!unwind.empty()) {
            std::vector<unsigned char> info{1,unwind.back().offset,static_cast<uint8_t>(unwind.size()),0};
            for(auto it=unwind.rbegin();it!=unwind.rend();++it){info.push_back(it->offset);info.push_back(it->operation);}
            if(unwind.size()%2){info.push_back(0);info.push_back(0);}
            const auto metadata=put(info,4);
            functions_.push_back({static_cast<DWORD>(start-reinterpret_cast<uintptr_t>(memory_)),
                static_cast<DWORD>(start+bytes.size()-reinterpret_cast<uintptr_t>(memory_)),
                static_cast<DWORD>(metadata-reinterpret_cast<uintptr_t>(memory_))});
        }
        return start;
    }
    uintptr_t split_function(const std::vector<unsigned char>& bytes,size_t split,
        const std::vector<Unwind>& first,const std::vector<Unwind>& second) {
        if(!split || split>=bytes.size())throw std::runtime_error("Invalid split unwind range");
        const auto start=put(bytes);
        const auto add=[&](size_t begin,size_t end,const auto& unwind) {
            std::vector<unsigned char> info{1,unwind.back().offset,static_cast<uint8_t>(unwind.size()),0};
            for(auto it=unwind.rbegin();it!=unwind.rend();++it){info.push_back(it->offset);info.push_back(it->operation);}
            if(unwind.size()%2){info.push_back(0);info.push_back(0);}
            const auto metadata=put(info,4),base=reinterpret_cast<uintptr_t>(memory_);
            functions_.push_back({static_cast<DWORD>(start+begin-base),static_cast<DWORD>(start+end-base),static_cast<DWORD>(metadata-base)});
        };
        add(0,split,first);add(split,bytes.size(),second);return start;
    }
    bool seal() {
        DWORD previous{};
        if(!memory_ || !VirtualProtect(memory_,capacity,PAGE_EXECUTE_READ,&previous))return false;
        if(!FlushInstructionCache(GetCurrentProcess(),memory_,used_))return false;
        if(!functions_.empty()) {
            if(!RtlAddFunctionTable(functions_.data(),static_cast<DWORD>(functions_.size()),
                reinterpret_cast<DWORD64>(memory_)))return false;
            registered_=true;
        }
        return true;
    }
    const unsigned char* data() const{return memory_;}
    size_t size() const{return used_;}
};
struct Bytes : std::vector<unsigned char> {
    void add(std::initializer_list<unsigned char> value){insert(end(),value);}
    template<class T> void number(T value) {
        const auto* first=reinterpret_cast<const unsigned char*>(&value);
        insert(end(),first,first+sizeof(value));
    }
    void absolute(unsigned reg,uintptr_t value){add({0x48,static_cast<unsigned char>(0xb8+reg)});number(value);}
};
}
