#pragma once
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include "wait_status.hpp"
#include "native_scalar.hpp"
#include "address_range.hpp"

namespace native_compat {
struct IdleWorker {
    DWORD thread{};
    uintptr_t continuation{};
    AddressRange refreshed_storage{};
};
template<class Check> bool registers_outside(const CONTEXT& context,Check&& check) {
    // CONTEXT serializes independent registers next to one another. A pointer
    // can occupy one GPR, or packed bytes within one vector register, but can
    // never span two registers simply because Windows stores them adjacently.
    const std::array<DWORD64,16> general{context.Rax,context.Rcx,context.Rdx,context.Rbx,
        context.Rsp,context.Rbp,context.Rsi,context.Rdi,context.R8,context.R9,
        context.R10,context.R11,context.R12,context.R13,context.R14,context.R15};
    if(!check(context.Rip,"instruction",0))return false;
    for(size_t i=0;i<general.size();++i)
        if(!check(general[i],"general-register",i))return false;
    const std::array<M128A,16> vectors{context.Xmm0,context.Xmm1,context.Xmm2,context.Xmm3,
        context.Xmm4,context.Xmm5,context.Xmm6,context.Xmm7,context.Xmm8,context.Xmm9,
        context.Xmm10,context.Xmm11,context.Xmm12,context.Xmm13,context.Xmm14,context.Xmm15};
    for(size_t i=0;i<vectors.size();++i)for(size_t offset=0;offset+sizeof(uintptr_t)<=sizeof(M128A);++offset) {
        uintptr_t value{};memcpy(&value,reinterpret_cast<const unsigned char*>(&vectors[i])+offset,sizeof(value));
        if(!check(value,"vector-register",i*sizeof(M128A)+offset))return false;
    }
    return true;
}
struct PausedThreads {
    std::vector<HANDLE> handles;
    std::vector<HANDLE> suspended;
    uintptr_t rejected_address{};
    DWORD rejected_thread{};
    const char* rejected_source="none";
    uintptr_t rejected_location{};
    bool contexts{};
    wait_status::Proof wait_proof;
    uintptr_t process_image{};
    bool pause(bool inspect_contexts=false) {
        if(!handles.empty() || !suspended.empty())return false;
        contexts=inspect_contexts;
        if(inspect_contexts){wait_proof.locate();process_image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));}
        const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snapshot==INVALID_HANDLE_VALUE)return false;
        THREADENTRY32 entry{sizeof(entry)};
        if(!Thread32First(snapshot,&entry)){CloseHandle(snapshot);return false;}
        do {
            if(entry.th32OwnerProcessID!=GetCurrentProcessId() || entry.th32ThreadID==GetCurrentThreadId())continue;
            const auto thread=OpenThread(THREAD_SUSPEND_RESUME|SYNCHRONIZE|
                (inspect_contexts?THREAD_GET_CONTEXT|THREAD_QUERY_LIMITED_INFORMATION:0),FALSE,entry.th32ThreadID);
            if(thread)handles.push_back(thread);
            else if(GetLastError()!=ERROR_INVALID_PARAMETER){CloseHandle(snapshot);return false;}
        } while(Thread32Next(snapshot,&entry));
        CloseHandle(snapshot);suspended.reserve(handles.size());
        for(auto thread:handles) {
            if(SuspendThread(thread)!=DWORD(-1))suspended.push_back(thread);
            else if(WaitForSingleObject(thread,0)!=WAIT_OBJECT_0)return false;
        }
        return true;
    }
    // True only for the first byte of a primary (unchained) function in this
    // process image's .pdata. Read from the mapped image directly: no loader
    // lock is taken while other threads are suspended.
    bool primary_function_entry(uintptr_t value) const {
        if(!process_image || value<=process_image)return false;
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(process_image);
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(process_image+dos->e_lfanew);
        const auto rva=value-process_image;
        if(rva>=nt->OptionalHeader.SizeOfImage)return false;
        const auto& directory=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        const auto* first=reinterpret_cast<const RUNTIME_FUNCTION*>(process_image+directory.VirtualAddress);
        const auto* last=first+directory.Size/sizeof(RUNTIME_FUNCTION);
        const auto* found=std::lower_bound(first,last,rva,[](const RUNTIME_FUNCTION& f,uintptr_t at){return f.BeginAddress<at;});
        if(!directory.Size || found==last || found->BeginAddress!=rva || found->UnwindData>=nt->OptionalHeader.SizeOfImage)return false;
        const auto flags=*reinterpret_cast<const unsigned char*>(process_image+found->UnwindData)>>3;
        return !(flags&UNW_FLAG_CHAININFO);
    }
    // Conservative scan of live registers and committed stack storage. A
    // reference may be stale, in which case the caller retries after resuming
    // threads. Never adjust a thread's instruction pointer to guess its intent.
    // `code` lists the protected ranges that hold only native instructions. A
    // stack value equal to a primary function entry there is a code pointer (a
    // stored callback): a return address follows a call inside its caller, so
    // it marks no active frame. Return addresses, interior code pointers,
    // registers and every data range still fail closed.
    bool outside(std::span<const AddressRange> ranges,bool scan_stack,const IdleWorker* worker=nullptr,
        std::span<const AddressRange> code={}) {
        if(!contexts || (worker && !scan_stack))return false;
        rejected_address=0;rejected_thread=0;rejected_source="none";rejected_location=0;
        bool worker_seen=false,worker_thread=false,worker_boundary=false;
        uintptr_t numeric_wait_status{};
        uintptr_t numeric_profile_frame{};
        const auto allowed=[&](uintptr_t value,const char* source,uintptr_t location) {
            // This exception requires a verified sleeping native worker and a
            // refresh bridge at its unchanged return address. Other pointers,
            // other native frames and all other threads still fail closed.
            if(worker_thread && (value==worker->continuation ||
                (value>=worker->refreshed_storage.begin && value<worker->refreshed_storage.end)))return true;
            if(!strcmp(source,"stack") && primary_function_entry(value))
                for(const auto& range:code)if(value>=range.begin && value<range.end)return true;
            for(const auto& range:ranges)if(value>=range.begin && value<range.end) {
                rejected_address=value;rejected_source=source;rejected_location=location;return false;
            }
            return true;
        };
        const auto values_allowed=[&](const void* data,size_t size,uintptr_t address) {
            const auto* bytes=static_cast<const unsigned char*>(data);
            // Byte scanning includes packed pointer fields and avoids relying
            // on the alignment of a suspended native caller's temporary data.
            for(size_t i=0;i+sizeof(uintptr_t)<=size;++i) {
                if(wait_status::overlaps_status(address+i,numeric_wait_status) ||
                    native_scalar::overlaps_id(address+i,numeric_profile_frame))continue;
                uintptr_t value{};memcpy(&value,bytes+i,sizeof(value));if(!allowed(value,"stack",address+i))return false;
            }
            return true;
        };
        // The initialization thread owns its temporary migration pointers, so
        // it is never suspended/scanned as foreign storage. Its active native
        // call chain must nevertheless stay outside every protected consumer.
        std::array<void*,128> callers{};
        const auto caller_count=CaptureStackBackTrace(0,static_cast<DWORD>(callers.size()),callers.data(),nullptr);
        if(!caller_count || caller_count==callers.size())return false;
        rejected_thread=GetCurrentThreadId();
        for(unsigned i=0;i<caller_count;++i)
            if(!allowed(reinterpret_cast<uintptr_t>(callers[i]),"calling-thread",i))return false;
        std::array<unsigned char,8192> buffer{};
        for(auto thread:suspended) {
            CONTEXT context{};context.ContextFlags=CONTEXT_CONTROL|CONTEXT_INTEGER|CONTEXT_FLOATING_POINT;
            if(!GetThreadContext(thread,&context))return false;
            rejected_thread=GetThreadId(thread);
            worker_thread=worker && worker->thread==rejected_thread;
            worker_boundary=worker_thread && context.Rip==worker->continuation;
            if(worker_thread)worker_seen=true;
            if(!registers_outside(context,allowed))return false;
            if(!scan_stack)continue;
            const auto read_memory=[](uintptr_t at,void* out,size_t size) {
                SIZE_T read{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(at),out,size,&read) && read==size;
            };
            numeric_wait_status=wait_proof.slot(context,read_memory);
            numeric_profile_frame=numeric_wait_status?native_scalar::frame(process_image,context,read_memory):0;
            MEMORY_BASIC_INFORMATION first{};
            if(!VirtualQuery(reinterpret_cast<void*>(context.Rsp),&first,sizeof(first)))return false;
            uintptr_t cursor=context.Rsp;
            for(;;) {
                MEMORY_BASIC_INFORMATION region{};
                if(!VirtualQuery(reinterpret_cast<void*>(cursor),&region,sizeof(region)))return false;
                if(region.AllocationBase!=first.AllocationBase)break;
                const auto end=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
                if(end<=cursor || region.State!=MEM_COMMIT || (region.Protect&(PAGE_NOACCESS|PAGE_GUARD)))return false;
                while(cursor<end) {
                    const auto size=std::min<size_t>(buffer.size(),end-cursor);
                    SIZE_T read{};
                    if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(cursor),buffer.data(),size,&read) ||
                        read!=size || !values_allowed(buffer.data(),size,cursor))return false;
                    if(worker_thread)for(size_t i=0;i+8<=size;++i)if((cursor+i)%8==0) {
                        uintptr_t value{};memcpy(&value,buffer.data()+i,8);
                        if(value==worker->continuation)worker_boundary=true;
                    }
                    cursor+=size;
                    if(cursor<end && size>=sizeof(uintptr_t))cursor-=sizeof(uintptr_t)-1;
                }
            }
            if(worker_thread && !worker_boundary)return false;
        }
        if(worker && !worker_seen)return false;
        rejected_thread=0;return true;
    }
    PausedThreads()=default;
    PausedThreads(const PausedThreads&)=delete;
    ~PausedThreads(){for(auto thread:suspended)ResumeThread(thread);for(auto thread:handles)CloseHandle(thread);}
};
}
