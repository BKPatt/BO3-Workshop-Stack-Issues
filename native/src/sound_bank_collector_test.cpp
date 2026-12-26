#include "sound_bank_collector.hpp"
#include "sound_bank_expansion.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Native {
    unsigned char* base=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x18100000,MEM_RESERVE,PAGE_READWRITE));
    Native(){check(base!=nullptr,"Reserve collector image");}
    ~Native(){if(base)VirtualFree(base,0,MEM_RELEASE);}
    void commit(uint32_t at,size_t size) {
        const auto page=at&~uint32_t{4095};
        check(VirtualAlloc(base+page,size+at-page,MEM_COMMIT,PAGE_READWRITE)!=nullptr,"Commit collector fixture");
    }
    void seed(uint32_t at,const void* bytes,size_t size){commit(at,size);std::memcpy(base+at,bytes,size);}
    uintptr_t address() const{return reinterpret_cast<uintptr_t>(base);}
};
std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[]="0123456789abcdef";std::string text;
    for(auto value:bytes){text+=digits[value>>4];text+=digits[value&15];}return text;
}
void export_component(const std::filesystem::path& directory,const sound_bank_collector::Component& component) {
    if(directory.empty())return;
    std::filesystem::create_directories(directory);
    std::ofstream out(directory/(component.legacy?"collector-production-21201493.json":"collector-production-24784313.json"));
    out<<"{\"build\":\""<<(component.legacy?"21201493":"24784313")<<"\",\"image\":"<<component.image
        <<",\"original\":"<<reinterpret_cast<uintptr_t>(component.banks->original())
        <<",\"extra\":"<<reinterpret_cast<uintptr_t>(component.banks->extra())
        <<",\"capacity_address\":"<<reinterpret_cast<uintptr_t>(component.banks->capacity_address())
        <<",\"pointers\":"<<reinterpret_cast<uintptr_t>(component.cache->pointers.data())
        <<",\"count\":"<<reinterpret_cast<uintptr_t>(&component.cache->count)
        <<",\"code\":{\"address\":"<<reinterpret_cast<uintptr_t>(component.code.data())<<",\"bytes\":\""
        <<hex({component.code.data(),component.code.size()})<<"\"},\"edits\":[";
    bool comma=false;
    for(const auto& edit:component.edits) {
        if(comma)out<<',';comma=true;
        out<<"{\"rva\":"<<edit.rva<<",\"original\":\""<<hex({edit.original.data(),edit.size})
            <<"\",\"replacement\":\""<<hex({edit.replacement.data(),edit.size})<<"\"}";
    }
    out<<"]}\n";check(out.good(),"Write collector production manifest");
}
size_t check_unwind(const sound_bank_collector::Component& component) {
    size_t cases=0;
    for(const auto& edit:component.edits)if(edit.replacement[0]==0xe8) {
        int32_t relative{};std::memcpy(&relative,edit.replacement.data()+1,4);
        const auto address=component.image+edit.rva+5+static_cast<intptr_t>(relative);
        DWORD64 image{};const auto* function=RtlLookupFunctionEntry(address,&image,nullptr);
        check(function!=nullptr,"Collector bridge has no unwind registration");
        const auto size=image+function->EndAddress-address;
        for(size_t offset:{size_t{0},size_t{2},size-3,size-1}) {
            std::array<DWORD64,6> stack{};constexpr DWORD64 caller=0x1234567812345678;
            const auto rsp=reinterpret_cast<DWORD64>(&stack[2]);stack[1]=0x111222;stack[2]=caller;
            CONTEXT context{};context.ContextFlags=CONTEXT_ALL;context.Rip=address+offset;
            context.Rsp=offset==0 || offset==size-1?rsp:rsp-8;
            void* handler{};DWORD64 establisher{};
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,image,context.Rip,const_cast<PRUNTIME_FUNCTION>(function),
                &context,&handler,&establisher,nullptr);
            check(context.Rip==caller && context.Rsp==rsp+8,"Collector bridge failed native Windows unwind");++cases;
        }
    }
    return cases;
}
}

