#include "near_memory.hpp"
#include "native_bridge.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

// Simulated address spaces for the near-image allocator. Addresses are never
// dereferenced; the fake OS only records which placements it would grant.
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}

struct Region {uintptr_t begin,end;DWORD state;};
struct FakeOs {
    std::vector<Region> regions;            // what VirtualQuery reports
    std::vector<Region> hidden;             // host mappings the OS view omits (Wine)
    bool has_bounded=true;
    uintptr_t bounded_result=0;             // 0: search like Wine's map_free_area
    mutable std::vector<uintptr_t> granted,released;
    mutable unsigned fixed_calls=0,bounded_calls=0;

    bool query(uintptr_t address,MEMORY_BASIC_INFORMATION& info) const {
        for(const auto& r:regions)if(address>=r.begin && address<r.end) {
            info={};info.BaseAddress=reinterpret_cast<void*>(address&~uintptr_t{0xfff});
            info.RegionSize=r.end-(address&~uintptr_t{0xfff});info.State=r.state;return true;
        }
        return false;
    }
    bool available(uintptr_t at,size_t bytes) const {
        const auto end=at+((bytes+0xfff)&~size_t{0xfff});
        bool free=false;
        for(const auto& r:regions)if(at>=r.begin && end<=r.end && r.state==MEM_FREE)free=true;
        for(const auto& h:hidden)if(at<h.end && end>h.begin)return false;
        for(const auto g:granted)if(at<g+0x10000 && end>g)return false;
        return free;
    }
    void* fixed(uintptr_t at,size_t bytes,DWORD) const {
        ++fixed_calls;
        if(at%near_memory::granularity || !available(at,bytes))return nullptr;
        granted.push_back(at);return reinterpret_cast<void*>(at);
    }
    void* bounded(uintptr_t lowest,uintptr_t highest_end,size_t bytes,DWORD) const {
        ++bounded_calls;
        check(lowest%near_memory::granularity==0,"Bounded lowest must be granularity aligned");
        check((highest_end+1)%0x1000==0,"Bounded highest end must be one below a page");
        if(!has_bounded)return nullptr;
        if(bounded_result){granted.push_back(bounded_result);return reinterpret_cast<void*>(bounded_result);}
        const auto span=(bytes+0xfff)&~size_t{0xfff};
        for(auto at=lowest;at+span-1<=highest_end;at+=near_memory::granularity)
            if(available(at,bytes)){granted.push_back(at);return reinterpret_cast<void*>(at);}
        return nullptr;
    }
    void release(void* memory) const {released.push_back(reinterpret_cast<uintptr_t>(memory));}
};

constexpr uintptr_t image=0x140000000;
constexpr uintptr_t low=image+0x20000000,high=image+0x70000000;
constexpr DWORD type=MEM_RESERVE|MEM_COMMIT;

void historical_first_fit_is_unchanged() {
    FakeOs os;
    os.regions={{low,low+0x123000,MEM_COMMIT},{low+0x123000,high+0x10000000,MEM_FREE}};
    const auto at=reinterpret_cast<uintptr_t>(near_memory::allocate_with(os,low,high,high,0x10000,type));
    check(at==low+0x130000,"Windows placement must stay at the first aligned free address");
    check(os.bounded_calls==0 && os.fixed_calls==1,"A successful scan must not reach the fallbacks");
}

// Issue #14: under Proton the whole window is reported free, but a host
// mapping owns its first address. The historical scan tried only that address.
void hidden_host_mapping_uses_os_search() {
    FakeOs os;
    os.regions={{image,image+0x1d75c000,MEM_COMMIT},{image+0x1d75c000,image+0x100000000,MEM_FREE}};
    os.hidden={{low,low+0x08000000}};
    const auto at=reinterpret_cast<uintptr_t>(near_memory::allocate_with(os,low,high,high,0x10000,type));
    check(at==low+0x08000000,"The OS-bounded search must find space after the hidden mapping");
    check(os.bounded_calls==1,"The OS-bounded search must run once");
}

void hidden_host_mapping_without_bounded_api_probes() {
    FakeOs os;os.has_bounded=false;
    os.regions={{image+0x1d75c000,image+0x100000000,MEM_FREE}};
    os.hidden={{low,low+0x00350000}};
    const auto at=reinterpret_cast<uintptr_t>(near_memory::allocate_with(os,low,high,high,0x10000,type));
    check(at==low+0x00350000,"The probe must step past refused addresses");
}

void bounded_result_outside_window_is_released() {
    FakeOs os;os.bounded_result=high+0x10000;
    os.regions={{low,high,MEM_FREE}};
    os.hidden={{low,high}};
    check(!near_memory::allocate_with(os,low,high,high,0x10000,type),"Nothing inside the window is available");
    check(os.released.size()==1 && os.released[0]==high+0x10000,"An out-of-window OS result must be released");
}

void window_and_limit_are_never_widened() {
    FakeOs os;
    os.regions={{low-0x10000000,high+0x10000000,MEM_FREE}};
    os.hidden={{low-0x10000000,high-0x20000}};
    // Only [high-0x20000, high) remains; 0x30000 bytes cannot end at or below the limit.
    check(!near_memory::allocate_with(os,low,high,high,0x30000,type),"The allocation must not cross the limit");
    for(const auto g:os.granted)check(g>=low && g+0x30000<=high,"Every grant must stay inside the window");
    FakeOs open;open.regions=os.regions;open.hidden=os.hidden;
    // An unclamped caller (end may pass high) can still start in the last aligned slot.
    const auto at=reinterpret_cast<uintptr_t>(near_memory::allocate_with(open,low,high,high+0x30000,0x30000,type));
    check(at==high-0x20000,"An allocation may start before high and end at its limit");
}

void real_code_storage_is_near() {
    // Live Windows allocation relative to this test's own image.
    const auto self=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    native_bridge::Code code;
    check(code.prepare(self),"Native bridge code storage must allocate near the image");
    const auto at=reinterpret_cast<uintptr_t>(code.data());
    check(at>=self+0x20000000 && at+0x10000<=self+0x70000000,"Native bridge code storage left its window");
}
}

int main() {
    try {
        historical_first_fit_is_unchanged();
        hidden_host_mapping_uses_os_search();
        hidden_host_mapping_without_bounded_api_probes();
        bounded_result_outside_window_is_released();
        window_and_limit_are_never_widened();
        real_code_storage_is_near();
    } catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;
    }
    std::cout<<"near memory tests passed\n";
    return 0;
}
