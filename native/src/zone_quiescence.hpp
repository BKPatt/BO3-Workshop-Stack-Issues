#pragma once
#include "paused_threads.hpp"
#include "zone_expansion.hpp"

namespace zone_expansion {
class Quiescence {
    uintptr_t image_{};
    std::array<HANDLE,3> events_{};
    std::array<native_compat::AddressRange,6> ranges_{};
    native_compat::IdleWorker worker_{};
    template<class T> bool read(uintptr_t address,T& value) const {
        SIZE_T size{};
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof(value),&size) && size==sizeof(value);
    }
public:
    bool prepare(uintptr_t image,bool legacy) {
        const auto& profile=zone_profile::event_profiles[legacy?1:0];
        std::array<unsigned char,206> bytes{};std::array<unsigned char,289> worker_bytes{};
        std::array<unsigned char,7> sleep_bytes{};uintptr_t create_event{},sleep{},worker_function{};DWORD worker_id{};
        if(!read(image+profile.creation,bytes) || bytes!=profile.original ||
            !read(image+0x1424f00,worker_bytes) || worker_bytes!=profile.worker ||
            !read(image+profile.sleep,sleep_bytes) || sleep_bytes!=profile.sleep_original ||
            !read(image+profile.sleep_iat,sleep) ||
            sleep!=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"Sleep")) ||
            !read(image+profile.create_event_iat,create_event) ||
            create_event!=reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"CreateEventA")))return false;
        if(!read(image+0x1753f8a0,events_) || !events_[0] || !events_[1] || !events_[2] ||
            !read(image+0x1753f6b8,worker_id) || !worker_id || !read(image+0x1753f778,worker_function) ||
            worker_function!=image+0x1424f00)return false;
        image_=image;
        for(unsigned i=0;i<4;++i)ranges_[i]={image+tables[i].original,image+tables[i].original+tables[i].old_bytes};
        // Includes the native entry allocation, linking, stashing, querying,
        // zone conversion/scheduling and unload paths from the checked audit.
        ranges_[4]={image+0x141f000,image+0x1426251};
        ranges_[5]={image+0x5e6050,image+0x5e62a3};
        worker_={worker_id,image+0x142501c,{image+tables[3].original,image+tables[3].original+tables[3].old_bytes}};
        return true;
    }
    bool idle() const {
        std::array<HANDLE,3> current{};
        if(!image_ || !read(image_+0x1753f8a0,current) || current!=events_)return false;
        // All three were verified as manual-reset events. These zero-time
        // observations do not consume or change any native notification.
        return WaitForSingleObject(events_[0],0)==WAIT_TIMEOUT &&
            WaitForSingleObject(events_[1],0)==WAIT_OBJECT_0 && WaitForSingleObject(events_[2],0)==WAIT_OBJECT_0;
    }
    bool paused_idle(native_compat::PausedThreads& threads) const {
        return idle() && threads.outside(ranges_,true,&worker_) && idle();
    }
};
}
