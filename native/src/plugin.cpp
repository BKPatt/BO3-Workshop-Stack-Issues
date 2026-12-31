// Workshop Stack plugin for Ezz BOIII. Ezz loads every DLL in its plugins
// folders (%LOCALAPPDATA%\boiii\plugins, <game>\boiii\plugins) at startup.
// This plugin does nothing until the player activates Workshop Stack in MODS.
// Then it loads Workshop Stack's own bo3_stack.dll from that mod's installed
// folder and rebuilds the frontend, so Stack's menus install through its hooks
// exactly as after a normal activation. It never loads another mod's DLL.
#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <share.h>
#include <string>
#include "build_identity.hpp"
#include "client_plugin.hpp"
#include "engine_image.hpp"
#include "game_build.hpp"
#include "status.hpp"
#include "win_paths.hpp"

namespace {
HMODULE module{};
HANDLE unpacked{};
std::atomic<bool> stopping{false};
FILE* logfile{};
// 24784313 engine RVAs used by the plugin (Ezz symbol table, column 1).
constexpr uintptr_t active_mod_rva=0x1670dd20;
constexpr uintptr_t cbuf_add_text_rva=0x20df890;
constexpr uintptr_t running_ui_level_rva=0x20ef8f0;
constexpr unsigned char running_ui_level_entry[]{0x48,0x83,0xec,0x28,0x48,0x8b,0x0d};
// The engine's own protected entry: a jump to a fixed place in the game image
// (observed under Ezz v3.0.0, which calls this function itself).
constexpr unsigned char cbuf_add_text_entry[]{0xe9,0xfc,0x4e,0xab,0x19};
constexpr DWORD poll_ms=250;
constexpr unsigned settle_polls=8;
constexpr DWORD start_timeout_ms=60000;

void log(const char* format,...) {
    if(!logfile)return;
    SYSTEMTIME now{};GetLocalTime(&now);
    fprintf(logfile,"%02u:%02u:%02u.%03u ",now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
    va_list args;va_start(args,format);vfprintf(logfile,format,args);va_end(args);
    fputc('\n',logfile);fflush(logfile);
}
void show(const std::string& message) {
    win_paths::show_error_box(message.c_str(),"BO3 Workshop Stack - Ezz plugin");
}
bool read(uintptr_t address,void* out,size_t size) {
    SIZE_T count{};
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&count) && count==size;
}
std::filesystem::path module_path(HMODULE handle) {
    std::wstring buffer(32768,L'\0');
    const auto length=GetModuleFileNameW(handle,buffer.data(),static_cast<DWORD>(buffer.size()));
    if(!length || length>=buffer.size())return {};
    buffer.resize(length);
    return buffer;
}
// Workshop Stack already runs: another route loaded it (a future Ezz that
// allows loadlib, or the manual helper). The plugin then has nothing to do.
bool stack_present() {
    if(GetModuleHandleW(L"bo3_stack.dll"))return true;
    for(const auto state:{L"Ready",L"Failed"}) {
        const auto event=OpenEventW(SYNCHRONIZE,FALSE,stack_status::name(state,GetCurrentProcessId()).c_str());
        if(!event)continue;
        const bool set=WaitForSingleObject(event,0)==WAIT_OBJECT_0;
        CloseHandle(event);
        if(set)return true;
    }
    return false;
}
// The frontend map is running (not a match or a loading screen).
bool in_frontend(uintptr_t base) {
    unsigned char entry[sizeof(running_ui_level_entry)]{};
    if(!read(base+running_ui_level_rva,entry,sizeof(entry)) || memcmp(entry,running_ui_level_entry,sizeof(entry))) {
        static bool reported=false;
        if(!reported){reported=true;log("WAIT: UI level check changed; Workshop Stack is not started");}
        return false;
    }
    return reinterpret_cast<bool(*)()>(base+running_ui_level_rva)();
}
// Rebuild the frontend through Ezz's own luiReload command, queued with the
// engine's console buffer.
void reload_frontend(uintptr_t base) {
    unsigned char entry[sizeof(cbuf_add_text_entry)]{};
    if(!read(base+cbuf_add_text_rva,entry,sizeof(entry)) || memcmp(entry,cbuf_add_text_entry,sizeof(entry))) {
        log("RELOAD skipped: console buffer entry changed");return;
    }
    if(!in_frontend(base)) {
        log("RELOAD skipped: not in the frontend");return;
    }
    reinterpret_cast<void(*)(int,const char*)>(base+cbuf_add_text_rva)(0,"luiReload\n");
    log("RELOAD queued luiReload");
}
bool wait_unpacked() {
    while(!stopping.load()) {
        if(WaitForSingleObject(unpacked,1000)==WAIT_OBJECT_0)return true;
    }
    return false;
}
DWORD WINAPI watch(void*) {
    try {
        const auto own=module_path(module);
        const auto log_path=own.parent_path()/L"bo3_stack_plugin.log";
        logfile=_wfsopen(win_paths::extended_wpath(log_path.native()).c_str(),L"w",_SH_DENYWR);
        log("PLUGIN %s for %s",stack_status::version,client_plugin::ezz_version.data());
        const auto launcher=engine_image::launcher();
        const auto launcher_hash=build_identity::sha256(launcher);
        const bool supported_client=launcher_hash==client_plugin::ezz_launcher_sha256;
        log("CLIENT %s sha256=%s supported=%d",win_paths::utf8(launcher).c_str(),launcher_hash.c_str(),supported_client);
        if(!wait_unpacked())return 0;
        // Ezz points the process image base at the mapped BlackOps3.exe.
        const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto game=engine_image::path(base);
        const auto game_hash=build_identity::sha256(game);
        const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
        const bool supported_game=game_hash==game_build::updated.sha256 &&
            game_build::matches_image(game_build::updated,pe->OptionalHeader.CheckSum,pe->OptionalHeader.SizeOfImage);
        log("GAME %s sha256=%s base=%p supported=%d",win_paths::utf8(game).c_str(),game_hash.c_str(),reinterpret_cast<void*>(base),supported_game);
        if(!supported_game) {
            log("IDLE: this plugin reads engine state of Steam build %s only",game_build::updated.steam_build);
            return 0;
        }
        client_plugin::Settle settle;
        while(!stopping.load()) {
            Sleep(poll_ms);
            if(stack_present()) {log("IDLE: Workshop Stack was already started by another route");return 0;}
            client_plugin::ActiveMod mod{};
            if(!read(base+active_mod_rva,&mod,sizeof(mod)))continue;
            const auto dll=client_plugin::stack_dll(mod,[](const std::string& path){
                const auto attributes=GetFileAttributesA(path.c_str());
                return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
            });
            if(!settle.observe(dll && in_frontend(base)?dll:std::nullopt,settle_polls))continue;
            log("ACTIVATED %s",dll->c_str());
            if(!supported_client) {
                show("Workshop Stack's Ezz plugin was tested with "+std::string(client_plugin::ezz_version)+" only.\n\n"
                    "This Ezz build (boiii.exe SHA-256 "+launcher_hash+") is different, so Workshop Stack was not started. "
                    "Check the Workshop page for an updated plugin.");
                log("REFUSED unsupported client");return 0;
            }
            stack_status::Signals signals(GetCurrentProcessId());
            stack_status::SharedDetails details(GetCurrentProcessId());
            const auto loaded=LoadLibraryExA(dll->c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
            if(!loaded) {
                const auto error=GetLastError();
                log("LOAD failed error=%lu",error);
                show("Workshop Stack could not be loaded from\n"+*dll+"\n\nWindows error "+std::to_string(error)+". Restart Ezz and try again.");
                return 0;
            }
            log("LOADED %s at %p",dll->c_str(),reinterpret_cast<void*>(loaded));
            const HANDLE events[]{signals.ready,signals.failed};
            const auto result=signals?WaitForMultipleObjects(2,events,FALSE,start_timeout_ms):WAIT_FAILED;
            if(result==WAIT_OBJECT_0) {
                log("READY");
                reload_frontend(base);
            } else {
                const auto message=result==WAIT_OBJECT_0+1?details.message():std::string();
                log("START failed result=%lu %s",result,message.c_str());
                show(message.empty()?"Workshop Stack did not finish starting. See bo3_stack.log in the Workshop Stack folder and restart Ezz.":message);
            }
            return 0;
        }
        return 0;
    } catch(const std::exception& e) {
        log("FATAL exception in plugin watcher: %s",e.what());
        return 0;
    } catch(...) {
        log("FATAL unknown exception in plugin watcher");
        return 0;
    }
}
}

extern "C" __declspec(dllexport) const char* p_name() {return "BO3 Workshop Stack";}
extern "C" __declspec(dllexport) void post_load() {}
// Ezz calls this after the game image is unpacked; engine data is valid then.
extern "C" __declspec(dllexport) void post_unpack() {if(unpacked)SetEvent(unpacked);}
extern "C" __declspec(dllexport) void pre_destroy() {stopping.store(true);}

BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH) {
        module=instance;DisableThreadLibraryCalls(instance);
        // Ezz frees plugins at exit; the watcher may still be running then.
        HMODULE pinned{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&p_name),&pinned);
        unpacked=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(const auto thread=CreateThread(nullptr,0,watch,nullptr,0,nullptr))CloseHandle(thread);
    }
    return TRUE;
}