int main(int argc,char** argv) try {
    using namespace sound_bank_collector;
    const auto directory=argc==2?std::filesystem::path(argv[1]):std::filesystem::path{};
    size_t guards{},rollbacks{},foreign{},refusals{},unwinds{};
    for(bool legacy:{false,true}) {
        Native native;const auto base=native.address();const uint32_t shift=legacy?0x6c0:0;
        native.commit(sound_bank_expansion::records_rva,32*sound_bank_storage::record_size);
        sound_bank_expansion::State sound;
        check(sound.prepare(base,legacy,{reinterpret_cast<sound_bank_storage::Record*>(native.base+sound_bank_expansion::records_rva),32},
            {base+0x1000,base+0x2000,base+0x3000,base+0x4000,base+0x5000}),"Prepare actual sound State");
        Component component;check(component.prepare(base,legacy,sound.storage),"Prepare coordinated collector");
        unwinds+=check_unwind(component);
        check(component.edits.size()==9 && component.append_to(sound.edits) && sound.edits.size()==50,
            "Append collector to actual sound ownership transaction");
        const auto original_size=sound.edits.size();
        check(!component.append_to(sound.edits) && sound.edits.size()==original_size,"Accepted duplicate collector edits");
        const auto& expected=legacy?profile::bytes_21201493:profile::bytes_24784313;
        for(const auto& guard:profile::guards)native.seed(guard.begin+shift,expected.data()+guard.offset,guard.end-guard.begin);
        for(const auto& edit:sound.edits)native.seed(edit.rva,edit.original.data(),edit.size);
        std::array<uintptr_t,8> original{0x1100,0x2200,0x3300,0x4400,0x5500,0x6600,0x7700,0x8800};
        uint32_t count=3;native.seed(pointers_rva,original.data(),sizeof(original));native.seed(count_rva,&count,4);
        auto read=[&](uint32_t at,void* out,size_t size) {SIZE_T copied{};
            return ReadProcessMemory(GetCurrentProcess(),native.base+at,out,size,&copied) && copied==size;};
        auto absolute=[&](uintptr_t at,void* out,size_t size) {
            return at>=base && at-base<=UINT32_MAX && read(static_cast<uint32_t>(at-base),out,size);};
        auto write=[&](uint32_t at,const unsigned char* bytes,size_t size){std::memcpy(native.base+at,bytes,size);return true;};
        const auto unchanged=[&]() {
            check(!std::memcmp(native.base+pointers_rva,original.data(),sizeof(original)) &&
                !std::memcmp(native.base+count_rva,&count,4),"Collector changed original eight-pointer cache/count");
            check(component.validate_guards(absolute),"Collector failed full original guard restoration");
            for(const auto& edit:sound.edits)
                check(!std::memcmp(native.base+edit.rva,edit.original.data(),edit.size),"Combined sound rollback changed original instruction");
        };
        check(component.validate_guards(absolute) && component.capture(absolute),"Capture guarded collector cache");
        check(component.cache->count==count && std::equal(original.begin(),original.end(),component.cache->pointers.begin()) &&
            std::all_of(component.cache->pointers.begin()+8,component.cache->pointers.end(),[](auto p){return !p;}),
            "Collector snapshot did not preserve eight original pointers and initialize tail");
        const uint32_t invalid=9;native.seed(count_rva,&invalid,4);
        check(!component.capture(absolute) && !component.captured,"Accepted native count beyond original eight-pointer cache");++refusals;
        native.seed(count_rva,&count,4);
        for(unsigned fail=0;fail<2;++fail) {
            size_t reads=0;auto unreadable=[&](uintptr_t at,void* out,size_t size){return reads++!=fail && absolute(at,out,size);};
            check(!component.capture(unreadable) && !component.captured,"Accepted unreadable native collector snapshot");++refusals;
        }
        // Fresh activation snapshot, including sources changed after prepare.
        original[0]=0x99887766;count=8;native.seed(pointers_rva,original.data(),sizeof(original));native.seed(count_rva,&count,4);
        check(component.capture(absolute) && component.cache->count==8 && component.cache->pointers[0]==original[0],"Used stale collector snapshot");
        for(const auto& guard:profile::guards)for(uint32_t n=0;n<guard.end-guard.begin;++n) {
            native.base[guard.begin+shift+n]^=0x80;
            check(!component.validate_guards(absolute),"Accepted changed native collector/caller/selection byte");
            native.base[guard.begin+shift+n]^=0x80;++guards;
        }
        for(size_t fail=0;fail<sound.edits.size();++fail)for(bool after:{false,true}) {
            bool injected=false;const auto& target=sound.edits[fail];
            auto failing=[&](uint32_t at,const unsigned char* bytes,size_t size) {
                if(!injected && at==target.rva && !std::memcmp(bytes,target.replacement.data(),size)) {
                    injected=true;if(after)write(at,bytes,size);return false;
                }
                return write(at,bytes,size);
            };
            check(!sound.transaction.apply(sound.edits,read,failing) && injected && sound.transaction.rollback_ok,
                "Combined sound/collector failure did not roll back completely");
            unchanged();++rollbacks;
        }
        for(const auto& target:component.edits) {
            native.base[target.rva]^=0x80;
            check(!sound.transaction.apply(sound.edits,read,write),"Accepted foreign collector instruction");
            native.base[target.rva]^=0x80;++refusals;
            check(sound.transaction.apply(sound.edits,read,write),"Apply actual combined sound/collector manifest");
            native.base[target.rva]^=0x80;const auto changed=native.base[target.rva];
            check(!sound.transaction.restore(sound.edits,read,write) && native.base[target.rva]==changed,
                "Rollback overwrote a foreign-owned collector instruction");
            native.seed(target.rva,target.replacement.data(),target.size);
            check(sound.transaction.restore(sound.edits,read,write),"Restore remaining owned collector edit");
            unchanged();++foreign;
        }
        export_component(directory,component);
    }
    std::cout<<"PASS: both builds, 50 combined sound/collector edits, "<<guards<<" full-guard mutations, "
        <<rollbacks<<" before/after-write rollbacks, "<<foreign<<" foreign ownership cases, "<<refusals
        <<" instruction/snapshot refusals, "<<unwinds<<" Windows unwind cases; original eight-pointer cache/count preserved.\n";
    return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
