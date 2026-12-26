#include "sound_bank_loading.hpp"
#include <bit>
#include <cstdlib>
#include <iostream>

namespace {
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Probe {
    std::array<uint64_t,16> input{},output{};
    uint64_t flags{},stack_before{},stack_after{};
    std::array<std::array<uint64_t,2>,6> xmm_input{},xmm_output{};
};
void memory(native_bridge::Bytes& out,bool load,unsigned reg,uint32_t offset) {
    out.add({static_cast<unsigned char>(0x49|(reg>=8?4:0)),static_cast<unsigned char>(load?0x8b:0x89),
        static_cast<unsigned char>(0x87|((reg&7)<<3))});out.number(offset);
}
uintptr_t wrapper(native_bridge::Code& code,uintptr_t target) {
    native_bridge::Bytes out;
    for(unsigned reg:{3u,5u,6u,7u,12u,13u,14u,15u}) {
        if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x50+(reg&7)));
    }
    out.add({0x48,0x83,0xec,0x28,0x49,0x89,0xcf,0x4c,0x89,0x7c,0x24,0x20});
    memory(out,false,4,offsetof(Probe,stack_before));
    for(unsigned reg=0;reg<15;++reg)if(reg!=4)memory(out,true,reg,reg*8);
    for(unsigned reg=0;reg<6;++reg) {
        out.add({0xf3,0x41,0x0f,0x6f,static_cast<unsigned char>(0x87|(reg<<3))});
        out.number<uint32_t>(offsetof(Probe,xmm_input)+reg*16);
    }
    memory(out,true,15,15*8);out.add({0x68,0x02,0x02,0,0,0x9d});
    out.add({0xff,0x15,2,0,0,0,0xeb,8});out.number(target);
    out.add({0x9c,0x41,0x57,0x4c,0x8b,0x7c,0x24,0x30});
    for(unsigned reg=0;reg<15;++reg)if(reg!=4)memory(out,false,reg,offsetof(Probe,output)+reg*8);
    out.add({0x48,0x8b,0x04,0x24});memory(out,false,0,offsetof(Probe,output)+15*8);
    out.add({0x48,0x8b,0x44,0x24,8});memory(out,false,0,offsetof(Probe,flags));
    out.add({0x48,0x8d,0x44,0x24,16});memory(out,false,0,offsetof(Probe,stack_after));
    memory(out,false,0,offsetof(Probe,output)+4*8);
    for(unsigned reg=0;reg<6;++reg) {
        out.add({0xf3,0x41,0x0f,0x7f,static_cast<unsigned char>(0x87|(reg<<3))});
        out.number<uint32_t>(offsetof(Probe,xmm_output)+reg*16);
    }
    out.add({0x48,0x8d,0x64,0x24,16,0x48,0x83,0xc4,0x28});
    for(unsigned reg:{15u,14u,13u,12u,7u,6u,5u,3u}) {
        if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x58+(reg&7)));
    }
    out.push_back(0xc3);return code.function(out);
}
uint64_t flags(uint32_t left,uint32_t right) {
    const uint32_t result=left-right;
    return (left<right?1:0)|((std::popcount(static_cast<unsigned char>(result))%2)==0?4:0)|
        ((left^right^result)&16)|(result==0?64:0)|((result>>31)?128:0)|
        ((((left^right)&(left^result))>>31)?2048:0);
}
size_t unwind(const sound_bank_bridges::Function& fn) {
    std::vector<size_t> points{0,fn.push_size};
    for(const auto epilogue:fn.epilogues) {points.push_back(epilogue);points.push_back(epilogue+fn.push_size);}
    for(size_t offset:points) {
        DWORD64 base{};const auto entry=RtlLookupFunctionEntry(fn.address+offset,&base,nullptr);
        check(entry!=nullptr,"Sound iterator lacks Windows unwind metadata");
        alignas(16) std::array<uint64_t,64> stack{};
        stack[49]=0x123456789abcdef0;
        const bool returned=std::any_of(fn.epilogues.begin(),fn.epilogues.end(),[&](size_t e){return offset==e+fn.push_size;});
        const size_t used=offset==0 || returned?0:8;
        CONTEXT context{};context.ContextFlags=CONTEXT_FULL;
        context.Rip=fn.address+offset;context.Rsp=reinterpret_cast<uintptr_t>(&stack[49])-used;
        context.Rbx=0x12340000;context.Rbp=0x56780000;
        void* handler{};DWORD64 frame{};
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,entry,&context,&handler,&frame,nullptr);
        check(context.Rip==stack[49] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[50]) &&
            context.Rbx==0x12340000 && context.Rbp==0x56780000,"Sound iterator unwind changed parent stack/registers");
    }
    return points.size();
}
struct EnsureCall {sound_bank_storage::Storage* value{};uint32_t patch{};bool result{},allow{};};
EnsureCall ensure_call;
void ensure_probe(sound_bank_storage::Storage* value,uint32_t patch) {
    ensure_call.value=value;ensure_call.patch=patch;
    if(ensure_call.allow)ensure_call.result=value->ensure_slots(patch?2:1);
    else ensure_call.result=value->ensure_slots(patch?2:1,0,0,0,[](void*,size_t){return false;},
        [](uint32_t)->sound_bank_storage::Record*{return nullptr;});
}
size_t allocator_unwind(const sound_bank_loading::Function& fn) {
    const std::vector<std::pair<size_t,size_t>> points{{0,0},{1,8},{2,16},{3,24},{5,32},{7,40},{9,48},{11,56},{18,184},
        {fn.size-19,184},{fn.size-12,56},{fn.size-10,48},{fn.size-8,40},{fn.size-6,32},{fn.size-4,24},
        {fn.size-3,16},{fn.size-2,8},{fn.size-1,0}};
    for(const auto& [offset,used]:points) {
        DWORD64 base{};const auto entry=RtlLookupFunctionEntry(fn.address+offset,&base,nullptr);
        check(entry!=nullptr,"Sound allocator lacks unwind metadata");
        std::array<uint64_t,64> stack{};stack[49]=0x123456789abcdef0;
        CONTEXT context{};context.ContextFlags=CONTEXT_FULL;
        context.Rip=fn.address+offset;context.Rsp=reinterpret_cast<uintptr_t>(&stack[49])-used;
        context.Rbx=0x1234;context.Rbp=0x5678;
        void* handler{};DWORD64 frame{};
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,entry,&context,&handler,&frame,nullptr);
        check(context.Rip==stack[49] && context.Rsp==reinterpret_cast<uintptr_t>(&stack[50]) &&
            context.Rbx==0x1234 && context.Rbp==0x5678,"Sound allocator unwind lost parent stack/registers");
    }
    return points.size();
}
size_t allocation_cases(size_t& unwind_cases) {
    using namespace sound_bank_storage;
    size_t cases{};
    const auto image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for(bool legacy:{false,true})for(bool allow:{false,true})for(uint32_t free:{0u,1u,2u})for(uint32_t patch:{0u,1u,UINT32_MAX}) {
        std::vector<Record> records(32);for(auto& record:records)record.bank=1;
        for(uint32_t i=0;i<free;++i)records[i*7].bank=0;
        const auto before=records;
        Storage storage;check(storage.prepare(records),"Prepare native allocation callback storage");
        native_bridge::Code code;check(code.prepare(image),"Prepare allocation callback arena");
        native_bridge::Bytes helper;
        sound_bank_bridges::absolute(helper,11,0xbadbadbad);
        for(unsigned char offset:{8,16,24,32})helper.add({0x4c,0x89,0x5c,0x24,offset});
        helper.add({0x48,0x83,0xec,0x28});
        sound_bank_bridges::absolute(helper,0,reinterpret_cast<uintptr_t>(&ensure_probe));helper.add({0xff,0xd0});
        for(unsigned reg:{0u,1u,2u,8u,9u,10u,11u})sound_bank_bridges::absolute(helper,reg,0xbad000000000ull+reg);
        for(unsigned reg=0;reg<6;++reg)helper.add({0x66,0x0f,0xef,static_cast<unsigned char>(0xc0|(reg<<3)|reg)});
        helper.add({0x48,0x83,0xc4,0x28,0xc3});
        // Only the production allocator is unwound below; this test helper's
        // deliberate ABI clobbers exercise saved GPRs/XMMs and all home slots.
        const auto callback=code.function(helper);
        const auto fn=sound_bank_loading::allocator(code,callback,storage);
        const auto run=reinterpret_cast<void(*)(Probe*)>(wrapper(code,fn.address));
        check(code.seal(),"Seal allocation callback arena");
        if(!allow && !free && !patch)unwind_cases+=allocator_unwind(fn);
        Probe probe;
        for(unsigned reg=0;reg<16;++reg)probe.input[reg]=0x1234567800000000ull+reg;
        probe.input[15]=0xfedcba9800000000ull|patch;
        for(unsigned reg=0;reg<6;++reg)probe.xmm_input[reg]={0x123456789abcdef0ull+reg,0xfedcba9876543210ull-reg};
        ensure_call={nullptr,0,false,allow};run(&probe);
        for(unsigned reg=0;reg<16;++reg)if(reg!=4)check(probe.output[reg]==probe.input[reg],"Sound allocation changed a live native register");
        check(probe.xmm_output==probe.xmm_input && probe.stack_before==probe.stack_after,
            "Sound allocation changed native XMM state or the stack");
        const auto required=patch?2u:1u;
        check(ensure_call.value==&storage && ensure_call.patch==patch && ensure_call.result==(allow || free>=required),
            "Sound allocation requested the wrong number of records or ignored refusal");
        check(storage.capacity()==(allow && free<required?160u:32u) &&
            std::memcmp(records.data(),before.data(),records.size()*record_size)==0,
            "Sound allocation moved native records or changed capacity after refusal");
        check((legacy?sound_bank_profile::ensure_site.legacy:sound_bank_profile::ensure_site.current)==
            0x2510a58+(legacy?0x6c0:0),"Wrong allocation insertion profile");
        ++cases;
    }
    return cases;
}
}
int main() try {
    using namespace sound_bank_storage;
    size_t cases{},index_cases{},sort_cases{},countdown_cases{},reverse_cases{},counter_cases{},unwind_cases{};
    for(bool legacy:{false,true}) {
        const auto image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        std::vector<Record> native(original_records);for(auto& r:native)r.bank=1;
        Storage storage;check(storage.prepare(native),"Prepare native sound records");
        sound_bank_bridges::ForwardReaders readers;
        check(readers.prepare(image,legacy,storage),"Prepare exact-profile sound iterators");
        native_bridge::Code harness;check(harness.prepare(image),"Prepare native test wrappers");
        using Run=void(*)(Probe*);
        std::vector<Run> actual,control;
        for(size_t i=0;i<readers.functions.size();++i) {
            const auto& site=sound_bank_profile::forward_sites[i];
            check(readers.edits[i].rva==(legacy?site.legacy:site.current),"Wrong game profile selected");
            actual.push_back(reinterpret_cast<Run>(wrapper(harness,readers.functions[i].address)));
            std::vector<unsigned char> original(site.bytes.begin(),site.bytes.begin()+site.size);original.push_back(0xc3);
            control.push_back(reinterpret_cast<Run>(wrapper(harness,harness.function(original))));
            unwind_cases+=unwind(readers.functions[i]);
        }
        std::vector<Run> index_actual,index_control;
        std::vector<sound_bank_bridges::Function> index_functions;
        for(const auto& site:sound_bank_profile::index_sites) {
            const auto fn=sound_bank_bridges::indexed(harness,site,storage);
            index_functions.push_back(fn);
            index_actual.push_back(reinterpret_cast<Run>(wrapper(harness,fn.address)));
            std::vector<unsigned char> original(site.bytes.begin(),site.bytes.end());original.push_back(0xc3);
            index_control.push_back(reinterpret_cast<Run>(wrapper(harness,harness.function(original))));
            // Function tables become visible when this arena is sealed below.
        }
        std::vector<sound_bank_bridges::Function> other_functions;
        const auto tested=[&](sound_bank_bridges::Function fn) {
            other_functions.push_back(fn);
            return reinterpret_cast<Run>(wrapper(harness,fn.address));
        };
        const auto captured=[&](const auto& bytes,size_t size) {
            std::vector<unsigned char> body(bytes.begin(),bytes.begin()+size);body.push_back(0xc3);
            return reinterpret_cast<Run>(wrapper(harness,harness.function(body)));
        };
        const auto fragment_control=[&](const sound_bank_profile::Fragment& fragment) {
            return captured(legacy?fragment.legacy_bytes:fragment.current_bytes,fragment.size);
        };
        std::vector<Run> countdown_actual,countdown_control;
        for(const auto& site:sound_bank_profile::countdown_sites) {
            countdown_actual.push_back(tested(sound_bank_bridges::countdown(harness,site,storage)));
            countdown_control.push_back(captured(site.bytes,site.size));
        }
        const Run count_start=tested(sound_bank_bridges::counter_start(harness,false,storage));
        const Run progress_start=tested(sound_bank_bridges::counter_start(harness,true,storage));
        const Run count_start_control=fragment_control(sound_bank_profile::countdown_start);
        const Run progress_start_control=fragment_control(sound_bank_profile::progress_start);
        const Run reverse_start=tested(sound_bank_bridges::reverse_start(harness,storage));
        const Run reverse_step=tested(sound_bank_bridges::reverse_step(harness,storage));
        const Run reverse_control=fragment_control(sound_bank_profile::reverse_step);
        const Run refresh_bound=tested(sound_bank_bridges::refresh_bound(harness,storage));
        const Run refresh_control=fragment_control(sound_bank_profile::refresh_bound);
        using Compare=Storage::Compare;
        const auto compare=reinterpret_cast<Compare>(harness.function(std::vector<unsigned char>(
            sound_bank_profile::comparator_bytes.begin(),sound_bank_profile::comparator_bytes.end())));
        check(harness.seal(),"Seal native test wrappers");
        for(const auto& fn:index_functions)unwind_cases+=unwind(fn);
        for(const auto& fn:other_functions)unwind_cases+=unwind(fn);
        for(bool expanded:{false,true}) {
            if(expanded)check(storage.ensure_spare() && storage.capacity()==160,"Expand sound records for machine-code tests");
            const auto probe_input=[] {
                Probe result;
                for(unsigned reg=0;reg<16;++reg)result.input[reg]=0x1122334400000000ull+reg;
                return result;
            };
            const auto compare_registers=[](const Probe& actual,const auto& expected,const char* message) {
                for(unsigned reg=0;reg<16;++reg)if(reg!=4)check(actual.output[reg]==expected[reg],message);
                check(actual.stack_before==actual.stack_after,"Sound bridge changed parent stack");
            };
            for(unsigned kind=0;kind<2;++kind) {
                auto probe=probe_input();probe.input[8]=1;auto golden=probe;
                (kind?progress_start_control:count_start_control)(&golden);
                (kind?progress_start:count_start)(&probe);
                auto expected=golden.output;expected[kind?2:7]=storage.capacity();
                compare_registers(probe,expected,"Sound countdown setup changed unrelated registers");
                check((probe.flags&0x8c5)==(golden.flags&0x8c5),"Sound countdown setup changed native flags");
                ++counter_cases;
            }
            for(size_t site_index=0;site_index<countdown_actual.size();++site_index) {
                const auto& site=sound_bank_profile::countdown_sites[site_index];
                for(uint32_t slot=0;slot<storage.capacity();++slot) {
                    auto probe=probe_input();
                    probe.input[site.pointer]=reinterpret_cast<uintptr_t>(storage.at(slot))+site.field;
                    probe.input[site.counter]=storage.capacity()-slot;
                    auto golden=probe;countdown_control[site_index](&golden);countdown_actual[site_index](&probe);
                    auto expected=golden.output;
                    expected[site.pointer]=slot+1<storage.capacity()?reinterpret_cast<uintptr_t>(storage.at(slot+1))+site.field:
                        probe.input[site.pointer]+record_size;
                    compare_registers(probe,expected,"Sound countdown skipped/repeated a record or changed native state");
                    check((probe.flags&0x8d5)==(golden.flags&0x8d5),"Sound countdown changed ADD carry or DEC flags");
                    ++countdown_cases;
                }
                // CF must still come from ADD when the pointer arithmetic wraps;
                // DEC supplies every other arithmetic flag, including at INT64_MIN.
                for(uint64_t remaining:{0ull,1ull,0x8000000000000000ull,0xffffffffffffffffull}) {
                    auto probe=probe_input();probe.input[site.pointer]=UINT64_MAX-10;probe.input[site.counter]=remaining;
                    auto golden=probe;countdown_control[site_index](&golden);countdown_actual[site_index](&probe);
                    compare_registers(probe,golden.output,"Sound countdown overflow control changed registers");
                    check((probe.flags&0x8d5)==(golden.flags&0x8d5),"Sound countdown overflow control changed native flags");
                    ++countdown_cases;
                }
            }
            {
                auto probe=probe_input();reverse_start(&probe);auto expected=probe.input;
                expected[5]=storage.capacity()-1;expected[3]=reinterpret_cast<uintptr_t>(storage.at(storage.capacity()-1));
                compare_registers(probe,expected,"Sound reverse iteration started from the wrong last record");
                check((probe.flags&0x8d5)==0,"Sound reverse setup changed flags preserved by native MOV/LEA");
                ++counter_cases;
            }
            for(uint32_t slot=storage.capacity();slot--;) {
                auto probe=probe_input();probe.input[3]=reinterpret_cast<uintptr_t>(storage.at(slot));
                probe.input[5]=0xfedcba9800000000ull|slot;
                probe.input[14]=reinterpret_cast<uintptr_t>(storage.original());
                auto golden=probe;
                golden.input[3]=reinterpret_cast<uintptr_t>(storage.original())+size_t{slot}*record_size;
                reverse_control(&golden);reverse_step(&probe);
                auto expected=golden.output;expected[3]=slot?reinterpret_cast<uintptr_t>(storage.at(slot-1)):
                    reinterpret_cast<uintptr_t>(storage.original())-record_size;
                compare_registers(probe,expected,"Sound reverse traversal skipped/repeated a record or changed native state");
                check((probe.flags&0x8d5)==(golden.flags&0x8d5),"Sound reverse loop changed native logical termination flags");
                ++reverse_cases;
            }
            for(uint32_t index:{0u,31u,32u,159u,160u,65535u,0x7fffffffu,0x80000000u,UINT32_MAX}) {
                auto probe=probe_input();probe.input[3]=0xfedcba9800000000ull|index;auto golden=probe;
                refresh_control(&golden);refresh_bound(&probe);
                compare_registers(probe,golden.output,"Sound refresh bound changed the native signed index extension");
                check((probe.flags&0x8d5)==flags(index,storage.capacity()),"Sound refresh bound used the wrong comparison width");
                ++counter_cases;
            }
            for(size_t i=0;i<actual.size();++i) {
                const auto& site=sound_bank_profile::forward_sites[i];
                for(uint32_t index:{0u,31u,32u,33u,159u,160u,65535u,0x7fffffffu,0x80000000u,UINT32_MAX})
                    for(uintptr_t pointer:{reinterpret_cast<uintptr_t>(storage.original()),
                        reinterpret_cast<uintptr_t>(storage.original()+30),reinterpret_cast<uintptr_t>(storage.original()+31),
                        reinterpret_cast<uintptr_t>(storage.extra()),reinterpret_cast<uintptr_t>(storage.extra()+5)}) {
                        Probe probe;
                        for(unsigned reg=0;reg<16;++reg)probe.input[reg]=0x1122334400000000ull+reg;
                        probe.input[site.pointer]=pointer+site.field;
                        probe.input[site.index]=0xfedcba9800000000ull|index;
                        Probe golden=probe;if(!expanded)control[i](&golden);
                        actual[i](&probe);
                        auto expected=probe.input;
                        expected[site.pointer]=storage.advance(probe.input[site.pointer],site.field);
                        for(unsigned reg=0;reg<16;++reg)if(reg!=4)
                            check(probe.output[reg]==expected[reg],"Native sound iterator changed an unrelated register or crossed the wrong boundary");
                        check(probe.stack_before==probe.stack_after && (probe.flags&0x8d5)==flags(index,storage.capacity()),
                            "Native sound iterator changed the stack or final comparison flags");
                        if(!expanded) {
                            for(unsigned reg=0;reg<16;++reg)if(reg!=4)
                                check(probe.output[reg]==golden.output[reg],"Unexpanded bridge disagrees with captured native fragment");
                            check((probe.flags&0x8d5)==(golden.flags&0x8d5),"Unexpanded bridge changed native flags");
                        }
                        ++cases;
                    }
            }
            for(size_t i=0;i<index_actual.size();++i) {
                const auto& site=sound_bank_profile::index_sites[i];
                for(uint64_t index:{0ull,1ull,30ull,31ull,32ull,33ull,159ull,160ull,65534ull,
                    65535ull,0xffffffffull,0x7fffffffffffffffull,0xffffffffffffffffull}) {
                    Probe probe;for(unsigned reg=0;reg<16;++reg)probe.input[reg]=0x1122334400000000ull+reg;
                    probe.input[site.reg]=index;Probe golden=probe;
                    index_control[i](&golden);index_actual[i](&probe);
                    auto expected=golden.output;
                    if(expanded && index>=32)expected[site.reg]+=reinterpret_cast<uintptr_t>(storage.extra())-
                        reinterpret_cast<uintptr_t>(storage.original())-original_records*record_size;
                    for(unsigned reg=0;reg<16;++reg)if(reg!=4)
                        check(probe.output[reg]==expected[reg],"Segmented index addressing changed native registers or selected the wrong record");
                    check((probe.flags&0x801)==(golden.flags&0x801) && probe.stack_before==probe.stack_after,
                        "Segmented index addressing changed native overflow/carry or stack ownership");
                    ++index_cases;
                }
            }
        }
        // Run the actual native comparator against the segmented sorting code,
        // including empty records, unsigned priority extremes and duplicate keys.
        for(unsigned pass=0;pass<3;++pass) {
            for(uint32_t i=0;i<storage.capacity();++i) {
                auto* r=storage.at(i);r->bank=i%7==0?0:i+1;
                std::memset(r->state.data(),static_cast<unsigned char>(i),r->state.size());
                std::memcpy(r->state.data(),&i,4);
                const uint32_t priority=pass==0?i:pass==1?UINT32_MAX-i:(i%5)*0x40000000u;
                std::memcpy(reinterpret_cast<unsigned char*>(r)+0x1258,&priority,4);
            }
            std::vector<Record> expected;for(uint32_t i=0;i<storage.capacity();++i)expected.push_back(*storage.at(i));
            std::qsort(expected.data(),expected.size(),record_size,compare);
            check(storage.sort(compare,std::qsort),"Segmented sort rejected native comparator");
            std::vector<bool> seen(storage.capacity());
            for(uint32_t i=0;i<storage.capacity();++i) {
                const auto* r=storage.at(i);uint32_t id{};std::memcpy(&id,r->state.data(),4);
                check(id<seen.size() && !seen[id],"Native comparator sort lost/duplicated a record");seen[id]=true;
                check(!i || compare(storage.at(i-1),r)<=0,"Segmented sort disagrees with native priority/empty ordering");
                check(r->bank==(id%7==0?0:id+1),"Sound bank pointer separated from sorted metadata");
                check(std::memcmp(r,&expected[i],record_size)==0,"Segmented adapter changed the supplied sorter's exact record order");
                for(size_t field=4;field<r->state.size();++field)if(field<0x1250 || field>=0x1254)
                    check(r->state[field]==static_cast<unsigned char>(id),"Native comparator sort corrupted a record field");
            }
            ++sort_cases;
        }
    }
    const auto allocations=allocation_cases(unwind_cases);
    std::cout<<cases<<" native sound iterator cases, "<<index_cases<<" native indexed-address cases, "<<sort_cases
        <<" native-comparator segmented sorts, "<<countdown_cases<<" countdown cases, "<<reverse_cases
        <<" reverse steps, "<<counter_cases<<" counter/setup cases, "<<allocations<<" allocation ABI cases, and "
        <<unwind_cases<<" Windows unwind cases passed.\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';return 1;
}
