#pragma once
#include "sound_allocation_storage.hpp"
#include "sound_allocation_profile.hpp"
#include "native_bridge.hpp"
#include "weapon_patch_transaction.hpp"
#include "paused_threads.hpp"
#include "sound_heap_overflow.hpp"

namespace sound_allocation {
inline void absolute(native_bridge::Bytes& b,unsigned reg,uintptr_t value) {
    b.add({static_cast<unsigned char>(reg<8?0x48:0x49),static_cast<unsigned char>(0xb8+(reg&7))});b.number(value);
}
inline void indirect(native_bridge::Bytes& b,unsigned reg) {
    b.add({static_cast<unsigned char>(reg<8?0x48:0x4d),0x8b,static_cast<unsigned char>(((reg&7)<<3)|(reg&7))});
    // RBP/R13 require an explicit zero displacement.
    if((reg&7)==5){b.back()|=0x40;b.push_back(0);}
}
__declspec(noinline) inline bool ensure(Storage* storage) noexcept {
    // Keep a real helper frame for ownership/quiescence; an optimized tail jump
    // would not have its own RUNTIME_FUNCTION or retained caller return address.
    volatile bool result=storage->ensure_free();return result;
}
inline uintptr_t allocate_bridge(native_bridge::Code& code,Storage& storage) {
    native_bridge::Bytes b;b.add({0x9c,0x50,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,
        0x48,0x81,0xec,0x80,0,0,0});
    for(unsigned n=0;n<6;++n)b.add({0xf3,0x0f,0x7f,static_cast<unsigned char>(0x44|(n<<3)),0x24,static_cast<unsigned char>(0x20+n*16)});
    absolute(b,1,reinterpret_cast<uintptr_t>(&storage));absolute(b,0,reinterpret_cast<uintptr_t>(&ensure));b.add({0xff,0xd0});
    for(unsigned n=0;n<6;++n)b.add({0xf3,0x0f,0x6f,static_cast<unsigned char>(0x44|(n<<3)),0x24,static_cast<unsigned char>(0x20+n*16)});
    b.add({0x48,0x81,0xc4,0x80,0,0,0,0x41,0x5b,0x41,0x5a,0x41,0x59,0x41,0x58,0x5a,0x58,0x9d});
    absolute(b,0,storage.address()+0x50);absolute(b,1,storage.end_address(3));indirect(b,1);b.add({0xc3});
    return code.function(b,{{1,2},{2,2},{3,2},{5,2},{7,2},{9,2},{11,2},{18,0xf2}});
}
struct State {
    native_bridge::Code code;
    Storage storage;
    sound_heap::Context heap;
    std::vector<weapon_patch::Edit> edits;
    weapon_patch::Transaction transaction;
    std::vector<native_compat::AddressRange> ranges;
    uintptr_t image{};
    bool legacy{},prepared{};
    uint32_t failed_guard{};
    std::atomic<bool> active{};
    bool prepare(uintptr_t base,bool old) {
        if(image || !base)return false;image=base;legacy=old;
        if(!code.prepare(image) || !storage.prepare())return false;
        const auto shift=legacy?0x6c0u:0u;
        const auto& bytes=legacy?sound_allocation_profile::legacy_bytes:sound_allocation_profile::current_bytes;
        for(const auto& site:sound_allocation_profile::sites) {
            weapon_patch::Edit edit{};edit.rva=site.rva+shift;edit.size=site.size;
            for(const auto& g:sound_allocation_profile::guards)if(site.rva>=g.rva && site.rva+site.size<=g.rva+g.size)
                std::memcpy(edit.original.data(),bytes.data()+g.offset+site.rva-g.rva,site.size);
            native_bridge::Bytes b;uintptr_t function{};
            if(site.kind==2)function=allocate_bridge(code,storage);
            else {
                if(site.kind==0)absolute(b,site.reg,storage.address()+site.value);
                else if(site.kind==1){absolute(b,site.reg,storage.end_address(site.value));indirect(b,site.reg);}
                else if(site.kind==3) {
                    b.add({0x41,0x53});absolute(b,11,storage.address());b.add({0x41,0x83,0x7b,0x50,0,0x41,0x5b});
                } else if(site.kind==4 || site.kind==6) {
                    absolute(b,2,storage.capacity_address());b.add({0x8b,0x12});
                    if(site.kind==4)b.add({0x49,0x8b,0xcf});else absolute(b,1,storage.address());
                } else if(site.kind==5) {
                    b.add({0x41,0x53});absolute(b,11,reinterpret_cast<uintptr_t>(&storage.touched));
                    b.add({0x41,0xc6,0x03,1,0x41,0x5b});absolute(b,0,storage.address()+0x48);
                } else return false;
                b.add({0xc3});function=code.function(b,(site.kind==3 || site.kind==5)?
                    std::vector<native_bridge::Code::Unwind>{{2,2}}:std::vector<native_bridge::Code::Unwind>{});
            }
            const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)return false;
            edit.replacement.fill(0x90);edit.replacement[0]=0xe8;const auto relative=static_cast<int32_t>(delta);
            std::memcpy(edit.replacement.data()+1,&relative,4);edits.push_back(edit);
        }
        heap.ledger=&storage;heap.image=image;heap.error_address=image+0x20eb9f0+shift;
        const std::array<uint32_t,3> entries{0x2208cf0u,0x2209180u,0x22090c0u};
        const std::array<uint8_t,3> lengths{13,13,6};
        const std::array<uintptr_t,3> helpers{reinterpret_cast<uintptr_t>(&sound_heap::Context::allocate),
            reinterpret_cast<uintptr_t>(&sound_heap::Context::free),reinterpret_cast<uintptr_t>(&sound_heap::Context::validate)};
        const std::array<std::vector<native_bridge::Code::Unwind>,3> unwind{{
            {{6,0x60},{7,0x70},{9,0xe0},{13,0x32},{10,0},{13,0x54}},
            {{6,0x70},{10,0x52},{8,0},{10,0x34}},
            {{2,0x30},{6,0x32}}
        }};
        for(size_t i=0;i<entries.size();++i) {
            weapon_patch::Edit edit{};edit.rva=entries[i]+shift;edit.size=lengths[i];
            for(const auto& g:sound_allocation_profile::guards)if(g.rva==entries[i])
                std::copy_n(bytes.data()+g.offset,edit.size,edit.original.data());
            native_bridge::Bytes gateway;gateway.insert(gateway.end(),edit.original.begin(),edit.original.begin()+edit.size);
            gateway.absolute(0,image+edit.rva+edit.size);gateway.add({0xff,0xe0});
            const auto original=code.function(gateway,unwind[i]);
            if(i==0)heap.allocate_gateway=original;else if(i==1)heap.free_gateway=original;else heap.validate_gateway=original;
            native_bridge::Bytes wrapper;
            if(i==0)wrapper.add({0x4d,0x89,0xc1,0x49,0x89,0xd0,0x48,0x89,0xca});
            else if(i==1)wrapper.add({0x48,0x89,0xca});
            wrapper.absolute(1,reinterpret_cast<uintptr_t>(&heap));wrapper.absolute(0,helpers[i]);wrapper.add({0xff,0xe0});
            const auto function=code.function(wrapper);
            const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)return false;
            edit.replacement.fill(0x90);edit.replacement[0]=0xe9;const auto relative=static_cast<int32_t>(delta);
            std::memcpy(edit.replacement.data()+1,&relative,4);edits.push_back(edit);
            DWORD64 owner{};const auto* frame=RtlLookupFunctionEntry(helpers[i],&owner,nullptr);
            if(!frame)return false;ranges.push_back({owner+frame->BeginAddress,owner+frame->EndAddress});
        }
        std::sort(edits.begin(),edits.end(),[](const auto& a,const auto& b){return a.rva<b.rva;});
        if(!weapon_patch::Transaction::valid(edits) || !code.seal())return false;
        for(const auto& g:sound_allocation_profile::guards)ranges.push_back({image+g.rva+shift,image+g.rva+shift+g.size});
        ranges.push_back({image+original_rva,image+original_rva+original_rows*stride+1});
        for(uintptr_t field:{0x48u,0x50u,0x5cu})
            ranges.push_back({image+original_rva+original_rows*stride+field,image+original_rva+original_rows*stride+field+1});
        ranges.push_back({storage.address(),storage.address()+size_t{maximum_rows}*stride+0x5d});
        ranges.push_back({reinterpret_cast<uintptr_t>(code.data()),reinterpret_cast<uintptr_t>(code.data())+code.size()});
        DWORD64 helper_image{};const auto* helper=RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(&ensure),&helper_image,nullptr);
        if(!helper)return false;ranges.push_back({helper_image+helper->BeginAddress,helper_image+helper->EndAddress});
        prepared=true;return true;
    }
    template<class Read> bool validate_guards(Read& read) {
        if(!prepared)return false;failed_guard=0;std::array<unsigned char,444> actual{};
        const auto& bytes=legacy?sound_allocation_profile::legacy_bytes:sound_allocation_profile::current_bytes;
        for(const auto& g:sound_allocation_profile::guards) {
            const auto at=g.rva+(legacy?0x6c0:0);
            if(!read(at,actual.data(),g.size) || memcmp(actual.data(),bytes.data()+g.offset,g.size)) {failed_guard=at;return false;}
        }
        return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const{return prepared && threads.outside(ranges,true);}
    template<class Read,class Write> bool apply(Read& read,Write& write) {
        if(active.load() || !validate_guards(read) || !storage.capture(image,read))return false;
        if(!transaction.apply(edits,read,write)){if(transaction.rollback_ok)storage.reset_capture();return false;}
        active.store(true,std::memory_order_release);return true;
    }
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(storage.touched.load() || heap.overflow.count() || storage.capacity()!=original_rows || !transaction.restore(edits,read,write))return false;
        active.store(false,std::memory_order_release);return storage.reset_capture();
    }
};
}
