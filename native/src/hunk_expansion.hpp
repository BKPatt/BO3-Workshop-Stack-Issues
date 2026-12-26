#pragma once
#include "hunk_storage.hpp"
#include "hunk_profile.hpp"
#include "native_bridge.hpp"
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"
#include "package_memory_profile.hpp"

namespace hunk_expansion {
inline uintptr_t reader(native_bridge::Code& code,uintptr_t headers,uintptr_t pointers) {
    native_bridge::Bytes out;
    // Reproduce the native arithmetic flags before replacing only the record
    // address. All scratch registers and flags are restored; no helper call
    // or allocation is needed on the native search/unload path.
    out.insert(out.end(),hunk_profile::reader_original.begin(),hunk_profile::reader_original.end());
    out.add({0x9c,0x50,0x52,0x41,0x53,0x48,0x89,0xf8,0x49,0xbb});out.number(headers);
    out.add({0x4c,0x29,0xd8,0x31,0xd2,0x41,0xbb});out.number<uint32_t>(hunk_storage::header_size);
    out.add({0x49,0xf7,0xf3,0x49,0xbb});out.number(pointers);
    out.add({0x4d,0x8b,0x34,0xc3,0x48,0x8d,0x04,0x5b,0x48,0xc1,0xe0,4,0x49,0x01,0xc6,
             0x41,0x5b,0x5a,0x58,0x9d,0xc3});
    return code.function(out,{{16,2},{17,2},{18,2},{20,2}});
}
struct State {
    hunk_storage::Storage storage;
    native_bridge::Code code;
    std::array<weapon_patch::Edit,4> edits{};
    weapon_patch::Transaction transaction;
    std::array<native_compat::AddressRange,14> ranges{};
    uintptr_t image{};
    bool legacy{};
    bool prepare(uintptr_t base,bool old,uintptr_t begin_helper,uintptr_t overflow_helper=0,uintptr_t retire_helper=0) {
        image=base;legacy=old;
        if((!code.data() && !code.prepare(base)) || !storage.prepare(base))return false;
        const auto& profile=hunk_profile::profiles[old?1:0];
        native_bridge::Bytes begin;
        // The unchanged native prefix keeps its TLS behavior and produces
        // R8=original header, R9=name. Tail-call with the original ABI frame.
        begin.add({0x4c,0x89,0xc1,0x4c,0x89,0xca});begin.absolute(0,begin_helper);begin.add({0xff,0xe0});
        native_bridge::Bytes retire;
        retire.add({0x49,0x89,0x36,0xff,0x4f,0x38}); // Original clear-name/count decrement.
        if(retire_helper) {
            retire.add({0x9c,0x50,0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,
                0x48,0x83,0xec,0x28,0x48,0x89,0xf9});
            retire.absolute(0,retire_helper);retire.add({0xff,0xd0,0x48,0x83,0xc4,0x28,
                0x41,0x5b,0x41,0x5a,0x41,0x59,0x41,0x58,0x5a,0x59,0x58,0x9d});
        }
        retire.push_back(0xc3);
        const auto retired=retire_helper?code.function(retire,{{7,2},{8,2},{9,2},{10,2},{12,2},{14,2},{16,2},{18,2},{22,0x42}}):code.function(retire);
        const auto& memory=package_memory::profiles[old?1:0];
        native_bridge::Bytes overflow;
        size_t restored_stack{};
        if(overflow_helper) {
            // Entered by JMP inside PMem_Alloc with its native pool lock held.
            // The original return address is at RSP+0x78; the helper receives
            // the address of that slot. Preserve its TLS cleanup;
            // skip only the exhausted arena's commit/position update on success.
            overflow.add({0x48,0x83,0xec,0x30,0x48,0x8d,0x84,0x24,0xa8,0,0,0,
                0x48,0x89,0x44,0x24,0x20,0x48,0x89,0xe9,0x4c,0x29,0xf1,
                0x48,0x89,0xfa,0x48,0xf7,0xda,0x49,0xb8});
            overflow.number(base+hunk_storage::headers_rva);overflow.add({0x49,0x01,0xf0,0x49,0x89,0xd9});
            overflow.absolute(0,overflow_helper);overflow.add({0xff,0xd0,0x48,0x83,0xc4,0x30});
            restored_stack=overflow.size();
            overflow.add({0x48,0x85,0xc0,0x74,0x14,0x48,0x89,0xc3,0x44,0x8b,0x44,0x24,0x38});
            overflow.absolute(0,base+memory.allocator+0x1da);overflow.add({0xff,0xe0}); // Native unlock/return.
        }
        // Preserve the native resource failure path when no spill is eligible
        // or actual allocation fails; no null pointer enters the DB loader.
        overflow.add({0x48,0x89,0xe8,0x4c,0x29,0xe8,0x48,0x8b,0x4b,0x18,0x4c,0x29,0xf1,
            0x48,0x2b,0xc1,0x48,0xa3});overflow.number(base+0x1670dcf0);
        overflow.absolute(0,base+memory.allocator+0x13f);overflow.add({0xff,0xe0});
        // A JMP keeps PMem_Alloc's original frame. Describe all its saved
        // registers, then the helper's shadow space. A separate post-call
        // range accounts for RSP after the shadow space has been restored.
        const std::vector<native_bridge::Code::Unwind> original_frame{
            {0,0x70},{0,0xc0},{0,0xd0},{0,0xe0},{0,0xf0},{0,0x92},
            {17,0},{0,0x34},{18,0},{0,0x54},{19,0},{0,0x64}};
        auto helper_frame=original_frame;helper_frame.push_back({4,0x52});
        const auto overflow_bridge=overflow_helper?code.split_function(overflow,restored_stack,helper_frame,original_frame):code.function(overflow,original_frame);
        const std::array<uintptr_t,4> bridges{code.function(begin),reader(code,storage.headers(),
            reinterpret_cast<uintptr_t>(storage.pointers().data())),retired,overflow_bridge};
        edits[0]={profile.begin,7,{0x41,0x8b,0x48,0x38,0x4d,0x89,0x08},{}};
        edits[1]={profile.reader,15,hunk_profile::reader_original,{}};
        constexpr unsigned char release_bytes[]{0x49,0x89,0x36,0xff,0x4f,0x38};
        const auto release=std::search(profile.release.begin(),profile.release.end(),std::begin(release_bytes),std::end(release_bytes));
        if(release==profile.release.end())return false;
        edits[2]={profile.release_entry+static_cast<uint32_t>(release-profile.release.begin()),6,{0x49,0x89,0x36,0xff,0x4f,0x38},{}};
        edits[3]={memory.allocator+0x135,10,{}, {}};
        std::copy_n(memory.bytes.data()+0x135,10,edits[3].original.data());
        for(size_t i=0;i<edits.size();++i) {
            auto& edit=edits[i];std::fill_n(edit.replacement.begin(),edit.size,static_cast<unsigned char>(0x90));
            edit.replacement[0]=(i==1 || i==2)?0xe8:0xe9;
            const auto delta=static_cast<intptr_t>(bridges[i])-static_cast<intptr_t>(base+edit.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)return false;
            const auto relative=static_cast<int32_t>(delta);memcpy(edit.replacement.data()+1,&relative,4);
        }
        for(size_t i=0;i<hunk_storage::header_count;++i) {
            const auto header=base+hunk_storage::headers_rva+i*hunk_storage::header_size;
            ranges[i]={header+hunk_storage::records_offset,header+0xf40};
        }
        ranges[11]={base+profile.push_entry,base+profile.push_entry+profile.push.size()};
        ranges[12]={base+profile.release_entry,base+profile.release_entry+profile.release.size()};
        ranges[13]={base+memory.allocator,base+memory.allocator+memory.bytes.size()};
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    template<class Read> bool capture(Read read) {
        const auto& profile=hunk_profile::profiles[legacy?1:0];
        std::array<unsigned char,126> push{};std::array<unsigned char,733> release{};
        if(!read(profile.push_entry,push.data(),push.size()) || push!=profile.push ||
           !read(profile.release_entry,release.data(),release.size()) || release!=profile.release)return false;
        const auto& memory=package_memory::profiles[legacy?1:0];
        std::array<unsigned char,567> allocator{};std::array<unsigned char,58> caller{};
        if(!read(memory.allocator,allocator.data(),allocator.size()) || allocator!=memory.bytes ||
           !read(package_memory::caller_start,caller.data(),caller.size()) || caller!=memory.caller)return false;
        std::array<unsigned char,16> aligned{};
        if(!read(package_memory::aligned_caller_start,aligned.data(),aligned.size()) || aligned!=package_memory::aligned_caller)return false;
        return storage.capture([&](uintptr_t address,void* out,size_t size){return read(static_cast<unsigned>(address-image),out,size);});
    }
    bool quiescent(native_compat::PausedThreads& threads) const{return threads.outside(ranges,true);}
};
}
