#pragma once
#include "stream_file_storage.hpp"
#include "stream_file_profile.hpp"
#include "native_bridge.hpp"
#include <stdexcept>
#include "paused_threads.hpp"
#include "weapon_patch_transaction.hpp"

namespace stream_file_bridges {
using Bytes=native_bridge::Bytes;
inline void absolute(Bytes& out,unsigned reg,uintptr_t value) {
    out.add({static_cast<unsigned char>(reg>=8?0x49:0x48),static_cast<unsigned char>(0xb8+(reg&7))});
    out.number(value);
}
inline void cmp(Bytes& out,unsigned left,unsigned right) {
    out.add({static_cast<unsigned char>(0x48|(left>=8?1:0)|(right>=8?4:0)),0x39,
        static_cast<unsigned char>(0xc0|((right&7)<<3)|(left&7))});
}
inline void lea_sum(Bytes& out,unsigned destination,unsigned right) {
    // Indexed forms use R10/R11 as the index; no RSP/R12 index ambiguity.
    out.add({static_cast<unsigned char>(0x48|(destination>=8?5:0)|(right>=8?2:0)),0x8d,
        static_cast<unsigned char>(0x84|((destination&7)<<3)),
        static_cast<unsigned char>(((right&7)<<3)|(destination&7))});
    out.number<int32_t>(0);
}
inline void target(Bytes& out,size_t at,size_t end) {
    if(end-at-1>127)throw std::runtime_error("Streaming bridge branch is out of reach");
    out[at]=static_cast<unsigned char>(end-at-1);
}
}

namespace stream_file_expansion {
struct State {
    stream_file_storage::Storage storage;
    native_bridge::Code code;
    std::vector<weapon_patch::Edit> edits;
    std::vector<native_compat::AddressRange> ranges;
    weapon_patch::Transaction transaction;
    uintptr_t image{};
    bool legacy{},active{},published{};
    uint32_t failed_guard{};

    static void jump(native_bridge::Bytes& out,uintptr_t address) {
        out.add({0xff,0x25,0,0,0,0});out.number(address);
    }
    uintptr_t bridge(const stream_file_profile::Site& site,std::span<const unsigned char> original,uintptr_t allocator) {
        using namespace stream_file_bridges;
        using namespace stream_file_storage;
        Bytes out;
        const auto shift=legacy?0x6c0u:0u;
        if(site.kind==stream_file_profile::Kind::allocator) {
            jump(out,allocator);return code.function(out);
        }
        out.add({0x41,0x53}); // Every bridge preserves the scratch register R11.
        if(site.kind==stream_file_profile::Kind::conversion) {
            absolute(out,11,native_slots);cmp(out,site.reg,11);out.add({0x72,0});const auto low=out.size()-1;
            absolute(out,11,maximum_slots);cmp(out,site.reg,11);out.add({0x73,0});const auto high=out.size()-1;
            out.insert(out.end(),original.begin(),original.end());
            absolute(out,11,storage.extra()-storage.original()-native_slots*stride);lea_sum(out,site.reg,11);
            out.add({0x41,0x5b,0xc3});target(out,low,out.size());target(out,high,out.size());
            out.insert(out.end(),original.begin(),original.end());out.add({0x41,0x5b,0xc3});
        } else if(site.kind==stream_file_profile::Kind::bound) {
            absolute(out,11,storage.last_address());
            if(site.bank) { // RBP's original comparison is 64-bit.
                out.add({0x45,0x8b,0x1b});cmp(out,site.reg,11);
            } else {
                out.add({static_cast<unsigned char>(0x41|(site.reg>=8?4:0)),0x3b,
                    static_cast<unsigned char>(0x03|((site.reg&7)<<3))});
            }
            out.add({0x41,0x5b,0x77,14});
            jump(out,image+site.rva+shift+site.size);jump(out,image+site.target+shift);
        } else if(site.kind==stream_file_profile::Kind::end) {
            absolute(out,11,storage.end_address(site.bank));
            out.add({static_cast<unsigned char>(0x49|(site.reg>=8?4:0)),0x8b,
                static_cast<unsigned char>(0x03|((site.reg&7)<<3)),0x41,0x5b,0xc3});
        } else if(site.kind==stream_file_profile::Kind::step) {
            out.insert(out.end(),original.begin(),original.end());
            absolute(out,11,storage.original()+native_slots*stride+(site.bank?0x128:0x108));
            cmp(out,site.reg,11);out.add({0x75,10});
            absolute(out,site.reg,storage.extra()+(site.bank?0x128:0x108));
            out.add({0x41,0x5b,0xc3});
        }
        return code.function(out,{{2,2}});
    }
    bool prepare(uintptr_t base,bool old,uintptr_t allocator) {
        if(image || !allocator)return false;
        image=base;legacy=old;
        if(!storage.prepare(base) || !code.prepare(base))return false;
        for(const auto& site:stream_file_profile::sites) {
            weapon_patch::Edit edit{site.rva+(old?0x6c0u:0u),site.size,old?site.old_bytes:site.bytes,{}};
            const auto function=bridge(site,{edit.original.data(),edit.size},allocator);
            const auto delta=static_cast<intptr_t>(function)-static_cast<intptr_t>(image+edit.rva+5);
            if(delta<INT32_MIN || delta>INT32_MAX)return false;
            edit.replacement.fill(0x90);
            edit.replacement[0]=(site.kind==stream_file_profile::Kind::bound || site.kind==stream_file_profile::Kind::allocator)?0xe9:0xe8;
            const auto relative=static_cast<int32_t>(delta);std::memcpy(edit.replacement.data()+1,&relative,4);
            edits.push_back(edit);ranges.push_back({image+edit.rva,image+edit.rva+edit.size});
        }
        // No record or native worker base moves. Only the old allocator must
        // finish entirely before replacing its ring algorithm. Requiring the
        // infinite stream worker's whole body to finish would never become idle.
        ranges.push_back({base+0x2121e70+(old?0x6c0:0),base+0x2121fdb+(old?0x6c0:0)});
        ranges.push_back({reinterpret_cast<uintptr_t>(code.data()),reinterpret_cast<uintptr_t>(code.data())+code.size()});
        return weapon_patch::Transaction::valid(edits) && code.seal();
    }
    template<class Read> bool validate_guards(Read read) {
        failed_guard=0;std::array<unsigned char,64> bytes{};
        for(const auto& guard:stream_file_profile::guards) {
            const auto at=guard.rva+(legacy?0x6c0u:0u);
            const auto& expected=legacy?guard.old_bytes:guard.bytes;
            if(!read(at,bytes.data(),guard.size) || std::memcmp(bytes.data(),expected.data(),guard.size)) {
                failed_guard=at;return false;
            }
        }
        return true;
    }
    bool quiescent(native_compat::PausedThreads& threads) const{return threads.outside(ranges,true);}
    template<class Read,class Write> bool apply(Read& read,Write& write) {
        const auto absolute=[&](uintptr_t at,void* out,size_t size) {
            return at>=image && at-image<=UINT32_MAX && read(static_cast<uint32_t>(at-image),out,size);
        };
        if(active || !validate_guards(read) || !storage.validate(absolute) || !transaction.apply(edits,read,write))return false;
        active=true;return true;
    }
    bool publish() {if(!active)return false;published=true;return true;}
    template<class Read,class Write> bool restore(Read& read,Write& write) {
        if(published || storage.capacity()!=stream_file_storage::native_slots)return false;
        if(!transaction.restore(edits,read,write))return false;active=false;return true;
    }
    int allocate() noexcept{return active?storage.allocate():-1;}
};
}
