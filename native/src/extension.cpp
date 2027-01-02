#include <windows.h>
#include <MinHook.h>
#include <array>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <share.h>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdlib>
#include <map>
#include <memory>
#include <atomic>
#include <cctype>
#include <intrin.h>
#include "lua_runtime.hpp"
#include "native_compat.hpp"
#include "pre2023_compat.hpp"
#include "native_compat_handoff.hpp"
#include "stack_logic.hpp"
#include "selection_editor.hpp"
#include "frontend_source.hpp"
#include "stream_routing.hpp"
#include "script_dependencies.hpp"
#include "precache.hpp"
#include "zone_plan.hpp"
#include "asset_capacity.hpp"
#include "asset_priority.hpp"
#include "status.hpp"
#include "build_identity.hpp"
#include "t7_compat.hpp"
#include "foreign_detour.hpp"
#include "script_pipeline.hpp"
#include "script_protocol_pairs.hpp"
#include "script_asset_lookup.hpp"
#include "sound_bank_runtime.hpp"
#include "clientfield_registration.hpp"
#include "clientfield_registration_profile.hpp"
#include "clientfield_ui_models.hpp"
#include "scriptmover_capacity.hpp"
#include "toplayer_capacity.hpp"
#include "hud_widget_bindings.hpp"
#include "lua_stock_tables.hpp"
#include "lua_datasource_aliases.hpp"
#include "lua_model_registry.hpp"
#include "component_ranking.hpp"
#include "presets.hpp"
#include "lua_require_dependencies.hpp"
#include "lua_patch_wrappers.hpp"
#include "lua_module_exports.hpp"
#include "lua_stock_widget_fields.hpp"
#include "hud_lifecycle.hpp"
#include "provider_lua.hpp"
#include "lua_errors.hpp"
#include "log_limits.hpp"
#include "menu_capacity.hpp"
#include "bg_cache_capacity.hpp"
#include "fx_capacity.hpp"
#include "xpak_slots.hpp"
#include "hunk_expansion.hpp"
#include "package_caller.hpp"
#include "package_memory.hpp"
#include "page_arena.hpp"
#include "sound_allocation_expansion.hpp"
#include "map_entry.hpp"
#include "engine_image.hpp"
#include "weapon_expansion.hpp"
#include "asset_entry_expansion.hpp"
#include "stream_file_expansion.hpp"
#include "material_image_expansion.hpp"
#include "model_mesh_mesh_expansion.hpp"
#include "model_mesh_expansion.hpp"
#include "image_capacity_expansion.hpp"
#include "capacity_guard_read.hpp"
#include "empty_image_requests.hpp"
#include "xpak_candidates.hpp"
#include "stream_reindex.hpp"
#include "mod_preview_fallback.hpp"
#include "atlas_copy_guard.hpp"
#include "page_budget.hpp"
#include "zone_info_table.hpp"
#include "zone_expansion.hpp"
#include "zone_quiescence.hpp"
#include "stash_marks.hpp"
#include "asset_name_lifetime.hpp"
#include "asset_name_storage.hpp"
#include "client_system_expansion.hpp"
#include "objective_scopes.hpp"
#include "gametype_settings.hpp"
#include "weapon_registry.hpp"
#include "mod_catalog.hpp"
#include "stack_share.hpp"
#include "steam_presence.hpp"
#include "provider_storage.hpp"
#include "scrvar_expansion.hpp"
#include "script_terminal_recovery.hpp"
#include "xpak_dependencies.hpp"
#include "win_paths.hpp"
#include <set>
#include <unordered_map>

namespace {
HMODULE module;
uintptr_t base;
const game_build::Profile* compatibility_profile;
FILE* logfile;
std::mutex log_lock;
t7_compat::Adapter t7_adapter;
// Optional: grows BO3's 32-row sound-bank table. When unavailable, same-named
// provider banks keep native override behavior and nothing else changes.
sound_bank_runtime::Runtime expanded_sound;
// Each process writes at most 64 MiB; exit, fault and refusal lines keep a
// small reserve past that so a late failure is still recorded.
log_limits::SessionBudget log_budget;
bool important_log(const char* format) {
    for(const std::string_view prefix:{"PROCESS EXIT","FAULT","REFUSED","ERROR "})
        if(std::string_view(format).starts_with(prefix))return true;
    return false;
}
// Set while one diagnostic writes several lines from a game thread (a script
// error and its frames); the lines are flushed together once at its end.
thread_local bool log_batch{};
void flush_log() {std::lock_guard lock(log_lock);if(logfile)fflush(logfile);}
void log(const char* format, ...) {
    std::lock_guard lock(log_lock);
    if (!logfile) return;
    char prefix[48];
    const int prefix_length=snprintf(prefix,sizeof prefix,"[%llu:%lu] ",GetTickCount64(),GetCurrentThreadId());
    va_list args; va_start(args, format);
    va_list measure; va_copy(measure,args);
    const int length=vsnprintf(nullptr,0,format,measure); va_end(measure);
    const bool important=important_log(format);
    const auto admitted=log_budget.admit(size_t(std::max(prefix_length,0))+size_t(std::max(length,0))+1,important);
    if(admitted.notice)
        fprintf(logfile,"%sLOG LIMIT this session reached %llu MiB; ordinary lines are dropped until BO3 restarts (exit and fault lines are still written)\n",
            prefix,static_cast<unsigned long long>(log_budget.limit_bytes()>>20));
    if(admitted.line){fputs(prefix,logfile);vfprintf(logfile,format,args);fputc('\n',logfile);}
    va_end(args);
    if((admitted.line || admitted.notice) && (!log_batch || important))fflush(logfile);
}
// Diagnostic only: when the process ends itself, record who asked, then exit
// unchanged. Unwound frames and a raw scan of the calling stack for game code
// addresses are both logged, because protected game code often has no unwind
// data.
std::string exit_address(uintptr_t address) {
    HMODULE owner{};
    if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(address),&owner))return {};
    std::wstring wide(32768,L'\0');
    const auto length=GetModuleFileNameW(owner,wide.data(),static_cast<DWORD>(wide.size()));
    if(!length || length>=wide.size())return {};
    wide.resize(length);
    const std::string path=win_paths::utf8(wide);
    const char* bslash=strrchr(path.c_str(),'\\');
    const char* fslash=strrchr(path.c_str(),'/');
    const char* slash=(bslash && fslash)?(bslash>fslash?bslash:fslash):(bslash?bslash:fslash);
    const char* name=slash?slash+1:path.c_str();
    char text[96];snprintf(text,sizeof text,"%s+%llx",name,static_cast<unsigned long long>(address-reinterpret_cast<uintptr_t>(owner)));
    return text;
}
void log_process_exit(const char* via,unsigned code) {
    void* frames[32]{};
    const auto count=RtlCaptureStackBackTrace(1,32,frames,nullptr);
    std::string unwound;
    for(USHORT i=0;i<count;++i)unwound+=exit_address(reinterpret_cast<uintptr_t>(frames[i]))+" ";
    std::string scanned;unsigned found=0;
    const auto top=reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
    MEMORY_BASIC_INFORMATION region{};
    if(VirtualQuery(reinterpret_cast<void*>(top),&region,sizeof region)) {
        const auto end=std::min(top+0x4000,reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize);
        for(auto at=top;at+8<=end && found<40;at+=8) {
            const auto value=*reinterpret_cast<const uintptr_t*>(at);
            if(value>=base && value<base+0x20000000){scanned+=exit_address(value)+" ";++found;}
        }
    }
    log("PROCESS EXIT via %s code=0x%x unwound: %s",via,code,unwound.c_str());
    log("PROCESS EXIT via %s stack game addresses: %s",via,scanned.c_str());
}
using ExitProcessFn=void(WINAPI*)(UINT);
using NtTerminateProcessFn=LONG(NTAPI*)(HANDLE,LONG);
ExitProcessFn native_exit_process;
NtTerminateProcessFn native_terminate_process;
std::atomic<bool> exit_logged{};
void WINAPI exit_process_hook(UINT code) {
    if(!exit_logged.exchange(true))log_process_exit("ExitProcess",code);
    native_exit_process(code);
}
LONG NTAPI terminate_process_hook(HANDLE process,LONG code) {
    if((!process || process==GetCurrentProcess() || GetProcessId(process)==GetCurrentProcessId()) && !exit_logged.exchange(true))
        log_process_exit("NtTerminateProcess",static_cast<unsigned>(code));
    return native_terminate_process(process,code);
}
// Diagnostic only: the first few access violations (handled or not) with the
// faulting address, registers and game addresses on the faulting stack. The
// exception always continues to the game's own handlers unchanged.
std::atomic<unsigned> fault_reports{};
// A fault inside a script built-in names neither the script nor what it
// looked up. Also logged, read only: both VMs' script positions (without
// waiting on the range lock) and register values that are script string IDs,
// read the way BO3's verified SL_ConvertToString reads them (a built-in that
// failed a lookup usually still holds the name).
void log_script_frames(int instance,bool wait);
std::atomic<uintptr_t> fault_string_table{};
void log_fault_strings(const CONTEXT& c) {
    uintptr_t table{};
    if(!fault_string_table || !lua_bindings::read_guarded(fault_string_table.load(),table) || !table)return;
    const std::pair<const char*,DWORD64> registers[]{{"rax",c.Rax},{"rbx",c.Rbx},{"rcx",c.Rcx},{"rdx",c.Rdx},{"rsi",c.Rsi},{"rdi",c.Rdi},
        {"rbp",c.Rbp},{"r8",c.R8},{"r9",c.R9},{"r12",c.R12},{"r13",c.R13},{"r14",c.R14},{"r15",c.R15}};
    std::string found;
    for(const auto& [name,value]:registers) {
        if(!value || value>=0x100000)continue;
        char text[64]{};size_t length=0;
        while(length+1<sizeof(text) && lua_bindings::read_guarded(table+4+value*0x1c+length,text[length]) && text[length]>=0x20 && text[length]<0x7f)++length;
        if(length<2 || text[length])continue;
        found+=std::string(" ")+name+"="+std::to_string(value)+" '"+text+"'";
    }
    if(!found.empty())log("FAULT script strings:%s",found.c_str());
}
LONG CALLBACK fault_logger(EXCEPTION_POINTERS* info) {
    static thread_local bool inside{};
    if(inside || lua_bindings::guarded_read || !info || !info->ExceptionRecord || !info->ContextRecord ||
       info->ExceptionRecord->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION || fault_reports.fetch_add(1)>=6)return EXCEPTION_CONTINUE_SEARCH;
    inside=true;
    const auto& record=*info->ExceptionRecord;const auto& c=*info->ContextRecord;
    std::string scanned;unsigned found=0;
    MEMORY_BASIC_INFORMATION region{};
    if(VirtualQuery(reinterpret_cast<void*>(c.Rsp),&region,sizeof region) && region.State==MEM_COMMIT) {
        const auto end=std::min<uintptr_t>(c.Rsp+0x2000,reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize);
        for(auto at=static_cast<uintptr_t>(c.Rsp);at+8<=end && found<24;at+=8) {
            const auto value=*reinterpret_cast<const uintptr_t*>(at);
            if(value>=base && value<base+0x20000000){scanned+=exit_address(value)+" ";++found;}
        }
    }
    log("FAULT access violation at %s %s %llx thread=%lu",exit_address(reinterpret_cast<uintptr_t>(record.ExceptionAddress)).c_str(),
        record.NumberParameters>0 && record.ExceptionInformation[0]?"write":"read",
        static_cast<unsigned long long>(record.NumberParameters>1?record.ExceptionInformation[1]:0),GetCurrentThreadId());
    log("FAULT registers rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx rbp=%llx r8=%llx r9=%llx r10=%llx r11=%llx r12=%llx r13=%llx r14=%llx r15=%llx",
        c.Rax,c.Rbx,c.Rcx,c.Rdx,c.Rsi,c.Rdi,c.Rbp,c.R8,c.R9,c.R10,c.R11,c.R12,c.R13,c.R14,c.R15);
    log("FAULT stack game addresses: %s",scanned.c_str());
    log_fault_strings(c);
    log_script_frames(0,false);
    log_script_frames(1,false);
    inside=false;
    return EXCEPTION_CONTINUE_SEARCH;
}
void report_t7() {
    if(const auto count=t7_adapter.repaired.exchange(0))log("T7 COMPAT initialized missing exception continuation pointer: Scroptss 3.04 (%u module loads)",count);
    if(const auto count=t7_adapter.unsupported.exchange(0))log("T7 COMPAT unknown DLL layout; left untouched (%u observations)",count);
    if(const auto count=t7_adapter.occupied.exchange(0))log("T7 COMPAT existing different continuation pointer; left untouched (%u observations)",count);
}
struct WorkshopData {
    char title[100], internal_name[32], publisher_id[32], description[256];
    char content_path[260], content_directory[260], zone_directory[260];
    uint32_t version, padding;
    uint64_t publisher_number;
    uint32_t publisher_hash, type;
};
static_assert(sizeof(WorkshopData)==0x4c8);
std::vector<WorkshopData> snapshot_stack();
std::vector<std::string> provider_ids(const std::vector<WorkshopData>& selected);
using ZoneInfo=stack_logic::ZoneInfo;
using LoadAssets = void(*)(ZoneInfo*, unsigned, int, int);
using TryLoad = int(*)(const char*, int, const void*);
using ZonePath = int(*)(const char*,const char*,int,char*,int,const char*);
using MenuSetMod = int(*)(void*);
struct AssetEntry {int type,padding;void* header; unsigned char rest[16];};
using LinkAsset = AssetEntry*(*)(AssetEntry*,int);
LoadAssets load_assets;
TryLoad try_load;
ZonePath zone_path;
MenuSetMod menu_set_mod;
MenuSetMod menu_info;
using CheckModChanges=void(*)(int);
CheckModChanges check_mod_changes;
bool(*mod_assets_busy)();
const int* mod_load_state;
extern std::atomic<bool> script_transforms_pending;
extern std::atomic<bool> level_zone_loaded;
extern std::atomic<bool> stack_disabled;
extern std::atomic<unsigned> composition_refreshes;
void compose_scripts();
bool composition_view_stale();
std::string current_settings_context();
void publish_stack_profile();
extern std::atomic<bool> weapon_retry_pending;
void retry_weapon_expansion();
extern std::atomic<bool> mesh_image_retry_pending;
void retry_mesh_image_expansion();
extern std::atomic<bool> xpak_slots_retry_pending;
void retry_xpak_slots();
extern std::atomic<bool> model_retry_pending;
void retry_model_expansion();
extern std::atomic<bool> scrvar_retry_pending;
extern ULONGLONG scrvar_retry_at;
void retry_scrvar_expansion();
extern std::atomic<bool> scriptmover_pending,toplayer_pending;
void activate_scriptmover_capacity();
void activate_toplayer_capacity();
void sync_wire_protocol();
void run_stream_reindex();
void replay_mod_preview();
void mod_change_check_hook(int client) {
    check_mod_changes(client);
    if(client==0)publish_stack_profile();
    // Compose scripts at the native idle boundary, after DB promoted the new
    // headers and before a later transition (map load) links them.
    if(client==0 && script_transforms_pending.load() && *mod_load_state==0 && !mod_assets_busy() &&
       script_transforms_pending.exchange(false))compose_scripts();
    // Run any pending post-promotion stream reindex as soon as DB is idle,
    // even while a level zone is loaded (gun-mod textures promoted during map
    // load would otherwise wait until returning to the frontend).
    if(client==0 && *mod_load_state==0 && !mod_assets_busy())run_stream_reindex();
    // Recompose when BO3 promoted a different active script after the last
    // composition. Frontend only: never while a level's scripts may be linked.
    if(client==0 && *mod_load_state==0 && !mod_assets_busy() && !level_zone_loaded.load()) {
        if(weapon_retry_pending.load(std::memory_order_acquire))retry_weapon_expansion();
        if(mesh_image_retry_pending.load(std::memory_order_acquire))retry_mesh_image_expansion();
        if(xpak_slots_retry_pending.load(std::memory_order_acquire))retry_xpak_slots();
        if(model_retry_pending.load(std::memory_order_acquire))retry_model_expansion();
        if(scrvar_retry_pending.load(std::memory_order_acquire))retry_scrvar_expansion();
        if(scriptmover_pending.load(std::memory_order_acquire))activate_scriptmover_capacity();
        if(toplayer_pending.load(std::memory_order_acquire))activate_toplayer_capacity();
        sync_wire_protocol();
        replay_mod_preview();
        static ULONGLONG last_check{};
        const auto now=GetTickCount64();
        if(now-last_check>=500) {
            last_check=now;
            if(composition_refreshes.load()<8 && composition_view_stale()) {
                const auto attempt=++composition_refreshes;
                log("SCRIPT COMPOSITION active scripts changed after composition; recomposing (%u)",attempt);
                compose_scripts();
            }
        }
    }
}
using DrawModLabel=void(*)(int,int);
DrawModLabel draw_mod_label;
void mod_label_hook(int a,int b) {
    // The stock renderer exposes only one mod and also draws over match HUDs.
    // Our frontend-only Lua prompt replaces it while Workshop Stack is active.
    if(stack_disabled.load(std::memory_order_relaxed))draw_mod_label(a,b);
}
LinkAsset link_asset;
using AssetPriority=int(*)(const AssetEntry*,const AssetEntry*);
using AssetZoneName=const char*(*)(const AssetEntry*);
AssetPriority native_asset_priority;
AssetZoneName asset_zone_name;
std::atomic<std::shared_ptr<const asset_priority::Table>> priority_table{std::make_shared<const asset_priority::Table>()};
std::atomic<unsigned> priority_reports{};
// Per-component rankings for the applied stack (empty = numbered order).
std::atomic<std::shared_ptr<const component_ranking::Config>> component_rules{std::make_shared<const component_ranking::Config>()};
MenuSetMod package_require;
using ZoneDependency=bool(*)(const char*,const char*,const char**);
ZoneDependency zone_dependency;
using OpenSoundBank=bool(*)(bool,void*,void*);
OpenSoundBank open_sound_bank;
using ScriptError=void(*)(int,const char*,bool);
ScriptError script_error;
void log_script_frames(int instance,bool wait=true);
// One script error at one script position is logged with its frames ten times,
// then counted (summaries at 100, 1,000, ...). A mod repeating an error every
// frame otherwise writes gigabytes per session. Numbers in the message do not
// count (a map quoting each failing vector logged ~700 errors a second on the
// server thread). The engine's own error handling is unchanged.
std::mutex script_error_lock;
log_limits::RepeatThrottle script_error_repeats;
__declspec(noinline) void report_script_error(int instance,const char* message,bool terminal) {
    const char* text=message?message:"<null>";
    uintptr_t position{};
    if(instance==0 || instance==1)
        position=*reinterpret_cast<const uintptr_t*>(base+game_build::addresses.script_position+size_t(instance)*32);
    const uint64_t error_key=terminal?0:log_limits::value_free_key(text,position^(uint64_t(instance)<<63));
    log_limits::RepeatThrottle::Result repeat;
    {
        std::lock_guard lock(script_error_lock);
        repeat=terminal?log_limits::RepeatThrottle::Result{log_limits::RepeatThrottle::Decision::log,1}:
            script_error_repeats.record(error_key);
    }
    using D=log_limits::RepeatThrottle::Decision;
    if(repeat.decision==D::skip)return;
    log_batch=true;
    if(repeat.decision==D::summarize && repeat.shared)
        log("SCRIPT ERROR %llu errors at new positions not logged (4,096 distinct errors already tracked); latest: instance=%d %s",
            static_cast<unsigned long long>(repeat.count),instance,text);
    else if(repeat.decision==D::summarize)
        log("SCRIPT ERROR repeated %llu times (further repeats not logged) instance=%d terminal=%d %s",
            static_cast<unsigned long long>(repeat.count),instance,terminal,text);
    else log("SCRIPT ERROR instance=%d terminal=%d %s",instance,terminal,text);
    log_script_frames(instance);
    log_batch=false;
    flush_log();
}
void script_error_hook(int instance,const char* message,bool terminal) {
    report_script_error(instance,message,terminal);
    script_error(instance,message,terminal);
}
using AllocateAsset=void*(*)(int);
AllocateAsset allocate_asset;
// Optional: asset entries (one per linked asset, XASSET_ENTRY_POOL_SIZE) grow
// in segments within the native 32-bit index window when the free list runs
// out. Without it the native fatal error stays.
asset_entry_expansion::State expanded_entries;
using AllocateEntry=AssetEntry*(*)(int,unsigned);
AllocateEntry allocate_entry;
AssetEntry* allocate_entry_hook(int type,unsigned zone) {
    if(expanded_entries.active.load() && !*expanded_entries.head) {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        GlobalMemoryStatusEx(&memory);
        const auto previous=expanded_entries.storage.slots();
        if(expanded_entries.grow({memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys})) {
            log("ASSET ENTRIES grew=%u->%u used=%u segments=%zu committed=%zu first=%p",previous,
                expanded_entries.storage.slots(),*expanded_entries.allocated,expanded_entries.storage.segments(),
                expanded_entries.storage.committed(),reinterpret_cast<void*>(*expanded_entries.head));
        } else {
            log("ASSET ENTRIES growth refused slots=%u used=%u available_physical=%llu available_commit=%llu",previous,
                *expanded_entries.allocated,memory.ullAvailPhys,memory.ullAvailPageFile);
        }
    }
    // The native allocator keeps its initialization, accounting and error
    // path, including the ordinary fatal error if growth was refused.
    return allocate_entry(type,zone);
}
// Address of an asset entry by its native index, including grown segments.
uintptr_t asset_entry_address(uint32_t index) {
    if(expanded_entries.storage.base())return expanded_entries.storage.address(index);
    return index && index<asset_entry_storage::native_slots?base+game_build::addresses.asset_entries+uintptr_t(index)*32:0;
}
// Optional: active streaming-file records (Stream_GetNextFileID, native 128)
// grow in place after the original array. IDs and records never move; the
// native caller keeps its lock and error path.
stream_file_expansion::State expanded_stream_files;
int allocate_stream_file() {
    const auto before=expanded_stream_files.storage.capacity();
    const auto result=expanded_stream_files.allocate();
    if(result>=0) {
        const auto after=expanded_stream_files.storage.capacity();
        if(after!=before)log("STREAM FILES grew=%u->%u",before,after);
        return result;
    }
    // Never return a fabricated ID when memory or the final integer bound fails.
    using Error=void(*)(const char*,...);
    reinterpret_cast<Error>(base+0x2287930+(expanded_stream_files.legacy?0x6c0:0))(
        "Stream_GetNextFileID: Could not reserve another streaming file record (%u).",
        expanded_stream_files.storage.capacity());
    std::terminate();
}
asset_capacity::Storage asset_storage;
// Optional: material headers beyond the native 22,528 with every indexed
// reader routed through the coordinated bridge (activate_material_expansion).
material_capacity::State expanded_materials;
// Optional: meshes beyond the native 35,840 and images beyond the native
// 49,152 (activate_mesh_image_expansion). Their streaming routines share one
// native stack frame, so neither pool grows until both transactions applied.
model_mesh_mesh_expansion::State expanded_meshes;
image_capacity::State expanded_images;
// Optional: xmodel headers beyond the native 11,264, up to the 16,384 that the
// renderer's 14-bit draw-key model field encodes (activate_model_expansion).
model_mesh_expansion::State expanded_models;
// Optional: server GSC variable pool expanded 32x (130,000 -> 4,194,304 slots),
// client CSC variable pool expanded ~4x (65,000 -> 262,144 slots), server/client
// gScrVarGlob[0/1].hashList tables expanded 64x (65,536 -> 4,194,304 buckets),
// plus cross-thread Scr_TerminalError recovery (activate_scrvar_expansion;
// GitHub #49, #52, #55, #56).
scrvar_expansion::State expanded_scrvars;
script_terminal_recovery::DeferredDrop deferred_script_drop;
script_terminal_recovery::SvFrameFn native_sv_frame{};
script_terminal_recovery::ComFrameTryBlockFn native_com_frame_try_block{};
script_terminal_recovery::SysIsMainThreadFn native_sys_is_main_thread{};
script_terminal_recovery::TlsGetFn native_tls_get{};
script_terminal_recovery::UnwindScopedCsFn native_unwind_scoped_cs{};
script_terminal_recovery::NativeLongjmpFn native_longjmp{};
std::atomic<bool> script_terminal_recovery_ready{false};
void(*native_init_variables)(int){};
void(*native_terminal_error)(int,const char*){};
bool scrvar_extended_first{};
void init_variables_hook(int instance) {
    if(instance==0)deferred_script_drop.reset();
    expanded_scrvars.on_before_init_variables(instance,base);
    native_init_variables(instance);
    if(instance==0 && scrvar_retry_pending.load(std::memory_order_acquire)) {
        scrvar_retry_at=0;
        retry_scrvar_expansion();
        if(expanded_scrvars.active.load(std::memory_order_acquire))return;
    }
    expanded_scrvars.on_after_init_variables(instance,scrvar_extended_first);
}
static_assert(model_mesh_mesh_expansion::shared_frame.entry==image_capacity::shared_frame.entry &&
    model_mesh_mesh_expansion::shared_frame.allocation==image_capacity::shared_frame.allocation &&
    model_mesh_mesh_expansion::shared_frame.image_bitmap_offset==image_capacity::shared_frame.image_bitmap_offset &&
    model_mesh_mesh_expansion::shared_frame.image_bitmap_bytes==image_capacity::shared_frame.image_bitmap_bytes &&
    model_mesh_mesh_expansion::shared_frame.cookie_offset==image_capacity::shared_frame.cookie_offset);
using PrepareZones=int(*)(ZoneInfo*,int,char*,ZoneInfo*,int);
using ScheduleZones=void(*)(ZoneInfo*,int);
PrepareZones prepare_zones;
ScheduleZones schedule_zones;
struct PreparedZones {
    std::vector<std::array<char,64>> names;
    std::vector<ZoneInfo> entries;
    ZoneInfo* stock_output{};
    int count{};
};
thread_local PreparedZones prepared_zones;
// BO3's zone table has 64 usable slots (index 0 means "no zone"). A loaded
// zone beyond them is silently given index 0: its assets then belong to no
// zone, so priority, unload and stash promotion mishandle them (stale material
// techniques with released input layouts: "Vertex type ... doesn't have the
// information used by shader"). Optional component, see zone_expansion.hpp.
zone_expansion::State expanded_zones;
// Verified at the supported build's DB load error call: file, line, error
// category, format, varargs. ERR_DROP returns the user to the game error flow.
void load_error(const char* message) {
    log("LOAD REFUSED %s",message);
    using Error=void(*)(const char*,int,int,const char*,...);
    reinterpret_cast<Error>(base+game_build::addresses.game_error)("bo3_stack",0,2,"%s",message);
}
// Optional: growing hunk tracking records, plus separate memory for a DB CPU
// package block when the permanent package arena is full (the native path
// quits the process with "out of memory"). Overflow blocks are released only
// after their native hunk has been popped; arena counters never move.
hunk_expansion::State expanded_hunks;
uintptr_t hunk_begin(void* header,uintptr_t name) {
    if(!expanded_hunks.storage.begin(header,name)) {
        load_error("The native memory tracking records could not grow. Existing allocations were preserved; see bo3_stack.log.");
        return 0;
    }
    uintptr_t result{};memcpy(&result,static_cast<unsigned char*>(header)+0x30,8);return result;
}
package_memory::Storage& package_overflow() {static auto* storage=new package_memory::Storage;return *storage;}
page_arena::Arena& page_overflow() {static auto* arena=new page_arena::Arena;return *arena;}
// Page-pool blocks placed outside the native arena are found by BO3's page
// commit queue only through this owner lookup.
using LookupPageOwner=uintptr_t(*)(uintptr_t);
LookupPageOwner lookup_page_owner;
std::atomic<bool> page_owner_hooked{};
uintptr_t lookup_page_owner_hook(uintptr_t address) {
    if(const auto owner=lookup_page_owner(address))return owner;
    return page_overflow().owner(address);
}
void* allocate_package_overflow(size_t bytes,size_t alignment,uintptr_t header,uintptr_t allocator,const uintptr_t* return_slot) {
    // Only the verified DB CPU-block caller. Its two native paths request the
    // permanent package arena's type-0 (0x8000-aligned) or type-2
    // (0x10000-aligned) allocator; each must match its own header slot.
    // PMem_Alloc already owns this arena's native critical section here.
    // Another mod may wrap PMem_Alloc (AAE 4.1.x's AAEUnified.dll does), so
    // the immediate return address can be that wrapper's: step over such
    // frames by their own unwind data to the game code that made the call.
    // The arena and allocator checks below still apply to the arguments the
    // wrapper actually passed.
    const auto immediate=*return_slot;
    const auto caller=package_caller::resolve(return_slot,base,package_caller::image_end(base));
    static std::atomic<int> refusals{};
    const auto refuse=[&](const char* reason)->void* {
        if(refusals.fetch_add(1)<16)log("PACKAGE MEMORY overflow refused bytes=%llu alignment=0x%llx caller=blackops3.exe+%llx return=%p header=+%llx hunks=%u: %s",
            static_cast<unsigned long long>(bytes),static_cast<unsigned long long>(alignment),static_cast<unsigned long long>(caller?caller-base:0),
            reinterpret_cast<void*>(immediate),
            static_cast<unsigned long long>(header-base),header==base+hunk_storage::headers_rva?*reinterpret_cast<uint32_t*>(header+0x38):0u,reason);
        return nullptr;
    };
    if(caller!=base+package_memory::caller_return)return refuse("unverified caller");
    if(header!=base+hunk_storage::headers_rva)return refuse("not the permanent package arena");
    const auto slot=alignment==0x8000?0:alignment==0x10000?2:-1;
    if(slot<0 || !allocator || *reinterpret_cast<uintptr_t*>(header+0xf40+slot*8)!=allocator)return refuse("allocator does not match the caller's native slot");
    if(slot==0 && *reinterpret_cast<uint32_t*>(allocator)!=2)return refuse("unexpected allocator kind");
    const auto count=*reinterpret_cast<uint32_t*>(header+0x38);
    if(!count || count>=hunk_storage::maximum_records || !*reinterpret_cast<uintptr_t*>(header))return refuse("no active hunk");
    if(slot==2) {
        // Page-pool allocator: reserve address space only; BO3 commits and
        // decommits the pages itself through the extended owner lookup.
        if(!page_owner_hooked.load(std::memory_order_acquire))return refuse("page-pool owner lookup unavailable");
        if(*reinterpret_cast<uint32_t*>(allocator)!=0)return refuse("unexpected page-pool allocator kind");
        auto& arena=page_overflow();
        const auto result=arena.allocate(count,bytes,reinterpret_cast<const unsigned char*>(allocator),page_arena::default_capacity,
            [](size_t size){return VirtualAlloc(nullptr,size,MEM_RESERVE,PAGE_READWRITE);});
        log("PACKAGE MEMORY page overflow bytes=%llu hunk=%u address=%p arena_used=%llu",static_cast<unsigned long long>(bytes),count-1,
            reinterpret_cast<void*>(result),static_cast<unsigned long long>(arena.used()));
        return reinterpret_cast<void*>(result);
    }
    MEMORYSTATUSEX memory{sizeof(memory)};
    if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<0x40000000ull ||
       bytes>memory.ullAvailPageFile-0x40000000ull) {
        log("PACKAGE MEMORY overflow unavailable bytes=%llu: insufficient commit headroom",static_cast<unsigned long long>(bytes));return nullptr;
    }
    auto& owned=package_overflow();
    auto* result=owned.allocate(count,bytes,alignment,
        [](size_t size){return VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);},
        [](void* address){VirtualFree(address,0,MEM_RELEASE);});
    log("PACKAGE MEMORY overflow bytes=%llu type=%d hunk=%u address=%p owned_bytes=%llu wrapped=%d",static_cast<unsigned long long>(bytes),slot,
        count-1,result,static_cast<unsigned long long>(owned.bytes()),immediate!=caller?1:0);
    return result;
}
void retire_package_overflow(uintptr_t header) {
    if(header!=base+hunk_storage::headers_rva)return;
    const auto count=*reinterpret_cast<uint32_t*>(header+0x38);
    const auto released=package_overflow().retire(count,[](void* address){VirtualFree(address,0,MEM_RELEASE);});
    if(released)log("PACKAGE MEMORY retired bytes=%llu remaining_hunks=%u",static_cast<unsigned long long>(released),count);
    if(const auto pages=page_overflow().retire(count))
        log("PACKAGE MEMORY page overflow retired bytes=%llu remaining_hunks=%u",static_cast<unsigned long long>(pages),count);
}
int prepare_hook(ZoneInfo* input,int count,char* names,ZoneInfo* output,int capacity) {
    if(reinterpret_cast<uintptr_t>(_ReturnAddress())!=base+game_build::addresses.prepare_return)
        return prepare_zones(input,count,names,output,capacity);
    auto& owned=prepared_zones;
    owned.stock_output=nullptr;
    // The inspected converter emits at most patch, localized patch, localized,
    // and base records per input. Stock DB_LoadXAssets has room for only 32.
    if(count<0 || count>INT_MAX/4) {load_error("The mod stack's package count exceeds BO3's loading interface.");return 0;}
    const auto needed=std::max(32,count*4);
    try {owned.names.resize(needed);owned.entries.resize(needed);}
    catch(...) {load_error("There is not enough memory to prepare this mod stack. Load fewer mods.");return 0;}
    const auto result=prepare_zones(input,count,reinterpret_cast<char*>(owned.names.data()),owned.entries.data(),needed);
    const auto zone_capacity=expanded_zones.active.load()?zone_expansion::capacity:64u;
    if(result<0 || result>needed || static_cast<unsigned>(result)>zone_capacity) {
        load_error("This mod stack needs more package slots in one load than BO3's zone table supports. Load fewer mods or mods with fewer packages.");
        return 0;
    }
    owned.stock_output=output;owned.count=result;
    log("LOAD BUFFER inputs=%d capacity=%d prepared=%d zone_scan_limit=%u",count,needed,result,expanded_zones.scan_limit);
    return result;
}
void schedule_hook(ZoneInfo* zones,int count) {
    auto& owned=prepared_zones;
    if(reinterpret_cast<uintptr_t>(_ReturnAddress())==base+game_build::addresses.schedule_return && zones==owned.stock_output) {
        owned.stock_output=nullptr;
        if(count!=owned.count) {load_error("The game changed a prepared package batch. Restart BO3 before retrying.");return;}
        zones=owned.entries.data();
    }
    if(expanded_zones.active.load() && !expanded_zones.room_for_batch(count<0?UINT32_MAX:static_cast<uint32_t>(count))) {
        load_error("The loaded packages and this batch exceed the expanded zone table.");return;
    }
    schedule_zones(zones,count);
}
void* allocate_hook(int type) {
    auto result=allocate_asset(type);
    if(result || (!asset_capacity::header_size(type) && type!=4 && type!=5 && type!=6 && type!=9))return result;
    if(type==10 && !expanded_sound.active.load(std::memory_order_acquire))return nullptr;
    auto& pool=reinterpret_cast<asset_capacity::Pool*>(base+game_build::addresses.asset_pools)[type];
    if(type==4) {
        // Model IDs are dense; the single extra segment is published only
        // after every indexed consumer was rerouted.
        const auto previous=pool.capacity;
        if(!expanded_models.grow(pool)) {
            log("MEMORY pool=4 growth refused capacity=%d used=%d active=%d",pool.capacity,pool.allocated,
                expanded_models.active.load(std::memory_order_acquire));
            return nullptr;
        }
        log("MEMORY pool=4 grew=%d->%d bytes=%zu",previous,pool.capacity,
            static_cast<size_t>(pool.capacity-previous)*pool.item_size);
        return allocate_asset(type);
    }
    if(type==5 || type==9) {
        // Mesh and image streaming share one native stack frame. Neither pool
        // exposes extra IDs until both coordinated transactions succeeded.
        if(!expanded_meshes.active.load(std::memory_order_acquire) ||
           !expanded_images.active.load(std::memory_order_acquire))return nullptr;
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory))return nullptr;
        const auto previous=pool.capacity;
        if(!(type==5?expanded_meshes.grow(pool):
             expanded_images.storage.grow(pool,memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys))) {
            log("MEMORY pool=%d growth refused capacity=%d used=%d available_physical=%llu available_commit=%llu",type,pool.capacity,pool.allocated,memory.ullAvailPhys,memory.ullAvailPageFile);
            return nullptr;
        }
        log("MEMORY pool=%d grew=%d->%d bytes=%zu",type,previous,pool.capacity,
            static_cast<size_t>(pool.capacity-previous)*pool.item_size);
        return allocate_asset(type);
    }
    if(type==6) {
        // Materials are index-addressed; grow only after every native reader
        // was rerouted, inside the reservation that keeps IDs contiguous.
        if(!expanded_materials.active.load(std::memory_order_acquire))return nullptr;
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory))return nullptr;
        const auto previous=pool.capacity;
        if(!expanded_materials.storage.grow(pool,memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys)) {
            log("MEMORY pool=6 growth refused capacity=%d used=%d available_physical=%llu available_commit=%llu",pool.capacity,pool.allocated,memory.ullAvailPhys,memory.ullAvailPageFile);
            return nullptr;
        }
        log("MEMORY pool=6 grew=%d->%d retained=%zu",previous,pool.capacity,expanded_materials.storage.committed());
        return allocate_asset(type);
    }
    // Only pointer-addressed header pools whose native layout matches exactly.
    if(!asset_capacity::supported(type,pool.item_size))return nullptr;
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
    if(!GlobalMemoryStatusEx(&memory))return nullptr;
    const auto bytes=asset_capacity::growth_bytes(pool,memory.ullAvailPhys,memory.ullAvailPageFile,memory.ullTotalPhys);
    // DB already serializes allocation and free operations. Grow at the exact
    // exhaustion point on that same thread, without moving any existing header.
    const auto previous=pool.capacity;
    if(!asset_storage.grow_with_fallback(pool,bytes,type)) {
        log("MEMORY pool=%d growth refused capacity=%d used=%d available_physical=%llu available_commit=%llu",type,pool.capacity,pool.allocated,memory.ullAvailPhys,memory.ullAvailPageFile);
        return nullptr;
    }
    log("MEMORY pool=%d grew=%d->%d bytes=%zu retained=%zu",type,previous,pool.capacity,bytes,asset_storage.committed);
    return allocate_asset(type);
}
std::mutex stack_lock;
std::vector<WorkshopData> stack;
bool stack_initialized=false;
// Turned off from the editor: every mod is unloaded and BO3's own MODS menu,
// mod label and single-mod loading return until Workshop Stack is selected in
// MODS again. The DLL and its capacity changes stay; they keep native behavior
// and cannot be undone while the game runs.
std::atomic<bool> stack_disabled{false};
// The mod whose settings/options profile BO3 uses (its fs_game). Defaults to
// the last mod; a player can pick any selected mod (e.g. a streaming or
// options mod that must stay the active one) without changing priorities.
std::string settings_profile;
// An applied stack waiting for BO3 to finish unloading its settings mod.
struct PendingApply {
    std::vector<WorkshopData> stack;
    std::shared_ptr<const component_ranking::Config> ranking;
    std::string settings,context;
};
std::optional<PendingApply> pending_apply;
// The second half's LoadMod, until BO3 makes that mod active.
struct ContinuedApply {std::string context;uint64_t issued{};int attempts{};};
std::optional<ContinuedApply> continued_apply;
std::string settings_context(const std::vector<WorkshopData>& selected,const std::string& preferred) {
    if(selected.empty())return {};
    for(const auto& mod:selected)if(!preferred.empty() && preferred==mod.publisher_id)return preferred;
    return selected.back().publisher_id;
}
std::string current_settings_context() {
    std::lock_guard lock(stack_lock);
    return settings_context(stack,settings_profile);
}
thread_local std::string current_extra;
thread_local std::string current_zone;
std::mutex stream_lock;
// Keep folder identities through unloading: selection is cleared before the
// engine releases the old zones and enumerates their streaming dependencies.
std::map<std::string,std::string> stream_folders;
std::map<const void*,std::string> sound_owners;
// Immutable bank-header positions for the native record sort's tie-break.
// Readers never take Workshop Stack locks while BO3 holds its sound lock.
std::atomic<std::shared_ptr<const std::map<uintptr_t,size_t>>> sound_bank_positions{std::make_shared<const std::map<uintptr_t,size_t>>()};
size_t sound_bank_position(uintptr_t header) {
    const auto positions=sound_bank_positions.load(std::memory_order_acquire);
    const auto found=positions->find(header);
    return found==positions->end()?sound_bank_runtime::unranked:found->second;
}
std::mutex sound_bank_name_lock;
std::set<std::string> sound_bank_names; // Node storage never moves.
xpak_dependencies::Registry xpak_dependency_registry;
void remember_stream_provider(const WorkshopData& mod) {
    std::lock_guard lock(stream_lock);
    stream_folders[mod.publisher_id]=mod.zone_directory;
}
std::vector<std::string> stream_provider_ids() {
    std::lock_guard lock(stream_lock);
    std::vector<std::string> ids;
    for(const auto& [id,folder]:stream_folders)ids.push_back(id);
    return ids;
}
std::string stream_folder(const std::string& id) {
    std::lock_guard lock(stream_lock);
    const auto found=stream_folders.find(id);
    return found==stream_folders.end()?"":found->second;
}
bool dependency_hook(const char* kind,const char* zone,const char** cursor) {
    const auto owned=[](const std::string& provider,const std::string& pak) {
        const auto folder=stream_folder(provider);
        if(folder.empty())return false;
        const auto base_dir=win_paths::extended(std::filesystem::path(folder));
        const auto exists=[&](const std::string& stem) {
            std::error_code ec;
            return std::filesystem::is_regular_file(base_dir/(stem+".xpak"),ec);
        };
        if(exists(pak))return true;
        for(const char* language:stack_logic::supported_languages)
            if(exists(std::string(language)+"_"+pak))return true;
        return false;
    };
    const auto unaliased_winner=[](const std::string& unaliased_zone) -> std::string {
        const auto table=priority_table.load(std::memory_order_acquire);
        if(!table)return {};
        if(const auto* rank=asset_priority::find(*table,unaliased_zone))return rank->provider;
        return {};
    };
    bool overflow=false;
    switch(xpak_dependency_registry.next(kind,zone,cursor,stream_provider_ids(),owned,unaliased_winner,&overflow)) {
    case xpak_dependencies::Handled::passthrough:
        return zone_dependency(kind,zone,cursor);
    case xpak_dependencies::Handled::yielded:
        log("STREAM dependency zone=%s alias=%s",zone,*cursor);
        return true;
    case xpak_dependencies::Handled::exhausted:
        if(overflow)load_error("A mod streaming package name exceeds BO3's filename buffer. Load fewer or differently packaged mods.");
        return false;
    }
    return false;
}
bool sound_bank_hook(bool streamed,void* asset_bank,void* load) {
    const auto bank=load?*static_cast<void**>(load):nullptr;
    std::string owner;
    {
        std::lock_guard lock(stream_lock);
        if(const auto found=sound_owners.find(bank);found!=sound_owners.end())owner=found->second;
    }
    struct Restore {std::string previous;~Restore(){current_extra=std::move(previous);}} restore{std::move(current_extra)};
    current_extra=owner;
    if(!owner.empty())log("SOUND bank=%p provider=%s streamed=%d",bank,owner.c_str(),streamed);
    return open_sound_bank(streamed,asset_bank,load);
}
std::mutex hud_lock;
struct HudModule { std::string provider,bytes; };
std::map<std::string,std::shared_ptr<HudModule>> hud_modules;
std::vector<std::shared_ptr<HudModule>> retained_hud_modules;
// Lua composition. Fresh provider copies are immutable; "active" digests
// record which version the engine actually linked for each module path.
lua_require_dependencies::Storage retained_lua_requires;
lua_module_exports::Storage retained_lua_exports;
lua_patch_wrappers::Storage retained_lua_wrappers;
provider_lua::Storage provider_lua_sources;
std::atomic<bool> provider_lua_limit_reported{};
// Objective tables and objective-handling Lua modules per provider (see
// objective_scopes.hpp). Stock objectives come only from the startup lookup:
// priority re-links provider tables without a provider, which must not count
// as stock.
objective_scopes::Storage objective_scope_store;
// Objective-handling modules left to the engine loader, reported once per stack.
std::mutex unscoped_objectives_lock;
std::set<std::string> unscoped_objectives_reported;
// Per-mod loadout saves (provider_storage.hpp). Private copies are reloaded
// from their files after every stack change; their memory is never freed.
std::atomic<bool> provider_storage_ready{};
std::atomic<uint64_t> provider_storage_generation{1};
void capture_objective_json(std::string_view provider,std::string_view bytes) {
    auto tokens=objective_scopes::json_tokens(bytes);
    log("OBJECTIVE TABLE provider=%s format=json tokens=%zu",provider.empty()?"stock":std::string(provider).c_str(),tokens.size());
    objective_scope_store.capture_table(provider,std::move(tokens));
}
// Zombies gametype settings files per provider (gametype_settings.hpp). The
// base game's copy is recorded at startup and whenever a provider's copy is
// about to displace one that still belongs to a stock zone.
gametype_settings::Storage gametype_setting_files;
// Values already reported for the current stack (a new stack reports again).
std::mutex gametype_setting_reports_lock;
std::set<std::string> gametype_setting_reports;
void capture_gametype_settings(const AssetEntry* entry,std::string_view provider) {
    if(!entry || entry->type!=47 || !entry->header)return;
    struct Raw {const char* name;uint64_t length;const char* buffer;};
    const auto raw=static_cast<const Raw*>(entry->header);
    if(!raw->name || !raw->buffer || raw->length>gametype_settings::maximum_text || strnlen_s(raw->name,256)==256)return;
    const std::string_view text(raw->buffer,static_cast<size_t>(raw->length));
    if(gametype_setting_files.capture(provider,raw->name,text))
        log("GAMETYPE SETTINGS file provider=%s name=%s settings=%zu",provider.empty()?"stock":std::string(provider).c_str(),raw->name,
            gametype_settings::parse(text).size());
}
// JSON tables compile to structured tables (asset type 49): name, cell/column/
// row counts, then 24-byte cells {type, value, hash}. Type 1 holds a string.
std::optional<std::set<std::string>> structured_table_tokens(const void* header) {
    struct Table {const char* name;int cells,columns,rows,padding;const unsigned char* values;};
    const auto table=static_cast<const Table*>(header);
    if(!table->values || table->columns<=0 || table->rows<=0 || table->columns>1024 || table->cells<=0 ||
       static_cast<int64_t>(table->columns)*table->rows!=table->cells ||
       static_cast<size_t>(table->cells)>objective_scopes::maximum_tokens)return {};
    std::set<std::string> tokens;
    for(size_t index{};index<static_cast<size_t>(table->cells);++index) {
        int type{};memcpy(&type,table->values+index*24,sizeof(type));
        if(type!=1)continue;
        const char* text{};memcpy(&text,table->values+index*24+8,sizeof(text));
        if(!text)continue;
        const auto length=strnlen_s(text,objective_scopes::maximum_token+1);
        if(length && length<=objective_scopes::maximum_token)tokens.emplace(text,length);
    }
    return tokens;
}
void capture_objective_table(const AssetEntry* entry,std::string_view provider,bool stock=false) {
    if(!entry || entry->type!=49 || !entry->header || (provider.empty() && !stock))return;
    const auto name=*static_cast<const char* const*>(entry->header);
    if(!name || strnlen_s(name,256)!=objective_scopes::table_name.size() || std::string_view(name)!=objective_scopes::table_name)return;
    try {
        if(auto tokens=structured_table_tokens(entry->header)) {
            log("OBJECTIVE TABLE provider=%s format=structured tokens=%zu",provider.empty()?"stock":std::string(provider).c_str(),tokens->size());
            objective_scope_store.capture_table(provider,std::move(*tokens));
        }
    } catch(const std::exception& error) {log("OBJECTIVE TABLE capture refused: %s",error.what());}
}
void capture_lua_sources(const AssetEntry* entry,std::string_view provider,bool active=false) {
    if(!entry || entry->type!=47 || !entry->header)return;
    struct Raw {const char* name;uint64_t length;const char* buffer;};
    const auto raw=static_cast<const Raw*>(entry->header);
    if(!raw->name || !raw->buffer || !raw->length || raw->length>4*1024*1024 || strnlen_s(raw->name,256)==256)return;
    try {
        // A stock copy comes from a stock zone load. Entries added outside any
        // zone load (re-linked stashed mod assets) have no provider here but
        // are not stock; recording them would let a mod's version stand in
        // for the version other mods were built against.
        if(provider.empty() && !active && current_zone.empty())return;
        const auto bytes=std::string_view(raw->buffer,static_cast<size_t>(raw->length));
        retained_lua_requires.capture(provider,raw->name,bytes,active);
        retained_lua_exports.capture(provider,raw->name,bytes,active);
        retained_lua_wrappers.capture(provider,raw->name,bytes,active);
        objective_scope_store.capture_module(provider,raw->name,bytes,active);
        if(!active && !provider.empty() && std::string_view(raw->name)==objective_scopes::table_name)capture_objective_json(provider,bytes);
        if(!provider_lua_sources.capture(provider,raw->name,bytes,active) && !provider_lua_limit_reported.exchange(true))
            log("LUA SOURCES limit reached at provider=%s module=%s; later modules keep engine behavior",std::string(provider).c_str(),raw->name);
    } catch(const std::exception& error) {log("LUA SOURCES capture refused: %s",error.what());}
}
void clear_lua_sources() {
    retained_lua_requires.clear();retained_lua_exports.clear();retained_lua_wrappers.clear();
    provider_lua_sources.clear();provider_lua_limit_reported.store(false);
    objective_scope_store.clear_providers();
    {
        std::lock_guard lock(unscoped_objectives_lock);
        unscoped_objectives_reported.clear();
    }
    provider_storage_generation.fetch_add(1);
    gametype_setting_files.clear_providers();
    std::lock_guard lock(gametype_setting_reports_lock);
    gametype_setting_reports.clear();
}
// Provider menu code runs in a private environment assembled by the frontend.
// Its ordinary requires use the engine's dependency order; replaying displaced
// public prerequisites there would initialize them in the wrong environment.
thread_local bool lua_menu_source_loading{};
struct LuaMenuLoadScope {
    bool previous;
    explicit LuaMenuLoadScope(bool root) noexcept:previous(lua_menu_source_loading) {if(root)lua_menu_source_loading=true;}
    ~LuaMenuLoadScope(){lua_menu_source_loading=previous;}
};
std::atomic<unsigned> hud_generation{1};
std::mutex collision_lock;
struct AssetVersion {std::string provider;uint64_t hash;};
std::map<std::pair<int,std::string>,AssetVersion> asset_versions;
std::map<std::pair<int,std::string>,std::string> named_asset_providers;
uint64_t fingerprint(const unsigned char* data,size_t length) {
    uint64_t hash=14695981039346656037ull;
    for(size_t i=0;i<length;i++){hash^=data[i];hash*=1099511628211ull;}
    return hash;
}
// General script composition. Fresh, unlinked bytecode is captured from every
// provider (and the stock zones) before the native linker touches it. At the
// next DB-idle point the ordered transform pipeline composes the active owner
// of each script from those immutable sources; outputs are owned buffers that
// stay alive for the process, because DB stashes may still reference them.
struct CompositionHeader {const char* name;uint32_t length,padding;const unsigned char* buffer;};
struct CompositionSource {std::string name,provider;uint64_t digest;std::shared_ptr<const std::vector<unsigned char>> bytes;};
std::mutex composition_lock;
std::vector<CompositionSource> composition_sources; // provider "" is stock
size_t composition_source_bytes{};
// Composed output buffer -> the (name, provider) whose fresh source it replaces.
std::map<const unsigned char*,std::pair<std::string,std::string>> composition_outputs;
// Outputs whose bytes are a stock client half paired with a server provider
// that ships none (attributed to the entry's own provider).
std::set<const unsigned char*> stock_paired_outputs;
// Composed output -> the bytes it replaced in its asset header (engine-owned
// or a provider's). Stock zones stay loaded across stacks, so an output (with
// includes and pairing additions for one stack) must never become the next
// stack's engine source: it is recomposed from, or restored to, the original.
// A provider script is restored too when a later pass no longer composes it
// (its output can name helpers that another, since replaced, script supplied).
struct EngineOriginal {const unsigned char* buffer;uint32_t length;};
std::map<const unsigned char*,EngineOriginal> engine_originals;
// Bytecode buffer -> provider whose zone supplied it, recorded when the fresh
// script is captured. The buffer stays with its zone even when DB linking
// swaps header contents, so ownership no longer depends on zone indexes.
std::map<const unsigned char*,std::string> script_buffer_owners;
std::vector<std::shared_ptr<std::vector<unsigned char>>> retained_compositions;
std::atomic<bool> script_transforms_pending{};
// The active script entries the last composition read and published. BO3 can
// promote a different same-named entry after that idle point (stock patch
// copies precede the selected mods' copies right after a mod load), which
// silently discards composed outputs and client/server pairing. Guarded by
// composition_lock; rechecked at frontend idle and recomposed when stale.
struct ComposedView {std::string name;const AssetEntry* entry;const CompositionHeader* header;const unsigned char* buffer;uint32_t length;};
std::vector<ComposedView> composition_view;
std::atomic<unsigned> composition_refreshes{};
// A level zone (alloc flag 0x800) is loaded: its scripts may be linked, so
// active script buffers are never replaced until it is freed again.
std::atomic<bool> level_zone_loaded{};
// Base zone of the level being loaded ("zm_zod"), empty outside a level load.
std::atomic<std::shared_ptr<const std::string>> selected_map_entry{std::make_shared<const std::string>()};
struct ScriptRange {uintptr_t address;size_t length;std::string name;};
std::mutex script_range_lock;
std::map<const void*,ScriptRange> script_ranges;
void remember_script(const AssetEntry* entry) {
    if(!entry || entry->type!=54 || !entry->header)return;
    struct Script {const char* name;uint32_t length,padding;const unsigned char* buffer;};
    const auto script=static_cast<const Script*>(entry->header);
    std::lock_guard lock(script_range_lock);
    script_ranges.erase(script);
    if(script->name && script->buffer && script->length>=72 && script->length<16*1024*1024)
        script_ranges[script]={reinterpret_cast<uintptr_t>(script->buffer),script->length,script->name};
}
std::mutex precache_lock;
std::map<std::pair<std::string,std::string>,precache::Records> precache_sources;
std::vector<std::shared_ptr<precache::Records>> retained_precaches;
void combine_precache(AssetEntry* entry) {
    if(entry->type!=85 || !entry->header || current_extra.empty())return;
    auto header=static_cast<precache::Header*>(entry->header);
    if(!header->name || !stack_logic::mod_zone(header->name))return;
    const auto selected=snapshot_stack();
    std::lock_guard lock(precache_lock);
    {
        auto& source=precache_sources[{current_extra,header->name}];
        source=precache::copy(*header);
        std::vector<const precache::Records*> sources;
        for(const auto& mod:selected)
            if(const auto found=precache_sources.find({mod.publisher_id,header->name});found!=precache_sources.end())sources.push_back(&found->second);
        if(sources.size()<2)return;
        auto merged=precache::combine(sources);
        // Lists contain no relocations and the engine reads them without edits.
        // Reuse identical unions across reloads; keep them alive for DB stashes.
        auto retained=std::find_if(retained_precaches.begin(),retained_precaches.end(),[&](const auto& old){
            return old->size()==merged.size() && (merged.empty() || !memcmp(old->data(),merged.data(),merged.size()*sizeof(precache::Record)));
        });
        if(retained==retained_precaches.end()) {
            retained_precaches.push_back(std::make_shared<precache::Records>(std::move(merged)));
            retained=std::prev(retained_precaches.end());
        }
        header->records=(*retained)->data();header->count=static_cast<uint32_t>((*retained)->size());
        log("PRECACHE combined name=%s providers=%zu entries=%u weapons=%zu",header->name,sources.size(),header->count,
            std::count_if((*retained)->begin(),(*retained)->end(),[](const auto& row){return row.type==7;}));
    }
}
bool composed_asset(const AssetEntry* entry) {
    if(entry->type==85) {
        const auto header=static_cast<const precache::Header*>(entry->header);
        if(!header->name || !stack_logic::mod_zone(header->name) || !header->records || !header->count)return false;
        std::lock_guard lock(precache_lock);
        return std::any_of(retained_precaches.begin(),retained_precaches.end(),[&](const auto& records){return header->records==records->data();});
    }
    if(entry->type==54) {
        const auto header=static_cast<const CompositionHeader*>(entry->header);
        std::lock_guard lock(composition_lock);
        return composition_outputs.contains(header->buffer);
    }
    return false;
}
// A composed script is its base provider's revision with the other providers'
// missing pieces added, so it keeps that provider's place in the order.
std::optional<asset_priority::Rank> composed_script_rank(const AssetEntry* entry,const asset_priority::Table& table) {
    if(entry->type!=54 || !entry->header)return std::nullopt;
    std::string provider;
    {
        std::lock_guard lock(composition_lock);
        const auto output=composition_outputs.find(static_cast<const CompositionHeader*>(entry->header)->buffer);
        if(output==composition_outputs.end())return std::nullopt;
        provider=output->second.second;
    }
    if(provider.empty())return std::nullopt;
    for(const auto& [zone,rank]:table)if(rank.provider==provider)return rank;
    return std::nullopt;
}
// The entry's native zone index: the byte at +0x10 (1..64), or the padding
// dword at +4 once the expanded zone table is active (see zone_expansion.hpp).
// 0 means no zone.
uint32_t entry_zone(const AssetEntry* entry) {
    if(!entry)return 0;
    if(expanded_zones.active.load()) {
        uint32_t zone{};memcpy(&zone,reinterpret_cast<const unsigned char*>(entry)+4,4);
        return zone<=zone_expansion::capacity?zone:0;
    }
    return entry->rest[0]<=64?entry->rest[0]:0;
}
const asset_priority::Rank* entry_rank(const AssetEntry* entry,const asset_priority::Table& table) {
    if(!entry || !asset_zone_name || !entry_zone(entry))return nullptr;
    const auto name=asset_zone_name(entry);
    if(!name)return nullptr;
    const auto length=strnlen_s(name,64);
    return length==64?nullptr:asset_priority::find(table,{name,length});
}
int priority_hook(const AssetEntry* candidate,const AssetEntry* existing) {
    // DB's original comparison returns true when the candidate takes priority.
    // Let DB retain its own header swaps, sorted stashes and unload promotion.
    const auto original=native_asset_priority(candidate,existing);
    if(!candidate || !existing || candidate->type!=existing->type || !candidate->header || !existing->header ||
       candidate->rest[2] || existing->rest[2] || candidate->rest[3] || existing->rest[3])return original;
    const auto table=priority_table.load();
    const auto incoming=entry_rank(candidate,*table),active=entry_rank(existing,*table);
    // Some mods ship compiler-generated empty scripts/zm/zm_<map>.gsc files.
    // One must never displace the selected map's own executable entry: the
    // server then never declares the map's animtrees ("Couldn't find animtree
    // ... on the server"). Structural check only; nonempty overrides, other
    // maps and other scripts keep normal priority.
    if(candidate->type==54 && bool(incoming)!=bool(active) && !composed_asset(candidate) && !composed_asset(existing)) {
        const auto map=selected_map_entry.load();
        const auto stock=incoming?existing:candidate,empty=incoming?candidate:existing;
        const auto* stock_script=static_cast<const CompositionHeader*>(stock->header);
        const auto* empty_script=static_cast<const CompositionHeader*>(empty->header);
        const auto zone=asset_zone_name && entry_zone(stock)?asset_zone_name(stock):nullptr;
        if(!map->empty() && zone && strnlen_s(zone,64)<64 && stock_script->name && empty_script->name &&
           stock_script->buffer && empty_script->buffer && empty_script->length<=512 && stock_script->length<=16*1024*1024) {
            const std::string_view name(stock_script->name,strnlen_s(stock_script->name,256));
            if(name==std::string_view(empty_script->name,strnlen_s(empty_script->name,256)) &&
               map_entry::matching_map(*map,zone,name) &&
               map_entry::empty({empty_script->buffer,empty_script->length},name) &&
               map_entry::executable({stock_script->buffer,stock_script->length})) {
                log("MAP ENTRY preserved map=%s script=%.*s empty_provider=%s",map->c_str(),static_cast<int>(name.size()),name.data(),
                    (incoming?incoming:active)->provider.c_str());
                return incoming?0:1;
            }
        }
    }
    const auto zone_name_view=[](const AssetEntry* entry) -> std::string_view {
        if(!entry || !asset_zone_name || !entry_zone(entry))return {};
        const char* z=asset_zone_name(entry);
        if(!z)return {};
        const size_t len=strnlen_s(z,64);
        return len<64?std::string_view(z,len):std::string_view{};
    };
    if(const auto companion=asset_priority::resolve_companion_priority(
        incoming,active,zone_name_view(candidate),zone_name_view(existing),*selected_map_entry.load()))
        return *companion;
    if(!incoming || !active || incoming->provider==active->provider)return original;
    // Composed precaches are unions of every provider: keep them active
    // regardless of which mod supplied the final header. A composed script
    // keeps its base provider's place, so a higher-priority fresh script
    // displaces it and is composed at the next idle point; otherwise a union
    // composed before that provider's zone loaded would outrank it.
    const bool incoming_composed=composed_asset(candidate),active_composed=composed_asset(existing);
    const auto rules=component_rules.load();
    auto in=*incoming,act=*active;
    bool ranked=incoming_composed==active_composed;
    if(!ranked)if(const auto owner=composed_script_rank(incoming_composed?candidate:existing,*table)) {
        (incoming_composed?in:act)=*owner;ranked=true;
        if(in.provider==act.provider)return original;
    }
    const auto preferred=!ranked?int(incoming_composed):
        (incoming_composed && active_composed?original:int(component_ranking::incoming_wins(*rules,candidate->type,
            in.provider,in.position,act.provider,act.position)));
    if(preferred!=original && priority_reports.fetch_add(1)<64)
        log("PRIORITY type=%d winner=%s lower=%s composed=%d",candidate->type,
            preferred?in.provider.c_str():act.provider.c_str(),
            preferred?act.provider.c_str():in.provider.c_str(),incoming_composed||active_composed);
    return preferred;
}
bool stock_zone_entry(const AssetEntry* entry) {
    if(!entry || !asset_zone_name || !entry_zone(entry))return false;
    const auto name=asset_zone_name(entry);
    if(!name)return false;
    const std::string_view value(name,strnlen_s(name,64));
    return !value.empty() && value.size()<64 && value.find("_mod")==std::string_view::npos;
}
// A base-game revision of this asset is loaded: the active entry or one of the
// displaced entries in its stash chain belongs to a stock zone. Header swaps
// move zone metadata between these entries, so the whole chain is checked.
bool stock_revision_loaded(const AssetEntry* entry) {
    std::set<uint32_t> seen;
    while(entry && seen.size()<256) {
        if(stock_zone_entry(entry))return true;
        uint32_t next{};memcpy(&next,entry->rest+12,4);
        if(!next || !seen.insert(next).second)return false;
        entry=reinterpret_cast<const AssetEntry*>(asset_entry_address(next));
    }
    return false;
}
void capture_composition_source(const AssetEntry* entry) {
    if(!entry || entry->type!=54 || !entry->header)return;
    const auto script=static_cast<const CompositionHeader*>(entry->header);
    if(!script->name || !script->buffer || script->length<72 || script->length>16*1024*1024)return;
    const std::string_view name(script->name,strnlen_s(script->name,256));
    if(!name.starts_with("scripts/") || (!name.ends_with(".gsc") && !name.ends_with(".csc")))return;
    if(composed_asset(entry))return; // A derived output is never a new source.
    const auto owner=entry_rank(entry,*priority_table.load());
    const std::string provider=owner?owner->provider:stock_zone_entry(entry)?std::string():current_extra;
    try {
        const std::span<const unsigned char> bytes(script->buffer,script->length);
        script_composition::Script(bytes).unlinked();
        const auto digest=fingerprint(script->buffer,script->length);
        std::lock_guard lock(composition_lock);
        // Providers keep their latest fresh copy; stock keeps each revision.
        const auto same=std::find_if(composition_sources.begin(),composition_sources.end(),[&](const auto& item){
            return item.name==name && item.provider==provider && (!provider.empty() || item.digest==digest);
        });
        if(!provider.empty())script_buffer_owners[script->buffer]=provider;
        if(same!=composition_sources.end() && same->digest==digest)return;
        if(composition_source_bytes+bytes.size()>256*1024*1024)return;
        auto copy=std::make_shared<const std::vector<unsigned char>>(bytes.begin(),bytes.end());
        if(same!=composition_sources.end()) {
            composition_source_bytes-=same->bytes->size();
            *same={std::string(name),provider,digest,std::move(copy)};
        } else composition_sources.push_back({std::string(name),provider,digest,std::move(copy)});
        composition_source_bytes+=bytes.size();
        if(!provider.empty())script_transforms_pending.store(true);
    } catch(const std::exception&) {
        // Already linked (an incumbent) or not a T7 script: nothing to capture.
    }
}
AssetEntry* active_script_entry(const std::string& name) {
    const auto read=[](uintptr_t address,void* target,size_t size) {
        SIZE_T copied{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),target,size,&copied) && copied==size;
    };
    return reinterpret_cast<AssetEntry*>(script_asset_lookup::find(name,base+game_build::addresses.asset_hash_buckets,read,
        asset_entry_address));
}
std::string active_script_provider(const AssetEntry* entry,const unsigned char* buffer) {
    if(const auto output=composition_outputs.find(buffer);output!=composition_outputs.end())return output->second.second;
    if(const auto owner=script_buffer_owners.find(buffer);owner!=script_buffer_owners.end())return owner->second;
    if(const auto owner=entry_rank(entry,*priority_table.load()))return owner->provider;
    return {};
}
// Content identity, for an active script whose zone metadata and buffer were
// both lost to DB header swaps: unlinked active bytes identical to a provider's
// captured fresh source belong to that provider. Caller holds composition_lock.
std::string content_script_provider(const std::string& name,const CompositionHeader* header) {
    const auto digest=fingerprint(header->buffer,header->length);
    for(const auto& source:composition_sources)
        if(!source.provider.empty() && source.digest==digest && source.name==name)return source.provider;
    return {};
}
// Caller holds composition_lock.
template<class Current>
void remember_composition_view(const Current& current) {
    composition_view.clear();
    for(const auto& [name,item]:current)
        composition_view.push_back({name,item.entry,item.header,item.header->buffer,item.header->length});
}
bool composition_view_stale() {
    std::lock_guard lock(composition_lock);
    for(const auto& item:composition_view) {
        const auto entry=active_script_entry(item.name);
        if(entry!=item.entry || !entry || entry->header!=item.header || item.header->buffer!=item.buffer || item.header->length!=item.length)
            return true;
    }
    return false;
}
std::set<std::string> compose_scripts_pass(const std::vector<std::string>& ids,const std::set<std::string>& follow);
void compose_scripts() {
    const auto selected=snapshot_stack();
    const auto ids=provider_ids(selected);
    if(ids.empty()) {
        // An empty stack runs the engine's own scripts.
        std::lock_guard lock(composition_lock);
        for(const auto& [output,original]:engine_originals) {
            const auto owner=composition_outputs.find(output);
            const auto entry=owner==composition_outputs.end()?nullptr:active_script_entry(owner->second.first);
            if(!entry || entry->type!=54 || !entry->header)continue;
            const auto header=static_cast<CompositionHeader*>(entry->header);
            if(header->buffer!=output)continue;
            header->buffer=original.buffer;header->length=original.length;
            remember_script(entry);
            log("SCRIPT RESTORED name=%s engine bytes=%u",owner->second.first.c_str(),original.length);
        }
        composition_view.clear();
        return;
    }
    std::lock_guard lock(composition_lock);
    // A pass that pairs a client half with stock while the active server half
    // took that client provider's statements is discarded unpublished and run
    // again with the client half kept.
    std::set<std::string> follow;
    for(size_t pass=0;pass<4;++pass) {
        auto retry=compose_scripts_pass(ids,follow);
        if(retry.empty())return;
        follow.merge(retry);
    }
    log("SCRIPT COMPOSITION transaction refused: client pairing did not settle");
}
// Caller holds composition_lock. Returns the client halves to keep with their
// own provider in another pass; nothing is published when it returns any.
std::set<std::string> compose_scripts_pass(const std::vector<std::string>& ids,const std::set<std::string>& follow) {
    const auto rank=[&](const std::string& provider){return size_t(std::find(ids.begin(),ids.end(),provider)-ids.begin());};
    try {
        struct Active {AssetEntry* entry;CompositionHeader* header;const unsigned char* buffer;uint32_t length;uint64_t digest;std::string provider;};
        std::map<std::string,Active> current;
        std::vector<script_composition::Source> inputs;
        std::vector<std::shared_ptr<const std::vector<unsigned char>>> storage;
        std::set<const CompositionSource*> used;
        std::set<std::string> visited;
        std::vector<std::string> pending;
        std::set<std::string> forced,stock_paired;
        std::set<std::string> stock_names;
        size_t owner_reports=0;
        const auto queue_includes=[&](const std::string& name,std::span<const unsigned char> bytes) {
            for(auto dependency:script_dependencies::includes(bytes)) {
                if(!dependency.ends_with(".gsc") && !dependency.ends_with(".csc"))dependency+=name.ends_with(".csc")?".csc":".gsc";
                pending.push_back(std::move(dependency));
            }
        };
        for(const auto& source:composition_sources){pending.push_back(source.name);queue_includes(source.name,*source.bytes);}
        size_t snapshot_bytes=0;
        while(!pending.empty()) {
            const auto name=std::move(pending.back());pending.pop_back();
            if(!visited.insert(name).second)continue;
            const auto entry=active_script_entry(name);
            if(!entry || entry->type!=54 || !entry->header)continue;
            const auto header=static_cast<CompositionHeader*>(entry->header);
            if(!header->buffer || header->length<72 || header->length>16*1024*1024)continue;
            // The active owner's provider comes from its zone; a composed output
            // maps back to the fresh source it replaced.
            auto provider=active_script_provider(entry,header->buffer);
            if(provider.empty()) {
                provider=content_script_provider(name,header);
                if(!provider.empty() && owner_reports<24){++owner_reports;log("SCRIPT OWNER by content name=%s provider=%s",name.c_str(),provider.c_str());}
            }
            const CompositionSource* fresh=nullptr;
            const auto fresh_copy=[&](const std::string& owner){
                const CompositionSource* found=nullptr;
                for(const auto& source:composition_sources)if(source.name==name && source.provider==owner)found=&source;
                return found;
            };
            // The client half of a script follows the provider of its active
            // server half, so both VMs register the same clientfields. A server
            // provider that ships no client half pairs with the stock one.
            const CompositionSource* stock_client=nullptr;
            if(const auto server=script_protocol_pairs::server_counterpart(name)) {
                const auto server_entry=active_script_entry(*server);
                if(server_entry && server_entry->type==54 && server_entry->header) {
                    const auto server_header=static_cast<CompositionHeader*>(server_entry->header);
                    auto server_provider=active_script_provider(server_entry,server_header->buffer);
                    if(server_provider.empty())server_provider=content_script_provider(*server,server_header);
                    // Only an unambiguous stock revision can stand in.
                    size_t stock_revisions=0;
                    for(const auto& source:composition_sources)
                        if(source.name==name && source.provider.empty()){stock_client=&source;++stock_revisions;}
                    if(stock_revisions!=1)stock_client=nullptr;
                    const bool client_provider_ships_server=std::any_of(composition_sources.begin(),composition_sources.end(),
                        [&](const auto& source){return source.name==*server && source.provider==provider;});
                    if(const auto owner=script_protocol_pairs::client_provider(provider,server_provider,
                           !server_provider.empty() && rank(server_provider)<ids.size(),fresh_copy(server_provider)!=nullptr,
                           !provider.empty() && rank(provider)<ids.size(),stock_client!=nullptr,client_provider_ships_server)) {
                        if(owner->empty() && follow.contains(name)) {
                            log("SCRIPT PAIR client=%s keeps provider=%s: its server statements are composed into %s",
                                name.c_str(),provider.c_str(),server->c_str());
                            stock_client=nullptr;
                        } else if(owner->empty()) {
                            log("SCRIPT PAIR client=%s follows stock: server provider=%s ships no client half (was %s)",
                                name.c_str(),server_provider.c_str(),provider.c_str());
                        } else {
                            log("SCRIPT PAIR client=%s follows server provider=%s (was %s)",name.c_str(),owner->c_str(),provider.c_str());
                            provider=*owner;stock_client=nullptr;
                        }
                        forced.insert(name);
                    } else stock_client=nullptr;
                }
            }
            // An earlier stock pairing in this entry is replaced when the
            // pairing no longer applies.
            if(!stock_client && stock_paired_outputs.contains(header->buffer))forced.insert(name);
            if(stock_client) {
                // The entry keeps its provider attribution; its active bytes
                // are the stock client half (an engine input, never a donor).
                stock_paired.insert(name);
                snapshot_bytes+=header->length;
                if(snapshot_bytes>256*1024*1024)throw std::runtime_error("Active script snapshot budget exhausted");
                current[name]={entry,header,header->buffer,header->length,fingerprint(header->buffer,header->length),provider};
                inputs.push_back({name,"",ids.size(),*stock_client->bytes,true,true});
                queue_includes(name,*stock_client->bytes);
                continue;
            }
            if(!provider.empty())fresh=fresh_copy(provider);
            else if(owner_reports<24 && std::any_of(composition_sources.begin(),composition_sources.end(),[&](const auto& s){return s.name==name && !s.provider.empty();})) {
                ++owner_reports;
                const auto zone=asset_zone_name?asset_zone_name(entry):nullptr;
                const auto table=priority_table.load();
                const auto digest=fingerprint(header->buffer,header->length);
                const bool stock_match=std::any_of(composition_sources.begin(),composition_sources.end(),[&](const auto& s){
                    return s.name==name && s.provider.empty() && s.digest==digest;});
                log("SCRIPT OWNER unresolved name=%s zone_index=%u zone=%.63s in_table=%d table=%zu composed_buffer=%d stock_match=%d",name.c_str(),
                    entry_zone(entry),zone?zone:"<null>",zone && asset_priority::find(*table,{zone,strnlen_s(zone,64)})?1:0,
                    table->size(),composition_outputs.contains(header->buffer)?1:0,stock_match?1:0);
            }
            snapshot_bytes+=header->length;
            if(snapshot_bytes>256*1024*1024)throw std::runtime_error("Active script snapshot budget exhausted");
            current[name]={entry,header,header->buffer,header->length,fingerprint(header->buffer,header->length),provider};
            if(stock_revision_loaded(entry))stock_names.insert(name);
            if(fresh && rank(provider)<ids.size()) {
                inputs.push_back({name,provider,rank(provider),*fresh->bytes,true});used.insert(fresh);
                queue_includes(name,*fresh->bytes);
            } else {
                // Engine-owned (linked or uncaptured stock) scripts are binding
                // metadata only; they never supply or receive copied bytecode.
                // A previous stack's output is read as the engine bytes it replaced.
                std::span<const unsigned char> engine(header->buffer,header->length);
                if(const auto original=engine_originals.find(header->buffer);original!=engine_originals.end())
                    engine={original->second.buffer,original->second.length};
                auto linked=std::make_shared<const std::vector<unsigned char>>(engine.begin(),engine.end());
                storage.push_back(linked);
                inputs.push_back({name,"",ids.size(),*linked,true,true});
                try{queue_includes(name,*linked);}catch(const std::exception&){}
            }
        }
        std::map<std::string,std::vector<script_composition::View>> stock;
        for(const auto& source:composition_sources) {
            if(source.provider.empty()){stock[source.name].push_back(*source.bytes);stock_names.insert(source.name);}
            else if(!used.contains(&source) && rank(source.provider)<ids.size())
                inputs.push_back({source.name,source.provider,rank(source.provider),*source.bytes,false});
        }
        auto result=script_pipeline::run(inputs,stock,&stock_names);
        // The stock client half lacks that provider's client registrations.
        std::map<std::string,std::string> paired_providers;
        for(const auto& name:stock_paired)paired_providers[name]=current.at(name).provider;
        if(auto retry=script_protocol_pairs::donor_clients(paired_providers,result.donors,follow);!retry.empty()) {
            for(const auto& name:retry)log("SCRIPT PAIR client=%s retried: provider=%s server statements were composed in",
                name.c_str(),paired_providers.at(name).c_str());
            return retry;
        }
        size_t logged=0;
        for(const auto& diagnostic:result.diagnostics)
            if(logged++<256 || diagnostic.starts_with("System presence") || diagnostic.find(" provider copy: ")!=std::string::npos)log("SCRIPT COMPOSITION %s",diagnostic.c_str());
        // A followed client half is published even when no transform changed it.
        for(const auto& name:forced) {
            if(std::any_of(result.outputs.begin(),result.outputs.end(),[&](const auto& output){return output.name==name;}))continue;
            const auto input=std::find_if(inputs.begin(),inputs.end(),[&](const auto& item){return item.name==name && item.active;});
            if(input==inputs.end())continue;
            result.outputs.push_back({name,script_composition::Bytes(input->bytes.begin(),input->bytes.end()),0,0});
        }
        // A script holding an earlier output that this pass does not recompose
        // gets the bytes this pass reads for it: kept when they match (a client
        // half paired earlier and still paired), its original bytes when that
        // is what the pass reads, otherwise republished.
        std::vector<std::string> restore;
        for(const auto& [name,item]:current) {
            const auto original=engine_originals.find(item.buffer);
            if(original==engine_originals.end() ||
               std::any_of(result.outputs.begin(),result.outputs.end(),[&](const auto& output){return output.name==name;}))continue;
            const auto input=std::find_if(inputs.begin(),inputs.end(),[&](const auto& source){return source.name==name && source.active;});
            const auto same=[](std::span<const unsigned char> bytes,const unsigned char* buffer,size_t length) {
                return bytes.size()==length && std::equal(bytes.begin(),bytes.end(),buffer);
            };
            if(input==inputs.end() || same(input->bytes,original->second.buffer,original->second.length))restore.push_back(name);
            else if(!same(input->bytes,item.buffer,item.length))
                result.outputs.push_back({name,script_composition::Bytes(input->bytes.begin(),input->bytes.end()),0,0});
        }
        if(result.outputs.empty() && restore.empty()){remember_composition_view(current);return {};}
        // Recheck every participating active script before publishing anything.
        for(const auto& [name,item]:current) {
            if(active_script_entry(name)!=item.entry || item.entry->header!=item.header || item.header->buffer!=item.buffer ||
               item.header->length!=item.length || fingerprint(item.buffer,item.length)!=item.digest)
                throw std::runtime_error("Active script changed during composition");
        }
        std::vector<std::shared_ptr<std::vector<unsigned char>>> prepared;
        for(auto& output:result.outputs) {
            if(!current.contains(output.name))throw std::runtime_error("Composed script has no active owner: "+output.name);
            prepared.push_back(std::make_shared<std::vector<unsigned char>>(std::move(output.bytes)));
        }
        retained_compositions.reserve(retained_compositions.size()+prepared.size());
        for(size_t i=0;i<result.outputs.size();++i) {
            const auto& name=result.outputs[i].name;const auto& item=current.at(name);
            retained_compositions.push_back(prepared[i]);
            composition_outputs[prepared[i]->data()]={name,item.provider};
            stock_paired_outputs.erase(item.buffer);
            if(stock_paired.contains(name))stock_paired_outputs.insert(prepared[i]->data());
            {
                const auto previous=engine_originals.find(item.buffer);
                engine_originals[prepared[i]->data()]=previous!=engine_originals.end()?previous->second:EngineOriginal{item.buffer,item.length};
            }
            item.header->buffer=prepared[i]->data();item.header->length=static_cast<uint32_t>(prepared[i]->size());
            remember_script(item.entry);
            log("SCRIPT COMPOSED name=%s provider=%s functions=%zu includes=%zu bytes=%zu",name.c_str(),item.provider.empty()?"<engine>":item.provider.c_str(),
                result.outputs[i].functions,result.outputs[i].includes,prepared[i]->size());
        }
        for(const auto& name:restore) {
            const auto& item=current.at(name);const auto original=engine_originals.at(item.buffer);
            item.header->buffer=original.buffer;item.header->length=original.length;
            remember_script(item.entry);
            log("SCRIPT RESTORED name=%s %s bytes=%u",name.c_str(),item.provider.empty()?"engine":item.provider.c_str(),original.length);
        }
        remember_composition_view(current);
    } catch(const std::exception& error) {log("SCRIPT COMPOSITION transaction refused: %s",error.what());}
    return {};
}
void remember_sound_owner(const AssetEntry* entry) {
    if(!entry || entry->type!=10 || !entry->header)return;
    const auto table=priority_table.load();
    const auto owner=entry_rank(entry,*table);
    std::lock_guard lock(stream_lock);
    if(owner)sound_owners[entry->header]=owner->provider;
    else sound_owners.erase(entry->header);
    auto positions=std::make_shared<std::map<uintptr_t,size_t>>(*sound_bank_positions.load());
    if(owner)(*positions)[reinterpret_cast<uintptr_t>(entry->header)]=owner->position;
    else positions->erase(reinterpret_cast<uintptr_t>(entry->header));
    sound_bank_positions.store(std::move(positions),std::memory_order_release);
}
// BO3 Mod Tools name a mod's sound bank after its zone, so every provider's
// zm_mod bank is "zm_mod.all". The DB keys assets by name and keeps only one,
// silencing every alias of the others (e.g. a weapon pack's gunfire). The
// sound runtime never uses the bank name to register, locate files, look up
// aliases or unload, so a bank from a different selected provider than the
// active same-named bank links under a distinct owned name. Stock banks,
// same-provider reloads and banks outside the stack keep native behavior.
// Alias precedence follows the load order through the record-sort tie-break.
void distinguish_sound_bank(AssetEntry* entry) {
    if(!entry || entry->type!=10 || !entry->header || !expanded_sound.active.load(std::memory_order_acquire))return;
    auto& name=*static_cast<const char**>(entry->header);
    if(!name || strnlen_s(name,200)>=200)return;
    const auto table=priority_table.load();
    const auto ranked=entry_rank(entry,*table);
    const std::string incoming_provider=ranked?ranked->provider:current_extra;
    if(incoming_provider.empty() || std::none_of(table->begin(),table->end(),[&](const auto& row){return row.second.provider==incoming_provider;}))return;
    const auto read=[](uintptr_t address,void* target,size_t size) {
        SIZE_T copied{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),target,size,&copied) && copied==size;
    };
    const auto active=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(name,base+game_build::addresses.asset_hash_buckets,read,
        asset_entry_address,10));
    if(!active || active==entry || !active->header)return;
    const auto owner=entry_rank(active,*table);
    if(!owner || owner->provider==incoming_provider)return;
    // Keep BO3's trailing ":e" encryption marker at the end of the name.
    std::string text(name),suffix;
    if(text.size()>2 && text.ends_with(":e")){suffix=":e";text.resize(text.size()-2);}
    text+="@"+incoming_provider+suffix;
    const char* distinct{};
    {
        std::lock_guard lock(sound_bank_name_lock);
        distinct=sound_bank_names.insert(std::move(text)).first->c_str();
    }
    log("SOUND BANK distinct provider=%s active_provider=%s name=%s linked=%s",incoming_provider.c_str(),owner->provider.c_str(),name,distinct);
    name=distinct;
}
bool read_memory(uintptr_t address,void* output,size_t size) {
    SIZE_T copied{};
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),output,size,&copied) && copied==size;
}
// Two mods that each register the same server clientfield (same bank, name,
// bits, version and type) would otherwise hit the engine's duplicate-field
// error. Identical declarations from distinct providers share the existing
// native field; anything else, including one provider repeating its own
// registration, keeps the engine's error. Client callbacks are never changed.
clientfield_registration::Ownership server_field_ownership;
std::mutex server_field_lock;
std::atomic<unsigned> server_field_reports{};
std::atomic<bool> clientfield_sharing{};
using RegisterClientfield=clientfield_registration::Field*(*)(uint32_t,uint32_t,int32_t,uint32_t,uint8_t,uintptr_t,bool,bool);
RegisterClientfield register_clientfield;
// Resolve the declaring script from the native VM, then revalidate that the
// current DB still owns its buffer.
uint64_t server_field_provider() {
    const auto vm=base+game_build::addresses.script_vm;
    int count{};
    if(!read_memory(vm+0x10,&count,sizeof(count)) || count<0 || count>63)return 0;
    const auto table=priority_table.load();
    std::lock_guard lock(script_range_lock);
    for(int frame=count;frame>=0;--frame) {
        uintptr_t position{};
        if(!read_memory(vm+0x40+size_t(frame)*40,&position,sizeof(position)))return 0;
        for(const auto& [_,range]:script_ranges) {
            if(position<range.address || position-range.address>=range.length || !range.name.ends_with(".gsc") ||
               range.name=="scripts/shared/clientfield_shared.gsc")continue;
            const auto entry=active_script_entry(range.name);
            if(!entry || entry->type!=54 || !entry->header)continue;
            const auto header=static_cast<const CompositionHeader*>(entry->header);
            if(reinterpret_cast<uintptr_t>(header->buffer)!=range.address || header->length!=range.length)continue;
            const auto owner=active_script_provider(entry,header->buffer);
            if(owner.empty() || owner.size()>20)return 0;
            uint64_t id=0;
            for(const auto c:owner) {
                if(c<'0' || c>'9' || id>(UINT64_MAX-uint64_t(c-'0'))/10)return 0;
                id=id*10+uint64_t(c-'0');
            }
            return id;
        }
    }
    return 0;
}
// The provider of the script VM `instance` is executing (the code a builtin
// was called from), when the DB still links that buffer. Empty for the base
// game's scripts and anything unresolved.
std::string executing_script_provider(int instance) {
    uintptr_t position{};
    if(!read_memory(base+game_build::addresses.script_position+size_t(instance)*32,&position,sizeof(position)) || !position)return {};
    std::lock_guard lock(script_range_lock);
    for(const auto& [_,range]:script_ranges) {
        if(position<range.address || position-range.address>=range.length)continue;
        const auto entry=active_script_entry(range.name);
        if(!entry || entry->type!=54 || !entry->header)return {};
        const auto header=static_cast<const CompositionHeader*>(entry->header);
        if(reinterpret_cast<uintptr_t>(header->buffer)!=range.address || header->length!=range.length)return {};
        return active_script_provider(entry,header->buffer);
    }
    return {};
}
// Per-mod gametype settings (gametype_settings.hpp): getgametypesetting in
// both VMs, with natives decoded from the verified builtins.
struct GametypeSettingNatives {
    const char*(*argument)(int,unsigned);int(*type)(const char*);
    uint32_t(*integer)(const char*,bool);float(*real)(const char*,bool);
    void(*push_integer)(int,int);void(*push_real)(int,float);
    uintptr_t gametype_dvar;
};
GametypeSettingNatives gametype_setting_natives{};
std::atomic<bool> gametype_settings_ready{};
void(*native_server_gametype_setting)();
void(*native_client_gametype_setting)();
// The g_gametype dvar's current string, when the record is the expected one.
std::optional<uintptr_t> gametype_dvar_text(uintptr_t pointer) {
    namespace gs=gametype_settings;
    uintptr_t dvar{};
    if(!read_memory(pointer,&dvar,sizeof(dvar)) || !dvar)return {};
    unsigned char record[gs::dvar_string_offset+8]{};
    if(!read_memory(dvar,record,sizeof(record)))return {};
    uint32_t name{},type{};uintptr_t text{};
    memcpy(&name,record,4);memcpy(&type,record+gs::dvar_type_offset,4);memcpy(&text,record+gs::dvar_string_offset,8);
    if(name!=gs::gametype_dvar_hash || type!=gs::string_dvar)return {};
    return text;
}
std::string current_gametype() {
    namespace gs=gametype_settings;
    const auto pointer=gametype_dvar_text(gametype_setting_natives.gametype_dvar);
    if(!pointer || !*pointer)return {};
    const auto text=*pointer;
    std::string value;
    while(value.size()<=gs::maximum_name) {
        // Read up to the end of the page so a short string never crosses into
        // an unmapped one.
        char chunk[16]{};const size_t count=std::min<size_t>(sizeof(chunk),4096-(text+value.size())%4096);
        if(!read_memory(text+value.size(),chunk,count))return {};
        const auto length=strnlen(chunk,count);value.append(chunk,length);
        if(length<count)return value.size()<=gs::maximum_name?gs::lower(value):std::string();
    }
    return {};
}
// The value the engine's winning settings files give a setting: the
// gametype's file, then the default file. Parsed files are cached by buffer.
std::mutex winning_settings_lock;
std::map<std::pair<const void*,uint64_t>,gametype_settings::Values> winning_settings;
std::optional<std::string> winning_gametype_setting(const std::string& type,const std::string& key) {
    namespace gs=gametype_settings;
    const auto read=[](uintptr_t address,void* target,size_t size){return read_memory(address,target,size);};
    for(const auto& file:{type,std::string(gs::default_type)}) {
        const auto name=std::string(gs::prefix)+file+std::string(gs::suffix);
        const auto entry=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(name,base+game_build::addresses.asset_hash_buckets,
            read,asset_entry_address,47));
        if(!entry || !entry->header)continue;
        struct Raw {const char* name;uint64_t length;const char* buffer;};
        const auto raw=static_cast<const Raw*>(entry->header);
        if(!raw->buffer || raw->length>gs::maximum_text)continue;
        std::lock_guard lock(winning_settings_lock);
        auto cached=winning_settings.find({raw->buffer,raw->length});
        if(cached==winning_settings.end()) {
            if(winning_settings.size()>=64)winning_settings.clear();
            cached=winning_settings.emplace(std::make_pair(raw->buffer,raw->length),gs::parse(std::string_view(raw->buffer,static_cast<size_t>(raw->length)))).first;
        }
        if(const auto found=cached->second.find(key);found!=cached->second.end())return found->second;
    }
    return {};
}
struct GametypeSettingValue {bool real;uint32_t integer;float value;};
// A mod's own value for a setting its files define, when the engine holds the
// value its winning files loaded (the player did not change it) and that
// value differs. Anything unexpected keeps the engine's value.
std::optional<GametypeSettingValue> provider_gametype_setting(int instance,const char* name) noexcept {
    namespace gs=gametype_settings;
    try {
        const auto length=strnlen_s(name,gs::maximum_name+1);
        if(!length || length>gs::maximum_name)return {};
        const auto key=gs::lower(std::string_view(name,length));
        if(!gametype_setting_files.defined(key))return {};
        const auto provider=executing_script_provider(instance);
        if(provider.empty())return {};
        const auto type=current_gametype();
        if(type.empty())return {};
        const auto own=gametype_setting_files.value(provider,type,key);
        if(!own)return {};
        const auto& natives=gametype_setting_natives;
        const int kind=natives.type(name);
        if(kind<0)return {};
        const auto winner=winning_gametype_setting(type,key);
        GametypeSettingValue result{};
        std::string engine;
        if(static_cast<unsigned>(kind-5)<=1) {
            const float live=natives.real(name,false),loaded=natives.real(name,true);
            const auto mine=gs::real(*own);
            if(live!=loaded || !mine || *mine==loaded)return {};
            if(winner)if(const auto value=gs::real(*winner);!value || *value!=loaded)return {};
            result={true,0,*mine};engine=std::to_string(loaded);
        } else {
            const uint32_t live=natives.integer(name,false),loaded=natives.integer(name,true);
            const auto mine=gs::integer(*own);
            if(live!=loaded || !mine || *mine==loaded)return {};
            if(winner)if(const auto value=gs::integer(*winner);!value || *value!=loaded)return {};
            result={false,*mine,0};engine=std::to_string(loaded);
        }
        {
            std::lock_guard lock(gametype_setting_reports_lock);
            if(gametype_setting_reports.size()<512 && gametype_setting_reports.insert(provider+"|"+type+"|"+key).second)
                log("GAMETYPE SETTING provider=%s gametype=%s name=%s value=%s engine=%s vm=%d",provider.c_str(),type.c_str(),key.c_str(),
                    own->c_str(),engine.c_str(),instance);
        }
        return result;
    } catch(...) {return {};}
}
void gametype_setting_builtin(int instance,void(*native)()) {
    if(!gametype_settings_ready.load(std::memory_order_acquire) || stack_disabled.load(std::memory_order_acquire))return native();
    // A non-string argument raises the same script error as the native
    // builtin, before any state of ours exists.
    const auto name=gametype_setting_natives.argument(instance,0);
    const auto value=name?provider_gametype_setting(instance,name):std::nullopt;
    if(!value)return native();
    if(value->real)gametype_setting_natives.push_real(instance,value->value);
    else gametype_setting_natives.push_integer(instance,static_cast<int>(value->integer));
}
void server_gametype_setting_hook() {gametype_setting_builtin(0,native_server_gametype_setting);}
void client_gametype_setting_hook() {gametype_setting_builtin(1,native_client_gametype_setting);}
// Verifies both builtin records, both builtins, every native they call and the
// gametype dvar. Returns the builtins' addresses.
std::optional<std::array<uintptr_t,2>> prepare_gametype_settings(uintptr_t image_end) {
    namespace gs=gametype_settings;
    const auto& a=game_build::addresses;
    if(!a.server_gametype_setting || !a.client_gametype_setting || !a.gametype_dvar)return {};
    const auto refuse=[](const char* reason){log("GAMETYPE SETTINGS per-mod values unavailable: %s",reason);return std::nullopt;};
    const auto verified=[&](uintptr_t address,std::string_view pattern) {
        std::vector<unsigned char> code(gs::pattern_size(pattern));
        return address>=base && address+code.size()<=image_end && read_memory(address,code.data(),code.size()) && gs::matches(code.data(),pattern);
    };
    std::array<uintptr_t,2> builtins{};std::optional<gs::Natives> natives;
    for(size_t vm=0;vm<2;++vm) {
        gs::BuiltinRecord record{};
        if(!read_memory(base+(vm?a.client_gametype_setting:a.server_gametype_setting),&record,sizeof(record)) || !gs::valid(record) ||
           record.function<base || record.function>=image_end)return refuse("builtin record changed");
        std::vector<unsigned char> code(gs::pattern_size(vm?gs::client_builtin:gs::server_builtin));
        if(!read_memory(record.function,code.data(),code.size()))return refuse("builtin unreadable");
        const auto decoded=gs::builtin_targets(code.data(),record.function,vm==1);
        if(!decoded || (natives && !(*natives==*decoded)))return refuse("builtin changed");
        natives=decoded;builtins[vm]=static_cast<uintptr_t>(record.function);
    }
    if(!verified(natives->argument,gs::argument_reader) || !verified(natives->type,gs::type_reader) ||
       !verified(natives->integer,gs::integer_reader) || !verified(natives->real,gs::real_reader) ||
       !verified(natives->push_integer,gs::integer_pusher) || !verified(natives->push_real,gs::real_pusher))
        return refuse("a setting native changed");
    gametype_setting_natives={reinterpret_cast<const char*(*)(int,unsigned)>(natives->argument),reinterpret_cast<int(*)(const char*)>(natives->type),
        reinterpret_cast<uint32_t(*)(const char*,bool)>(natives->integer),reinterpret_cast<float(*)(const char*,bool)>(natives->real),
        reinterpret_cast<void(*)(int,int)>(natives->push_integer),reinterpret_cast<void(*)(int,float)>(natives->push_real),base+a.gametype_dvar};
    if(!gametype_dvar_text(base+a.gametype_dvar))return refuse("gametype dvar changed");
    return builtins;
}
// The base game's settings files for common Zombies gametypes, read at
// startup while the stock zones own them.
void capture_stock_gametype_settings() {
    namespace gs=gametype_settings;
    const auto read=[](uintptr_t address,void* target,size_t size){return read_memory(address,target,size);};
    for(const auto type:{"default","zclassic","zstandard","zgrief","zcleansed","zsurvival","zmeat","zturned"}) {
        const auto name=std::string(gs::prefix)+type+std::string(gs::suffix);
        const auto entry=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(name,base+game_build::addresses.asset_hash_buckets,
            read,asset_entry_address,47));
        if(entry && stock_zone_entry(entry))capture_gametype_settings(entry,{});
    }
}
struct FieldRegistrationPlan {
    uintptr_t registry{},address{};
    uint64_t provider{},owner{};
    uint32_t bank{},slot{};
    bool tracked{},share{};
    clientfield_registration::Field current{};
};
FieldRegistrationPlan plan_server_field(const clientfield_registration::Definition& incoming,uintptr_t caller) noexcept {
    FieldRegistrationPlan plan{};
    try {
        if(!clientfield_sharing.load(std::memory_order_acquire) || incoming.bank>=14)return plan;
        uint32_t tls_index{};uintptr_t tls{},context{};
        if(!read_memory(base+0x1a8258e0,&tls_index,4) || tls_index>=64 ||
           !read_memory(__readgsqword(0x58)+size_t(tls_index)*8,&tls,8) ||
           !read_memory(tls+0x2f8,&context,8) || context!=base+0xa173a90)return plan;
        std::array<uintptr_t,3> policy{};
        if(!read_memory(context+0x3cc80,policy.data(),sizeof(policy)) ||
           policy!=std::array<uintptr_t,3>{base+0x19c3800,base+0x19c3820,base+0x19c3810})return plan;
        uint32_t finalized{},count{};
        if(!read_memory(context+8,&plan.registry,8) || !plan.registry ||
           !read_memory(plan.registry,&finalized,4) || finalized!=0 ||
           !read_memory(plan.registry+size_t(incoming.bank)*0x4018+8,&count,4) || count>2048)return {};
        plan.bank=incoming.bank;plan.slot=count;plan.tracked=true;
        // Only the fully guarded server script builtin establishes a script
        // provider. Native code registrations still retire stale slot records.
        if(caller==base+0x1a63cab)plan.provider=server_field_provider();
        const auto find=reinterpret_cast<clientfield_registration::Field*(*)(uint32_t,uint32_t,bool)>(base+0x133ad0);
        plan.address=reinterpret_cast<uintptr_t>(find(incoming.bank,incoming.name,false));
        if(!plan.address)return plan;
        std::array<uintptr_t,2048> fields{};
        if(!read_memory(plan.registry+size_t(incoming.bank)*0x4018+16,fields.data(),size_t(count)*8))return {};
        const auto found=std::find(fields.begin(),fields.begin()+count,plan.address);
        if(found==fields.begin()+count)return {};
        plan.slot=static_cast<uint32_t>(found-fields.begin());
        clientfield_registration::Field current{};
        if(!read_memory(plan.address,&current,sizeof(current)))return {};
        std::lock_guard lock(server_field_lock);
        plan.share=server_field_ownership.share(plan.bank,plan.slot,plan.address,plan.provider,current,incoming,false);
        plan.owner=server_field_ownership.owner(plan.bank,plan.slot);plan.current=current;
    } catch(...) {return {};}
    return plan;
}
void remember_server_field(const FieldRegistrationPlan& plan,clientfield_registration::Field* result) noexcept {
    if(!plan.tracked || !result || plan.slot>=2048)return;
    try {
        uintptr_t current{};clientfield_registration::Field field{};
        if(!read_memory(plan.registry+size_t(plan.bank)*0x4018+16+size_t(plan.slot)*8,&current,8) ||
           current!=reinterpret_cast<uintptr_t>(result) || !read_memory(current,&field,sizeof(field)))return;
        std::lock_guard lock(server_field_lock);
        server_field_ownership.remember(plan.bank,plan.slot,current,plan.provider,field);
    } catch(...) {}
}
// The engine sizes each set from fixed network fields (scriptmover has four
// 32-bit words) and refuses a field that does not fit. Before that error, log
// who holds the set's bits so the conflicting mods can be identified.
std::atomic<unsigned> field_space_reports{};
void report_field_space(const FieldRegistrationPlan& plan,uint32_t name,uint32_t bits) noexcept {
    try {
        const auto set=plan.registry+size_t(plan.bank)*0x4018;
        int32_t words{},count{};
        if(!read_memory(set+0x4010,&words,4) || !read_memory(set+8,&count,4) || words<=0 || words>64 || count<0 || count>2048)return;
        std::array<uintptr_t,2048> fields{};
        if(count && !read_memory(set+16,fields.data(),size_t(count)*8))return;
        std::map<uint64_t,std::pair<uint32_t,uint32_t>> by_provider;
        std::vector<std::tuple<uint32_t,uint32_t,uint64_t>> listed;
        uint32_t used=0;
        {
            std::lock_guard lock(server_field_lock);
            for(int32_t slot=0;slot<count;++slot) {
                clientfield_registration::Field field{};
                if(!read_memory(fields[slot],&field,sizeof(field)))return;
                const auto owner=server_field_ownership.owner(plan.bank,slot);
                used+=field.bits;auto& total=by_provider[owner];total.first+=field.bits;++total.second;
                listed.emplace_back(field.name,field.bits,owner);
            }
        }
        if(used+bits<=uint32_t(words)*32 || field_space_reports.fetch_add(1)>=4)return;
        using Name=const char*(*)(int);
        const auto text=[name_of=reinterpret_cast<Name>(base+0x12d7180)](uint32_t id){const char* t=id?name_of(int(id)):nullptr;return t?t:"?";};
        log("CLIENTFIELD SPACE bank=%u capacity=%d bits used=%u adding=%s bits=%u provider=%llu",
            plan.bank,words*32,used,text(name),bits,plan.provider);
        for(const auto& [provider,total]:by_provider)
            log("CLIENTFIELD SPACE bank=%u provider=%llu bits=%u fields=%u",plan.bank,provider,total.first,total.second);
        for(const auto& [id,size,provider]:listed)
            log("CLIENTFIELD SPACE bank=%u field=%s bits=%u provider=%llu",plan.bank,text(id),size,provider);
    } catch(...) {}
}
// Scriptmover clientfield capacity; see scriptmover_capacity.hpp. The network
// table is swapped once at an idle frontend frame (`scriptmover_pending`);
// only then do newly initialized registries get the fifth set-8 word.
std::vector<scriptmover_capacity::NetField> scriptmover_table;
std::atomic<bool> scriptmover_pending{},scriptmover_ready{};
uint32_t scriptmover_lookup_rva{};
uintptr_t scriptmover_descriptor{};
uint64_t scriptmover_native_table{};
int32_t scriptmover_native_count{};
// Toplayer clientfield capacity; see toplayer_capacity.hpp. Swapped at the
// same idle frontend frame, with the change-check thunk.
std::vector<scriptmover_capacity::NetField> toplayer_table;
std::atomic<bool> toplayer_pending{},toplayer_ready{};
uintptr_t toplayer_descriptor{};
uint64_t toplayer_native_table{};
int32_t toplayer_native_count{};
// Dynamic on-wire protocol mode: expanded ("wsft") while >=1 mod is active or
// pending in Workshop Stack, vanilla ("-") when Stack is turned off or empty
// so Public Match and unmodded online sessions speak stock BO3 snapshots.
std::atomic<bool> wire_protocol_expanded{true};
bool toplayer_legacy{};
native_bridge::Code toplayer_code;
std::array<weapon_patch::Edit,1> toplayer_edits{};
weapon_patch::Transaction toplayer_transaction;
using CopyPlayerState=void(*)(uintptr_t,uintptr_t);
CopyPlayerState native_copy_player_state;
// Keeps the destination's spare toplayer word, as the native keeps the other five.
void copy_player_state_hook(uintptr_t to,uintptr_t from) {
    if(!toplayer_ready.load(std::memory_order_acquire) || !wire_protocol_expanded.load(std::memory_order_acquire)) {
        native_copy_player_state(to,from);return;
    }
    const auto kept=*reinterpret_cast<const uint32_t*>(to+toplayer_capacity::spare_offset);
    native_copy_player_state(to,from);
    *reinterpret_cast<uint32_t*>(to+toplayer_capacity::spare_offset)=kept;
}
template<size_t Words> using OwnedSets=std::array<std::pair<uintptr_t,scriptmover_capacity::OwnedWords<Words>>,8>;
std::mutex clientfield_sets_lock;
OwnedSets<scriptmover_capacity::words> scriptmover_sets{};
OwnedSets<toplayer_capacity::words> toplayer_sets{};
OwnedSets<actor_capacity::words> actor_sets{};
std::atomic<bool> actor_ready{};
std::atomic<unsigned> scriptmover_reports{},toplayer_reports{},actor_reports{};
void(*native_init_clientfields)();
std::string game_string(uint64_t address) {
    char text[64]{};
    if(!address || !read_memory(address,text,sizeof(text)-1))return {};
    return text;
}
// The registry BG_InitClientFields just filled (the calling thread's).
uintptr_t current_clientfield_registry() noexcept {
    uint32_t tls_index{};uintptr_t tls{},context{},registry{};
    if(!read_memory(base+0x1a8258e0,&tls_index,4) || tls_index>=64 ||
       !read_memory(__readgsqword(0x58)+size_t(tls_index)*8,&tls,8) || !read_memory(tls+0x2f8,&context,8) || !context ||
       !read_memory(context+8,&registry,8))return 0;
    return registry;
}
// Gives one set of a freshly initialized registry its owned, wider word
// array when the native one is exactly as `native_ok` expects.
template<size_t Native,size_t Words> void widen_clientfield_set(uintptr_t registry,uint32_t bank,
    bool(*native_ok)(int32_t,const std::array<scriptmover_capacity::Word,Native>&),const std::array<scriptmover_capacity::Word,Words>& value,
    OwnedSets<Words>& sets,std::atomic<unsigned>& reports,const char* label) noexcept {
    using scriptmover_capacity::Word;
    try {
        if(!registry)return;
        const auto set=registry+8+size_t(bank)*0x4018;
        int32_t count{},native{};uintptr_t array{};std::array<Word,Native> current{};
        if(!read_memory(set,&count,4) || !read_memory(set+0x4008,&native,4) || !read_memory(set+0x4010,&array,8) || !array ||
           !read_memory(array,current.data(),sizeof(current)) || count!=0 || !native_ok(native,current)) {
            if(reports.fetch_add(1)<4)log("%s CLIENTFIELDS registry=%p kept native set (count=%d words=%d)",label,
                reinterpret_cast<void*>(registry),count,native);
            return;
        }
        std::lock_guard lock(clientfield_sets_lock);
        auto slot=std::find_if(sets.begin(),sets.end(),[&](const auto& item){return item.first==registry;});
        if(slot==sets.end())slot=std::find_if(sets.begin(),sets.end(),[](const auto& item){return !item.first;});
        if(slot==sets.end()) {
            if(reports.fetch_add(1)<4)log("%s CLIENTFIELDS no storage for registry=%p; native set kept",label,reinterpret_cast<void*>(registry));
            return;
        }
        slot->first=registry;slot->second.reset(value);
        // The native array stays in the registry's hunk; teardown frees it
        // there and skips the owned one (see OwnedWords). Pointer first, then
        // the count the readers bound it with.
        const auto owned=reinterpret_cast<uintptr_t>(slot->second.words.data());
        *reinterpret_cast<uintptr_t*>(set+0x4010)=owned;
        *reinterpret_cast<int32_t*>(set+0x4008)=int32_t(Words);
    } catch(...) {}
}
void init_clientfields_hook() {
    native_init_clientfields();
    if(!wire_protocol_expanded.load(std::memory_order_acquire))return;
    const bool scriptmover=scriptmover_ready.load(std::memory_order_acquire),toplayer=toplayer_ready.load(std::memory_order_acquire);
    if(!scriptmover && !toplayer)return;
    const auto registry=current_clientfield_registry();
    if(scriptmover)widen_clientfield_set(registry,scriptmover_capacity::bank,&scriptmover_capacity::native_set,
        scriptmover_capacity::widened(),scriptmover_sets,scriptmover_reports,"SCRIPTMOVER");
    if(toplayer)widen_clientfield_set(registry,toplayer_capacity::bank,&toplayer_capacity::native_set,
        toplayer_capacity::widened(),toplayer_sets,toplayer_reports,"TOPLAYER");
    if(actor_ready.load(std::memory_order_acquire))widen_clientfield_set(registry,actor_capacity::bank,&actor_capacity::native_set,
        actor_capacity::widened(),actor_sets,actor_reports,"ACTOR");
}
// Main thread, idle frontend: no snapshot is written or read.
void activate_scriptmover_capacity() {
    using namespace scriptmover_capacity;
    scriptmover_pending.store(false);
    try {
        std::vector<std::pair<std::string,int32_t>> lookup;
        for(uint32_t i=0;i<words;++i) {
            uint64_t name{};int32_t offset{};
            if(!read_memory(base+scriptmover_lookup_rva+i*0x18,&name,8) || !read_memory(base+scriptmover_lookup_rva+i*0x18+8,&offset,4))
                throw std::runtime_error("word table unreadable");
            lookup.emplace_back(game_string(name),offset);
        }
        if(!word_table(lookup))throw std::runtime_error("word table changed");
        const auto read_table=[](uint32_t type,const char* expected) {
            const auto descriptor=base+descriptors_rva+size_t(type)*descriptor_stride;
            uint64_t table{},name{};int32_t count{};
            if(!read_memory(descriptor,&table,8) || !read_memory(descriptor+8,&count,4) || !read_memory(descriptor+0x30,&name,8) ||
               game_string(name)!=expected || count<=0 || count>1024 || !table)throw std::runtime_error(std::string(expected)+" changed");
            std::vector<NetField> fields(static_cast<size_t>(count));
            if(!read_memory(table,fields.data(),fields.size()*sizeof(NetField)))throw std::runtime_error(std::string(expected)+" unreadable");
            return std::pair{descriptor,fields};
        };
        const auto [descriptor,scriptmover]=read_table(scriptmover_type,"scriptMoverStateFields");
        const auto actor=read_table(actor_type,"actorEntityStateFields").second;
        auto table=extended(scriptmover,actor,[](uint64_t name){return game_string(name);});
        if(!table)throw std::runtime_error("network tables changed");
        scriptmover_descriptor=descriptor;
        scriptmover_native_table=*reinterpret_cast<const uint64_t*>(descriptor);
        scriptmover_native_count=*reinterpret_cast<const int32_t*>(descriptor+8);
        scriptmover_table=std::move(*table);
        if(wire_protocol_expanded.load(std::memory_order_acquire)) {
            // Pointer first: a count read before it still bounds the old table.
            *reinterpret_cast<uint64_t*>(descriptor)=reinterpret_cast<uint64_t>(scriptmover_table.data());
            *reinterpret_cast<int32_t*>(descriptor+8)=static_cast<int32_t>(scriptmover_table.size());
        }
        scriptmover_ready.store(true,std::memory_order_release);
        log("SCRIPTMOVER CLIENTFIELDS ready: %zu network fields, %u words (%u bits)",scriptmover_table.size(),words,words*32);
    } catch(const std::exception& error) {
        log("SCRIPTMOVER CLIENTFIELDS unavailable: %s; native %u bits kept",error.what(),native_words*32);
    }
}
// Main thread, idle frontend: no snapshot is written or read. The change
// check learns the spare word first; the descriptor follows, and registries
// get the sixth word when the engine next initializes them.
void activate_toplayer_capacity() {
    using namespace toplayer_capacity;
    toplayer_pending.store(false);
    try {
        const auto descriptor=base+descriptor_rva;
        uint64_t address{},name{};int32_t count{},flags{};
        if(!read_memory(descriptor,&address,8) || !read_memory(descriptor+8,&count,4) || !read_memory(descriptor+0xc,&flags,4) ||
           !read_memory(descriptor+0x30,&name,8) || game_string(name)!="playerStateFields" || count!=int32_t(native_count) ||
           flags!=int32_t(descriptor_flags) || !address)throw std::runtime_error("playerStateFields descriptor changed");
        std::vector<NetField> fields(native_count);
        if(!read_memory(address,fields.data(),fields.size()*sizeof(NetField)))throw std::runtime_error("playerStateFields unreadable");
        auto table=extended(fields,base+spare_name_rva,[](uint64_t text){return game_string(text);});
        if(!table)throw std::runtime_error("playerStateFields changed");
        auto read=[&](unsigned rva,void* out,size_t size){return read_memory(base+rva,out,size);};
        auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
        const std::array ranges{native_compat::AddressRange{base+check_rva,base+check_rva+check_bytes(toplayer_legacy).size()}};
        const auto deadline=GetTickCount64()+5000;
        const char* last="none";
        bool refused=false,ready=false;
        while(GetTickCount64()<deadline && !refused && !ready) {
            {
                // Nothing logs while threads are paused.
                native_compat::PausedThreads threads;
                std::array<unsigned char,0x2e> site{};
                if(!threads.pause(true)){last="pause";}
                else if(!threads.outside(ranges,true)){last="quiescence";}
                else if(!read(check_rva,site.data(),site.size()) || site!=check_bytes(toplayer_legacy)){last="native code changed";refused=true;}
                else if(!toplayer_transaction.apply(toplayer_edits,read,write)){last="patch";refused=true;}
                else ready=true;
            }
            if(!ready && !refused)Sleep(10);
        }
        if(!ready)throw std::runtime_error(std::string("change check not patched (")+last+")");
        toplayer_descriptor=descriptor;
        toplayer_native_table=address;
        toplayer_native_count=count;
        toplayer_table=std::move(*table);
        if(wire_protocol_expanded.load(std::memory_order_acquire)) {
            // Pointer first: a count read before it still bounds the old table.
            *reinterpret_cast<uint64_t*>(descriptor)=reinterpret_cast<uint64_t>(toplayer_table.data());
            *reinterpret_cast<int32_t*>(descriptor+8)=static_cast<int32_t>(toplayer_table.size());
        }
        toplayer_ready.store(true,std::memory_order_release);
        log("TOPLAYER CLIENTFIELDS ready: %zu network fields, %u words (%u bits)",toplayer_table.size(),words,words*32);
        // Actor set: needs the patched change check above, and the table all
        // three actor entity types send must carry the spare union word.
        try {
            uint64_t shared{};
            for(const auto type:actor_capacity::entity_types) {
                const auto actor=base+scriptmover_capacity::descriptors_rva+size_t(type)*scriptmover_capacity::descriptor_stride;
                uint64_t fields_address{},actor_name{};int32_t actor_count{};
                if(!read_memory(actor,&fields_address,8) || !read_memory(actor+8,&actor_count,4) || !read_memory(actor+0x30,&actor_name,8) ||
                   game_string(actor_name)!="actorEntityStateFields" || actor_count<=0 || actor_count>1024 || !fields_address ||
                   (shared && shared!=fields_address))throw std::runtime_error("actorEntityStateFields changed");
                shared=fields_address;
                std::vector<NetField> actor_fields(static_cast<size_t>(actor_count));
                if(!read_memory(fields_address,actor_fields.data(),actor_fields.size()*sizeof(NetField)) ||
                   !actor_capacity::sends_spare(actor_fields,[](uint64_t text){return game_string(text);}))
                    throw std::runtime_error("actorEntityStateFields does not send the spare word as inspected");
            }
            actor_ready.store(true,std::memory_order_release);
            log("ACTOR CLIENTFIELDS ready: %u words (%u bits)",actor_capacity::words,actor_capacity::words*32);
        } catch(const std::exception& error) {
            log("ACTOR CLIENTFIELDS unavailable: %s; native %u bits kept",error.what(),actor_capacity::native_words*32);
        }
    } catch(const std::exception& error) {
        log("TOPLAYER CLIENTFIELDS unavailable: %s; native %u bits kept",error.what(),native_words*32);
    }
}
__declspec(noinline) clientfield_registration::Field* register_clientfield_hook(uint32_t bank,uint32_t name,
    int32_t version,uint32_t bits,uint8_t type,uintptr_t callback,bool host,bool zero_on_new) {
    const auto plan=plan_server_field({bank,name,version,bits,type,callback,host,zero_on_new},reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(plan.tracked && !plan.address)report_field_space(plan,name,bits);
    if(plan.share) {
        if(plan.registry && version!=INT32_MIN) {
            const uint32_t incoming_version=static_cast<uint32_t>(version<0?-int64_t(version):int64_t(version));
            uint32_t highest{};
            if(read_memory(plan.registry+clientfield_ui_models::registry_highest_version,&highest,4) && incoming_version>highest) {
                SIZE_T written{};
                WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(plan.registry+clientfield_ui_models::registry_highest_version),&incoming_version,4,&written);
            }
        }
        if(server_field_reports.fetch_add(1)<24)log("CLIENTFIELD shared identical server declaration bank=%u name_id=%u provider=%llu bits=%u version=%d",
            bank,name,plan.provider,bits,version);
        return reinterpret_cast<clientfield_registration::Field*>(plan.address);
    }
    if(plan.address && server_field_reports.fetch_add(1)<24)
        log("CLIENTFIELD duplicate server declaration kept native error bank=%u name_id=%u provider=%llu owner=%llu "
            "bits=%u/%u version=%d/%u%s type=%u/%u callback=%d host=%d zero_on_new=%d",bank,name,plan.provider,plan.owner,
            plan.current.bits,bits,version,plan.current.version,plan.current.negative_version?"(-)":"",plan.current.type,type,
            callback!=0,host,zero_on_new);
    // No lock or allocating local object survives this call: the native error
    // path may leave through a VM long jump instead of C++ stack unwinding.
    auto result=register_clientfield(bank,name,version,bits,type,callback,host,zero_on_new);
    remember_server_field(plan,result);
    return result;
}
// Client UI-model fields follow the local server; see clientfield_ui_models.hpp.
void(*native_clientfield_finalize)();
std::atomic<bool> ui_model_sync{};
std::atomic<unsigned> ui_model_reports{};
bool read_bank(uintptr_t registry,std::vector<clientfield_registration::Field>* fields,std::vector<uint32_t>* names,
    uint32_t bank=clientfield_ui_models::bank,std::vector<uintptr_t>* out_pointers=nullptr) {
    const auto set=registry+size_t(bank)*clientfield_ui_models::bank_stride;
    int32_t count{};
    if(!read_memory(set+8,&count,4) || count<0 || count>int32_t(clientfield_registration::fields_per_bank))return false;
    std::vector<uintptr_t> pointers(static_cast<size_t>(count));
    if(count && !read_memory(set+16,pointers.data(),pointers.size()*8))return false;
    for(const auto pointer:pointers) {
        clientfield_registration::Field field{};
        if(!pointer || !read_memory(pointer,&field,sizeof(field)))return false;
        if(fields)fields->push_back(field);
        if(names)names->push_back(field.name);
    }
    if(out_pointers)*out_pointers=std::move(pointers);
    return true;
}
void sync_client_ui_models() noexcept {
    // Static: a native registration error may leave through a VM long jump,
    // so no allocating local object may live across those calls. The client
    // registry is finalized on one thread.
    static std::vector<std::pair<uint32_t,clientfield_registration::Field>> to_declare;
    to_declare.clear();
    size_t ui_added=0,ui_dropped=0,ui_updated=0;
    size_t script_added=0,script_dropped=0,script_updated=0;
    try {
        uint32_t tls_index{};uintptr_t tls{},context{},client{},server{};
        uint32_t client_finalized{},server_finalized{};int32_t server_checksum{},received{};
        if(!read_memory(base+0x1a8258e0,&tls_index,4) || tls_index>=64 ||
           !read_memory(__readgsqword(0x58)+size_t(tls_index)*8,&tls,8) ||
           !read_memory(tls+0x2f8,&context,8) || !context || context==base+clientfield_ui_models::server_context_rva ||
           !read_memory(context+8,&client,8) || !client || !read_memory(client,&client_finalized,4) || client_finalized)return;
        // Only the local server whose registry produced the checksum this
        // client received; a remote or stale server registry is never used.
        if(!read_memory(base+clientfield_ui_models::server_registry_rva,&server,8) || !server || server==client ||
           !read_memory(server,&server_finalized,4) || server_finalized!=1 ||
           !read_memory(server+clientfield_ui_models::registry_checksum,&server_checksum,4) ||
           !read_memory(base+clientfield_ui_models::received_checksum_rva,&received,4) || server_checksum!=received)return;
        const auto convert=reinterpret_cast<const char*(*)(uint32_t)>(base+clientfield_ui_models::convert_string_rva);
        for(uint32_t bank=0;bank<clientfield_ui_models::banks;++bank) {
            const uint32_t sbank=clientfield_ui_models::server_bank(bank);
            std::vector<clientfield_registration::Field> server_fields,client_fields;
            std::vector<uintptr_t> pointers;
            if(!read_bank(server,&server_fields,nullptr,sbank) || !read_bank(client,&client_fields,nullptr,bank,&pointers)) {
                if(bank==clientfield_ui_models::bank)return;
                continue;
            }
            const auto client_set=client+size_t(bank)*clientfield_ui_models::bank_stride;
            const auto server_set=server+size_t(sbank)*clientfield_ui_models::bank_stride;
            int32_t client_words{},server_words{};
            uint32_t max_bits=UINT32_MAX;
            if(read_memory(client_set+0x4010,&client_words,4) && read_memory(server_set+0x4010,&server_words,4) &&
               client_words>0 && client_words<=64 && client_words<server_words) {
                max_bits=uint32_t(client_words)*32;
            }
            const auto plan=clientfield_ui_models::reconcile_bank(server_fields,client_fields,bank,max_bits);
            if(!plan)continue;
            bool updates_ok=true;
            for(const auto& update:plan->updated) {
                if(update.index>=pointers.size()) {updates_ok=false;break;}
                SIZE_T written{};
                if(!WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(pointers[update.index]),&update.patched,sizeof(update.patched),&written) ||
                   written!=sizeof(update.patched)) {
                    updates_ok=false;break;
                }
                const auto& before=client_fields[update.index];
                if(bank==clientfield_ui_models::bank)++ui_updated;
                else ++script_updated;
                if(ui_model_reports.fetch_add(1)<64) {
                    const char* text=convert(before.name);
                    log("CLIENTFIELD updated mismatched client field bank=%u name=%s bits=%u->%u type=%u->%u neg=%u->0 callback_kept=%d",
                        bank,text?text:"?",before.bits,update.patched.bits,before.type,update.patched.type,before.negative_version,update.callback_kept?1:0);
                }
            }
            if(!updates_ok) {
                log("CLIENTFIELD mismatched fields in bank=%u could not be updated",bank);
                continue;
            }
            const size_t dropped_count=static_cast<size_t>(std::count(plan->kept.begin(),plan->kept.end(),false));
            if(dropped_count) {
                std::vector<uintptr_t> retained;
                retained.reserve(pointers.size()-dropped_count);
                for(size_t i=0;i<pointers.size();++i)if(plan->kept[i])retained.push_back(pointers[i]);
                const int32_t count=static_cast<int32_t>(retained.size());
                SIZE_T written{};
                if((retained.empty() || (WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(client_set+16),retained.data(),retained.size()*8,&written) &&
                    written==retained.size()*8)) &&
                   WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(client_set+8),&count,4,&written) && written==4) {
                    if(bank==clientfield_ui_models::bank)ui_dropped+=dropped_count;
                    else script_dropped+=dropped_count;
                    for(size_t i=0;i<client_fields.size();++i)if(!plan->kept[i] && ui_model_reports.fetch_add(1)<64) {
                        const char* text=convert(client_fields[i].name);
                        if(bank==clientfield_ui_models::bank)log("CLIENTFIELD UI MODEL dropped client-only field name=%s",text?text:"?");
                        else log("CLIENTFIELD dropped client-only field bank=%u name=%s",bank,text?text:"?");
                    }
                } else {
                    if(bank==clientfield_ui_models::bank)log("CLIENTFIELD UI MODEL client-only fields=%zu could not be dropped",dropped_count);
                    else log("CLIENTFIELD client-only fields in bank=%u could not be dropped",bank);
                    continue;
                }
            }
            for(const auto& field:plan->added) {
                to_declare.emplace_back(bank,field);
                if(bank==clientfield_ui_models::bank)++ui_added;
                else ++script_added;
            }
        }
    } catch(...) {return;}
    const auto convert=reinterpret_cast<const char*(*)(uint32_t)>(base+clientfield_ui_models::convert_string_rva);
    const auto intern=reinterpret_cast<uint32_t(*)(const char*,uint32_t,uint32_t)>(base+clientfield_ui_models::get_string_rva);
    size_t ui_declared=0,script_declared=0;
    for(const auto& [bank,field]:to_declare) {
        const char* text=convert(field.name);
        if(!text || !*text || intern(text,1,3)!=field.name)continue;
        uint32_t received_highest{};
        if(read_memory(base+clientfield_ui_models::received_highest_version_rva,&received_highest,4) && field.version>received_highest) {
            const uint32_t bumped=field.version;
            SIZE_T written{};
            WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+clientfield_ui_models::received_highest_version_rva),&bumped,4,&written);
        }
        const bool ok=register_clientfield(bank,field.name,clientfield_ui_models::signed_version(field),
            field.bits,field.type,0,field.host!=0,field.zero_on_new!=0)!=nullptr;
        if(bank==clientfield_ui_models::bank) {
            if(ok)++ui_declared;
            if(ui_model_reports.fetch_add(1)<64)log("CLIENTFIELD UI MODEL declared server field name=%s bits=%u type=%u version=%d",
                text,field.bits,field.type,clientfield_ui_models::signed_version(field));
        } else {
            if(ok)++script_declared;
            if(ui_model_reports.fetch_add(1)<64)log("CLIENTFIELD declared server field without client handler bank=%u name=%s bits=%u type=%u version=%d",
                bank,text,field.bits,field.type,clientfield_ui_models::signed_version(field));
        }
    }
    if(script_added || script_dropped || script_updated)
        log("CLIENTFIELD script banks synced missing=%zu declared=%zu updated=%zu dropped=%zu",script_added,script_declared,script_updated,script_dropped);
    if(ui_added || ui_dropped || ui_updated)
        log("CLIENTFIELD UI MODEL synced missing=%zu declared=%zu updated=%zu dropped=%zu",ui_added,ui_declared,ui_updated,ui_dropped);
}
void clientfield_finalize_hook() {
    if(ui_model_sync.load(std::memory_order_acquire))sync_client_ui_models();
    native_clientfield_finalize();
}
// See mod_preview_fallback.hpp. Main thread only (Lua and the frame check).
void(*native_mod_preview)(const char*);
std::optional<std::string> mod_preview_deferred;
bool mod_preview_deferred_null{};
ULONGLONG mod_preview_deferred_at{};
bool black_image_textured() {
    uintptr_t image{},texture{};
    return lua_bindings::read_guarded(base+mod_preview_fallback::black_image_slot_rva,image) && image &&
        lua_bindings::read_guarded(image+mod_preview_fallback::texture_offset,texture) && texture;
}
void mod_preview_hook(const char* name) {
    if(black_image_textured()) {
        mod_preview_deferred.reset();
        native_mod_preview(name);
        return;
    }
    if(!mod_preview_deferred)log("MOD PREVIEW deferred name=%.63s: $black has no texture yet",name?name:"<null>");
    mod_preview_deferred=name?name:"";
    mod_preview_deferred_null=!name;
    mod_preview_deferred_at=GetTickCount64();
}
// See page_budget.hpp. Set once the page routines verify on this build.
using PageBudgetAdd=bool(*)(uint64_t);
PageBudgetAdd native_page_budget_add;
// Before each zone load: top BO3's zone page budget up under its own lock.
void top_up_page_budget() {
    if(!native_page_budget_add)return;
    namespace pb=page_budget;
    MEMORYSTATUSEX memory{sizeof(memory)};
    if(!GlobalMemoryStatusEx(&memory))return;
    const auto lock=reinterpret_cast<CRITICAL_SECTION*>(base+pb::lock_rva);
    uint32_t free{},added{};
    uint64_t total{};
    EnterCriticalSection(lock);
    free=*reinterpret_cast<volatile uint32_t*>(base+pb::table_rva+pb::free_offset);
    total=*reinterpret_cast<volatile uint64_t*>(base+pb::counter_rva);
    added=pb::pages_to_add(free,total,memory.ullAvailPageFile);
    if(added)native_page_budget_add(added);
    LeaveCriticalSection(lock);
    if(added)log("PAGE BUDGET added=%u pages total=%llu free_before=%u available_commit_mb=%llu",
        added,static_cast<unsigned long long>(total+added),free,static_cast<unsigned long long>(memory.ullAvailPageFile>>20));
}
// See atlas_copy_guard.hpp. Render thread. Every argument is one 64-bit slot,
// so all fourteen are forwarded unchanged.
using AtlasCopy=uint64_t(*)(uint64_t,uintptr_t,uint64_t,uint64_t,uint64_t,uintptr_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
AtlasCopy native_atlas_copy;
std::atomic<uint32_t> atlas_copy_skips{};
bool image_textured(uintptr_t image) {
    uintptr_t texture{};
    return image && lua_bindings::read_guarded(image+atlas_copy_guard::texture_offset,texture) && texture;
}
uint64_t atlas_copy_hook(uint64_t context,uintptr_t atlas,uint64_t a3,uint64_t a4,uint64_t a5,uintptr_t source,uint64_t a7,uint64_t a8,
                         uint64_t a9,uint64_t a10,uint64_t a11,uint64_t a12,uint64_t a13,uint64_t a14) {
    if(image_textured(atlas) && image_textured(source))return native_atlas_copy(context,atlas,a3,a4,a5,source,a7,a8,a9,a10,a11,a12,a13,a14);
    const auto skips=atlas_copy_skips.fetch_add(1)+1;
    if(skips<=8 || (skips&(skips-1))==0) {
        const auto name=[](uintptr_t image) {
            uintptr_t text{};char out[64]{};
            if(image && lua_bindings::read_guarded(image+0xf8,text) && text)
                for(size_t i=0;i+1<sizeof(out) && lua_bindings::read_guarded(text+i,out[i]) && out[i];++i) {}
            return std::string(out);
        };
        log("ATLAS COPY skipped (%u so far): %s %s has no texture (atlas %s)",skips,image_textured(source)?"atlas":"source",
            name(image_textured(source)?atlas:source).c_str(),name(atlas).c_str());
    }
    return 0;
}
void replay_mod_preview() {
    if(!mod_preview_deferred || !black_image_textured())return;
    const auto name=std::move(*mod_preview_deferred);
    mod_preview_deferred.reset();
    log("MOD PREVIEW replayed name=%.63s after %llu ms",mod_preview_deferred_null?"<null>":name.c_str(),GetTickCount64()-mod_preview_deferred_at);
    native_mod_preview(mod_preview_deferred_null?nullptr:name.c_str());
}
void log_script_frames(int instance,bool wait) {
    if(instance<0 || instance>1)return;
    // Verified in this build's Scr_Error and VM_Execute disassembly. Read only;
    // preserve BO3's error handling and never suppress a failed script call.
    const auto vm=base+game_build::addresses.script_vm+size_t(instance)*0x8a40;
    const auto count=*reinterpret_cast<const int*>(vm+0x10);
    std::unique_lock lock(script_range_lock,std::defer_lock);
    if(wait)lock.lock();
    else if(!lock.try_lock()){log("SCRIPT FRAME instance=%d not resolved: script list busy",instance);return;}
    if(!wait)log("SCRIPT FRAME at fault instance=%d",instance);
    const auto position=[&](const char* kind,int frame,uintptr_t pos) {
        for(const auto& [header,range]:script_ranges)
            if(pos>=range.address && pos-range.address<range.length) {
                log("SCRIPT FRAME %s %d %s +0x%zx",kind,frame,range.name.c_str(),pos-range.address);return;
            }
        log("SCRIPT FRAME %s %d unresolved=%p",kind,frame,reinterpret_cast<void*>(pos));
    };
    position("current",count,*reinterpret_cast<const uintptr_t*>(base+game_build::addresses.script_position+size_t(instance)*32));
    for(int i=std::clamp(count,0,63);i>=0;--i)
        position("caller",i,*reinterpret_cast<const uintptr_t*>(vm+0x40+size_t(i)*40));
}
std::string canonical(std::string name) {
    for(auto& c:name){if(c=='.'||c=='\\')c='/';else c=static_cast<char>(tolower(static_cast<unsigned char>(c)));}
    if(name.ends_with("/lua"))name.resize(name.size()-4);
    return name;
}
struct Pool { uint32_t count,padding; WorkshopData entries[128]; };
// The installed-mods catalog: the engine pool, or a verified client-owned pool
// when a community client redirected the engine lookups to its own records.
struct Catalog { WorkshopData* entries; uint32_t count; };
std::atomic<uintptr_t> client_catalog{0};
std::atomic<bool> client_catalog_missing_logged{false};
Catalog mods_pool() {
    const auto pool=reinterpret_cast<Pool*>(base+game_build::addresses.mods_pool);
    const Catalog engine{pool->entries,std::min(pool->count,128u)};
    const auto& a=game_build::addresses;
    if(!a.ugc_get_count || !a.ugc_get_by_id)return engine;
    using GetCount=uint32_t(*)(uint32_t);
    using GetById=WorkshopData*(*)(uint32_t,const char*);
    const auto get_count=reinterpret_cast<GetCount>(base+a.ugc_get_count);
    const auto get_by_id=reinterpret_cast<GetById>(base+a.ugc_get_by_id);
    constexpr uint32_t mod_zone=1;
    const auto count=get_count(mod_zone);
    if(const auto header=client_catalog.load()) {
        uint32_t stored{};
        if(read_memory(header,&stored,sizeof(stored)) && stored==count)
            return {reinterpret_cast<WorkshopData*>(header+mod_catalog::header_size),count};
        client_catalog.store(0);
    }
    const auto in_engine=[&](const WorkshopData* record){return record>=pool->entries && record<pool->entries+128;};
    if(count==engine.count && (!count || get_by_id(mod_zone,engine.entries[0].publisher_id)==&engine.entries[0]))return engine;
    // Find one record the client returns: the active mod (Workshop Stack when
    // it was just activated), else this loader's own Workshop/mods folder.
    std::vector<std::string> ids;
    const auto active=reinterpret_cast<const WorkshopData*>(base+a.active_mod);
    ids.emplace_back(active->publisher_id,strnlen_s(active->publisher_id,sizeof(active->publisher_id)));
    std::wstring path(32768,L'\0');
    if(const auto length=GetModuleFileNameW(module,path.data(),static_cast<DWORD>(path.size()));length && length<path.size()) {
        path.resize(length);
        const auto folder=std::filesystem::path(path).parent_path();
        ids.push_back(win_paths::utf8(folder.filename()));
        ids.push_back(win_paths::utf8(folder.parent_path().filename()));
    }
    if(std::unique_lock lock(stack_lock,std::try_to_lock);lock && !stack.empty())
        ids.emplace_back(stack.front().publisher_id,strnlen_s(stack.front().publisher_id,sizeof(stack.front().publisher_id)));
    ids.emplace_back("3798094543");
    ids.emplace_back("bo3_workshop_stack");
    const auto by_id=[&](const char* id){return const_cast<const WorkshopData*>(get_by_id(mod_zone,id));};
    const auto readable=[](uintptr_t address,size_t size){return foreign_detour::readable(address,size);};
    for(const auto& id:ids) {
        if(id.empty() || id.size()>=32)continue;
        const auto record=get_by_id(mod_zone,id.c_str());
        if(!record || in_engine(record))continue;
        if(const auto header=mod_catalog::locate<WorkshopData>(record,count,by_id,readable)) {
            client_catalog.store(header);
            log("CATALOG client-owned mod pool at %p count=%u (engine pool count=%u)",reinterpret_cast<void*>(header),count,engine.count);
            return {reinterpret_cast<WorkshopData*>(header+mod_catalog::header_size),count};
        }
    }
    if(!client_catalog_missing_logged.exchange(true))
        log("CATALOG engine lookups report %u mods but no verified pool holds them; using the engine pool (%u)",count,engine.count);
    return engine;
}
bool is_loader(const WorkshopData& mod) {
    return strncmp(mod.internal_name,"bo3_workshop_stack",sizeof(mod.internal_name))==0;
}
bool valid(const WorkshopData& mod) {
    const auto id=std::string(mod.publisher_id,strnlen_s(mod.publisher_id,32));
    return stack_logic::valid_id(id) && mod.type==1 && !is_loader(mod) && mod.zone_directory[0] && strnlen_s(mod.zone_directory,260)<260;
}
void seed_locked() {
    if(stack_initialized)return;
    const auto active=reinterpret_cast<WorkshopData*>(base+game_build::addresses.active_mod);
    if(valid(*active)) {stack.push_back(*active);stack_initialized=true;log("SEED active mod %.31s",active->publisher_id);}
}
std::vector<WorkshopData> snapshot_stack(){std::lock_guard lock(stack_lock);seed_locked();return stack;}
std::string ui_mods(const std::vector<WorkshopData>& mods) {
    std::string result="{";
    for(const auto& mod:mods) {
        result+="{id="+selection_editor::lua_string(mod.publisher_id)+",title="+
            selection_editor::lua_string(std::string_view(mod.title,strnlen_s(mod.title,sizeof(mod.title))))+"},";
    }
    return result+"}";
}
struct Selection {std::string_view ids,settings;std::optional<component_ranking::Config> ranking;};
// "<id,id,...>|<settings id>|<ranking>"; the last two parts are optional.
Selection parse_selection(std::string_view request) {
    Selection result;
    const auto first=request.find('|');
    result.ids=request.substr(0,first);
    if(first==request.npos){result.ranking=component_ranking::Config{};return result;}
    request.remove_prefix(first+1);
    const auto second=request.find('|');
    result.settings=request.substr(0,second);
    if(!result.settings.empty() && !stack_logic::valid_id(result.settings))return result;
    result.ranking=component_ranking::decode(second==request.npos?std::string_view():request.substr(second+1));
    return result;
}
template<class Run> void set_apply_error(Run& run,const std::string& message) {
    run("rawset(_G,'BO3StackApplyError',"+selection_editor::lua_string(message)+")");
}
bool writable_preset_directory(const std::filesystem::path& directory) {
    std::error_code ec;
    std::filesystem::create_directories(directory,ec);
    if(ec)return false;
    const auto probe=directory/(".probe_"+std::to_string(GetCurrentProcessId()));
    FILE* handle=_wfsopen(probe.c_str(),L"wb",_SH_DENYNO);
    if(!handle)return false;
    fclose(handle);
    std::filesystem::remove(probe,ec);
    return true;
}
std::filesystem::path preset_path(bool require_writable=false) {
    const auto game=engine_image::path(base);
    if(game.empty())throw std::runtime_error("Could not locate the game players folder.");
    const auto root=game.parent_path();
    const auto launcher=engine_image::launcher();
    std::error_code ec;
    const bool client_host=!launcher.empty() && !std::filesystem::equivalent(launcher,game,ec);
    const auto standard=root/"players"/"bo3_workshop_stack"/"presets.txt";
    const auto client_dir=root/"boiii_players";
    const auto client_presets=client_dir/"bo3_workshop_stack"/"presets.txt";
    std::vector<std::filesystem::path> candidates;
    if(std::filesystem::is_regular_file(standard,ec)) {
        candidates.push_back(standard);
        candidates.push_back(client_presets);
    } else if(std::filesystem::is_regular_file(client_presets,ec) || client_host || std::filesystem::is_directory(client_dir,ec)) {
        candidates.push_back(client_presets);
        candidates.push_back(standard);
    } else {
        candidates.push_back(standard);
        candidates.push_back(client_presets);
    }
    wchar_t local_app_data[MAX_PATH]{};
    if(const DWORD len=GetEnvironmentVariableW(L"LOCALAPPDATA",local_app_data,MAX_PATH);len>0 && len<MAX_PATH) {
        const auto fallback=std::filesystem::path(local_app_data)/"bo3_workshop_stack"/"presets.txt";
        if(!require_writable && std::filesystem::is_regular_file(fallback,ec) &&
           !std::filesystem::is_regular_file(standard,ec) && !std::filesystem::is_regular_file(client_presets,ec))
            candidates.insert(candidates.begin(),fallback);
        else candidates.push_back(fallback);
    }
    if(!require_writable) {
        for(const auto& candidate:candidates)if(std::filesystem::is_regular_file(candidate,ec))return candidate;
        return candidates.front();
    }
    for(const auto& candidate:candidates)if(writable_preset_directory(candidate.parent_path()))return candidate;
    return candidates.front();
}
presets::Result preset_request(std::string_view request,std::span<const WorkshopData> installed) {
    const bool mutating=(request!="list");
    presets::Store store(preset_path(mutating));
    if(request=="list")return store.list();
    const auto slash=request.find('/');
    if(slash==request.npos)return {false,"Invalid preset request."};
    const auto action=request.substr(0,slash);
    request.remove_prefix(slash+1);
    if(action=="delete")return store.change(action,request);
    const auto second=request.find('/');
    if(second==request.npos)return {false,"Invalid preset request."};
    std::string key(request.substr(0,second));
    if(action=="rename") {
        const auto name=presets::unhex(request.substr(second+1));
        if(!name)return {false,"Invalid preset name."};
        presets::Preset renamed;renamed.name=*name;
        return store.change(action,key,renamed);
    }
    if(action!="save" && action!="replace")return {false,"Invalid preset request."};
    if(action=="save") {
        const auto decoded=presets::unhex(key);
        if(!decoded)return {false,"Invalid preset name."};
        key=*decoded;
    }
    const auto selection=parse_selection(request.substr(second+1));
    if(!selection.ranking)return {false,"The component order could not be read."};
    const auto resolved=selection_editor::resolve<WorkshopData>(selection.ids,installed,
        [](const auto& mod){return std::string_view(mod.publisher_id);},valid);
    if(!resolved)return {false,"Could not save: a selected mod is missing. Refresh your draft first."};
    presets::Preset draft;
    for(const auto& mod:*resolved) {
        std::string title(mod.title,strnlen_s(mod.title,sizeof(mod.title)));
        for(auto& c:title)if(static_cast<unsigned char>(c)<32 || c==127)c=' ';
        draft.mods.push_back({mod.publisher_id,title.empty()?mod.publisher_id:title});
    }
    draft.settings=std::string(selection.settings);
    if(!presets::valid_settings(draft.settings,draft.mods))draft.settings.clear();
    draft.ranking=component_ranking::encode(component_ranking::prune(*selection.ranking,provider_ids(*resolved)));
    return store.change(action,key,draft);
}
std::string ui_presets(const presets::Result& result) {
    std::string out="{ok="+std::string(result.ok?"true":"false")+",message="+selection_editor::lua_string(result.message)+
        ",selected="+selection_editor::lua_string(result.selected)+",items={";
    for(const auto& item:result.items) {
        out+="{id="+selection_editor::lua_string(item.id)+",name="+selection_editor::lua_string(item.name)+
            ",settings="+selection_editor::lua_string(item.settings)+",ranking="+selection_editor::lua_string(item.ranking)+",mods={";
        for(const auto& mod:item.mods)out+="{id="+selection_editor::lua_string(mod.id)+",title="+selection_editor::lua_string(mod.title)+"},";
        out+="}},";
    }
    return out+"}}";
}
std::string lobby_load_mod(const std::string& context) {
    return "Engine.LobbyVM_CallFunc('LoadMod',{ugcName="+selection_editor::lua_string(context)+
        ",ugcType=LuaEnums.MODS_BASE_PATH,ugcVersion=1})";
}
// Second half of an apply whose settings mod was already active: once BO3 has
// moved off that mod and is idle, the lobby loads the stack like any switch.
template<class Run> bool continue_pending_apply(const char* active_publisher,Run&& run) {
    if(*mod_load_state!=0 || mod_assets_busy())return false;
    // The lobby can ignore a LoadMod that arrives while it is still finishing
    // the unload. The stack then stays applied with no mod active, and its
    // zones are not found when a map loads ("Could not find zone
    // 'en_zm_mod'"). Repeat the request until that mod is active.
    std::optional<std::string> retry;
    bool abandoned=false;
    {
        std::lock_guard lock(stack_lock);
        if(continued_apply) {
            const auto now=GetTickCount64();
            if(continued_apply->context==active_publisher || pending_apply)continued_apply.reset();
            else if(now-continued_apply->issued>=4000) {
                if(continued_apply->attempts>=4) {
                    stack.clear();settings_profile.clear();++hud_generation;continued_apply.reset();abandoned=true;
                } else {
                    ++continued_apply->attempts;continued_apply->issued=now;retry=continued_apply->context;
                }
            }
        }
    }
    if(abandoned)log("UI ERROR BO3 did not load the applied stack's settings mod after unloading the previous one; the stack was cleared");
    if(retry) {
        const bool ok=run(lobby_load_mod(*retry));
        log("UI APPLY retried context=%s ok=%d",retry->c_str(),ok);
        return ok;
    }
    PendingApply next;
    {
        std::lock_guard lock(stack_lock);
        if(!pending_apply || pending_apply->context==active_publisher)return false;
        next=std::move(*pending_apply);pending_apply.reset();
        stack=next.stack;settings_profile=next.settings;++hud_generation;
    }
    component_rules.store(next.ranking);
    sync_wire_protocol();
    if(run(lobby_load_mod(next.context))) {
        log("UI APPLY continued count=%zu context=%s",next.stack.size(),next.context.c_str());
        std::lock_guard lock(stack_lock);
        continued_apply=ContinuedApply{next.context,GetTickCount64(),1};
        return true;
    }
    {std::lock_guard lock(stack_lock);stack.clear();settings_profile.clear();++hud_generation;}
    log("UI ERROR BO3 refused to load the applied stack after unloading the previous one");
    return false;
}
void log_stack(const std::vector<WorkshopData>& mods) {
    for(const auto& m:mods)log("ENABLED %.31s %.99s",m.publisher_id,m.title);
}
enum class ApplyResult {unchanged,applied,refused};
// Applies a resolved stack through the lobby, exactly as the editor's Apply.
template<class Run> ApplyResult apply_stack(Run& run,const std::vector<WorkshopData>& resolved,const component_ranking::Config& requested,
                                            const std::string& preferred,const char* origin) {
    const auto previous=snapshot_stack();
    const auto ranking=std::make_shared<const component_ranking::Config>(component_ranking::prune(requested,provider_ids(resolved)));
    const auto previous_ranking=component_rules.load();
    std::string previous_settings;
    {std::lock_guard lock(stack_lock);previous_settings=settings_profile;}
    const auto context=settings_context(resolved,preferred);
    if(provider_ids(previous)==provider_ids(resolved) && *ranking==*previous_ranking && context==settings_context(previous,previous_settings))
        return ApplyResult::unchanged;
    {std::lock_guard lock(stack_lock);stack=resolved;stack_initialized=true;settings_profile=preferred;pending_apply.reset();continued_apply.reset();++hud_generation;}
    component_rules.store(ranking);
    // The lobby skips a mod that is already loaded, and BO3 drops its
    // online session when the active mod reloads outside the lobby's
    // LoadMod process. An unchanged settings mod therefore loads the
    // empty stack first (the stock unload), then this stack.
    const auto active=reinterpret_cast<const WorkshopData*>(base+game_build::addresses.active_mod);
    const auto same_context=context==active->publisher_id;
    if(same_context) {
        std::lock_guard lock(stack_lock);
        pending_apply=PendingApply{resolved,ranking,preferred,context};
        stack.clear();settings_profile.clear();
    }
    // Keep the lobby's UGC state synchronized too. Changing only
    // fs_game lets the lobby restore its previous mod after clear.
    if(!run(lobby_load_mod(same_context?std::string{}:context))) {
        {std::lock_guard lock(stack_lock);stack=previous;settings_profile=previous_settings;pending_apply.reset();continued_apply.reset();++hud_generation;}
        component_rules.store(previous_ranking);
        return ApplyResult::refused;
    }
    log("%s count=%zu context=%s ranking=%s%s",origin,resolved.size(),context.c_str(),
        component_ranking::encode(*ranking).c_str(),same_context?" after unloading the active settings mod":"");
    log_stack(resolved);
    sync_wire_protocol();
    return ApplyResult::applied;
}
// Turns Workshop Stack off without restarting BO3: the stock unload of every
// mod, then BO3's own menus and single-mod loading (stack_disabled). Tells the
// frontend whether BO3 will reload its menus (a mod was active).
template<class Run> bool disable_stack(Run& run) {
    if(stack_disabled.load(std::memory_order_acquire))return run("rawset(_G,'BO3StackDisableReloads',false)");
    const auto previous=snapshot_stack();
    const auto previous_ranking=component_rules.load();
    std::string previous_settings;
    {std::lock_guard lock(stack_lock);previous_settings=settings_profile;}
    const auto active=reinterpret_cast<const WorkshopData*>(base+game_build::addresses.active_mod);
    const std::string active_id(active->publisher_id,strnlen_s(active->publisher_id,sizeof(active->publisher_id)));
    const bool reloads=!active_id.empty();
    {std::lock_guard lock(stack_lock);stack.clear();stack_initialized=true;settings_profile.clear();pending_apply.reset();continued_apply.reset();++hud_generation;}
    component_rules.store(std::make_shared<const component_ranking::Config>());
    stack_disabled.store(true,std::memory_order_release);
    if(!run(std::string("rawset(_G,'BO3StackDisableReloads',")+(reloads?"true":"false")+")") ||
       (reloads && !run(lobby_load_mod({})))) {
        stack_disabled.store(false,std::memory_order_release);
        {std::lock_guard lock(stack_lock);stack=previous;settings_profile=previous_settings;++hud_generation;}
        component_rules.store(previous_ranking);
        return false;
    }
    sync_wire_protocol();
    log("STACK TURNED OFF previous=%zu active=%s reload=%d; BO3's own MODS menu is back until Workshop Stack is selected again. "
        "Wire protocol restored to vanilla while off",previous.size(),active_id.c_str(),reloads);
    return true;
}

// ---- Co-op stack sharing ----
// The host publishes its applied stack as Steam rich presence (friends only).
// A friend joining that host's lobby adopts the same stack before BO3 loads
// the lobby's advertised mod (the host's settings mod), so both games load
// identical content. Without a readable profile the join stays stock.
//
// Workshop Stack's weapon encoding differs from stock BO3, and the BG-cache
// checksum covers every precached name, so every player in a match needs
// Workshop Stack with the same stack: anyone else is disconnected with
// "Client/Server Index Mismatch". The host therefore also checks the other
// players in its lobby.
std::string running_build;
std::mutex share_lock;
// What the frontend tells a joined player: a toast headline and the full text.
struct JoinStatus {std::string headline,text;};
// The test override's simulated players: the remote host of this player's
// lobby, and another player in a lobby this player hosts. Each is a profile
// line or "none" (a player sharing no stack).
struct CoopOverride {
    std::optional<std::string> host,member;
    bool operator==(const CoopOverride&) const=default;
};
struct ShareState {
    steam_presence::Api api;
    ULONGLONG api_attempt{},last_publish{},last_refresh{};
    std::map<std::string,std::string> published;
    std::string header;
    std::map<uint64_t,ULONGLONG> requested;
    std::string sync_key;
    ULONGLONG sync_time{};
    JoinStatus status;
    std::set<std::string> logged;
    bool unavailable_logged{},restore_logged{};
    ULONGLONG verify_at{};
    // Other players in a lobby this player hosts, and when each was first seen.
    std::map<uint64_t,ULONGLONG> members;
    // The last remote lobby host seen, for explaining a later disconnect.
    uint64_t last_host{};
    ULONGLONG last_host_time{};
    // Shown in the frontend for a while after an index-mismatch disconnect.
    JoinStatus disconnect;
    ULONGLONG disconnect_time{};
    // Test override (players/bo3_workshop_stack/coop-test.txt): impersonates a
    // joined lobby host or another lobby player so both paths can be
    // exercised without joining anyone.
    ULONGLONG override_checked{};
    CoopOverride override_players;
} share;
inline constexpr uint64_t override_host=76561197960265729ull;
inline constexpr uint64_t override_member=76561197960265730ull;
// Requires share_lock.
const steam_presence::Api* steam_locked() {
    if(share.api.ready())return &share.api;
    const auto now=GetTickCount64();
    if(share.api_attempt && now-share.api_attempt<30000)return nullptr;
    share.api_attempt=now;
    share.api=steam_presence::Api::load();
    if(!share.api.ready()) {
        if(!share.unavailable_logged)log("COOP Steam friends interface unavailable; stack sharing is off");
        share.unavailable_logged=true;
        return nullptr;
    }
    log("COOP Steam rich presence ready");
    return &share.api;
}
// Logs a co-op message once per distinct text, so per-frame callers stay quiet.
void log_share_once(const std::string& text) {
    std::lock_guard lock(share_lock);
    if(share.logged.size()<256 && share.logged.insert(text).second)log("COOP %s",text.c_str());
}
// The Workshop Stack expansions active in this process that change what a
// host and its clients exchange (stack_share::Profile::layout).
std::string network_layout();
// A mod's installed revision (stack_share::fingerprint of its fastfiles), or
// nullopt when its zone directory cannot be listed. Cached for 30 s per mod.
std::mutex fingerprint_lock;
std::map<std::string,std::pair<ULONGLONG,std::optional<std::string>>> mod_fingerprints;
std::optional<std::string> mod_fingerprint(const WorkshopData& mod) {
    const std::string directory(mod.zone_directory,strnlen_s(mod.zone_directory,sizeof(mod.zone_directory)));
    const auto now=GetTickCount64();
    {
        std::lock_guard lock(fingerprint_lock);
        if(const auto found=mod_fingerprints.find(directory);found!=mod_fingerprints.end() && now-found->second.first<30000)
            return found->second.second;
    }
    std::optional<std::string> value;
    std::vector<std::pair<std::string,uint64_t>> files;
    std::error_code error;
    std::filesystem::directory_iterator entry(std::filesystem::path(directory),error);
    for(const std::filesystem::directory_iterator end;!error && entry!=end;entry.increment(error)) {
        std::error_code item_error;
        const auto& path=entry->path();
        if(!entry->is_regular_file(item_error) || _wcsicmp(path.extension().c_str(),L".ff"))continue;
        const auto size=entry->file_size(item_error);
        if(item_error)continue;
        const auto name=path.filename().u8string();
        files.emplace_back(std::string(name.begin(),name.end()),size);
    }
    if(!error && !directory.empty())value=stack_share::fingerprint(std::move(files));
    std::lock_guard lock(fingerprint_lock);
    mod_fingerprints[directory]={now,value};
    return value;
}
std::optional<stack_share::Profile> local_profile() {
    std::optional<stack_share::Profile> profile;
    std::vector<WorkshopData> mods;
    {
        // A same-settings apply is briefly unloaded; report the stack it loads next.
        std::lock_guard lock(stack_lock);
        if(pending_apply) {
            mods=pending_apply->stack;
            profile=stack_share::Profile{stack_status::version,running_build,pending_apply->context,provider_ids(mods),
                component_ranking::encode(*pending_apply->ranking),{},{}};
        }
    }
    if(!profile) {
        mods=snapshot_stack();
        if(mods.empty())return std::nullopt;
        profile=stack_share::Profile{stack_status::version,running_build,current_settings_context(),provider_ids(mods),
            component_ranking::encode(*component_rules.load()),{},{}};
    }
    profile->layout=network_layout();
    for(const auto& mod:mods)profile->fingerprints.push_back(mod_fingerprint(mod).value_or(stack_share::fingerprint({})));
    return profile;
}
stack_share::Local local_identity() {return {stack_status::version,running_build,network_layout(),local_profile()};}
// Main thread, BO3's per-frame mod check. Changed keys are sent at once; all
// keys are rewritten each minute, and at once when the published header is
// missing from this player's own rich presence (BO3 or Steam cleared it), so
// a friend joining never finds the host without a profile for long.
void publish_stack_profile() {
    const auto now=GetTickCount64();
    {std::lock_guard lock(share_lock);if(now-share.last_publish<2000)return;share.last_publish=now;}
    const auto profile=local_profile();
    const auto presence=stack_share::publish(profile);
    std::lock_guard lock(share_lock);
    const auto api=steam_locked();
    if(!api)return;
    bool refresh=now-share.last_refresh>=60000;
    const std::string header_key(stack_share::header_key);
    if(!refresh && !share.header.empty() && !share.verify_at && share.published.contains(header_key)) {
        const auto self=api->self();
        if(self && api->get(self,header_key.c_str())!=share.published[header_key]) {
            refresh=true;
            if(!share.restore_logged)log("COOP PUBLISH restoring the profile: it was missing from this player's Steam status");
            share.restore_logged=true;
        }
    }
    if(refresh)share.last_refresh=now;
    for(const auto& key:stack_share::owned_keys()) {
        const auto found=presence.find(key);
        const auto value=found==presence.end()?std::string():found->second;
        const auto old=share.published.find(key);
        if(!refresh && (old==share.published.end()?value.empty():old->second==value))continue;
        if(api->set(key.c_str(),value.c_str()))share.published[key]=value;
    }
    const auto header=presence.empty()?std::string():presence.begin()->second;
    if(header!=share.header) {
        share.header=header;
        share.verify_at=now+3000;
        // The full text lets two players' logs be compared after a disconnect.
        const auto text=profile?stack_share::serialize(*profile):std::nullopt;
        log("COOP PUBLISH %s",header.empty()?"cleared (no stack applied)":("profile "+header+" "+(text?*text:std::string())).c_str());
    } else if(share.verify_at && now>=share.verify_at) {
        // Read the published keys back through Steam, as a friend would.
        share.verify_at=0;
        const auto self=api->self();
        size_t matched=0;
        for(const auto& key:stack_share::owned_keys()) {
            const auto found=share.published.find(key);
            if(api->get(self,key.c_str())==(found==share.published.end()?std::string():found->second))++matched;
        }
        log("COOP PUBLISH readback self=%llu keys_matching=%zu/%zu",static_cast<unsigned long long>(self),matched,stack_share::owned_keys().size());
    }
}
// The test override's players, rechecked every 2 s. Lines "host <profile>"
// and "member <profile>" (profile text or "none"); a line without a prefix is
// the host, as in the first version of the file. Requires share_lock.
const CoopOverride& override_locked() {
    const auto now=GetTickCount64();
    if(share.override_checked && now-share.override_checked<2000)return share.override_players;
    share.override_checked=now;
    CoopOverride players;
    try {
        std::ifstream file(preset_path().parent_path()/"coop-test.txt");
        std::string line;
        while(file && std::getline(file,line)) {
            while(!line.empty() && (line.back()=='\r' || line.back()=='\n' || line.back()==' '))line.pop_back();
            if(line.starts_with("member "))players.member=line.substr(7);
            else if(line.starts_with("host "))players.host=line.substr(5);
            else if(!line.empty() && !players.host)players.host=line;
        }
    } catch(...) {}
    if(!(players==share.override_players))
        log("COOP TEST override host=%s member=%s",players.host?("'"+*players.host+"'").c_str():"off",
            players.member?("'"+*players.member+"'").c_str():"off");
    share.override_players=players;
    return share.override_players;
}
// True while the override impersonates a remote lobby host.
bool override_active() {std::lock_guard lock(share_lock);return override_locked().host.has_value();}
bool override_member_active() {std::lock_guard lock(share_lock);return override_locked().member.has_value();}
// Any player's published profile. nullopt: Steam unavailable. Requests a
// refresh at most every 5 s per player.
std::optional<stack_share::Read> read_profile(uint64_t player,stack_share::Profile& profile) {
    std::lock_guard lock(share_lock);
    if(player==override_host || player==override_member) {
        const auto& players=override_locked();
        if(const auto& line=player==override_host?players.host:players.member) {
            if(*line=="none")return stack_share::Read::none;
            const auto parsed=stack_share::deserialize(*line);
            if(!parsed)return stack_share::Read::unreadable;
            profile=*parsed;
            return stack_share::Read::profile;
        }
    }
    const auto api=steam_locked();
    if(!api)return std::nullopt;
    const auto now=GetTickCount64();
    if(auto& last=share.requested[player];!last || now-last>=5000){last=now;api->request(player);}
    return stack_share::read([&](const std::string& key){return api->get(player,key.c_str());},profile);
}
// A player's Steam name for messages, or their XUID when Steam has none.
std::string player_name(uint64_t player) {
    if(player==override_member)return "Test player";
    std::string name;
    {std::lock_guard lock(share_lock);if(const auto api=steam_locked())name=api->name(player);}
    return name.empty()?"Player "+std::to_string(player):name.substr(0,32);
}
// Remembers the remote host of this player's lobby, so a later index-mismatch
// disconnect can be explained as a co-op content difference.
void note_remote_host(uint64_t host) {
    std::lock_guard lock(share_lock);
    share.last_host=host;share.last_host_time=GetTickCount64();
}
// Logs once whether a VM's own-lobby host XUID text parses and equals the
// signed-in Steam account (validates the XUID format without another player).
void check_own_xuid(const char* where,std::string_view text) {
    const auto parsed=stack_share::parse_xuid(text);
    uint64_t self{};
    {std::lock_guard lock(share_lock);if(const auto api=steam_locked())self=api->self();}
    log_share_once(std::string(where)+" own lobby host XUID '"+std::string(text.substr(0,64))+"' parses="+(parsed?"yes":"no")+
        " steam_self="+(parsed && *parsed==self?"match":"differs ("+std::to_string(self)+")"));
}
const WorkshopData* installed_entry(const std::string& id) {
    const auto pool=mods_pool();
    for(unsigned i=0;i<pool.count;i++)if(valid(pool.entries[i]) && id==pool.entries[i].publisher_id)return &pool.entries[i];
    return nullptr;
}
bool installed_mod(const std::string& id) {return installed_entry(id)!=nullptr;}
// This player's fingerprint of an installed mod; empty when unknown.
std::string installed_fingerprint(const std::string& id) {
    const auto mod=installed_entry(id);
    return mod?mod_fingerprint(*mod).value_or(std::string()):std::string();
}
// "Title (id)" for an installed mod, the bare id otherwise.
std::string mod_label(const std::string& id) {
    const auto mod=installed_entry(id);
    if(!mod)return id;
    return std::string(mod->title,strnlen_s(mod->title,60))+" ("+id+")";
}
std::optional<std::vector<WorkshopData>> resolve_mods(const std::vector<std::string>& ids) {
    std::string joined;
    for(const auto& id:ids)joined+=(joined.empty()?"":",")+id;
    const auto pool=mods_pool();
    return selection_editor::resolve<WorkshopData>(joined,{pool.entries,pool.count},
        [](const auto& m){return std::string_view(m.publisher_id);},valid);
}
// Lua shared by the lobby VM (during the lobby's LoadMod) and the frontend VM:
// the first active lobby decides; its host's XUID when another player hosts,
// "self:<XUID>" when this player hosts. "?" reports missing lobby functions.
constexpr std::string_view lobby_host_source=R"(local host=''
local ok=pcall(function()
    for _,lobby in ipairs({Enum.LobbyType.LOBBY_TYPE_GAME,Enum.LobbyType.LOBBY_TYPE_PRIVATE}) do
        if Engine.IsLobbyActive(lobby) then
            host=tostring(Engine.GetLobbyHostXuid(lobby))
            if Engine.IsLobbyHost(lobby) then host='self:'..host end
            return
        end
    end
end)
if not ok then host='?' end
rawset(_G,'BO3StackLobbyHost',host))";
// The remote host of the caller's active lobby, if another player hosts it.
// Call only from a native function invoked by this VM, on its thread.
std::optional<uint64_t> lobby_remote_host(void* vm) {
    if(override_active())return override_host;
    std::string error;
    if(!lua_runtime::execute(base,vm,lobby_host_source,"bo3_stack/lobby_host",error)) {
        log_share_once("lobby host lookup failed: "+error);
        return std::nullopt;
    }
    const auto text=lua_bindings::string_value(lua_runtime::global(vm,"BO3StackLobbyHost"),64);
    if(text.starts_with("self:")) {check_own_xuid("lobby VM",std::string_view(text).substr(5));return std::nullopt;}
    const auto host=stack_share::parse_xuid(text);
    if(!host && !text.empty())log_share_once(text=="?"?"a lobby mod load ran in a VM without the lobby functions":
        "lobby host is not a Steam account XUID: '"+text+"'");
    if(host)note_remote_host(*host);
    return host;
}
// Makes `mods` the applied stack without a lobby load (BO3 is about to load
// the settings mod itself). Clears any half-finished editor apply.
void adopt_stack(const std::vector<WorkshopData>& mods,const component_ranking::Config& ranking,const std::string& settings) {
    {std::lock_guard lock(stack_lock);stack=mods;stack_initialized=true;settings_profile=settings;pending_apply.reset();continued_apply.reset();++hud_generation;}
    component_rules.store(std::make_shared<const component_ranking::Config>(component_ranking::prune(ranking,provider_ids(mods))));
    sync_wire_protocol();
}
stack_share::Plan join_plan(const stack_share::Profile& profile,const stack_share::Local& local) {
    return stack_share::plan(profile,local,installed_mod,installed_fingerprint);
}
JoinStatus join_message(uint64_t host,const stack_share::Plan& plan,const stack_share::Profile& profile,const stack_share::Local& local) {
    const JoinStatus status{stack_share::headline(plan),stack_share::message(plan,profile,local,mod_label)};
    if(!status.text.empty())log_share_once("host "+std::to_string(host)+": "+status.text);
    std::lock_guard lock(share_lock);
    share.status=status;
    return status;
}
enum class JoinLoad {ordinary,adopted};
// Loads only the host's advertised mod, as stock BO3 does, rather than adding
// it to this player's own stack.
JoinLoad join_load_single(uint64_t host,const std::string& id,const char* reason) {
    const auto single=resolve_mods({id});
    if(!single)return JoinLoad::ordinary;
    // BO3 polls the same selection repeatedly during its transition.
    if(provider_ids(snapshot_stack())==std::vector<std::string>{id} && component_rules.load()->empty())return JoinLoad::adopted;
    adopt_stack(*single,{},id);
    log("COOP JOIN host=%llu %s; loading only its mod %s",static_cast<unsigned long long>(host),reason,id.c_str());
    return JoinLoad::adopted;
}
// The lobby loads its advertised mod `id` on a joining player. Adopt the host's
// published stack first. When this player cannot match it, load only that mod
// as stock BO3 would; refusing the load makes the lobby retry it every frame.
// The frontend watcher shows the reason. Anything uncertain stays stock.
JoinLoad join_load(void* vm,const std::string& id) {
    if(!stack_logic::valid_id(id))return JoinLoad::ordinary;
    const auto host=lobby_remote_host(vm);
    if(!host)return JoinLoad::ordinary;
    stack_share::Profile profile;
    const auto read=read_profile(*host,profile);
    if(!read)return JoinLoad::ordinary;
    if(*read==stack_share::Read::unreadable) {
        log_share_once("host "+std::to_string(*host)+" profile is incomplete; loading its mod normally for now");
        return JoinLoad::ordinary;
    }
    if(*read==stack_share::Read::none)return join_load_single(*host,id,"shares no stack");
    if(profile.settings!=id) {
        log_share_once("host "+std::to_string(*host)+" advertises "+id+" but its stack uses "+profile.settings+"; loading normally");
        return JoinLoad::ordinary;
    }
    const auto local=local_identity();
    const auto plan=join_plan(profile,local);
    join_message(*host,plan,profile,local);
    if(plan.decision==stack_share::Decision::matched)return JoinLoad::adopted;
    if(plan.decision!=stack_share::Decision::apply)return join_load_single(*host,id,"stack cannot be matched");
    const auto mods=resolve_mods(profile.ids);
    const auto ranking=component_ranking::decode(profile.ranking);
    if(!mods || !ranking) {
        log_share_once("host "+std::to_string(*host)+" profile could not be resolved; loading normally");
        return JoinLoad::ordinary;
    }
    adopt_stack(*mods,*ranking,profile.settings);
    log("COOP JOIN host=%llu adopted count=%zu context=%s ranking=%s",static_cast<unsigned long long>(*host),mods->size(),
        profile.settings.c_str(),profile.ranking.c_str());
    log_stack(*mods);
    return JoinLoad::adopted;
}
// Frontend watcher: a joined player whose loaded mod already equals the
// lobby's mod gets no lobby load, so compare the stacks and apply if needed.
template<class Run> JoinStatus join_sync(Run& run,uint64_t host) {
    if(*mod_load_state!=0 || mod_assets_busy()) {std::lock_guard lock(share_lock);return share.status;}
    stack_share::Profile profile;
    const auto read=read_profile(host,profile);
    if(!read || *read!=stack_share::Read::profile)return {};
    const auto local=local_identity();
    const auto plan=join_plan(profile,local);
    const auto status=join_message(host,plan,profile,local);
    if(plan.decision!=stack_share::Decision::apply)return status;
    std::string key=std::to_string(host)+"|"+profile.settings+"|"+profile.ranking;
    for(const auto& id:profile.ids)key+="|"+id;
    {
        // One attempt per host profile every 20 s while BO3 performs the load.
        std::lock_guard lock(share_lock);
        const auto now=GetTickCount64();
        if(share.sync_key==key && now-share.sync_time<20000)return {};
        share.sync_key=key;share.sync_time=now;
    }
    const auto mods=resolve_mods(profile.ids);
    const auto ranking=component_ranking::decode(profile.ranking);
    if(!mods || !ranking)return {};
    const auto result=apply_stack(run,*mods,*ranking,profile.settings,"COOP APPLY");
    if(result==ApplyResult::refused)return {"Host stack load failed","Could not load the host's mod stack. Leave the lobby and join again."};
    if(result!=ApplyResult::applied)return {};
    return {"Loading host's stack","Loading the host's mod stack ("+std::to_string(mods->size())+" mods)."};
}
// Host side of the frontend watcher: the other players in a lobby this player
// hosts. A player who will be disconnected at match start (no Workshop Stack,
// or a different stack) is reported once they have had time to sync.
JoinStatus member_sync(std::string_view list) {
    if(list=="?")log_share_once("the frontend cannot list the players in this hosted lobby; they are not checked");
    auto members=stack_share::parse_xuids(list);
    if(override_member_active())members.push_back(override_member);
    const auto host=local_profile();
    const auto now=GetTickCount64();
    {
        std::lock_guard lock(share_lock);
        for(auto seen=share.members.begin();seen!=share.members.end();)
            seen=std::find(members.begin(),members.end(),seen->first)==members.end()?share.members.erase(seen):std::next(seen);
        for(const auto member:members)share.members.try_emplace(member,now);
    }
    // Without an applied stack this player shares nothing to compare against.
    if(!host)return {};
    JoinStatus status;
    for(const auto member:members) {
        ULONGLONG seen{};
        {std::lock_guard lock(share_lock);seen=share.members[member];}
        stack_share::Profile profile;
        const auto read=read_profile(member,profile);
        if(!read)return {};
        const auto state=stack_share::member_state(*read,profile,*host);
        if(state==stack_share::Member::matched || state==stack_share::Member::pending)continue;
        // A joining friend adopts and publishes the host's stack within seconds.
        if(now-seen<20000)continue;
        const auto text=stack_share::member_message(state,player_name(member),profile,*host);
        log_share_once("lobby player "+std::to_string(member)+": "+text);
        if(status.headline.empty())status.headline=stack_share::member_headline(state);
        status.text+=(status.text.empty()?"":"\n\n")+text;
    }
    return status;
}
// An index-mismatch disconnect, explained in the frontend for ten minutes.
JoinStatus recent_disconnect() {
    std::lock_guard lock(share_lock);
    if(share.disconnect.headline.empty() || GetTickCount64()-share.disconnect_time>=600000)return {};
    return share.disconnect;
}
// BO3 disconnects a client whose BG-cache checksum differs from the server's
// (EXE_ERR_BG_CACHE, "Client/Server Index Mismatch"). Both checksums stay in
// globals that are identical on both supported Steam builds. Called from the
// engine error hook, before BO3 unwinds; must not throw.
void note_index_mismatch() noexcept try {
    uint32_t server{},client{};
    const auto checksums_rva=game_build::addresses.bg_cache_checksums;
    const bool sums=checksums_rva && read_memory(base+checksums_rva,&server,sizeof(server)) && read_memory(base+checksums_rva+4,&client,sizeof(client));
    std::unique_lock lock(share_lock,std::try_to_lock);
    if(!lock) {log("INDEX MISMATCH server=%08x client=%08x (co-op state busy)",server,client);return;}
    const auto now=GetTickCount64();
    const bool joined=share.last_host && now-share.last_host_time<1800000;
    log("INDEX MISMATCH server=%08x client=%08x checksums=%s host=%llu published=%s last_join=%s",server,client,sums?"read":"unreadable",
        joined?static_cast<unsigned long long>(share.last_host):0ull,share.header.empty()?"none":share.header.c_str(),
        share.status.headline.empty()?"matched or none":share.status.headline.c_str());
    if(!joined)return;
    share.disconnect={"Host's content differs",
        "BO3 disconnected you with \"Client/Server Index Mismatch\": the content you loaded differs from the host's. "
        "Every player needs Workshop Stack "+std::string(stack_status::version)+" active, the host's exact mods in the same order "
        "(the same Workshop revisions) and the same game build. Joining a Steam friend's lobby applies their stack automatically; "
        "compare this list with the host's Loaded Mods, and send both players' bo3_stack.log files with a report."};
    share.disconnect_time=now;
} catch(...) {}
int ui_request(void* vm,std::string_view request) {
    std::string error;
    const auto run=[&](std::string_view source){return lua_runtime::execute(base,vm,source,"bo3_stack/ui_bridge",error);};
    // Recheck the real VM's map on every request, including read-only requests.
    const auto checked=run("rawset(_G,'BO3StackFrontendAllowed',Engine.GetCurrentMap()=='core_frontend')");
    const auto allowed=lua_runtime::global(vm,"BO3StackFrontendAllowed");
    // HKS booleans occupy the low 32 bits of the value union. Its upper
    // bytes can retain a previous pointer and must not participate in truth.
    if(!checked || !lua_bindings::boolean_true(allowed)) {
        *lua_runtime::top(vm)++=lua_runtime::Object{1,0,0};return 1;
    }
    // Turned off: a menu left from before cannot load mods or a host's stack.
    if(stack_disabled.load(std::memory_order_acquire) && (request.starts_with("apply/") || request.starts_with("join-sync/"))) {
        *lua_runtime::top(vm)++=lua_runtime::Object{1,0,0};return 1;
    }
    // The frontend requests its state whenever its lobby menu is rebuilt.
    continue_pending_apply(reinterpret_cast<const WorkshopData*>(base+game_build::addresses.active_mod)->publisher_id,run);
    bool ok=false;
    if(request=="disable") {
        ok=disable_stack(run);
        if(!ok)set_apply_error(run,"BO3 refused to unload the mods. Try again from the main menu.");
    } else if(request=="state") {
        std::vector<WorkshopData> installed;
        const auto pool=mods_pool();
        for(unsigned i=0;i<pool.count;++i)if(valid(pool.entries[i]))installed.push_back(pool.entries[i]);
        std::string groups="{";
        for(const auto& descriptor:component_ranking::descriptors)
            groups+="{key="+selection_editor::lua_string(descriptor.key)+",label="+selection_editor::lua_string(descriptor.label)+
                ",description="+selection_editor::lua_string(descriptor.description)+"},";
        groups+="}";
        ok=run("rawset(_G,'BO3StackNativeState',{active="+ui_mods(snapshot_stack())+",available="+ui_mods(installed)+
            ",settings="+selection_editor::lua_string(current_settings_context())+
            ",ranking="+selection_editor::lua_string(component_ranking::encode(*component_rules.load()))+
            ",groups="+groups+",version="+selection_editor::lua_string(stack_status::version)+"})");
    } else if(request=="menu-providers") {
        std::string list="{";
        for(const auto& provider:provider_lua_sources.catalog_providers(provider_ids(snapshot_stack())))
            list+="{id="+selection_editor::lua_string(provider.id)+",active="+(provider.active?"true":"false")+
                ",menus="+(provider.menus?"true":"false")+"},";
        ok=run("rawset(_G,'BO3StackMenuProviders',"+list+"})");
    } else if(request.starts_with("menu-displaced/") || request.starts_with("menu-source/")) {
        const bool execute=request.starts_with("menu-source/");
        const auto spec=request.substr(execute?12:15);
        const auto slash=spec.find('/');
        if(slash!=spec.npos) {
            const auto provider=std::string(spec.substr(0,slash));
            const auto path=canonical(std::string(spec.substr(slash+1)));
            const auto ids=provider_ids(snapshot_stack());
            const bool selected=std::find(ids.begin(),ids.end(),provider)!=ids.end();
            if(!execute)ok=selected && provider_lua_sources.displaced(provider,path);
            else if(selected)if(const auto source=provider_lua_sources.get(provider,path)) {
                const auto environments=lua_runtime::global(vm,"BO3StackMenuEnvironments");
                const auto environment=(environments.type&15)==5?lua_bindings::lookup(environments.value,provider.c_str()):lua_runtime::Object{};
                if((environment.type&15)==5) {
                    const bool previous=lua_menu_source_loading;
                    lua_menu_source_loading=true;
                    ok=lua_runtime::execute(base,vm,*source->bytes,("bo3_stack/menu/"+provider+"/"+path).c_str(),error,environment);
                    lua_menu_source_loading=previous;
                    log("MENU SOURCE provider=%s module=%s sha256=%s executed=%d",provider.c_str(),path.c_str(),source->digest.c_str(),ok);
                }
            }
        }
    } else if(request.starts_with("presets/")) {
        presets::Result result;
        try {
            const auto pool=mods_pool();
            result=preset_request(request.substr(8),{pool.entries,pool.count});
        } catch(const std::exception&) {
            result={false,"Could not access presets. Existing presets were preserved."};
        }
        // Transport success is separate from disk/validation status, so the
        // menu can show a specific message instead of stale results.
        ok=run("rawset(_G,'BO3StackPresetResult',"+ui_presets(result)+")");
    } else if(request.starts_with("note/")) {
        log("UI NOTE %.*s",static_cast<int>(std::min<size_t>(request.size()-5,2048)),request.data()+5);
        ok=true;
    } else if(request.starts_with("diagnostic/")) {
        log("UI CALLBACK ERROR %.*s",static_cast<int>(std::min<size_t>(request.size()-11,2048)),request.data()+11);
        ok=true;
    } else if(request.starts_with("apply/")) {
        const auto pool=mods_pool();
        const auto selection=parse_selection(request.substr(6));
        const auto resolved=selection.ranking?selection_editor::resolve<WorkshopData>(selection.ids,
            {pool.entries,pool.count},[](const auto& m){return std::string_view(m.publisher_id);},valid):std::nullopt;
        if(!selection.ranking)set_apply_error(run,"The component order could not be read. Reopen the editor and try again.");
        else if(!resolved)set_apply_error(run,"A selected mod is missing or no longer installed. Reopen the editor and try again.");
        if(resolved) {
            ok=apply_stack(run,*resolved,*selection.ranking,std::string(selection.settings),"UI APPLY")!=ApplyResult::refused;
            if(!ok)set_apply_error(run,"BO3 refused to switch the active mod. Try again from the main menu.");
        }
    } else if(request.starts_with("join-sync/")) {
        // "<host XUID>" while another player hosts this player's lobby;
        // "self:<own XUID>|<player XUID>,..." while this player hosts; empty
        // when not joined, "?" when this VM cannot read the lobby host.
        const auto text=std::string(request.substr(10));
        auto host=stack_share::parse_xuid(text);
        JoinStatus status;
        if(text.starts_with("self:") && !override_active()) {
            const auto bar=text.find('|');
            check_own_xuid("frontend",std::string_view(text).substr(5,bar==text.npos?text.npos:bar-5));
            status=member_sync(bar==text.npos?std::string_view():std::string_view(text).substr(bar+1));
        } else {
            if(!host && !text.empty() && !text.starts_with("self:"))
                log_share_once(text=="?"?"the frontend cannot read the lobby host; syncing only when the lobby loads a mod":
                    "frontend lobby host is not a Steam account XUID: '"+text.substr(0,64)+"'");
            if(override_active())host=override_host;
            if(host)note_remote_host(*host);
            status=host?join_sync(run,*host):JoinStatus{};
        }
        if(status.headline.empty())status=recent_disconnect();
        ok=run("rawset(_G,'BO3StackJoinStatus',{headline="+selection_editor::lua_string(status.headline)+
            ",text="+selection_editor::lua_string(status.text)+"})");
    }
    if(!error.empty())log("UI ERROR %s",error.c_str());
    *lua_runtime::top(vm)++=lua_runtime::Object{1,0,ok?1u:0u};return 1;
}
std::vector<std::string> provider_ids(const std::vector<WorkshopData>& selected) {
    std::vector<std::string> ids;for(const auto& m:selected)ids.emplace_back(m.publisher_id);return ids;
}
std::string cached_runtime_payload_hash(const std::string& zone_directory) {
    static std::mutex lock;
    static std::map<std::string,std::string> cache;
    {
        std::lock_guard guard(lock);
        if(const auto found=cache.find(zone_directory);found!=cache.end())return found->second;
    }
    const auto payload=win_paths::extended(std::filesystem::path(zone_directory)/"T7Overcharged.ff");
    std::error_code missing;
    const std::string digest=std::filesystem::is_regular_file(payload,missing)?build_identity::sha256(payload):std::string();
    std::lock_guard guard(lock);
    if(cache.size()>=256)cache.clear();
    cache[zone_directory]=digest;
    return digest;
}
bool selected_compatibility_owner(std::string_view path) {
    if(!compatibility_profile || compatibility_profile->pre2023_arxan ||
       compatibility_profile->sites.size()!=std::size(compat_sites) || !provider_lua::ui(path))return false;
    const auto selected=snapshot_stack();
    for(const auto& mod:selected) {
        const std::string directory(mod.zone_directory,strnlen_s(mod.zone_directory,sizeof(mod.zone_directory)));
        if(directory.empty())continue;
        const auto digest=cached_runtime_payload_hash(directory);
        if(!digest.empty() && native_compat_handoff::takes_runtime_ownership(compatibility_profile->sha256,digest))return true;
    }
    return false;
}
void release_lua_chunk_hook();
bool handoff_compatibility_ownership(std::string_view path) {
    static std::atomic<bool> shared_retained{false};
    if(!native_compat::transaction.owns_any() || shared_retained.load(std::memory_order_acquire) || !selected_compatibility_owner(path))return true;
    // A partially shared transaction can belong to T7, CleanOps, or another
    // compatible patcher. Retain it: Stack must never restore another owner's
    // bytes on behalf of this runtime.
    if(!native_compat::transaction.owns_all()) {
        if(!shared_retained.exchange(true))
            log("COMPAT HANDOFF retained shared native ownership; selected runtime sees the existing compatible state");
        return true;
    }
    const std::span<const CompatSite,std::size(compat_sites)> sites(compatibility_profile->sites);
    const bool released=native_compat::restore(base,sites);
    log("COMPAT HANDOFF selected native owner released=%d sites=%zu",released,sites.size());
    return released;
}
// A T7Overcharged runtime (AAE, UEM) finds engine functions by their first
// bytes: AAE resolves hksi_hksL_loadbuffer this way and aborts ("offset is
// 0x0") when that entry is hooked. The chunk loader's hook only names Lua
// chunks in error reports, so remove it as soon as BO3 resolves a file from
// a mod folder that ships such a runtime. This runs for every runtime
// version, with or without T7Patch, and before any of the mod's Lua runs.
void release_chunk_hook_for_runtime(const char* resolved) {
    static std::atomic<bool> released{false};
    if(released.load(std::memory_order_acquire) || !resolved || !*resolved)return;
    std::string_view path(resolved);
    const auto slash=path.find_last_of("/\\");
    if(slash==std::string_view::npos)return;
    const std::string folder(path.substr(0,slash));
    static std::mutex lock;
    static std::set<std::string> checked;
    {
        std::lock_guard guard(lock);
        if(!checked.insert(folder).second)return;
    }
    std::error_code missing;
    if(!std::filesystem::is_regular_file(win_paths::extended(std::filesystem::path(folder)/"T7Overcharged.ff"),missing))return;
    if(released.exchange(true))return;
    log("LUA DIAGNOSTIC %s ships a T7Overcharged runtime",folder.c_str());
    release_lua_chunk_hook();
}
std::string provider_for(const std::string& resource,const std::vector<WorkshopData>& selected) {
    if(!stack_logic::safe_resource(resource))return {};
    for(const auto& m:selected) {
        std::error_code ec;
        if(std::filesystem::is_regular_file(win_paths::extended(std::filesystem::path(m.zone_directory)/resource),ec))return m.publisher_id;
    }
    return {};
}
int info_hook(void* vm) {
    report_t7();
    const auto selected=snapshot_stack();
    auto pool=mods_pool();
    const auto n=pool.count;
    std::vector<WorkshopData> backup(pool.entries,pool.entries+n);
    for(unsigned i=0;i<n;i++) {
        if(is_loader(pool.entries[i])) {
            snprintf(pool.entries[i].title,100,stack_disabled.load()?"[OFF] BO3 Workshop Stack":"[READY] BO3 Workshop Stack");
            continue;
        }
        const auto it=std::find_if(selected.begin(),selected.end(),[&](const auto& m){return strcmp(m.publisher_id,pool.entries[i].publisher_id)==0;});
        if(it!=selected.end()) snprintf(pool.entries[i].title,100,"[ON %zu] %.86s",size_t(it-selected.begin()+1),backup[i].title);
    }
    const auto result=menu_info(vm);
    for(unsigned i=0;i<n;i++) memcpy(pool.entries[i].title,backup[i].title,100);
    return result;
}

int menu_mod_hook(void* vm) {
    // The menu's first argument is a HavokScript string object. Use its native
    // conversion routine on the calling UI thread; retain BO3's normal transition.
    const auto lua_base=*reinterpret_cast<void**>(static_cast<char*>(vm)+0x50);
    using ToString=const char*(*)(void*,void*,size_t*);
    const auto id=reinterpret_cast<ToString>(base+game_build::addresses.lua_to_string)(vm,lua_base,nullptr);
    log("MENU select=%.31s",id?id:"");
    WorkshopData selected{};
    const auto pool=mods_pool();
    for(unsigned i=0;i<pool.count;i++)
        if(id && strcmp(id,pool.entries[i].publisher_id)==0) selected=pool.entries[i];
    // Turned off: BO3 loads only the selected mod, as without Workshop Stack,
    // until Workshop Stack itself is selected again.
    if(stack_disabled.load(std::memory_order_acquire)) {
        if(!is_loader(selected)) {
            {std::lock_guard lock(stack_lock);if(!stack.empty())++hud_generation;stack.clear();stack_initialized=true;}
            return menu_set_mod(vm);
        }
        stack_disabled.store(false,std::memory_order_release);
        log("STACK TURNED ON: Workshop Stack was selected in BO3's MODS menu");
    }
    // A joining player: the lobby is loading its host's mod.
    if(join_load(vm,id?std::string(id,strnlen_s(id,32)):std::string())==JoinLoad::adopted)return menu_set_mod(vm);
    {
        std::lock_guard lock(stack_lock);
        seed_locked();stack_initialized=true;
        if(is_loader(selected)) { /* The bootstrap is a control, not a gameplay slot. */ }
        else if(!valid(selected)) {if(!stack.empty())++hud_generation;stack.clear();}
        else {
            if(stack_logic::select(stack,selected,[](const auto& m){return std::string_view(m.publisher_id);}))++hud_generation;
        }
        log("STACK count=%zu",stack.size());
        for(const auto& m:stack) log("ENABLED %.31s %.99s",m.publisher_id,m.title);
    }
    return menu_set_mod(vm);
}
void assets_hook(ZoneInfo* zones,unsigned count,int sync,int suppress) {
    log("LOAD count=%u sync=%d suppress=%d",count,sync,suppress);
    top_up_page_budget();
    if(!level_zone_loaded.load())sync_wire_protocol();
    // A map started right after a composition can unload the frontend before
    // the 500 ms frontend check sees a script BO3 promoted meanwhile (L3: BO1's
    // _zm_magicbox over Reaper's, whose missing functions Reaper's
    // _zm_reap_common then calls). Check once more before the transition.
    if(!level_zone_loaded.load() && mod_load_state && mod_assets_busy && *mod_load_state==0 && !mod_assets_busy() &&
       composition_refreshes.load()<8 && composition_view_stale()) {
        const auto attempt=++composition_refreshes;
        log("SCRIPT COMPOSITION active scripts changed before a zone load; recomposing (%u)",attempt);
        compose_scripts();
    }
    for(unsigned i=0;i<count && i<128;i++) {
        const auto& z=zones[i];
        log("ZONE %.63s alloc=%x free=%x slot=%d free_slot=%d buffer=%p size=%zu",z.name?z.name:"<null>",z.alloc_flags,z.free_flags,z.alloc_slot,z.free_slot,z.buffer,z.buffer_size);
        if(z.free_flags&0x800){level_zone_loaded.store(false);composition_refreshes=0;selected_map_entry.store(std::make_shared<const std::string>());}
        if(z.name && (z.alloc_flags&0x800)) {
            level_zone_loaded.store(true);
            if(std::string_view(z.name).starts_with("zm_"))
                selected_map_entry.store(std::make_shared<const std::string>(asset_priority::base_zone(z.name)));
        }
    }
    const auto active=reinterpret_cast<const WorkshopData*>(base+game_build::addresses.active_mod);
    const auto applied=snapshot_stack();
    const auto selected=stack_logic::loadable_selection(applied,
        std::string_view(active->publisher_id,strnlen_s(active->publisher_id,sizeof(active->publisher_id))));
    if(selected.size()!=applied.size())
        log("PLAN no mod is active; the applied stack (%zu mods) loads once BO3 loads its settings mod",applied.size());
    const auto has_zone=[](const auto& mod,const char* name) {
        std::error_code ec;
        return std::filesystem::is_regular_file(win_paths::extended(std::filesystem::path(mod.zone_directory)/(std::string(name)+".ff")),ec);
    };
    const auto game_root=base?engine_image::path(base).parent_path():std::filesystem::path{};
    const auto has_stock_zone=[&](const char* name) {
        if(!name || !*name || game_root.empty())return false;
        std::error_code ec;
        return std::filesystem::is_regular_file(win_paths::extended(game_root/"zone"/(std::string(name)+".ff")),ec);
    };
    const auto extra_companions=[](const auto& mod) {
        std::vector<std::string> extra;
        for(const char* base_z:{"core_mod","zm_mod"}) {
            if(auto paks=xpak_dependency_registry.captured_paks(mod.publisher_id,base_z)) {
                for(auto& pak:*paks)if(stack_logic::companion_zone(pak))extra.push_back(std::move(pak));
            }
        }
        return extra;
    };
    // Publish an immutable per-selection table before the engine loads or
    // unloads zones. Duplicate definitions obey ON 1, ON 2, ... across phases.
    {
        auto table=std::make_shared<const asset_priority::Table>(asset_priority::make_table(selected,has_zone,[](const auto& m){return m.publisher_id;}));
        if(*table!=*priority_table.load()) {
            std::string keys;
            for(const auto& [zone,rank]:*table)keys+=zone+"="+rank.provider+" ";
            log("PRIORITY TABLE stack=%zu %s",selected.size(),keys.c_str());
        }
        priority_table.store(std::move(table));
    }
    priority_reports.store(0);
    stack_logic::ZonePlan plan({zones,count},selected,has_zone,[](const auto& m){return m.publisher_id;},has_stock_zone,extra_companions);
    // Each load batch supplies fresh source lists. Old unions stay alive only
    // for the engine's existing asset stashes, never as input to a new stack.
    {
        std::lock_guard lock(precache_lock);
        for(const auto& zone:plan.zones)if(zone.name && stack_logic::mod_zone(zone.name))
            std::erase_if(precache_sources,[&](const auto& item){return item.first.second==zone.name;});
    }
    // A fresh core batch or an empty stack starts a new source inventory. Old
    // outputs stay retained (and recognized) for the engine's existing stashes;
    // engine scripts still holding one are recomposed or restored afterwards.
    if(selected.empty() || std::any_of(plan.zones.begin(),plan.zones.end(),[](const auto& zone){
        return zone.name && asset_priority::base_zone(zone.name)=="core_mod";
    })) {
        std::lock_guard lock(composition_lock);
        composition_sources.clear();script_buffer_owners.clear();composition_source_bytes=0;
        script_transforms_pending.store(!engine_originals.empty());
        composition_view.clear();composition_refreshes=0;
        clear_lua_sources();
    }
    for(const auto& mod:selected)remember_stream_provider(mod);
    log("PLAN requested=%u packages=%zu providers=%zu",count,plan.zones.size(),selected.size());
    load_assets(plan.zones.data(),static_cast<unsigned>(plan.zones.size()),sync,suppress);
    if(mod_load_state && *mod_load_state==0 && mod_assets_busy && !mod_assets_busy())
        run_stream_reindex();
}
int try_hook(const char* name,int flags,const void* buffer) {
    log("TRY %.63s flags=%x buffer=%p",name,flags,buffer);
    auto previous=current_extra;
    auto previous_zone=current_zone;
    current_zone=name;
    const auto selected=snapshot_stack();
    const auto alias=stack_logic::parse_alias(name,provider_ids(selected));
    current_extra=alias?alias->provider:"";
    std::string logical=name;
    if(!stack_logic::mod_zone(logical) && logical.size()>3 && logical[2]=='_')logical.erase(0,3);
    if(current_extra.empty() && stack_logic::mod_zone(logical))current_extra=provider_for(std::string(name)+".ff",selected);
    const auto result=try_load(name,flags,buffer);
    current_extra=previous;
    current_zone=previous_zone;
    log("RESULT %.63s result=%d",name,result);
    return result;
}

AssetEntry* asset_hook(AssetEntry* entry,int allow) {
    // Return to the game's load-error flow only after releasing our mutexes.
    try {combine_precache(entry);}
    catch(const std::exception& error){load_error(error.what());return nullptr;}
    capture_composition_source(entry);
    if(entry->type==xpak_dependencies::zone_info_asset_type && entry->header)
        xpak_dependency_registry.capture_zone_info(current_extra,current_zone,entry->header);
    // Boot-time stock UI zones load before Stack runs, so their Lua is never
    // seen as a stock zone load. The entry a provider's module is about to
    // displace is that stock copy while it still belongs to a stock zone.
    if(entry->type==47 && entry->header && !current_extra.empty()) {
        struct Raw {const char* name;uint64_t length;const char* buffer;};
        const auto raw=static_cast<const Raw*>(entry->header);
        if(raw->name && strnlen_s(raw->name,240)<240) {
            const auto read=[](uintptr_t address,void* target,size_t size) {
                SIZE_T copied{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),target,size,&copied) && copied==size;
            };
            const auto active=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(raw->name,
                base+game_build::addresses.asset_hash_buckets,read,asset_entry_address,47));
            if(active && active!=entry && stock_zone_entry(active)) {
                capture_lua_sources(active,{});
                capture_gametype_settings(active,{});
            }
        }
    }
    capture_lua_sources(entry,current_extra);
    capture_objective_table(entry,current_extra);
    if(!current_extra.empty())capture_gametype_settings(entry,current_extra);
    if(!current_extra.empty() && entry->header &&
       ((entry->type>=23 && entry->type<=26) || entry->type==34 || entry->type==43 || entry->type==45 || entry->type==48)) {
        const auto name=*static_cast<const char**>(entry->header);
        if(name) {
            std::lock_guard lock(collision_lock);
            const auto key=std::make_pair(entry->type,std::string(name));
            if(const auto old=named_asset_providers.find(key);old!=named_asset_providers.end() && old->second!=current_extra)
                log("ASSET OVERLAP type=%d name=%s earlier=%s later=%s",entry->type,name,old->second.c_str(),current_extra.c_str());
            named_asset_providers[key]=current_extra;
            log("NAMED ASSET type=%d zone=%s name=%s",entry->type,current_zone.c_str(),name);
        }
    }
    if(!current_extra.empty() && entry->header && (entry->type==0x2f || entry->type==0x36)) {
        struct Bytes {const char* name;uint64_t length;const unsigned char* buffer;};
        const auto bytes=static_cast<const Bytes*>(entry->header);
        const size_t length=entry->type==0x36?static_cast<uint32_t>(bytes->length):bytes->length;
        if(bytes->name && bytes->buffer && length<16*1024*1024) {
            const auto hash=fingerprint(bytes->buffer,length);
            const auto key=std::make_pair(entry->type,std::string(bytes->name));
            std::lock_guard lock(collision_lock);
            if(const auto found=asset_versions.find(key);found!=asset_versions.end() && found->second.provider!=current_extra && found->second.hash!=hash) {
                const bool adapted=entry->type==0x2f && canonical(bytes->name)=="ui/hudinject/hudinject";
                log("%s type=%x name=%s earlier=%s later=%s",adapted?"HUD_SHARED":"CONFLICT",entry->type,bytes->name,found->second.provider.c_str(),current_extra.c_str());
            }
            asset_versions[key]={current_extra,hash};
        }
    }
    if(current_zone.find("_mod")!=std::string::npos && entry->type==0x2f && entry->header) {
        struct RawFile {const char* name; uint64_t length; const char* buffer;};
        auto raw=static_cast<RawFile*>(entry->header);
        log("RAW zone=%s name=%.240s length=%llu",current_zone.c_str(),raw->name?raw->name:"",raw->length);
        if(raw->name && canonical(raw->name)=="ui/hudinject/hudinject" && raw->buffer && raw->length>0 && raw->length<4*1024*1024) {
            std::string provider=current_extra;
            if(provider.empty())for(const auto& m:snapshot_stack()) {
                std::error_code ec;
                if(std::filesystem::is_regular_file(win_paths::extended(std::filesystem::path(m.zone_directory)/(current_zone+".ff")),ec)){provider=m.publisher_id;break;}
            }
            if(!provider.empty()) {
                auto copy=std::make_shared<HudModule>(HudModule{provider,std::string(raw->buffer,raw->length)});
                std::lock_guard lock(hud_lock);
                const auto old=hud_modules.find(provider);
                if(old==hud_modules.end() || old->second->bytes!=copy->bytes) {
                    hud_modules[provider]=copy;retained_hud_modules.push_back(copy);++hud_generation;
                    log("HUD captured provider=%s bytes=%zu",provider.c_str(),copy->bytes.size());
                }
            }
        }
    }
    if(current_zone.find("_mod")!=std::string::npos && entry->type==0x36 && entry->header) {
        const auto name=*static_cast<const char**>(entry->header);
        log("SCRIPT zone=%s name=%.240s",current_zone.c_str(),name?name:"");
    }
    // Asset headers can be swapped/stashed during linking. Track both pointers;
    // asynchronous sound opens receive the final bank object, not loader TLS.
    const auto sound=entry->type==10;
    if(sound)distinguish_sound_bank(entry);
    const auto result=link_asset(entry,allow);
    if(result && result->type==47 && result->header)capture_lua_sources(result,{},true);
    // DB may swap a new header with an active one. Track both after that swap;
    // the diagnostic table is bounded by allocated script headers across reloads.
    remember_script(entry);
    if(result!=entry)remember_script(result);
    if(sound){remember_sound_owner(entry);if(result!=entry)remember_sound_owner(result);}
    return result;
}
void restore_lua_exports(void* vm,const std::string& path) {
    const auto selected=snapshot_stack();if(selected.empty())return;
    for(const auto& item:retained_lua_exports.plan(path,provider_ids(selected))) {
        bool missing=false;
        for(const auto& [root,key]:item.missing) {
            if(root=="_G") {
                if((lua_runtime::global(vm,key.c_str()).type&15)==0)missing=true;
                continue;
            }
            const auto table=lua_runtime::global(vm,root.c_str());
            if((table.type&15)==5 && (lua_bindings::lookup(table.value,key.c_str()).type&15)==0)missing=true;
        }
        if(!missing)continue;
        const auto marker=lua_module_exports::marker(item.source.digest,path);
        if((lua_runtime::global(vm,marker.c_str()).type&15)!=0)continue;
        const auto digest=build_identity::sha256(std::span<const unsigned char>(
            reinterpret_cast<const unsigned char*>(item.source.bytes->data()),item.source.bytes->size()));
        if(digest!=item.source.digest || !lua_module_exports::inspect(*item.source.bytes))continue;
        std::string keys="{";
        for(const auto& [root,key]:item.missing)keys+="{"+selection_editor::lua_string(root)+","+selection_editor::lua_string(key)+"},";
        keys+="}";
        std::string error;
        const auto begin="local previous=rawget(_G,'BO3StackModuleExportRequest')\nrawset(_G,'BO3StackModuleExportRequest',{previous=previous,keys="+keys+"})\nrawset(_G,"+selection_editor::lua_string(marker)+",false)";
        const bool opened=lua_runtime::execute(base,vm,begin,"bo3_stack/ui_exports_begin",error);
        bool ok=opened && lua_runtime::execute(base,vm,lua_module_exports::environment_source,"bo3_stack/ui_exports_environment",error);
        lua_runtime::Object environment{};
        if(ok) {
            const auto request=lua_runtime::global(vm,"BO3StackModuleExportRequest");
            if((request.type&15)==5)environment=lua_bindings::lookup(request.value,"environment");
            ok=(environment.type&15)==5;
        }
        if(ok)ok=lua_runtime::execute(base,vm,*item.source.bytes,("bo3_stack/ui_exports/"+item.source.provider+"/"+path).c_str(),error,environment);
        if(ok)ok=lua_runtime::execute(base,vm,lua_module_exports::publish_source,"bo3_stack/ui_exports_publish",error);
        const auto failure=error;
        if(opened) {
            const auto finish="local s=rawget(_G,'BO3StackModuleExportRequest')\nrawset(_G,'BO3StackModuleExportRequest',s.previous)\ns.previous=nil\n"+
                (ok?"rawset(_G,"+selection_editor::lua_string(marker)+",true)":std::string());
            if(!lua_runtime::execute(base,vm,finish,"bo3_stack/ui_exports_finish",error))ok=false;
        }
        log("LUA EXPORTS module=%s provider=%s definitions=%zu restored=%d sha256=%s error=%s",path.c_str(),item.source.provider.c_str(),item.missing.size(),ok,digest.c_str(),failure.c_str());
    }
}
// See lua_stock_tables.hpp: CoD tables a consumer was built against, from the
// version of the module it was built against (its provider's own, else stock)
// that another provider's replacement displaced.
// Bytecode scans by digest (definitions or reads), bounded.
std::mutex lua_scan_lock;
std::map<std::pair<std::string,bool>,std::shared_ptr<const std::optional<std::set<std::string>>>> lua_scans;
std::shared_ptr<const std::optional<std::set<std::string>>> lua_scan(const provider_lua::Source& source,bool definitions) {
    const auto key=std::pair(source.digest,definitions);
    {
        std::lock_guard lock(lua_scan_lock);
        if(const auto found=lua_scans.find(key);found!=lua_scans.end())return found->second;
    }
    auto result=std::make_shared<const std::optional<std::set<std::string>>>(definitions?
        hud_widget_bindings::class_definitions(*source.bytes):hud_widget_bindings::class_references(*source.bytes));
    std::lock_guard lock(lua_scan_lock);
    if(lua_scans.size()>=1024)lua_scans.clear();
    lua_scans[key]=result;
    return result;
}
void fill_stock_tables(void* vm,const std::string& path,const std::string& consumer,const std::vector<std::string>& ids) {
    if(consumer.empty() || consumer==path)return;
    const auto consumer_provider=provider_lua_sources.active_provider(consumer,ids);
    const auto linked=provider_lua_sources.active_provider(path,ids);
    if(!consumer_provider || !linked)return;
    const auto consumer_source=provider_lua_sources.get(*consumer_provider,consumer);
    if(!consumer_source || *linked==*consumer_provider)return;
    const auto own=provider_lua_sources.get(*consumer_provider,path);
    const auto stock=own?own:provider_lua_sources.stock(path);
    if(!stock) {
        static std::atomic<unsigned> reported{0};
        if(reported.fetch_add(1)<16)log("LUA STOCK TABLES module=%s consumer=%s: no stock copy",path.c_str(),consumer.c_str());
        return;
    }
    const auto defines_scan=lua_scan(*stock,true);
    const auto& defines=*defines_scan;
    if(!defines || defines->empty())return;
    const auto reads_scan=lua_scan(*consumer_source,false);
    const auto& reads=*reads_scan;
    if(!reads)return;
    const auto cod=lua_runtime::global(vm,"CoD");
    if((cod.type&15)!=5)return;
    std::set<std::string> missing;
    for(const auto& key:*reads)if(defines->contains(key) && (lua_bindings::lookup(cod.value,key.c_str()).type&15)==0)missing.insert(key);
    const auto keys=lua_stock_tables::wanted(*consumer_provider,*linked,*defines,*reads,missing);
    if(!keys)return;
    const auto identity=path+"|"+consumer+"|"+stock->digest;
    const auto marker="BO3StackStockTables_"+build_identity::sha256(std::span<const unsigned char>(
        reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
    if((lua_runtime::global(vm,marker.c_str()).type&15)!=0)return;
    std::string list="{",names;
    for(const auto& key:*keys){list+=selection_editor::lua_string(key)+",";names+=" "+key;}
    list+="}";
    std::string error;
    const auto begin="local previous=rawget(_G,'BO3StackStockTablesRequest')\nrawset(_G,'BO3StackStockTablesRequest',{previous=previous,keys="+list+"})\nrawset(_G,"+
        selection_editor::lua_string(marker)+",false)";
    const bool opened=lua_runtime::execute(base,vm,begin,"bo3_stack/stock_tables_begin",error);
    bool ok=opened && lua_runtime::execute(base,vm,lua_stock_tables::environment_source,"bo3_stack/stock_tables_environment",error);
    lua_runtime::Object environment{};
    float published=0;
    if(ok) {
        const auto request=lua_runtime::global(vm,"BO3StackStockTablesRequest");
        if((request.type&15)==5)environment=lua_bindings::lookup(request.value,"environment");
        ok=(environment.type&15)==5;
    }
    if(ok)ok=lua_runtime::execute(base,vm,*stock->bytes,("bo3_stack/stock_tables/"+path).c_str(),error,environment);
    if(ok)ok=lua_runtime::execute(base,vm,lua_stock_tables::publish_source,"bo3_stack/stock_tables_publish",error);
    if(ok) {
        const auto request=lua_runtime::global(vm,"BO3StackStockTablesRequest");
        if((request.type&15)==5) {
            const auto value=lua_bindings::lookup(request.value,"published");
            if((value.type&15)==3)memcpy(&published,&value.value,4);
        }
    }
    const auto failure=error;
    if(opened) {
        const auto finish="local s=rawget(_G,'BO3StackStockTablesRequest')\nrawset(_G,'BO3StackStockTablesRequest',s.previous)\ns.previous=nil\nrawset(_G,"+
            selection_editor::lua_string(marker)+",true)";
        lua_runtime::execute(base,vm,finish,"bo3_stack/stock_tables_finish",error);
    }
    log("LUA STOCK TABLES module=%s linked=%s consumer=%s provider=%s source=%s keys=%s published=%.0f ok=%d %s",path.c_str(),linked->c_str(),
        consumer.c_str(),consumer_provider->c_str(),own?"provider":"stock",names.c_str(),published,ok,ok?"":failure.c_str());
}
// Every module still loading may be the consumer: AAE's hud.lua reads
// CoD.AAEPowerUps, which a module required through its hudog defines.
void fill_stock_tables(void* vm,const std::string& path,const std::vector<std::string>& consumers) {
    if(consumers.empty())return;
    const auto ids=provider_ids(snapshot_stack());
    if(ids.size()<2)return;
    for(size_t i=consumers.size();i-->0;)fill_stock_tables(vm,path,consumers[i],ids);
}
// See lua_datasource_aliases.hpp. Pairs come from the modules the engine
// linked from a selected provider over a stock module, recomputed when the
// stored Lua copies or the stack change. Checked after each require: the
// stock source's base goes in right after the module defining it returns,
// before another module can extend it.
std::mutex datasource_alias_lock;
uint64_t datasource_alias_generation{};
std::string datasource_alias_stack;
std::shared_ptr<const std::vector<lua_datasource_aliases::Alias>> datasource_alias_plan;
std::map<std::pair<std::string,std::string>,std::optional<lua_datasource_aliases::Alias>> datasource_alias_scans;
std::shared_ptr<const std::vector<lua_datasource_aliases::Alias>> datasource_aliases(const std::vector<std::string>& ids) {
    const auto generation=provider_lua_sources.generation();
    std::string order;for(const auto& id:ids)order+=id+",";
    {
        std::lock_guard lock(datasource_alias_lock);
        if(datasource_alias_plan && generation==datasource_alias_generation && order==datasource_alias_stack)return datasource_alias_plan;
    }
    auto plan=std::make_shared<std::vector<lua_datasource_aliases::Alias>>();
    for(const auto& path:provider_lua_sources.modules()) {
        if(!provider_lua::ui(path))continue;
        const auto provider=provider_lua_sources.active_provider(path,ids);
        if(!provider)continue;
        const auto stock=provider_lua_sources.stock(path),own=provider_lua_sources.get(*provider,path);
        if(!stock || !own || stock->digest==own->digest)continue;
        const auto key=std::pair(stock->digest,own->digest);
        std::optional<lua_datasource_aliases::Alias> found;
        bool cached=false;
        {
            std::lock_guard lock(datasource_alias_lock);
            if(const auto scan=datasource_alias_scans.find(key);scan!=datasource_alias_scans.end()){found=scan->second;cached=true;}
        }
        if(!cached) {
            found=lua_datasource_aliases::alias(*stock->bytes,*own->bytes);
            std::lock_guard lock(datasource_alias_lock);
            if(datasource_alias_scans.size()>=4096)datasource_alias_scans.clear();
            datasource_alias_scans[key]=found;
        }
        if(found && std::find(plan->begin(),plan->end(),*found)==plan->end()) {
            plan->push_back(*found);
            const auto old=datasource_alias_plan;
            if(!old || std::find(old->begin(),old->end(),*found)==old->end())
                log("LUA DATASOURCE ALIAS planned module=%s provider=%s %s -> %s",path.c_str(),provider->c_str(),found->stock.c_str(),found->replacement.c_str());
        }
    }
    std::lock_guard lock(datasource_alias_lock);
    datasource_alias_generation=generation;datasource_alias_stack=std::move(order);datasource_alias_plan=plan;
    return plan;
}
void link_datasource_aliases(void* vm) {
    const auto selected=snapshot_stack();
    if(selected.size()<2)return;
    const auto plan=datasource_aliases(provider_ids(selected));
    if(plan->empty())return;
    const auto sources=lua_runtime::global(vm,"DataSources");
    if((sources.type&15)!=5)return;
    std::string calls;
    std::vector<const lua_datasource_aliases::Alias*> linking;
    for(const auto& alias:*plan) {
        const auto stock=lua_bindings::lookup(sources.value,alias.stock.c_str());
        if((stock.type&15)!=5)continue;
        if((lua_bindings::lookup(stock.value,"bo3stackBase").type&15)==0)calls+="A.base("+selection_editor::lua_string(alias.stock)+")\n";
        const auto target=lua_bindings::lookup(sources.value,alias.replacement.c_str());
        if((target.type&15)!=5 || (lua_bindings::lookup(target.value,"bo3stackAlias").type&15)!=0)continue;
        calls+="A.link("+selection_editor::lua_string(alias.stock)+","+selection_editor::lua_string(alias.replacement)+")\n";
        linking.push_back(&alias);
    }
    if(calls.empty())return;
    std::string error;
    if(!lua_runtime::execute(base,vm,lua_datasource_aliases::runtime_source,"bo3_stack/datasource_aliases",error) ||
       !lua_runtime::execute(base,vm,"local A=rawget(_G,'BO3StackDataSourceAlias')\n"+calls,"bo3_stack/datasource_alias",error)) {
        log("LUA DATASOURCE ALIAS error=%s",error.c_str());
        return;
    }
    for(const auto* alias:linking) {
        const auto target=lua_bindings::lookup(sources.value,alias->replacement.c_str());
        const auto state=(target.type&15)==5?lua_bindings::lookup(target.value,"bo3stackAlias"):lua_bindings::Object{};
        log("LUA DATASOURCE ALIAS %s runs extensions of %s: %s",alias->replacement.c_str(),alias->stock.c_str(),(state.type&15)==4?"linked":"declined");
    }
}
// See lua_datasource_aliases.hpp (Merge): widget modules several selected
// providers replace, each binding a list source of its own. Recomputed when
// the stored Lua copies or the stack change.
std::mutex list_merge_lock;
uint64_t list_merge_generation{};
std::string list_merge_stack;
std::shared_ptr<const std::vector<lua_datasource_aliases::Merge>> list_merge_plan;
std::shared_ptr<const std::vector<lua_datasource_aliases::Merge>> list_merges(const std::vector<std::string>& ids) {
    const auto generation=provider_lua_sources.generation();
    std::string order;for(const auto& id:ids)order+=id+",";
    {
        std::lock_guard lock(list_merge_lock);
        if(list_merge_plan && generation==list_merge_generation && order==list_merge_stack)return list_merge_plan;
    }
    auto plan=std::make_shared<std::vector<lua_datasource_aliases::Merge>>();
    for(const auto& path:provider_lua_sources.modules()) {
        if(!path.starts_with("ui/uieditor/widgets/"))continue;
        const auto provider=provider_lua_sources.active_provider(path,ids);
        if(!provider)continue;
        const auto stock=provider_lua_sources.stock(path),own=provider_lua_sources.get(*provider,path);
        if(!stock || !own || stock->digest==own->digest)continue;
        std::vector<std::pair<std::string,std::shared_ptr<const std::string>>> others;
        for(const auto& id:ids)if(id!=*provider)
            if(const auto other=provider_lua_sources.get(id,path);other && other->digest!=own->digest && other->digest!=stock->digest)
                others.emplace_back(id,other->bytes);
        if(others.empty())continue;
        const auto source=lua_datasource_aliases::winning_source(*stock->bytes,*own->bytes);
        if(!source)continue;
        lua_datasource_aliases::Merge merge{path,*source,{}};
        for(const auto& [id,bytes]:others)
            if(const auto donor=lua_datasource_aliases::donor_source(*stock->bytes,*bytes,*source))
                merge.donors.push_back({id,*donor});
        if(merge.donors.empty())continue;
        const auto old=list_merge_plan;
        if(!old || std::find(old->begin(),old->end(),merge)==old->end()) {
            std::string donors;
            for(const auto& donor:merge.donors)donors+=" "+donor.provider+":"+donor.source;
            log("LUA LIST MERGE planned module=%s winner=%s:%s donors=%s",path.c_str(),provider->c_str(),source->c_str(),donors.c_str());
        }
        plan->push_back(std::move(merge));
    }
    std::lock_guard lock(list_merge_lock);
    list_merge_generation=generation;list_merge_stack=std::move(order);list_merge_plan=plan;
    return plan;
}
std::optional<lua_datasource_aliases::Merge> list_merge_for(const std::string& path) {
    const auto selected=snapshot_stack();
    if(selected.size()<2)return {};
    const auto plan=list_merges(provider_ids(selected));
    for(const auto& merge:*plan)if(merge.module==path)return merge;
    return {};
}
// Before the winning module runs: its list source must keep its item function.
void track_list_sources(void* vm,const lua_datasource_aliases::Merge& merge) {
    std::string error;
    if(!lua_runtime::execute(base,vm,lua_datasource_aliases::merge_source,"bo3_stack/list_merge",error) ||
       !lua_runtime::execute(base,vm,"BO3StackListMerge.track()","bo3_stack/list_merge_track",error))
        log("LUA LIST MERGE module=%s track error=%s",merge.module.c_str(),error.c_str());
}
// After it ran: each donor version runs privately and its new rows join the list.
void merge_list_sources(void* vm,const lua_datasource_aliases::Merge& merge) {
    std::string error;
    if((lua_runtime::global(vm,"BO3StackListTracked").type&15)==0) {
        log("LUA LIST MERGE module=%s declined: list sources are not tracked",merge.module.c_str());
        return;
    }
    size_t adopted=0;
    for(const auto& donor:merge.donors) {
        const auto source=provider_lua_sources.get(donor.provider,merge.module);
        if(!source)continue;
        bool ok=lua_runtime::execute(base,vm,lua_datasource_aliases::donor_environment_source,"bo3_stack/list_donor_environment",error);
        const auto environment=ok?lua_runtime::global(vm,"BO3StackListDonorEnvironment"):lua_runtime::Object{};
        ok=ok && (environment.type&15)==5 &&
            lua_runtime::execute(base,vm,*source->bytes,("bo3_stack/list_donor/"+donor.provider+"/"+merge.module).c_str(),error,environment);
        if(ok)ok=lua_runtime::execute(base,vm,"assert(BO3StackListMerge.adopt(rawget(_G,'BO3StackListDonorEnvironment'),"+
            selection_editor::lua_string(donor.source)+","+selection_editor::lua_string(merge.source)+"),'donor list source not tracked')",
            "bo3_stack/list_donor_adopt",error);
        std::string ignored;
        lua_runtime::execute(base,vm,"rawset(_G,'BO3StackListDonorEnvironment',nil)","bo3_stack/list_donor_done",ignored);
        log("LUA LIST MERGE module=%s donor=%s:%s adopted=%d error=%s",merge.module.c_str(),donor.provider.c_str(),donor.source.c_str(),ok,ok?"":error.c_str());
        adopted+=ok;
    }
    if(!adopted)return;
    const bool merged=lua_runtime::execute(base,vm,"assert(BO3StackListMerge.merge("+selection_editor::lua_string(merge.source)+"),'winner list source not tracked')",
        "bo3_stack/list_merge_apply",error);
    const auto state=lua_runtime::global(vm,"BO3StackListMerge");
    const bool mirrored=(state.type&15)==5 && (lua_bindings::lookup(state.value,"mirrored").type&15)==3;
    log("LUA LIST MERGE module=%s winner=%s donors=%zu merged=%d public_donor_lists=%s error=%s",merge.module.c_str(),merge.source.c_str(),adopted,merged,
        mirrored?"merged":"none",merged?"":error.c_str());
}
// See lua_datasource_aliases.hpp (M.provider): the provider whose own copy of
// a module runs. A provider's copy identical to stock counts as stock.
std::optional<std::string> list_provider(const std::string& path,const std::vector<std::string>& ids) {
    const auto provider=provider_lua_sources.active_provider(path,ids);
    if(!provider)return {};
    const auto stock=provider_lua_sources.stock(path),own=provider_lua_sources.get(*provider,path);
    if(stock && own && stock->digest==own->digest)return {};
    return provider;
}
// Names the provider of the module about to run (or, after it, of the module
// that required it). After a module, reports the sources it defined over
// another provider's source of the same name.
void set_list_provider(void* vm,const std::optional<std::string>& provider,const std::string& path,bool after) {
    std::string error;
    if((lua_runtime::global(vm,"BO3StackListMerge").type&15)!=5 &&
       !lua_runtime::execute(base,vm,lua_datasource_aliases::merge_source,"bo3_stack/list_merge",error)) {
        log("LUA LIST OVERLAY module=%s install error=%s",path.c_str(),error.c_str());
        return;
    }
    // The overlay summary comes back through a global: an error() would also
    // be logged as a Lua error.
    const auto code="local M=BO3StackListMerge M.track() M.provider="+(provider?selection_editor::lua_string(*provider):std::string("nil"))+
        (after?" local o=M.overlaid if o then M.overlaid=nil rawset(_G,'BO3StackListOverlaid',table.concat(o,' ')) end":"");
    if(!lua_runtime::execute(base,vm,code,"bo3_stack/list_provider",error)) {
        log("LUA LIST OVERLAY module=%s error=%s",path.c_str(),error.c_str());
        return;
    }
    if(!after)return;
    const auto overlaid=lua_runtime::global(vm,"BO3StackListOverlaid");
    if((overlaid.type&15)!=4)return;
    log("LUA LIST OVERLAY module=%s %s",path.c_str(),lua_bindings::string_value(overlaid,1024).c_str());
    lua_runtime::execute(base,vm,"rawset(_G,'BO3StackListOverlaid',nil)","bo3_stack/list_overlaid_done",error);
}
// See lua_model_registry.hpp: the other selected providers' copies of the UI
// model registry fill the models and entries the linked copy left missing.
// Runs once per UI VM, before the HUD or lobby is built: the engine loads the registry
// itself, not through require. Order against the linked copy does not matter:
// every replayed write only fills a gap, so the linked copy still wins.
void replay_model_registry(void* vm) {
    const auto ids=provider_ids(snapshot_stack());
    if(ids.size()<2)return;
    const std::string path(lua_model_registry::module);
    const auto linked=provider_lua_sources.linked(path);
    if(!linked)return;
    const auto marker="BO3StackModelRegistry_"+linked->substr(0,32);
    if((lua_runtime::global(vm,marker.c_str()).type&15)!=0)return;
    {
        std::string error;
        lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",true)","bo3_stack/model_registry_marker",error);
    }
    std::vector<lua_model_registry::Copy> selected;
    for(const auto& id:ids)if(const auto source=provider_lua_sources.get(id,path))selected.push_back({id,source->digest});
    std::optional<lua_model_registry::Copy> stock;
    if(const auto source=provider_lua_sources.stock(path))stock=lua_model_registry::Copy{std::string(),source->digest};
    for(const auto& copy:lua_model_registry::replays(selected,stock,*linked)) {
        const auto source=copy.provider.empty()?provider_lua_sources.stock(path):provider_lua_sources.get(copy.provider,path);
        if(!source || source->digest!=copy.digest)continue;
        std::string error;
        const auto begin="local previous=rawget(_G,'BO3StackModelRegistryRequest')\nrawset(_G,'BO3StackModelRegistryRequest',{previous=previous})";
        const bool opened=lua_runtime::execute(base,vm,begin,"bo3_stack/model_registry_begin",error);
        bool ok=opened && lua_runtime::execute(base,vm,lua_model_registry::environment_source,"bo3_stack/model_registry_environment",error);
        lua_runtime::Object environment{};
        if(ok) {
            const auto request=lua_runtime::global(vm,"BO3StackModelRegistryRequest");
            if((request.type&15)==5)environment=lua_bindings::lookup(request.value,"environment");
            ok=(environment.type&15)==5;
        }
        // A failure part way keeps what it filled: every write only filled a gap.
        if(ok)ok=lua_runtime::execute(base,vm,*source->bytes,("bo3_stack/model_registry/"+(copy.provider.empty()?std::string("stock"):copy.provider)).c_str(),error,environment);
        const auto failure=error;
        float published=0,models=0;
        if(opened) {
            lua_runtime::execute(base,vm,lua_model_registry::publish_source,"bo3_stack/model_registry_publish",error);
            const auto request=lua_runtime::global(vm,"BO3StackModelRegistryRequest");
            if((request.type&15)==5) {
                for(const auto& [key,out]:{std::pair("published",&published),std::pair("models",&models)}) {
                    const auto value=lua_bindings::lookup(request.value,key);
                    if((value.type&15)==3)memcpy(out,&value.value,4);
                }
            }
            lua_runtime::execute(base,vm,"local s=rawget(_G,'BO3StackModelRegistryRequest')\nrawset(_G,'BO3StackModelRegistryRequest',s.previous)\ns.previous=nil",
                "bo3_stack/model_registry_finish",error);
        }
        log("LUA MODEL REGISTRY provider=%s linked=%.16s sha256=%.16s models=%.0f published=%.0f ok=%d %s",copy.provider.empty()?"stock":copy.provider.c_str(),
            linked->c_str(),copy.digest.c_str(),models,published,ok,ok?"":failure.c_str());
    }
}
// A replacement Lua module also replaces its require list and any patch
// wrappers other mods applied to the same original. Before the ordinary
// require, load the displaced providers' unconditional prerequisites and
// replay displaced sibling wrappers, so the winner still runs last.
void restore_lua_prerequisites(void* vm,const std::string& path) {
    if(lua_menu_source_loading)return;
    const auto ids=provider_ids(snapshot_stack());
    if(ids.empty())return;
    // Require-list roots load their displaced imports after the winner
    // (restore_lua_list_imports); their plans carry no prerequisites.
    if(const auto plan=retained_lua_requires.plan(path,ids);
       plan && !plan->imports.empty() && (!provider_lua::ui(path) || retained_lua_exports.safe_prerequisites(path,plan->imports,ids))) {
        const auto marker="BO3StackLuaImports_"+plan->digest;
        if((lua_runtime::global(vm,marker.c_str()).type&15)==0) {
            std::string error;
            // Per-VM pending state breaks cycles between restored edges.
            if(lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",false)","bo3_stack/lua_import_pending",error)) {
                size_t loaded{};
                for(const auto& dependency:plan->imports) {
                    if(lua_runtime::execute(base,vm,"require("+selection_editor::lua_string(dependency)+")","bo3_stack/lua_import",error))++loaded;
                    else log("LUA REQUIRES dependency failed consumer=%s dependency=%s error=%s",path.c_str(),dependency.c_str(),error.c_str());
                }
                if(loaded==plan->imports.size())lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",true)","bo3_stack/lua_import_complete",error);
                log("LUA REQUIRES consumer=%s restored=%zu total=%zu plan=%s",path.c_str(),loaded,plan->imports.size(),plan->digest.c_str());
            }
        }
    }
    if(const auto plan=retained_lua_wrappers.plan(path,ids)) {
        const auto marker="BO3StackLuaWrappers_"+plan->digest;
        if((lua_runtime::global(vm,marker.c_str()).type&15)==0) {
            std::string error;
            // Mark first: a wrapper that requires its own public name must
            // reach the ordinary loader, not replay the displaced chain.
            bool ok=lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",false)","bo3_stack/lua_wrappers_pending",error);
            size_t applied{};
            for(const auto& step:plan->steps) {
                if(!ok)break;
                ok=lua_runtime::execute(base,vm,*step.bytes,("bo3_stack/lua_wrapper/"+step.provider+"/"+path).c_str(),error);
                if(ok)++applied;
            }
            if(ok)lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",true)","bo3_stack/lua_wrappers_complete",error);
            log("LUA WRAPPERS module=%s displaced=%zu applied=%zu plan=%s error=%s",path.c_str(),plan->steps.size(),applied,plan->digest.c_str(),error.c_str());
        }
    }
}
// A UI require-list root (every selected version only requires modules, some
// inside `if CoD.isPC then` blocks) loses the other providers' menu
// registrations when one version wins. Once the winning list has run, load
// their other requires through the ordinary loader with their guards, as if
// each displaced version had also run (TF Options' TFPCUtility, ZShare's
// settings hook in codutilityrequire).
void restore_lua_list_imports(void* vm,const std::string& path) {
    if(lua_menu_source_loading)return;
    const auto ids=provider_ids(snapshot_stack());
    if(ids.empty())return;
    const auto plan=retained_lua_requires.plan(path,ids);
    if(!plan || plan->after.empty())return;
    const auto marker="BO3StackLuaImports_"+plan->digest;
    if((lua_runtime::global(vm,marker.c_str()).type&15)!=0)return;
    std::string error;
    // Per-VM pending state breaks cycles between restored edges.
    if(!lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",false)","bo3_stack/lua_import_pending",error))return;
    size_t loaded{};
    for(const auto& item:plan->after) {
        auto source="require("+selection_editor::lua_string(item.name)+")";
        // The guard is a checked dotted identifier path, e.g. CoD.isPC.
        if(!item.guard.empty())source="if "+item.guard+" then "+source+" end";
        if(lua_runtime::execute(base,vm,source,"bo3_stack/lua_import",error))++loaded;
        else log("LUA REQUIRES dependency failed consumer=%s dependency=%s guard=%s error=%s",path.c_str(),item.name.c_str(),item.guard.c_str(),error.c_str());
    }
    if(loaded==plan->after.size())lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(marker)+",true)","bo3_stack/lua_import_complete",error);
    log("LUA REQUIRES consumer=%s after_winner=1 restored=%zu total=%zu plan=%s",path.c_str(),loaded,plan->after.size(),plan->digest.c_str());
}
// Mods ask Engine.UsingModsUgcName() which mod they are, e.g. to find their
// own native DLL or files. BO3 answers with the settings-profile mod for every
// mod in a stack. While a provider's own module (the version the engine linked)
// loads, answer with that provider; otherwise keep the engine's answer.
// A mod that remembers that answer may later write it to fs_game, assuming it
// is the only mod loaded; in a stack fs_game names the settings mod, and any
// other value makes the engine reload. Such writes keep the engine's answer.
thread_local unsigned provider_require_depth{};
// Providers whose own (linked) modules are executing on this thread, innermost last.
thread_local std::vector<std::string> provider_consumers;
constexpr std::string_view provider_scope_install=R"lua(
local s=rawget(_G,"BO3StackProviderScope")
if not s then
    s={}
    rawset(_G,"BO3StackProviderScope",s)
    if Engine and type(Engine.UsingModsUgcName)=="function" then
        local original=Engine.UsingModsUgcName
        Engine.UsingModsUgcName=function(...)
            local n=#s
            if n>0 then return s[n] end
            return original(...)
        end
        if type(Engine.SetDvar)=="function" then
            local set=Engine.SetDvar
            Engine.SetDvar=function(name,value,...)
                local providers=rawget(s,"providers")
                if providers and type(name)=="string" and string.lower(name)=="fs_game" and providers[tostring(value)] then
                    local settings=original()
                    if settings and settings~="" then value=settings end
                end
                return set(name,value,...)
            end
        end
    end
end
)lua";
// `load` runs the module (the engine's require unless given).
int require_as_provider(void* vm,const std::string& path,const std::function<int()>& load={}) {
    const auto run=[&]{return load?load():package_require(vm);};
    const auto ids=provider_ids(snapshot_stack());
    const auto provider=ids.size()>1?provider_lua_sources.active_provider(path,ids):std::nullopt;
    if(!provider)return run();
    std::string error;
    // A failed require leaves through a VM long jump without the pop below;
    // a fresh outermost require discards any such stale entries.
    const auto clear=provider_require_depth==0?"for i=#s,1,-1 do s[i]=nil end\n":"";
    std::string providers="s.providers={";
    for(const auto& id:ids)providers+="["+selection_editor::lua_string(id)+"]=true,";
    providers+="}\n";
    if(!lua_runtime::execute(base,vm,std::string(provider_scope_install)+"local s=BO3StackProviderScope\n"+clear+providers+
        "s[#s+1]="+selection_editor::lua_string(*provider),"bo3_stack/provider_scope_push",error)) {
        log("PROVIDER SCOPE unavailable: %s",error.c_str());
        return run();
    }
    ++provider_require_depth;
    provider_consumers.push_back(*provider);
    const auto result=run();
    provider_consumers.pop_back();
    --provider_require_depth;
    lua_runtime::execute(base,vm,"local s=rawget(_G,'BO3StackProviderScope') if s then s[#s]=nil end","bo3_stack/provider_scope_pop",error);
    return result;
}
// A replaced widget follows its menu. When a provider's module is needed only
// by its own menu and another provider's menu displaced that menu, the winning
// menu gets the version it was built against: its provider's own copy, or
// stock. Widget-only replacements (no displaced consumer) keep normal priority.
std::set<std::string> widget_follow_reported;
struct WidgetFollow {std::string consumer,linked,displaced;};
std::optional<WidgetFollow> displaced_widget(const std::string& path) {
    if(provider_consumers.empty())return {};
    const auto consumer=provider_consumers.back();
    const auto ids=provider_ids(snapshot_stack());
    const auto linked=provider_lua_sources.active_provider(path,ids);
    if(!linked || *linked==consumer)return {};
    const auto displaced=provider_lua_sources.private_to_displaced(*linked,path);
    if(!displaced) {
        if(widget_follow_reported.size()<512 && widget_follow_reported.insert("kept|"+path+"|"+consumer).second)
            log("LUA WIDGET kept module=%s linked=%s consumer=%s (not private to a displaced menu)",path.c_str(),linked->c_str(),consumer.c_str());
        return {};
    }
    return WidgetFollow{consumer,*linked,*displaced};
}
void follow_displaced_widget(void* vm,const std::string& path,const WidgetFollow& follow) {
    const auto& consumer=follow.consumer;
    const auto linked=&follow.linked;
    const auto displaced=&follow.displaced;
    auto replacement=provider_lua_sources.get(consumer,path);
    const char* origin="provider";
    if(!replacement){replacement=provider_lua_sources.get("",path);origin="stock";}
    if(!replacement)return;
    std::string error;
    const auto ok=lua_runtime::execute(base,vm,*replacement->bytes,("bo3_stack/widget/"+path).c_str(),error);
    if(widget_follow_reported.insert(path+"|"+consumer).second)
        log("LUA WIDGET follows menu module=%s linked=%s displaced=%s consumer=%s used=%s ok=%d %s",path.c_str(),linked->c_str(),
            displaced->c_str(),consumer.c_str(),origin,ok,error.c_str());
}
// HUD menus of selected providers being loaded on this thread, innermost last,
// with the replaced stock-named widgets each one requires directly.
struct HudBind {std::string path,provider;std::vector<std::pair<std::string,std::string>> widgets;};
thread_local std::vector<HudBind> hud_binds;
// Modules being loaded on this thread, innermost last (diagnostics).
thread_local std::vector<std::string> lua_loading_modules;
std::optional<std::string> hud_binding_owner(const std::string& hud_provider,const std::string& path) {
    const auto linked=provider_lua_sources.active_provider(path,provider_ids(snapshot_stack()));
    if(!linked)return {};
    return hud_widget_bindings::owner(hud_provider,*linked,provider_lua_sources.get(hud_provider,path).has_value(),
        provider_lua_sources.get("",path).has_value());
}
void note_hud_widget(const std::string& path) {
    if(hud_binds.empty() || provider_consumers.empty())return;
    auto& bind=hud_binds.back();
    if(provider_consumers.back()!=bind.provider || path==bind.path)return;
    const auto owner=hud_binding_owner(bind.provider,path);
    if(!owner)return;
    for(const auto& [widget,_]:bind.widgets)if(widget==path)return;
    if(bind.widgets.size()<256)bind.widgets.emplace_back(path,*owner);
}
bool begin_hud_bindings(void* vm,const std::string& path) {
    if(!hud_widget_bindings::hud_menu(path))return false;
    const auto ids=provider_ids(snapshot_stack());
    if(ids.size()<2)return false;
    const auto provider=provider_lua_sources.active_provider(path,ids);
    if(!provider)return false;
    std::string error;
    if(!lua_runtime::execute(base,vm,hud_widget_bindings::begin_source,"bo3_stack/hud_bind_begin",error)) {
        log("LUA HUD BINDING unavailable menu=%s: %s",path.c_str(),error.c_str());
        return false;
    }
    hud_binds.push_back({path,*provider,{}});
    return true;
}
void finish_hud_bindings(void* vm,const HudBind& bind) {
    std::string error;
    const auto finish=[&] {
        std::string ignored;
        lua_runtime::execute(base,vm,hud_widget_bindings::finish_source,"bo3_stack/hud_bind_finish",ignored);
    };
    if(!lua_runtime::execute(base,vm,hud_widget_bindings::environment_source,"bo3_stack/hud_bind_environment",error)) {
        log("LUA HUD BINDING unavailable menu=%s: %s",bind.path.c_str(),error.c_str());
        return finish();
    }
    const auto request=lua_runtime::global(vm,"BO3StackHudBindRequest");
    const auto environment=(request.type&15)==5?lua_bindings::lookup(request.value,"environment"):lua_runtime::Object{};
    if((environment.type&15)!=5)return finish();
    // The HUD's whole widget tree must match what it was built against: bound
    // widgets bind the replaced stock-named widgets they require or name as
    // CoD.<Class>, and widgets nobody replaced are followed (not rebound) for
    // the same, since they are constructed while the bound classes are public.
    const auto ids=provider_ids(snapshot_stack());
    std::vector<std::pair<std::string,std::optional<std::string>>> queue{{bind.path,std::nullopt}};
    queue.insert(queue.end(),bind.widgets.begin(),bind.widgets.end());
    std::set<std::string> seen;
    for(const auto& [widget,_]:queue)seen.insert(widget);
    const auto classes_by_name=hud_widget_bindings::class_index(provider_lua_sources.modules());
    size_t bound=0,followed=0,replayed=0;
    std::set<std::string> bound_classes;
    std::vector<std::pair<std::string,provider_lua::Source>> followers;
    for(size_t i=0;i<queue.size() && i<1024;++i) {
        const auto [widget,owner]=queue[i];
        const auto linked=provider_lua_sources.active_provider(widget,ids);
        std::optional<provider_lua::Source> source;
        if(owner) {
            source=provider_lua_sources.get(*owner,widget);
            if(!source || bound>=256)continue;
            const auto ok=lua_runtime::execute(base,vm,*source->bytes,("bo3_stack/hud_bind/"+widget).c_str(),error,environment);
            log("LUA HUD BINDING menu=%s provider=%s widget=%s linked=%s used=%s sha256=%.16s ok=%d %s",bind.path.c_str(),bind.provider.c_str(),
                widget.c_str(),linked?linked->c_str():"?",owner->empty()?"stock":owner->c_str(),source->digest.c_str(),ok,ok?"":error.c_str());
            if(!ok)continue;
            ++bound;
            const auto defines=lua_scan(*source,true);
            if(*defines)bound_classes.insert((*defines)->begin(),(*defines)->end());
        } else {
            // Unreplaced: the public version is the HUD provider's or stock.
            source=linked?(*linked==bind.provider?provider_lua_sources.get(bind.provider,widget):std::nullopt):provider_lua_sources.stock(widget);
            if(!source)continue;
            ++followed;
            if(widget!=bind.path)followers.emplace_back(widget,*source);
        }
        std::vector<std::string> dependencies;
        if(const auto imports=lua_require_dependencies::prefix(*source->bytes))dependencies=*imports;
        if(const auto classes=hud_widget_bindings::class_references(*source->bytes))
            for(const auto& name:*classes)
                if(const auto path=hud_widget_bindings::class_module(name,classes_by_name))dependencies.push_back(*path);
        for(const auto& dependency:dependencies) {
            if(!dependency.starts_with("ui/uieditor/widgets/") || !seen.insert(dependency).second)continue;
            queue.emplace_back(dependency,hud_binding_owner(bind.provider,dependency));
        }
    }
    // An unreplaced module of the tree may have added fields to a table a bound
    // module defines (UEM's powerupscontainer sets CoD.PowerUps.ClientFieldNames
    // on the table hudpowerupszombie creates). It did so on the public table, so
    // the bound copy lacks them; running it again here, after the bound modules
    // and in tree order, gives the HUD the tables it was built with.
    for(const auto& [widget,source]:followers) {
        if(!bound || replayed>=64)break;
        const auto writes=hud_widget_bindings::class_field_writes(*source.bytes);
        if(!writes)continue;
        std::string classes;
        for(const auto& name:*writes)if(bound_classes.contains(name))classes+=(classes.empty()?"":",")+name;
        if(classes.empty())continue;
        const auto ok=lua_runtime::execute(base,vm,*source.bytes,("bo3_stack/hud_bind_replay/"+widget).c_str(),error,environment);
        log("LUA HUD BINDING menu=%s provider=%s replayed=%s classes=%s sha256=%.16s ok=%d %s",bind.path.c_str(),bind.provider.c_str(),
            widget.c_str(),classes.c_str(),source.digest.c_str(),ok,ok?"":error.c_str());
        if(ok)++replayed;
    }
    if(bound && !lua_runtime::execute(base,vm,hud_widget_bindings::wrap_source,"bo3_stack/hud_bind_wrap",error))
        log("LUA HUD BINDING wrap failed menu=%s: %s",bind.path.c_str(),error.c_str());
    else if(bound) {
        const auto number=[&](const char* key) {
            const auto request=lua_runtime::global(vm,"BO3StackHudBindRequest");
            if((request.type&15)!=5)return -1.0f;
            const auto value=lua_bindings::lookup(request.value,key);
            float out=-1;if((value.type&15)==3)memcpy(&out,&value.value,4);
            return out;
        };
        log("LUA HUD BINDING menu=%s provider=%s widgets=%zu followed=%zu replayed=%zu classes=%.0f menus=%.0f foreign=%.0f",bind.path.c_str(),
            bind.provider.c_str(),bound,followed,replayed,number("classes"),number("wrapped"),number("foreign"));
    }
    finish();
}
// Completes a require that a scope ran in place of the engine loader. As the
// engine's require does, the module's result (left on the stack by the run)
// becomes package.loaded[requested], or true when it returned nothing, and is
// require's result: a module that returns its table (Reaper's
// zm_unlockall_kits) must not give its consumers true.
int finish_scoped_require(void* vm,const std::string& loaded_key,const char* requested,bool executed) {
    if(!executed){*lua_runtime::top(vm)++=lua_runtime::Object{1,0,0};return 1;}
    const auto result=*(lua_runtime::top(vm)-1);
    const auto name=selection_editor::lua_string(requested);
    std::string error;
    if(lua_runtime::execute(base,vm,"local value=...\nrawset(_G,"+selection_editor::lua_string(loaded_key)+",true)\n"
        "local p=rawget(_G,'package')\nif type(p)=='table' and type(p.loaded)=='table' then\n"
        "if value~=nil then p.loaded["+name+"]=value elseif p.loaded["+name+"]==nil then p.loaded["+name+"]=true end\n"
        "return p.loaded["+name+"]\nend\nif value==nil then return true end\nreturn value","bo3_stack/scoped_require_loaded",error,{},&result,true)) {
        *(lua_runtime::top(vm)-2)=*(lua_runtime::top(vm)-1);
        --lua_runtime::top(vm);
    } else log("SCOPED REQUIRE could not record %s: %s",requested,error.c_str());
    if(((lua_runtime::top(vm)-1)->type&15)==0)*(lua_runtime::top(vm)-1)=lua_runtime::Object{1,0,1};
    return 1;
}
// Run an objective-handling module in its provider's objective scope instead of
// the engine loader. Returns empty only before any module code ran, so the
// caller can fall back to the ordinary require.
std::optional<int> require_objective_scoped(void* vm,const objective_scopes::Plan& plan,const char* requested) {
    const auto loaded=lua_runtime::global(vm,plan.loaded_key.c_str());
    // true: already executed in this VM; false: a cyclic require during execution.
    if((loaded.type&15)==1){*lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};return 1;}
    std::string error;
    bool ok=lua_runtime::execute(base,vm,objective_scopes::request_source(plan),"bo3_stack/objective_scope_request",error) &&
        lua_runtime::execute(base,vm,objective_scopes::environment_source,"bo3_stack/objective_scope",error);
    lua_runtime::Object environment{};
    if(ok) {
        environment=lua_runtime::global(vm,plan.environment_key.c_str());
        ok=(environment.type&15)==5;
        if(!ok)error="Objective scope environment is missing after initialization";
    }
    if(ok)ok=lua_runtime::execute(base,vm,"rawset(_G,"+objective_scopes::quote(plan.loaded_key)+",false)","bo3_stack/objective_scope_pending",error);
    if(!ok) {
        log("OBJECTIVE SCOPE unavailable provider=%s module=%s error=%s; engine loader used",plan.provider.c_str(),plan.path.c_str(),error.c_str());
        return {};
    }
    const auto chunk="bo3_stack/objective_scope/"+plan.provider+"/"+plan.path;
    const bool executed=lua_runtime::execute(base,vm,*plan.bytes,chunk.c_str(),error,environment,nullptr,true);
    log("OBJECTIVE SCOPE provider=%s module=%s hidden=%zu executed=%d plan=%s error=%s",plan.provider.c_str(),plan.path.c_str(),
        plan.hidden.size(),executed,plan.digest.c_str(),executed?"":error.c_str());
    return finish_scoped_require(vm,plan.loaded_key,requested,executed);
}
void report_unscoped_objectives(const std::string& path,const std::string& reason) {
    {
        std::lock_guard lock(unscoped_objectives_lock);
        if(unscoped_objectives_reported.size()>=256 || !unscoped_objectives_reported.insert(path).second)return;
    }
    log("OBJECTIVE SCOPE not used module=%s: %s",path.c_str(),reason.c_str());
}
// Per-mod loadout saves (provider_storage.hpp). A mod's storage modules run
// with a scoped Engine whose storage calls open a scope on this thread; while
// one is open, the native storage-context lookup serves that mod's private
// copy of the offline Zombies loadout save.
using StorageContext=void*(*)(int,int,int);
StorageContext native_storage_context;
std::atomic<uintptr_t> provider_storage_descriptor{};
std::mutex provider_storage_lock;
std::map<std::pair<std::string,int>,std::unique_ptr<provider_storage::Entry>> provider_storage_entries;
std::optional<provider_storage::Layout> provider_storage_layout;
std::map<std::string,std::filesystem::path> provider_storage_folders;
uint64_t provider_storage_folders_generation{};
std::set<std::string> provider_storage_reports;
struct StorageScope {
    std::string provider;
    // The mod's save folder; empty keeps the live save (the settings mod's).
    std::filesystem::path folder;
    std::vector<std::pair<provider_storage::Entry*,uint8_t*>> used;
};
thread_local std::vector<StorageScope> storage_scopes;
std::filesystem::path players_folder() {
    const auto game=engine_image::path(base);
    if(game.empty())return {};
    const auto root=game.parent_path();
    const auto launcher=engine_image::launcher();
    std::error_code ec;
    const bool client_host=!launcher.empty() && !std::filesystem::equivalent(launcher,game,ec);
    const auto client_dir=root/"boiii_players";
    const auto standard_dir=root/"players";
    if((client_host || !std::filesystem::is_directory(standard_dir,ec)) && std::filesystem::is_directory(client_dir,ec))
        return client_dir;
    return standard_dir;
}
std::filesystem::path provider_storage_folder(const std::string& provider) {
    const auto settings=current_settings_context();
    if(settings.empty() || settings==provider)return {};
    const auto selected=snapshot_stack();
    std::lock_guard lock(provider_storage_lock);
    const auto generation=provider_storage_generation.load();
    if(provider_storage_folders_generation!=generation){provider_storage_folders.clear();provider_storage_folders_generation=generation;}
    if(const auto found=provider_storage_folders.find(provider);found!=provider_storage_folders.end())return found->second;
    std::filesystem::path folder;
    std::string content,zone;
    for(const auto& mod:selected)if(provider==mod.publisher_id) {
        content.assign(mod.content_directory,strnlen_s(mod.content_directory,sizeof(mod.content_directory)));
        zone.assign(mod.zone_directory,strnlen_s(mod.zone_directory,sizeof(mod.zone_directory)));
        const auto players=players_folder();
        if(players.empty())continue;
        // A Workshop item's zone folder is its content folder; a local mod's
        // is <content>/zone. The content field can name neither.
        for(const auto& candidate:{content,zone,win_paths::utf8(std::filesystem::path(zone).parent_path())})
            if(folder.empty())folder=provider_storage::folder(players,candidate,mod.publisher_id);
    }
    if(folder.empty() && provider_storage_reports.insert("folder:"+provider).second)
        log("STORAGE provider=%s keeps the live save: its save folder could not be determined (content=%s zone=%s)",
            provider.c_str(),content.c_str(),zone.c_str());
    else if(!folder.empty() && provider_storage_reports.insert("found:"+provider).second)
        log("STORAGE provider=%s uses its own save folder %s",provider.c_str(),win_paths::utf8(folder).c_str());
    if(provider_storage_folders.size()<256)provider_storage_folders[provider]=folder;
    return folder;
}
// The live slot's descriptor names the offline Zombies loadout save.
bool storage_slot_verified(uintptr_t descriptor) {
    if(!descriptor)return false;
    if(provider_storage_descriptor.load(std::memory_order_acquire)==descriptor)return true;
    uintptr_t name{};char text[32]{};
    if(!read_memory(descriptor+8,&name,sizeof(name)) || !name || !read_memory(name,text,sizeof(text)-1) ||
       std::string_view(text)!=provider_storage::slot_name)return false;
    provider_storage_descriptor.store(descriptor,std::memory_order_release);
    return true;
}
void* provider_storage_context(uint8_t* live,int controller) noexcept {
    try {
        auto& scope=storage_scopes.back();
        if(scope.folder.empty() || controller<0 || controller>1)return live;
        const auto slot=live-provider_storage::context_offset;
        // Live context: buffer, size, DDL, write callback, user data.
        uintptr_t descriptor{},buffer{},def{};uint32_t size{};
        std::memcpy(&descriptor,slot,8);std::memcpy(&buffer,live,8);std::memcpy(&size,live+8,4);std::memcpy(&def,live+0x10,8);
        if(!storage_slot_verified(descriptor) || !buffer || size<0x100 || size>0x40000)return live;
        std::lock_guard lock(provider_storage_lock);
        if(!provider_storage_layout || provider_storage_layout->def!=def || provider_storage_layout->size!=size) {
            std::string reason;
            const auto read=[](uint64_t address,void* out,size_t bytes){return read_memory(static_cast<uintptr_t>(address),out,bytes);};
            provider_storage_layout=provider_storage::layout(read,def,size,reason);
            if(!provider_storage_layout) {
                if(provider_storage_reports.insert("layout:"+reason).second)log("STORAGE private saves unavailable: %s",reason.c_str());
                return live;
            }
            log("STORAGE layout size=%u header=%u class_bits=%zu",size,provider_storage_layout->header,provider_storage_layout->private_bits);
        }
        const auto& layout=*provider_storage_layout;
        auto* data=reinterpret_cast<uint8_t*>(buffer);
        if(!provider_storage::valid_file({data,size},layout)) {
            if(provider_storage_reports.insert("live").second)log("STORAGE private saves unavailable: live save header differs");
            return live;
        }
        auto found=provider_storage_entries.find({scope.provider,controller});
        if(found==provider_storage_entries.end()) {
            if(provider_storage_entries.size()>=256)return live;
            found=provider_storage_entries.emplace(std::pair(scope.provider,controller),std::make_unique<provider_storage::Entry>()).first;
        }
        auto& entry=*found->second;
        const auto generation=provider_storage_generation.load();
        if(entry.generation!=generation || entry.buffer.size()!=size) {
            const std::span<const uint8_t> current(data,size);
            entry.provider=scope.provider;entry.controller=controller;
            entry.path=scope.folder/provider_storage::file_name(controller);
            auto image=provider_storage::read_file(entry.path,size);
            entry.source="own save";
            if(!image || !provider_storage::valid_file(*image,layout)) {
                // A mod BO3 never ran alone starts from the base profile, as
                // BO3 itself starts a new mod's save.
                image=provider_storage::read_file(players_folder()/provider_storage::file_name(controller),size);
                entry.source="base profile";
                if(!image || !provider_storage::valid_file(*image,layout)) {
                    image.emplace(current.begin(),current.end());
                    for(size_t i=0;i<size;++i)(*image)[i]&=static_cast<uint8_t>(~layout.mask[i]);
                    entry.source="empty class data";
                }
            }
            provider_storage::seed(entry,current,*image,layout);
            entry.generation=generation;
            log("STORAGE private provider=%s controller=%d source=%s",entry.provider.c_str(),controller,entry.source);
        }
        provider_storage::exchange(entry,data,layout);
        std::memcpy(entry.slot.data(),slot,provider_storage::slot_size);
        const auto own=reinterpret_cast<uintptr_t>(entry.buffer.data());
        std::memcpy(entry.slot.data()+0x10,&own,8);std::memcpy(entry.slot.data()+provider_storage::context_offset,&own,8);
        if(std::none_of(scope.used.begin(),scope.used.end(),[&](const auto& item){return item.first==&entry;}))scope.used.emplace_back(&entry,data);
        return entry.slot.data()+provider_storage::context_offset;
    } catch(...) {return live;}
}
void* storage_context_hook(int controller,int type,int index) {
    const auto live=native_storage_context(controller,type,index);
    if(!live || index!=0 || storage_scopes.empty())return live;
    return provider_storage_context(static_cast<uint8_t*>(live),controller);
}
// Game-data changes made through a private copy reach the live save as the
// storage call returns.
void end_storage_scope() {
    if(storage_scopes.empty())return;
    const auto scope=std::move(storage_scopes.back());
    storage_scopes.pop_back();
    if(scope.used.empty())return;
    std::lock_guard lock(provider_storage_lock);
    if(!provider_storage_layout)return;
    for(const auto& [entry,live]:scope.used)
        if(entry->buffer.size()==provider_storage_layout->size)provider_storage::exchange(*entry,live,*provider_storage_layout);
}
bool save_provider_storage(const std::string& provider,int controller) {
    std::lock_guard lock(provider_storage_lock);
    const auto found=provider_storage_entries.find({provider,controller});
    if(found==provider_storage_entries.end() || !provider_storage_layout)return false;
    auto& entry=*found->second;
    if(entry.generation!=provider_storage_generation.load() || entry.path.empty() || entry.buffer.size()!=provider_storage_layout->size)return false;
    const auto data=provider_storage::compose(entry,*provider_storage_layout);
    if(data==entry.image)return true;
    if(!provider_storage::write_file(entry.path,data)) {
        log("STORAGE save failed provider=%s controller=%d error=%lu",provider.c_str(),controller,GetLastError());
        return false;
    }
    entry.image=data;
    log("STORAGE saved provider=%s controller=%d",provider.c_str(),controller);
    return true;
}
// bo3stack/storage/begin/<mod>, .../end, .../save/<controller>/<mod>. Served
// in every VM, frontend or match.
int storage_request(void* vm,std::string_view request) {
    bool ok=true;
    if(request.starts_with("begin/")) {
        StorageScope scope{std::string(request.substr(6))};
        if(provider_storage_ready.load(std::memory_order_acquire) && storage_scopes.size()<64)scope.folder=provider_storage_folder(scope.provider);
        storage_scopes.push_back(std::move(scope));
    } else if(request=="end") {
        end_storage_scope();
    } else if(request.starts_with("save/") && request.size()>7 && (request[5]=='0' || request[5]=='1') && request[6]=='/') {
        const std::string provider(request.substr(7));
        ok=provider_storage_ready.load(std::memory_order_acquire) && !provider_storage_folder(provider).empty() &&
            save_provider_storage(provider,request[5]-'0');
    } else ok=false;
    *lua_runtime::top(vm)++=lua_runtime::Object{1,0,ok?1u:0u};return 1;
}
struct StoragePlan {std::string provider,path,digest;std::shared_ptr<const std::string> bytes;};
// A stock module a mod keeps under another name ("<module>og" or
// "<module>_og") for its patch wrapper of that module to load first, as
// Girls' Frontline and AAE ship the UI libraries. It is the game's code, not
// the mod's own, so like a replacement of a stock module it keeps the live save.
bool stock_module_copy(const std::string& provider,const std::string& path) {
    for(const std::string_view suffix:{"_og","og"}) {
        if(!path.ends_with(suffix) || path.size()==suffix.size())continue;
        const auto base_module=path.substr(0,path.size()-suffix.size());
        if(provider_lua_sources.stock(base_module))return true;
        const auto wrapper=provider_lua_sources.get(provider,base_module);
        const auto imports=wrapper?lua_require_dependencies::prefix(*wrapper->bytes):std::nullopt;
        if(imports && std::find(imports->begin(),imports->end(),path)!=imports->end())return true;
    }
    return false;
}
// A storage module that is the linked copy of a mod other than the settings
// mod. Mods shipping the same module share one store: the settings mod's live
// save when it is one of them, otherwise the first such mod's. Replacements
// and copies of stock modules keep the live save.
std::optional<StoragePlan> storage_scope_plan(const std::string& path,const std::vector<std::string>& ids) {
    if(!provider_storage_ready.load(std::memory_order_acquire) || ids.size()<2)return {};
    const auto linked=provider_lua_sources.linked(path);
    if(!linked || provider_lua_sources.stock(path))return {};
    const auto settings=current_settings_context();
    std::optional<provider_lua::Source> owner;
    for(const auto& id:ids) {
        const auto source=provider_lua_sources.get(id,path);
        if(!source || source->digest!=*linked)continue;
        if(id==settings)return {};
        if(!owner)owner=source;
    }
    if(!owner || !provider_storage::uses_storage(*owner->bytes) || stock_module_copy(owner->provider,path))return {};
    return StoragePlan{owner->provider,path,*linked,owner->bytes};
}
std::optional<int> require_storage_scoped(void* vm,const StoragePlan& plan,const char* requested,const objective_scopes::Plan* objective) {
    const auto identity=plan.provider+":"+plan.path+":"+plan.digest;
    const auto digest=build_identity::sha256(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(identity.data()),identity.size()));
    // Both keys stay below the native 95-character lookup bound.
    const auto key="BO3StackStorageScope_"+digest,loaded_key="BO3StackStorageLoaded_"+digest;
    const auto loaded=lua_runtime::global(vm,loaded_key.c_str());
    if((loaded.type&15)==1){*lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};return 1;}
    std::string error,parent;
    bool ok=lua_runtime::execute(base,vm,provider_storage::engine_source,"bo3_stack/storage_engine",error);
    // An objective-scoped module keeps that scope underneath.
    if(ok && objective) {
        ok=lua_runtime::execute(base,vm,objective_scopes::request_source(*objective),"bo3_stack/objective_scope_request",error) &&
            lua_runtime::execute(base,vm,objective_scopes::environment_source,"bo3_stack/objective_scope",error);
        parent=objective->environment_key;
    }
    if(ok)ok=lua_runtime::execute(base,vm,"rawset(_G,'BO3StackStorageScopeRequest',{provider="+selection_editor::lua_string(plan.provider)+
        ",key="+selection_editor::lua_string(key)+(parent.empty()?std::string():",parent="+selection_editor::lua_string(parent))+"})",
        "bo3_stack/storage_scope_request",error) && lua_runtime::execute(base,vm,provider_storage::environment_source,"bo3_stack/storage_scope",error);
    lua_runtime::Object environment{};
    if(ok) {
        environment=lua_runtime::global(vm,key.c_str());
        ok=(environment.type&15)==5;
        if(!ok)error="Storage scope environment is missing after initialization";
    }
    if(ok)ok=lua_runtime::execute(base,vm,"rawset(_G,"+selection_editor::lua_string(loaded_key)+",false)","bo3_stack/storage_scope_pending",error);
    if(!ok) {
        log("STORAGE SCOPE unavailable provider=%s module=%s error=%s; engine loader used",plan.provider.c_str(),plan.path.c_str(),error.c_str());
        return {};
    }
    const auto chunk="bo3_stack/storage_scope/"+plan.provider+"/"+plan.path;
    bool executed=false;
    require_as_provider(vm,plan.path,[&]{executed=lua_runtime::execute(base,vm,*plan.bytes,chunk.c_str(),error,environment,nullptr,true);return 0;});
    log("STORAGE SCOPE provider=%s module=%s objective=%s executed=%d error=%s",plan.provider.c_str(),plan.path.c_str(),
        objective?objective->digest.c_str():"none",executed,executed?"":error.c_str());
    return finish_scoped_require(vm,loaded_key,requested,executed);
}
// The engine's own objectives table, read once at startup before any mod is
// linked; provider tables re-linked later carry no provider.
void capture_stock_objectives() {
    if(objective_scope_store.stock_known())return;
    const auto read=[](uintptr_t address,void* target,size_t size){return read_memory(address,target,size);};
    const auto buckets=base+game_build::addresses.asset_hash_buckets;
    try {
        if(const auto entry=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(objective_scopes::table_name,buckets,read,asset_entry_address,49)))
            capture_objective_table(entry,{},true);
        else if(const auto raw=reinterpret_cast<const AssetEntry*>(script_asset_lookup::find(objective_scopes::table_name,buckets,read,asset_entry_address,47))) {
            struct Raw {const char* name;uint64_t length;const char* buffer;};
            const auto header=static_cast<const Raw*>(raw->header);
            if(header && header->buffer && header->length && header->length<=4*1024*1024)
                capture_objective_json({},std::string_view(header->buffer,static_cast<size_t>(header->length)));
        }
    } catch(const std::exception& error) {log("OBJECTIVE TABLE stock capture refused: %s",error.what());}
    if(!objective_scope_store.stock_known())log("OBJECTIVE TABLE stock not found; objective scoping stays disabled");
}
std::mutex stock_widget_fields_lock;
std::map<std::string,std::shared_ptr<const std::string>> stock_widget_field_snippets;
bool register_stock_widget_fields(void* vm,const std::string& path) {
    if(!provider_lua::ui(path) || snapshot_stack().empty())return false;
    const auto stock=provider_lua_sources.stock(path);
    if(!stock)return false;
    const auto linked=provider_lua_sources.linked(path);
    const bool displaced_stock=linked && *linked!=stock->digest;
    const bool map_hud_contract=path.starts_with("ui/uieditor/menus/hud/t7hud_");
    if(!displaced_stock && !map_hud_contract)return false;
    std::shared_ptr<const std::string> snippet;
    {
        std::lock_guard lock(stock_widget_fields_lock);
        if(const auto found=stock_widget_field_snippets.find(stock->digest);found!=stock_widget_field_snippets.end())
            snippet=found->second;
    }
    if(!snippet) {
        const auto fields=lua_stock_widget_fields::inspect_widget_fields(*stock->bytes);
        snippet=std::make_shared<const std::string>(lua_stock_widget_fields::register_source(fields));
        std::lock_guard lock(stock_widget_fields_lock);
        if(stock_widget_field_snippets.size()>=1024)stock_widget_field_snippets.clear();
        stock_widget_field_snippets[stock->digest]=snippet;
    }
    if(snippet->empty())return false;
    const auto marker="BO3StackStockFields_"+stock->digest.substr(0,32);
    if((lua_runtime::global(vm,marker.c_str()).type&15)!=0)return false;
    std::string error;
    if(!lua_runtime::execute(base,vm,*snippet+"\nrawset(_G,"+selection_editor::lua_string(marker)+",true)","bo3_stack/stock_widget_fields",error)) {
        log("LUA STOCK WIDGET FIELDS module=%s error=%s",path.c_str(),error.c_str());
        return false;
    }
    return true;
}
int require_hook(void* vm) {
    const auto name=lua_runtime::argument(base,vm);
    if(name && std::string_view(name).starts_with("bo3stack/storage/"))return storage_request(vm,std::string_view(name).substr(17));
    if(name && std::string_view(name).starts_with("bo3stack/"))return ui_request(vm,std::string_view(name).substr(9));
    const auto path=name?canonical(name):std::string();
    if(!handoff_compatibility_ownership(path)) {
        const std::string reason="Workshop Stack could not release its complete native compatibility transaction to the selected runtime. Restart BO3 before retrying.";
        log("COMPAT HANDOFF REFUSED %s",reason.c_str());
        *lua_runtime::top(vm)++=lua_runtime::Object{1,0,0};return 1;
    }
    // The bootstrap only loads this DLL, which already runs. Skipping it keeps
    // a client that blocks package.loadlib from failing on every frontend
    // rebuild after its plugin started Stack.
    if(path=="ui/bo3stack/bootstrap") {
        static std::atomic<bool> reported{false};
        if(!reported.exchange(true))log("BOOTSTRAP skipped: Workshop Stack already runs");
        // Workshop Stack became the active mod again while turned off: turn
        // it back on and give this frontend the editor.
        if(stack_disabled.exchange(false)) {
            log("STACK TURNED ON: Workshop Stack is the active mod again");
            std::string error;
            if(!lua_runtime::execute(base,vm,selection_editor::frontend_source,"bo3_stack/frontend",error))log("UI INSTALL ERROR %s",error.c_str());
        }
        *lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};
        return 1;
    }
    const LuaMenuLoadScope menu_scope(provider_lua::catalog(path));
    restore_lua_prerequisites(vm,path);
    if(path=="ui/t7/utility/codutilityrequire" || path=="ui/uieditor/menus/mods/menumodsload" || path=="ui/uieditor/menus/lobby/lobby") {
        const auto result=require_as_provider(vm,path);
        restore_lua_list_imports(vm,path);
        // Lobby widgets also bind registry models (AAE's
        // lobbyRoot.lobbyList.bgbExtplayer), so fill them in the frontend too.
        replay_model_registry(vm);
        // Turned off: BO3's own menus stay.
        if(stack_disabled.load(std::memory_order_acquire))return result;
        std::string error;
        // Provider menu environments give a mod's displaced code its own save.
        if(provider_storage_ready.load(std::memory_order_acquire) &&
           !lua_runtime::execute(base,vm,provider_storage::engine_source,"bo3_stack/storage_engine",error))log("STORAGE ENGINE ERROR %s",error.c_str());
        if(!lua_runtime::execute(base,vm,selection_editor::frontend_source,"bo3_stack/frontend",error))log("UI INSTALL ERROR %s",error.c_str());
        return result;
    }
    const auto ensure_hud_lifecycle=[&](bool refresh_hooks) {
        const auto selected_mods=snapshot_stack();
        if(selected_mods.empty())return;
        std::string error;
        if((lua_runtime::global(vm,"BO3StackHudLifecycle").type&15)!=5) {
            if(!lua_runtime::execute(base,vm,hud_lifecycle::source,"bo3_stack/hud_lifecycle",error))
                log("HUD LIFECYCLE ERROR %s",error.c_str());
        } else if(refresh_hooks) {
            if(!lua_runtime::execute(base,vm,hud_lifecycle::refresh_source,"bo3_stack/hud_lifecycle_refresh",error))
                log("HUD LIFECYCLE REFRESH ERROR %s",error.c_str());
        }
    };
    const auto install_hud_lifecycle=[&]{ensure_hud_lifecycle(true);};
    if(path=="ui_mp/t6/hud") {
        // Kept on the loading stack: the modules it requires are its tables.
        auto& loading=lua_loading_modules;
        const auto consumers=loading;
        const auto fresh=name && !lua_runtime::module_loaded(vm,name);
        if(fresh)loading.push_back(path);
        const auto depth=loading.size();
        const auto result=require_as_provider(vm,path);
        if(fresh && loading.size()>=depth)loading.resize(depth-1);
        restore_lua_exports(vm,path);
        restore_lua_list_imports(vm,path);
        register_stock_widget_fields(vm,path);
        install_hud_lifecycle();
        fill_stock_tables(vm,path,consumers);
        replay_model_registry(vm);
        return result;
    }
    if(path!="ui/hudinject/hudinject") {
        const auto follow=displaced_widget(path);
        const auto fresh=name && !lua_runtime::module_loaded(vm,name);
        const auto first_load=follow && fresh;
        // Modules being loaded, for the failure trace and stock tables.
        auto& loading=lua_loading_modules;
        const auto consumers=loading;
        if(fresh)loading.push_back(path);
        const auto depth=loading.size();
        note_hud_widget(path);
        // Menus this module's tree defines inside a HUD binding are attributed
        // to its origin after it loaded (and after its own binding, if any).
        std::optional<hud_widget_bindings::MenuOrigin> menu_origin;
        if(fresh && !hud_binds.empty()) {
            const auto key=selection_editor::lua_string(path);
            std::string ignored;
            if(lua_runtime::execute(base,vm,hud_widget_bindings::mark_source(key),"bo3_stack/hud_bind_mark",ignored))
                menu_origin=hud_widget_bindings::menu_origin(hud_binds.back().provider,
                    provider_lua_sources.active_provider(path,provider_ids(snapshot_stack())));
        }
        const auto hud=fresh?begin_hud_bindings(vm,path):false;
        const auto hud_depth=hud_binds.size();
        const auto list_merge=fresh?list_merge_for(path):std::nullopt;
        if(list_merge)track_list_sources(vm,*list_merge);
        // Set when this module's provider differs from its requirer's.
        std::optional<std::optional<std::string>> list_parent;
        if(fresh) {
            const auto selected_mods=snapshot_stack();
            if(selected_mods.size()>=2) {
                const auto ids=provider_ids(selected_mods);
                auto own=list_provider(path,ids);
                auto parent=consumers.empty()?std::nullopt:list_provider(consumers.back(),ids);
                if(own!=parent) {
                    set_list_provider(vm,own,path,false);
                    list_parent=std::move(parent);
                }
            }
        }
        std::optional<int> scoped;
        if(fresh && !lua_menu_source_loading) {
            const auto selected_mods=snapshot_stack();
            if(!selected_mods.empty()) {
                const auto ids=provider_ids(selected_mods);
                std::string unscoped;
                const auto objective=objective_scope_store.plan(path,ids,&unscoped);
                if(!objective && objective_scope_store.handled(path))report_unscoped_objectives(path,unscoped);
                if(const auto storage=storage_scope_plan(path,ids))scoped=require_storage_scoped(vm,*storage,name,objective?&*objective:nullptr);
                else if(objective)scoped=require_objective_scoped(vm,*objective,name);
            }
        }
        const auto result=scoped?*scoped:require_as_provider(vm,path);
        if(list_parent)set_list_provider(vm,*list_parent,path,true);
        // A failed require long-jumps past this frame; trim to this depth.
        if(fresh && loading.size()>=depth)loading.resize(depth-1);
        if(hud && hud_binds.size()>=hud_depth) {
            auto bind=std::move(hud_binds[hud_depth-1]);
            hud_binds.resize(hud_depth-1);
            finish_hud_bindings(vm,bind);
        }
        if(menu_origin) {
            std::string ignored;
            lua_runtime::execute(base,vm,hud_widget_bindings::attribute_source(selection_editor::lua_string(path),*menu_origin),
                "bo3_stack/hud_bind_attribute",ignored);
        }
        if(first_load)follow_displaced_widget(vm,path,*follow);
        restore_lua_exports(vm,path);
        restore_lua_list_imports(vm,path);
        fill_stock_tables(vm,path,consumers);
        if(fresh) {
            const bool added_fields=register_stock_widget_fields(vm,path);
            if(path=="ui_mp/t6/zombie/basezombie" || path=="ui/uieditor/menus/startmenu/startmenu_main")
                ensure_hud_lifecycle(true);
            else if(added_fields)
                ensure_hud_lifecycle(false);
        }
        if(fresh && path==lua_model_registry::module)replay_model_registry(vm);
        if(fresh)link_datasource_aliases(vm);
        if(list_merge)merge_list_sources(vm,*list_merge);
        return result;
    }
    const auto selected=snapshot_stack();
    std::vector<std::shared_ptr<HudModule>> modules;
    {
        std::lock_guard lock(hud_lock);
        for(const auto& m:selected)if(const auto it=hud_modules.find(m.publisher_id);it!=hud_modules.end())modules.push_back(it->second);
    }
    if(modules.size()<2) {
        const auto result=package_require(vm);
        install_hud_lifecycle();
        return result;
    }
    const auto generation=hud_generation.load();
    const auto done=lua_runtime::global(vm,"BO3StackHudGeneration");
    float value{};memcpy(&value,&done.value,4);
    if((done.type&15)==3 && value==static_cast<float>(generation)) {
        *lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};return 1;
    }
    log("HUD combining %zu module providers",modules.size());
    std::string error;
    const auto run=[&](std::string_view code,const char* chunk){return lua_runtime::execute(base,vm,code,chunk,error);};
    bool ok=run(R"lua(
rawset(_G, "BO3StackHudAssembly", {handlers={}, original=CoD.DemoUtility.AddHUDWidgets})
)lua","bo3_stack/hud_begin");
    for(const auto& mod:modules) {
        if(!ok)break;
        const auto chunk="bo3_stack/"+mod->provider+"/hudinject.lua";
        ok=run("CoD.DemoUtility.AddHUDWidgets=BO3StackHudAssembly.original","bo3_stack/hud_reset") && run(mod->bytes,chunk.c_str()) && run(R"lua(
local s=BO3StackHudAssembly
assert(type(CoD.DemoUtility.AddHUDWidgets)=="function", "HUD module did not provide a callback")
table.insert(s.handlers, {callback=CoD.DemoUtility.AddHUDWidgets, class=CoD.HUDInject})
)lua","bo3_stack/hud_capture");
        log("HUD provider=%s executed=%d",mod->provider.c_str(),ok);
    }
    if(ok)ok=run(R"lua(
local handlers=BO3StackHudAssembly.handlers
CoD.DemoUtility.AddHUDWidgets=function(hud, controller)
    for _, handler in ipairs(handlers) do
        local previous=CoD.HUDInject
        CoD.HUDInject=handler.class
        local ok, err=pcall(handler.callback, hud, controller)
        CoD.HUDInject=previous
        if not ok then
            local life=rawget(_G, "BO3StackHudLifecycle")
            if type(life)=="table" and type(life.recordError)=="function" then
                pcall(life.recordError, "HUDInject", err)
            end
        end
    end
end
package.loaded["ui.hudinject.hudinject"]=true
rawset(_G, "BO3StackHudAssembly", nil)
)lua","bo3_stack/hud_finish");
    if(ok)ok=run("rawset(_G, 'BO3StackHudGeneration', "+std::to_string(generation)+")","bo3_stack/hud_generation");
    if(!ok){log("HUD ERROR %s",error.c_str());return package_require(vm);}
    *lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};
    install_hud_lifecycle();
    log("HUD combined successfully");return 1;
}
int path_hook(const char* name,const char* ext,int size,char* out,int type,const char* publisher) {
    if(!name || !ext || size<=0 || !out || type==2 || !stack_logic::safe_resource(std::string(name)+ext)) {
        const auto result=zone_path(name,ext,size,out,type,publisher);
        if(result>0 && out && size>0)release_chunk_hook_for_runtime(out);
        return result;
    }
    if(const auto stream=stack_logic::parse_stream_alias(std::string(name)+ext,stream_provider_ids())) {
        const auto folder=stream_folder(stream->provider);
        const int result=snprintf(out,size,"%s/%s",folder.c_str(),stream->resource.c_str());
        log("STREAM ROUTE %s%s => %s",name,ext,out);
        return result;
    }
    const auto selected=snapshot_stack();
    const auto alias=stack_logic::parse_alias(name,provider_ids(selected));
    const std::string actual=alias?alias->resource:name;
    std::string id=alias?alias->provider:(type==1?current_extra:"");
    if(id.empty() && type==1)id=provider_for(actual+ext,selected);
    if(!id.empty())if(const auto folder=stream_folder(id);!folder.empty()) {
        const int result=snprintf(out,size,"%s/%s%s",folder.c_str(),actual.c_str(),ext);
        log("ROUTE %.63s%.15s => %.259s",name,ext,out);
        release_chunk_hook_for_runtime(out);
        return result;
    }
    for(const auto& m:selected) if(!id.empty() && id==m.publisher_id) {
        const int result=snprintf(out,size,"%s/%s%s",m.zone_directory,actual.c_str(),ext);
        log("ROUTE %.63s%.15s => %.259s",name,ext,out);
        release_chunk_hook_for_runtime(out);
        return result;
    }
    const auto result=zone_path(name,ext,size,out,type,publisher);
    log("PATH %.63s%.15s type=%d publisher=%.31s => %.259s",name,ext,type,publisher?publisher:"",out);
    if(result>0)release_chunk_hook_for_runtime(out);
    return result;
}

struct HookSpec { uintptr_t rva; const char* bytes; size_t length; void* hook; void** original; };
// DB's promotion pass can swap stashed revisions into active headers after a
// load batch's last stream reindex; the promoted images and meshes then hold
// no XPAK locations. A promotion marks a reindex pending, and the next settled
// frontend frame runs the engine's reindex sequence, never alongside a zone
// load's own reindex (stream_reindex.hpp).
using PromoteAssets=void(*)();
PromoteAssets promote_assets;
void(*material_dirty_sort)(){};
std::atomic<bool> stream_reindex_ready{},stream_reindex_pending{};
std::atomic<unsigned> stream_reindex_runs{},stream_reindex_deferrals{};
struct StreamReindexSequence {
    void(*begin)(); void(*lock)(void*); bool(*busy)(); void(*sleep)(int); void(*reindex)(); void(*unlock)(void*);
    void(*after)(); void(*end)();
    void* const* lock_object; const volatile long* sections; const volatile int* pending_zones;
} stream_reindex_sequence;
void promote_assets_hook() {
    promote_assets();
    if(material_dirty_sort)material_dirty_sort();
    if(stream_reindex_ready.load(std::memory_order_acquire))stream_reindex_pending.store(true,std::memory_order_release);
}
void run_stream_reindex() {
    if(!stream_reindex_ready.load(std::memory_order_acquire) || !stream_reindex_pending.load(std::memory_order_acquire))return;
    const auto& s=stream_reindex_sequence;
    const auto defer=[] {
        const auto n=++stream_reindex_deferrals;
        if(!(n&(n-1)))log("STREAM REINDEX deferred: a zone load is queued or running (count=%u)",n);
    };
    // Cheap test first so a running load does not block this frame on its lock.
    if(*s.pending_zones || *s.sections)return defer();
    const auto start=GetTickCount64();
    s.begin();s.lock(*s.lock_object);
    // Holding the lock, only this thread's section may be open: a zone load's
    // DB thread reindexes after unlocking but before closing its section.
    const bool idle=*s.sections==1 && !*s.pending_zones;
    if(idle) {
        stream_reindex_pending.store(false,std::memory_order_release);
        while(s.busy())s.sleep(1);
        s.reindex();
    }
    s.unlock(*s.lock_object);s.after();s.end();
    if(!idle)return defer();
    const auto runs=++stream_reindex_runs;
    if(runs<=16 || !(runs&(runs-1)))log("STREAM REINDEX after promotion run=%u ms=%llu",runs,GetTickCount64()-start);
}
// Weapon registry. Packed weapon values hold the registry index in 9 bits, so
// natively 511 weapons (plus "none") fit; registering past that silently
// overwrote live weapons (#5). The guard turns that into a clear load error,
// and the optional expansion raises the limit to 65,534.
using RegisterWeapon=unsigned(*)(const void*,unsigned,int,bool);
RegisterWeapon register_weapon;
unsigned* registered_weapon_count;
weapon_registry::Header** registered_weapons;
using ClearWeapons=void(*)();
ClearWeapons clear_weapons;
weapon_expansion::State expanded_weapons;
using ResetBgCache=void(*)(int);
ResetBgCache reset_bg_cache;
menu_capacity::State expanded_menus;
bg_cache_capacity::State expanded_bg_cache;
fx_capacity::State expanded_fx;
void reset_bg_cache_hook(int bank) {
    if(expanded_weapons.active && bank>=0 && bank<2)
        memset(expanded_weapons.flags(static_cast<unsigned>(bank)),0,weapon_expansion::slots*sizeof(unsigned));
    expanded_menus.reset(bank);
    expanded_bg_cache.reset(bank);
    expanded_fx.reset(bank);
    reset_bg_cache(bank);
}
// BG-cache checksum (bank root -> hash). With the fx expansion active, used fx
// rows from 256 on are folded in with the engine's hash on both server and
// client; rows within the native 256 keep the native checksum.
using BgCacheChecksum=uint32_t(*)(uintptr_t);
BgCacheChecksum native_bg_checksum;
using EngineHash=uint32_t(*)(const void*,int,uint32_t);
EngineHash engine_hash;
std::atomic<unsigned> fx_checksum_reports{};
uint32_t bg_checksum_hook(uintptr_t root) {
    auto checksum=native_bg_checksum(root);
    if(!wire_protocol_expanded.load(std::memory_order_acquire) || !engine_hash)return checksum;
    const auto bank=expanded_fx.bank_of_root(base,root);
    if(bank<0) {
        if(expanded_fx.active && fx_checksum_reports.fetch_add(1)<4)
            log("FX EXPANSION checksum for unknown root %p kept native",reinterpret_cast<void*>(root));
        return checksum;
    }
    if(expanded_fx.active)
        checksum=fx_capacity::fold(checksum,expanded_fx.rows(unsigned(bank)),[](const void* bytes,int size,uint32_t seed){return engine_hash(bytes,size,seed);});
    const auto layout=network_layout();
    if(layout!="-") {
        const std::string tag="bo3stack:"+layout;
        checksum=engine_hash(tag.data(),static_cast<int>(tag.size()),checksum);
    }
    return checksum;
}
// The weapon expansion widens packed weapon values whatever the demand, so
// every player in a match needs it, and so does the scriptmover network table
// ("s"), the fx expansion ("f", fx indexes in eventParm) and the toplayer
// player-state table ("t"). When Workshop Stack is turned off or has 0 mods
// applied, sync_wire_protocol() switches on-wire instructions and descriptors
// back to stock BO3 ("-") so Public Match and vanilla sessions connect cleanly.
extern std::atomic<bool> scriptmover_ready,toplayer_ready;
std::string network_layout() {
    std::string layout;
    if(expanded_weapons.active)layout+='w';
    if(scriptmover_ready.load(std::memory_order_acquire))layout+='s';
    if(expanded_fx.active)layout+='f';
    if(toplayer_ready.load(std::memory_order_acquire))layout+='t';
    return layout.empty()?"-":layout;
}
bool want_wire_protocol_expanded() {
    if(stack_disabled.load(std::memory_order_acquire))return false;
    std::lock_guard lock(stack_lock);
    seed_locked();
    return !stack.empty() || pending_apply.has_value();
}
void sync_wire_protocol() {
    if(!base || !compatibility_profile || !compatibility_profile->has_steam_capacity_tables)return;
    const bool wanted=want_wire_protocol_expanded();
    const bool current=wire_protocol_expanded.load(std::memory_order_acquire);
    const bool weapons_differ=expanded_weapons.active && expanded_weapons.wire_expanded!=wanted;
    const bool fx_differ=expanded_fx.active && expanded_fx.wire_expanded!=wanted;
    if(current==wanted && !weapons_differ && !fx_differ)return;
    const bool legacy=compatibility_profile==&game_build::legacy;
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto weapon_ranges=expanded_weapons.wire_quiescence_ranges(base,legacy);
    bool switched=false;
    const char* reason="none";
    for(unsigned attempt=0;attempt<16 && !switched;++attempt) {
        if(attempt>0)Sleep(5);
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){reason="pause";continue;}
        if(weapons_differ && !threads.outside(weapon_ranges,false)){reason="weapon_quiescence";continue;}
        if(fx_differ && !expanded_fx.quiescent(threads)){reason="fx_quiescence";continue;}
        if(weapons_differ && !expanded_weapons.set_wire_expanded(wanted,read,write)){reason="weapon_wire";break;}
        if(fx_differ && !expanded_fx.set_wire_expanded(wanted,read,write)) {
            if(weapons_differ)expanded_weapons.set_wire_expanded(!wanted,read,write);
            reason="fx_wire";
            break;
        }
        if(scriptmover_ready.load(std::memory_order_acquire) && scriptmover_descriptor) {
            if(wanted) {
                *reinterpret_cast<uint64_t*>(scriptmover_descriptor)=reinterpret_cast<uint64_t>(scriptmover_table.data());
                *reinterpret_cast<int32_t*>(scriptmover_descriptor+8)=static_cast<int32_t>(scriptmover_table.size());
            } else {
                *reinterpret_cast<int32_t*>(scriptmover_descriptor+8)=scriptmover_native_count;
                *reinterpret_cast<uint64_t*>(scriptmover_descriptor)=scriptmover_native_table;
            }
        }
        if(toplayer_ready.load(std::memory_order_acquire) && toplayer_descriptor) {
            if(wanted) {
                *reinterpret_cast<uint64_t*>(toplayer_descriptor)=reinterpret_cast<uint64_t>(toplayer_table.data());
                *reinterpret_cast<int32_t*>(toplayer_descriptor+8)=static_cast<int32_t>(toplayer_table.size());
            } else {
                *reinterpret_cast<int32_t*>(toplayer_descriptor+8)=toplayer_native_count;
                *reinterpret_cast<uint64_t*>(toplayer_descriptor)=toplayer_native_table;
            }
        }
        wire_protocol_expanded.store(wanted,std::memory_order_release);
        switched=true;
    }
    const auto active_layout=wanted?network_layout():std::string("-");
    if(switched)log("WIRE PROTOCOL mode=%s layout=%s",wanted?"expanded":"vanilla",active_layout.c_str());
    else log("WIRE PROTOCOL switch to %s deferred (%s)",wanted?"expanded":"vanilla",reason);
}
// SCRIPT_MENU registration and release, script and LUI forms; (bank, name).
using MenuRegistration=uintptr_t(*)(int,const char*);
MenuRegistration register_menu,unregister_menu,register_lui_menu,unregister_lui_menu;
uintptr_t register_menu_hook(int bank,const char* name) {const auto r=register_menu(bank,name);expanded_menus.mirror(bank);return r;}
uintptr_t unregister_menu_hook(int bank,const char* name) {const auto r=unregister_menu(bank,name);expanded_menus.mirror(bank);return r;}
uintptr_t register_lui_menu_hook(int bank,const char* name) {const auto r=register_lui_menu(bank,name);expanded_menus.mirror(bank);return r;}
uintptr_t unregister_lui_menu_hook(int bank,const char* name) {const auto r=unregister_lui_menu(bank,name);expanded_menus.mirror(bank);return r;}
using FreeHunkAllocation=void(*)(void*,void*);
FreeHunkAllocation free_hunk_allocation;
void free_hunk_allocation_hook(void* hunk,void* allocation) {
    free_hunk_allocation(hunk,expanded_weapons.original_allocation(allocation));
}
void clear_weapons_hook() {
    if(expanded_weapons.active) {
        weapon_registry::clear_full({registered_weapons,weapon_expansion::slots},*registered_weapon_count);
        return;
    }
    if(*registered_weapon_count<weapon_registry::slots-1)return clear_weapons();
    log("WEAPON CLEANUP bounded last_index=%u",*registered_weapon_count);
    weapon_registry::clear_full(std::span<weapon_registry::Header*,weapon_registry::slots>(registered_weapons,weapon_registry::slots),*registered_weapon_count);
}
// The engine names Lua chunks by number; remember which bytes each name
// loaded so an error can name its module and provider.
int(*native_lua_load_buffer)(void*,const void*,const char*,size_t,const char*);
std::mutex lua_chunk_lock;
std::unordered_map<std::string,std::string> lua_chunk_digests;
int lua_load_buffer_hook(void* vm,const void* options,const char* bytes,size_t size,const char* name) {
    if(name && *name>='0' && *name<='9' && bytes && size) {
        const auto digest=build_identity::sha256(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(bytes),size));
        std::lock_guard lock(lua_chunk_lock);
        if(lua_chunk_digests.size()<65536)lua_chunk_digests[name]=digest;
    }
    return native_lua_load_buffer(vm,options,bytes,size,name);
}
// Restores the loader's original entry bytes; the trampoline stays allocated,
// so a call already inside the hook still returns through it.
void release_lua_chunk_hook() {
    static std::atomic<bool> released{false};
    if(!native_lua_load_buffer || released.exchange(true))return;
    const auto status=MH_DisableHook(reinterpret_cast<void*>(base+game_build::addresses.lua_load_buffer));
    log("LUA DIAGNOSTIC chunk-loader hook removed for the selected runtime status=%d",static_cast<int>(status));
}
void describe_lua_chunk(std::string_view message) {
    const auto end=message.find(':');
    if(end==std::string_view::npos || end==0)return;
    const std::string chunk_id(message.substr(0,end));
    std::string digest;
    {
        std::lock_guard lock(lua_chunk_lock);
        const auto found=lua_chunk_digests.find(chunk_id);
        if(found!=lua_chunk_digests.end())digest=found->second;
    }
    if(digest.empty()) {
        // Compiled chunks carry their own (numeric) source name. Cache needle
        // scans across provider_lua_sources by generation so repeated timer
        // errors while hksL_loadbuffer is unhooked never rescan 128 MiB/frame.
        static std::mutex cache_lock;
        static uint64_t cached_generation{};
        static std::unordered_map<std::string,std::vector<std::pair<std::string,std::string>>> chunk_owners_cache;
        const auto generation=provider_lua_sources.generation();
        std::vector<std::pair<std::string,std::string>> owners;
        bool hit=false;
        {
            std::lock_guard guard(cache_lock);
            if(cached_generation!=generation){chunk_owners_cache.clear();cached_generation=generation;}
            if(const auto found=chunk_owners_cache.find(chunk_id);found!=chunk_owners_cache.end()){owners=found->second;hit=true;}
        }
        if(!hit) {
            std::vector<std::string> needles{chunk_id};
            if(chunk_id.find_first_not_of("0123456789")==std::string::npos && chunk_id.size()<=10) {
                const auto value=static_cast<uint32_t>(std::stoull(chunk_id));
                std::string little(4,0),big(4,0);
                for(int i=0;i<4;++i){little[i]=static_cast<char>(value>>(i*8));big[3-i]=static_cast<char>(value>>(i*8));}
                needles.push_back(little);needles.push_back(big);
            }
            owners=provider_lua_sources.containing(needles);
            std::lock_guard guard(cache_lock);
            if(cached_generation==generation && chunk_owners_cache.size()<4096)chunk_owners_cache[chunk_id]=owners;
        }
        for(const auto& [provider,path]:owners)log("LUA ERROR CHUNK %s provider=%s module=%s",chunk_id.c_str(),provider.c_str(),path.c_str());
        if(owners.empty())log("LUA ERROR CHUNK %s not found in provider copies",chunk_id.c_str());
        return;
    }
    const auto owner=provider_lua_sources.by_digest(digest);
    log("LUA ERROR CHUNK %.*s sha256=%s provider=%s module=%s",static_cast<int>(end),message.data(),digest.c_str(),
        owner?owner->first.c_str():"?",owner?owner->second.c_str():"?");
}
// Diagnostic only: engine errors (drops, disconnects, fatals) are logged with
// their message before the engine's own error flow continues unchanged. No
// object with a destructor may live in this frame: a drop long-jumps out.
using GameError=void(*)(const char*,int,int,const char*,...);
GameError native_game_error;
std::atomic<unsigned> game_error_reports{};
// A BG-cache type limit is a per-level demand across every loaded precache
// list. Some limits are network formats (hint strings are one byte per
// entity; fx is 999 at most with the fx expansion), so they cannot grow
// further; log where the demand comes from, per list and per provider of a
// combined mod list, so a user can see which mods to drop.
void log_bg_cache_demand(const char* message) {
    const char* name=strstr(message,"BG_Cache_GetIndexInternal - Exceeded");
    if(name)name=strstr(name,"for type '");
    if(!name)return;
    name+=10;
    const char* end=strchr(name,'\'');
    if(!end || end==name || end-name>=32)return;
    const std::string type_name(name,end);
    uint32_t type=UINT32_MAX;
    const auto types_rva=game_build::addresses.bg_cache_types;
    for(uint32_t i=0;types_rva && i<29 && type==UINT32_MAX;i++) {
        uintptr_t text{};char row[32]{};
        if(read_memory(base+types_rva+i*40,&text,sizeof(text)) && text &&
           read_memory(text,row,sizeof(row)-1) && type_name==row)type=i;
    }
    if(type==UINT32_MAX)return;
    const auto names_of_type=[&](const precache::Record* records,size_t count) {
        std::set<std::string> names;
        for(size_t i=0;i<count;i++) {
            if(records[i].type!=type)continue;
            std::string lowered(records[i].name,strnlen(records[i].name,sizeof(records[i].name)));
            std::transform(lowered.begin(),lowered.end(),lowered.begin(),[](unsigned char c){return static_cast<char>(tolower(c));});
            names.insert(std::move(lowered));
        }
        return names;
    };
    asset_capacity::Pool pool{};
    if(!read_memory(base+game_build::addresses.asset_pools+85*sizeof(pool),&pool,sizeof(pool)) || !pool.original ||
       pool.item_size!=sizeof(precache::Header) || pool.capacity<=0 || pool.capacity>4096)return;
    const auto first=reinterpret_cast<uintptr_t>(pool.original),last=first+uintptr_t(pool.capacity)*pool.item_size;
    std::set<std::string> all,combined;
    std::string lists;
    for(int32_t i=0;i<pool.capacity;i++) {
        precache::Header header{};char list[64]{};
        if(!read_memory(first+uintptr_t(i)*pool.item_size,&header,sizeof(header)))continue;
        const auto text=reinterpret_cast<uintptr_t>(header.name);
        // Free slots link to other slots; live ones name a zone.
        if(!text || (text>=first && text<last) || !header.records || !header.count || header.count>200000 ||
           !read_memory(text,list,sizeof(list)-1) || !list[0])continue;
        std::vector<precache::Record> records(header.count);
        if(!read_memory(reinterpret_cast<uintptr_t>(header.records),records.data(),records.size()*sizeof(precache::Record)))continue;
        const auto names=names_of_type(records.data(),records.size());
        if(names.empty())continue;
        all.insert(names.begin(),names.end());
        char part[96];
        snprintf(part,sizeof(part)," %s=%zu",list,names.size());
        lists+=part;
        if(stack_logic::mod_zone(list))combined.insert(list);
    }
    log("BG CACHE LIMIT type=%s distinct=%zu lists:%s",type_name.c_str(),all.size(),lists.c_str());
    // Each selected provider's own list, and how many entries only it adds.
    std::unique_lock lock(precache_lock,std::try_to_lock);
    if(!lock)return;
    const auto selected=snapshot_stack();
    for(const auto& list:combined) {
        std::vector<std::pair<const WorkshopData*,std::set<std::string>>> providers;
        for(const auto& mod:selected)
            if(const auto found=precache_sources.find({mod.publisher_id,list});found!=precache_sources.end())
                providers.emplace_back(&mod,names_of_type(found->second.data(),found->second.size()));
        for(const auto& [mod,names]:providers) {
            size_t only{};
            for(const auto& entry:names)
                only+=std::none_of(providers.begin(),providers.end(),[&](const auto& other){return other.first!=mod && other.second.contains(entry);});
            log("BG CACHE LIMIT type=%s list=%s provider=%s (%.60s) entries=%zu only_this_mod=%zu",type_name.c_str(),list.c_str(),
                mod->publisher_id,mod->title,names.size(),only);
        }
    }
}
void game_error_hook(const char* file,int line,int code,const char* format,...) {
    char message[1024]{};
    va_list arguments;va_start(arguments,format);
    if(format)vsnprintf(message,sizeof(message),format,arguments);
    va_end(arguments);
    if(game_error_reports.fetch_add(1)<128) {
        log("GAME ERROR code=%d source=%s line=%d %s",code,file?file:"",line,message);
        log_bg_cache_demand(message);
    }
    if(!strcmp(message,"EXE_ERR_BG_CACHE"))note_index_mismatch();
    native_game_error(file,line,code,"%s",message);
}
// Diagnostic only: console errors (script link failures such as unresolved
// externals, which a client VM can report without dropping, and the engine's
// clientfield mismatch report) are logged, bounded, before the engine prints
// them unchanged. Missing-asset lookups (channel 35) are frequent with mods
// and get their own smaller budget so they cannot hide the rest.
using PrintError=void(*)(int,const char*,va_list);
PrintError native_print_error;
std::atomic<unsigned> print_error_reports{},asset_lookup_reports{};
void print_error_hook(int channel,const char* format,va_list arguments) {
    auto& budget=channel==35?asset_lookup_reports:print_error_reports;
    if(format && budget.fetch_add(1)<(channel==35?64u:512u)) {
        char message[4096]{};
        vsnprintf(message,sizeof(message),format,arguments);
        log("CONSOLE ERROR channel=%d %s",channel,message);
    }
    native_print_error(channel,format,arguments);
}
// Temporary diagnostic (identical routine and data on both Steam builds): when the client's
// clientfield checksum differs from the server's, dump both registries' field
// records before the engine disconnects.
uintptr_t(*native_clientfield_check)(int);
std::atomic<unsigned> clientfield_dumps{};
void dump_clientfields(const char* side,uintptr_t registry) {
    using Name=const char*(*)(int);
    const auto name=reinterpret_cast<Name>(base+0x12d7180);
    for(int bank=0;bank<14;++bank) {
        const auto set=registry+bank*0x4018;
        const int count=*reinterpret_cast<const int*>(set+8);
        log("CLIENTFIELD DUMP %s bank=%d count=%d",side,bank,count);
        for(int i=0;i<count && i<2048;++i) {
            const auto field=*reinterpret_cast<const unsigned char* const*>(set+0x10+i*8);
            char bytes[3*24+1]{};
            for(int j=0;j<24;++j)snprintf(bytes+j*3,4,"%02x ",field[0x18+j]);
            const auto id=*reinterpret_cast<const int*>(field+0x18);
            const char* text=id?name(id):nullptr;
            log("CLIENTFIELD %s %d %d %s | %s",side,bank,i,text?text:"?",bytes);
        }
    }
}
uintptr_t clientfield_check_hook(int client_value) {
    const int server_value=*reinterpret_cast<const int*>(base+0x56ba9b0);
    if(client_value!=server_value && clientfield_dumps.fetch_add(1)<2) {
        log("CLIENTFIELD CHECK mismatch client=%08x server=%08x",client_value,server_value);
        const auto block=reinterpret_cast<const uintptr_t*>(__readgsqword(0x58))[*reinterpret_cast<const uint32_t*>(base+0x1a8258e0)];
        dump_clientfields("server",*reinterpret_cast<const uintptr_t*>(base+0xa173a98));
        dump_clientfields("client",*reinterpret_cast<const uintptr_t*>(*reinterpret_cast<const uintptr_t*>(block+0x2f8)+8));
        if(std::unique_lock lock(composition_lock,std::try_to_lock);lock) {
            size_t stale=0;
            for(const auto& item:composition_view) {
                const auto entry=active_script_entry(item.name);
                const bool changed=entry!=item.entry || !entry || entry->header!=item.header || item.header->buffer!=item.buffer;
                const bool composed=entry && entry->header && composition_outputs.contains(static_cast<CompositionHeader*>(entry->header)->buffer);
                if(changed && stale++<64)log("CLIENTFIELD VIEW stale name=%s entry_changed=%d composed_now=%d",item.name.c_str(),entry!=item.entry,composed);
            }
            log("CLIENTFIELD VIEW items=%zu stale=%zu",composition_view.size(),stale);
        } else log("CLIENTFIELD VIEW busy");
    }
    return native_clientfield_check(client_value);
}
// Diagnostic only: protected Lua calls that fail are logged (bounded), so a
// blank or broken menu leaves its Lua error in bo3_stack.log, with the modules
// that were loading on this thread when it was raised.
void sv_frame_hook(int msec) {
    if(deferred_script_drop.is_pending()) {
        Sleep(1);
        return;
    }
    native_sv_frame(msec);
}
void com_frame_try_block_hook() {
    char drop_message[script_terminal_recovery::DeferredDrop::message_capacity];
    if(native_game_error && deferred_script_drop.consume(drop_message,sizeof(drop_message))) {
        log("SCRIPT TERMINAL RECOVERY executing deferred ERR_DROP on main thread: %s",drop_message);
        native_game_error("bo3_stack",0,2,"%s",drop_message);
    }
    if(stream_reindex_pending.load(std::memory_order_relaxed) &&
       mod_load_state && *mod_load_state==0 && mod_assets_busy && !mod_assets_busy())
        run_stream_reindex();
    native_com_frame_try_block();
}
void terminal_error_hook(int instance,const char* message) {
    report_script_error(instance,message,true);
    if(base && (instance==0 || instance==1)) {
        const uint32_t ptr_rva=instance==0?scrvar_expansion::variables_ptr_rva():scrvar_expansion::client_variables_ptr_rva();
        const auto* pool=*reinterpret_cast<const scrvar_expansion::ScrVar* const*>(base+ptr_rva);
        const bool expanded=expanded_scrvars.active.load(std::memory_order_acquire);
        const uint32_t limit=instance==0?
            (expanded?scrvar_expansion::expanded_slots:scrvar_expansion::original_slots):
            (expanded?scrvar_expansion::client_expanded_slots:scrvar_expansion::client_original_slots);
        if(pool) {
            char summary_text[384]{};
            const auto summary=script_terminal_recovery::summarize_pool(pool,limit);
            script_terminal_recovery::format_pool_summary(summary,summary_text,sizeof(summary_text));
            log("SCRVAR TERMINAL SUMMARY instance=%d %s",instance,summary_text);
        }
    }
    if(native_game_error && base) {
        const uint8_t developer=*reinterpret_cast<const uint8_t*>(base+scrvar_expansion::developer_rva());
        if(developer==0) {
            const bool fatal_client=(instance==1 && *reinterpret_cast<const int32_t*>(base+scrvar_expansion::setjmp_depth_rva()+4)<0);
            if(instance==0 || fatal_client) {
                if(script_terminal_recovery_ready.load(std::memory_order_acquire) &&
                   native_sys_is_main_thread && !native_sys_is_main_thread()) {
                    deferred_script_drop.record(instance,message);
                    if(instance==0)
                        *reinterpret_cast<uint8_t*>(base+scrvar_expansion::block_execution_rva())=1;
                    void* const jb=script_terminal_recovery::active_tls_jmp_buf(native_tls_get);
                    if(jb && native_longjmp && native_unwind_scoped_cs) {
                        log("SCRIPT TERMINAL RECOVERY unwinding server/worker thread via TLS jmp_buf=%p (instance=%d)",jb,instance);
                        native_unwind_scoped_cs();
                        native_longjmp(jb,script_terminal_recovery::longjmp_error_status);
                    }
                    log("SCRIPT TERMINAL RECOVERY deferred ERR_DROP to main thread without TLS jmp_buf (instance=%d)",instance);
                } else {
                    native_game_error("bo3_stack",0,2,"Script terminal error (instance %d): %s",instance,message?message:"<null>");
                }
            }
        }
    }
    native_terminal_error(instance,message);
}
int(*native_lua_pcall)(void*,int,int,int);
std::atomic<unsigned> lua_error_reports{};
std::mutex lua_error_lock;
log_limits::RepeatThrottle lua_error_repeats(8,1024);
__declspec(noinline) void record_lua_failure(void* vm,int result,void* caller) {
    const auto read=[](uintptr_t address,void* destination,size_t size) {
        SIZE_T copied{};
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),destination,size,&copied) && copied==size;
    };
    const auto error=lua_errors::capture(result,reinterpret_cast<uintptr_t>(vm),read);
    if(error.kind==lua_errors::Kind::string)
    {
        const std::string_view msg(error.message.data(),error.length);
        const uint64_t err_key=log_limits::value_free_key(msg,reinterpret_cast<uintptr_t>(caller));
        log_limits::RepeatThrottle::Result repeat;
        {
            std::lock_guard lock(lua_error_lock);
            repeat=lua_error_repeats.record(err_key);
        }
        if(repeat.decision==log_limits::RepeatThrottle::Decision::skip) {
            lua_loading_modules.clear();
            return;
        }
        if(repeat.decision==log_limits::RepeatThrottle::Decision::summarize) {
            log("LUA ERROR repeated %llu times caller=%p %.*s",static_cast<unsigned long long>(repeat.count),caller,static_cast<int>(error.length),error.message.data());
            lua_loading_modules.clear();
            return;
        }
        if(lua_error_reports.fetch_add(1)>=256) {
            lua_loading_modules.clear();
            return;
        }
        log_batch=true;
        log("LUA ERROR status=%d caller=%p truncated=%d %.*s",result,caller,error.truncated,static_cast<int>(error.length),error.message.data());
        if(!lua_loading_modules.empty()) {
            std::string chain;
            for(size_t i=lua_loading_modules.size();i-->0 && lua_loading_modules.size()-i<=4;)chain+=(chain.empty()?"":" < ")+lua_loading_modules[i];
            log("LUA ERROR loading %s",chain.c_str());
            // The error unwound these loads past their require frames.
            lua_loading_modules.clear();
        }
        describe_lua_chunk(msg);
        log_batch=false;
        flush_log();
    }
    else if(lua_error_reports.fetch_add(1)<256)
        log("LUA ERROR status=%d caller=%p object=%u capture=%d",result,caller,error.object_type,static_cast<int>(error.kind));
}
int lua_pcall_hook(void* vm,int arguments,int results,int error_function) {
    const auto caller=_ReturnAddress();
    const auto result=native_lua_pcall(vm,arguments,results,error_function);
    if(result && lua_error_reports.load(std::memory_order_relaxed)<256)record_lua_failure(vm,result,caller);
    return result;
}
unsigned register_weapon_hook(const void* weapon,unsigned index,int mode,bool register_configstring) {
    const bool wide_weapons=expanded_weapons.active && wire_protocol_expanded.load(std::memory_order_acquire);
    const unsigned limit=wide_weapons?weapon_expansion::undefined:weapon_registry::slots;
    if(index>=limit) {
        // The caller increments this before registration. Undo only the exact
        // first overflowing increment; all preceding registered slots remain.
        if(index==limit && *registered_weapon_count==index)--*registered_weapon_count;
        const auto name=weapon?*static_cast<const char* const*>(weapon):nullptr;
        log("WEAPON LIMIT index=%u limit=%u name=%.240s",index,limit,name?name:"<null>");
        load_error(wide_weapons?
            "This mod stack exceeds the expanded 65534 usable weapon slots. Weapons and their alternate/dual-wield variants share these slots. Remove a weapon pack, then retry.":
            "This mod stack exceeds BO3's 511 usable weapon slots. The expanded weapon limit was not available in this session (see bo3_stack.log). Remove a weapon pack, then retry.");
        return 0;
    }
    return register_weapon(weapon,index,mode,register_configstring);
}
// The thread parked in BO3Stack_Initialize while startup runs (BO3's main
// thread). Its live stack keeps whatever its earlier calls left there.
std::atomic<DWORD> initialize_thread{};
// Set when startup could not pause BO3 outside the weapon code and tables;
// the per-frame frontend check retries then, with BO3's main thread running.
std::atomic<bool> weapon_retry_pending{false};
unsigned weapon_retry_attempts{};
ULONGLONG weapon_retry_at{};
enum class WeaponPass {ready,transient,refused};
// One paused attempt. Logging waits until every thread is resumed.
WeaponPass weapon_expansion_pass(const char*& last) {
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    DWORD rejected_thread{};const char* rejected_source="none";uintptr_t rejected_address{},rejected_location{};
    WeaponPass result=WeaponPass::transient;
    {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_weapons.auxiliary.quiescent(threads)) {
            last="quiescence";
            rejected_thread=threads.rejected_thread;rejected_source=threads.rejected_source;
            rejected_address=threads.rejected_address;rejected_location=threads.rejected_location;
        }
        else if(!expanded_weapons.capture(base)){last="native layout";result=WeaponPass::refused;}
        else if(!expanded_weapons.transaction.apply(expanded_weapons.edits,read,write)){last="patch";result=WeaponPass::refused;}
        else {
            registered_weapons=reinterpret_cast<weapon_registry::Header**>(expanded_weapons.tables());
            expanded_weapons.activate(base);
            result=WeaponPass::ready;
        }
    }
    if(result==WeaponPass::ready)
        log("WEAPON EXPANSION ready usable=65534 instructions=%zu far_storage=%p near_tables=%p bytes=%zu",
            expanded_weapons.edits.size(),expanded_weapons.storage,expanded_weapons.near_tables,weapon_expansion::storage_size);
    else if(!strcmp(last,"native layout"))
        log("WEAPON EXPANSION capture refused: %s at %x",expanded_weapons.failure?expanded_weapons.failure:"unknown",expanded_weapons.failed_rva);
    else if(!strcmp(last,"patch"))
        log("WEAPON EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_weapons.transaction.error),
            expanded_weapons.transaction.failed_rva,expanded_weapons.transaction.rollback_ok);
    else if(rejected_thread) {
        // Kept for the timeout report: the last rejection only.
        static thread_local char detail[160];
        const bool image=rejected_address>=base && rejected_address<base+0x20000000;
        snprintf(detail,sizeof(detail),"quiescence: thread %lu%s %s %s%llx at %llx",rejected_thread,
            rejected_thread==initialize_thread.load()?" (waiting in BO3Stack_Initialize)":"",rejected_source,image?"rva ":"",
            static_cast<unsigned long long>(image?rejected_address-base:rejected_address),static_cast<unsigned long long>(rejected_location));
        last=detail;
    }
    return result;
}
// Optional capacity component, like the sound expansion: any refusal keeps
// the native registry and the 511-weapon guard; startup always continues.
void activate_weapon_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_weapons.prepare(base,legacy)) {
            log("WEAPON EXPANSION unavailable: %s; native 511 usable weapons kept",expanded_weapons.failure?expanded_weapons.failure:"prepare failed");
            return;
        }
    } catch(const std::exception& error) {log("WEAPON EXPANSION unavailable: %s; native 511 usable weapons kept",error.what());return;}
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        const auto result=weapon_expansion_pass(last);
        if(result==WeaponPass::ready)return;
        if(result==WeaponPass::refused)break;
        Sleep(10);
    }
    if(!strcmp(last,"native layout") || !strcmp(last,"patch")) {
        log("WEAPON EXPANSION unavailable (%s); native 511 usable weapons kept",last);
        return;
    }
    // A stale pointer in a parked thread's stack does not change while that
    // thread waits for this startup to finish. Retry from the frontend.
    log("WEAPON EXPANSION deferred (%s); retrying at the next idle frontend frame",last);
    weapon_retry_at=GetTickCount64();
    weapon_retry_pending.store(true,std::memory_order_release);
}
// Main thread, BO3's per-frame mod check, frontend idle only: no weapon is
// being registered and no level is loaded. One paused attempt per call.
void retry_weapon_expansion() {
    const auto now=GetTickCount64();
    if(now<weapon_retry_at)return;
    const char* last="none";
    const auto result=weapon_expansion_pass(last);
    ++weapon_retry_attempts;
    if(result==WeaponPass::ready) {
        weapon_retry_pending.store(false);
        log("WEAPON EXPANSION ready after %u frontend retries",weapon_retry_attempts);
        return;
    }
    if(result==WeaponPass::refused || weapon_retry_attempts>=120) {
        weapon_retry_pending.store(false);
        log("WEAPON EXPANSION unavailable (%s) after %u frontend retries; native 511 usable weapons kept",last,weapon_retry_attempts);
        return;
    }
    weapon_retry_at=now+250;
}
// Optional: 127 script-menu IDs per instance instead of 63. Its rows are reset
// through the BG-cache reset hook, so it runs only when that hook is active.
void activate_menu_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_menus.prepare(base,legacy)) {
            log("MENU EXPANSION unavailable: %s; native 63 menus kept",expanded_menus.failure?expanded_menus.failure:"prepare failed");
            return;
        }
    } catch(const std::exception& error) {log("MENU EXPANSION unavailable: %s; native 63 menus kept",error.what());return;}
    auto read=[&](uintptr_t rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_menus.quiescent(threads)){last="quiescence";}
        else if(!expanded_menus.capture(read)){last="native code changed by another runtime";break;}
        else if(!expanded_menus.transaction.apply(expanded_menus.edits,read,write)) {
            last="patch";
            log("MENU EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_menus.transaction.error),
                expanded_menus.transaction.failed_rva,expanded_menus.transaction.rollback_ok);
            break;
        } else {
            expanded_menus.active=true;
            log("MENU EXPANSION ready usable=%u per instance instructions=%zu far_storage=%p",menu_capacity::slots-1,
                expanded_menus.edits.size(),expanded_menus.storage);
            return;
        }
        Sleep(10);
    }
    log("MENU EXPANSION unavailable (%s); native 63 menus kept",last);
}
// Optional: 8,192 client FX rows per instance instead of 1,024 (fatal on
// Shadows of Evil with several large mods). Trigger (hint), localized and
// debug strings keep their native rows, counts and config strings: moving
// them left interaction prompts blank (GitHub #22), hint indexes are stored in
// one byte per entity, and the rows are part of the network checksum (#21).
// Its rows are reset through the BG-cache reset hook, so it runs only when
// that hook is active. Any refusal keeps the native tables.
void activate_bg_cache_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_bg_cache.prepare(base,legacy)) {
            log("BG CACHE EXPANSION unavailable: near storage could not be prepared; native capacity kept");
            return;
        }
    } catch(const std::exception& error) {log("BG CACHE EXPANSION unavailable: %s; native capacity kept",error.what());return;}
    auto read=[&](uintptr_t rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_bg_cache.quiescent(threads)){last="quiescence";}
        else if(!expanded_bg_cache.capture(read)){last="native code changed by another runtime";break;}
        else if(!expanded_bg_cache.transaction.apply(expanded_bg_cache.edits,read,write)) {
            last="patch";
            log("BG CACHE EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_bg_cache.transaction.error),
                expanded_bg_cache.transaction.failed_rva,expanded_bg_cache.transaction.rollback_ok);
            break;
        } else {
            expanded_bg_cache.active=true;
            log("BG CACHE EXPANSION ready client_fx=%u instructions=%zu storage=%p (string categories native)",
                bg_cache_capacity::client_fx_slots-1,expanded_bg_cache.edits.size(),expanded_bg_cache.storage);
            return;
        }
        Sleep(10);
    }
    log("BG CACHE EXPANSION unavailable (%s); native capacity kept",last);
}
// Optional: 999 networked fx per level instead of 255 (custom maps with
// several mods; see fx_capacity.hpp). Needs the checksum hook, the reset hook
// and the three fx network tables sending eventParm exactly as inspected. Any
// refusal keeps the native 256 rows and the native fx network fields.
void activate_fx_expansion() {
    using fx_capacity::NetField;
    const auto table=[](uint32_t type,const char* expected,std::vector<NetField>& fields) {
        const auto descriptor=base+scriptmover_capacity::descriptors_rva+size_t(type)*scriptmover_capacity::descriptor_stride;
        uint64_t address{},name{};int32_t count{};
        if(!read_memory(descriptor,&address,8) || !read_memory(descriptor+8,&count,4) || !read_memory(descriptor+0x30,&name,8) ||
           game_string(name)!=expected || count<=0 || count>1024 || !address)return false;
        fields.resize(static_cast<size_t>(count));
        return read_memory(address,fields.data(),fields.size()*sizeof(NetField));
    };
    std::vector<NetField> fx,loop,event;
    if(!table(8,"fxStateFields",fx) || !table(9,"loopFxEntityStateFields",loop) || !table(24,"eventEntityStateFields",event) ||
       !fx_capacity::sends_event_parm(fx) || !fx_capacity::sends_event_parm(loop) || !fx_capacity::sends_event_parm(event)) {
        log("FX EXPANSION unavailable: the fx network tables changed; native 255 fx kept");
        return;
    }
    try {
        if(!expanded_fx.prepare(base)) {
            log("FX EXPANSION unavailable: near storage could not be prepared; native 255 fx kept");
            return;
        }
    } catch(const std::exception& error) {log("FX EXPANSION unavailable: %s; native 255 fx kept",error.what());return;}
    auto read=[&](uintptr_t rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_fx.quiescent(threads)){last="quiescence";}
        else if(!expanded_fx.capture(read)){last="native code changed by another runtime";break;}
        else if(!expanded_fx.transaction.apply(expanded_fx.edits,read,write)) {
            last="patch";
            log("FX EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_fx.transaction.error),
                expanded_fx.transaction.failed_rva,expanded_fx.transaction.rollback_ok);
            break;
        } else {
            expanded_fx.active=true;
            log("FX EXPANSION ready fx=%u instructions=%zu storage=%p (indexes in eventParm)",fx_capacity::slots-1,
                expanded_fx.edits.size(),expanded_fx.storage);
            return;
        }
        Sleep(10);
    }
    log("FX EXPANSION unavailable (%s); native 255 fx kept",last);
}
// Optional: growing sound-allocation rows, plus owned aligned overflow blocks
// when a sound bank does not fit BO3's fixed sound heap (zm_zod's .sabl needs
// more than the free heap with several mods). Existing heap pointers and
// counters stay valid; blocks are released by exact pointer on unload.
sound_allocation::State expanded_sound_allocations;
void sound_heap_report(const char* action,const char* name,size_t bytes,size_t owned) {
    log("SOUND HEAP OVERFLOW %s bytes=%zu owned=%zu name=%.240s",action,bytes,owned,name?name:"");
}
void activate_sound_allocation_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        expanded_sound_allocations.heap.report=&sound_heap_report;
        if(!expanded_sound_allocations.prepare(base,legacy)) {
            log("SOUND ALLOCATION EXPANSION unavailable: storage or near code could not be prepared; native heap kept");
            return;
        }
    } catch(const std::exception& error) {log("SOUND ALLOCATION EXPANSION unavailable: %s; native heap kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_sound_allocations.quiescent(threads)){last="quiescence";}
        else if(!expanded_sound_allocations.apply(read,write)) {
            last=expanded_sound_allocations.failed_guard?"native code changed":"patch";
            log("SOUND ALLOCATION EXPANSION refused signature_rva=%x error=%d rva=%x rollback_ok=%d",expanded_sound_allocations.failed_guard,
                static_cast<int>(expanded_sound_allocations.transaction.error),expanded_sound_allocations.transaction.failed_rva,
                expanded_sound_allocations.transaction.rollback_ok);
            break;
        } else {
            log("SOUND ALLOCATION EXPANSION ready instructions=%zu original_rows=%u maximum_rows=%u heap_overflow=1",
                expanded_sound_allocations.edits.size(),sound_allocation::original_rows,sound_allocation::maximum_rows);
            return;
        }
        Sleep(10);
    }
    log("SOUND ALLOCATION EXPANSION unavailable (%s); native heap kept",last);
}
// Optional: up to 65,535 materials. The material routines' full signatures
// include instructions other capacity components already own (weapon masks in
// the graphics code); those are presented as their original bytes, and only
// while each edit is still demonstrably ours. Runs after the other patching
// components so no earlier guard sees a material edit.
void activate_material_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_materials.prepare(base,legacy,
            {reinterpret_cast<unsigned char*>(base+material_capacity::pool_rva),size_t{material_capacity::original_slots}*material_capacity::header_size},
            {reinterpret_cast<const uint32_t*>(base+material_capacity::distance_rva),material_capacity::original_slots})) {
            log("MATERIAL EXPANSION unavailable: storage or near code could not be prepared; native %u kept",material_capacity::original_slots);
            return;
        }
    } catch(const std::exception& error) {log("MATERIAL EXPANSION unavailable: %s; native %u kept",error.what(),material_capacity::original_slots);return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("MATERIAL EXPANSION unavailable: %s; native %u kept",capacity_guard_read::conflict(pair).c_str(),material_capacity::original_slots);
            return;
        }
    }
    auto material_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,manifests,read);
    };
    // Diagnostic: with debug_materials_extended_first next to this DLL,
    // ordinary loads use extended material IDs. Checked before pausing threads.
    std::wstring self(32768,L'\0');std::error_code missing;
    const auto self_len=GetModuleFileNameW(module,self.data(),static_cast<DWORD>(self.size()));
    const bool debug_front=self_len && self_len<self.size() && (self.resize(self_len),
        std::filesystem::exists(win_paths::extended(std::filesystem::path(self).parent_path()/L"debug_materials_extended_first"),missing));
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        bool front=false;
        {
            native_compat::PausedThreads threads;
            if(!threads.pause(true)){last="pause";}
            else if(!expanded_materials.quiescent(threads)){last="quiescence";}
            else if(!expanded_materials.apply(material_read,read,write)) {
                last=expanded_materials.failed_guard?"native code changed":"patch";
                log("MATERIAL EXPANSION refused signature_rva=%x error=%d rva=%x rollback_ok=%d",expanded_materials.failed_guard,
                    static_cast<int>(expanded_materials.transaction.error),expanded_materials.transaction.failed_rva,
                    expanded_materials.transaction.rollback_ok);
                break;
            } else {
                last="ready";
                if(debug_front)front=expanded_materials.storage.grow_front(
                    reinterpret_cast<asset_capacity::Pool*>(base+game_build::addresses.asset_pools)[6],
                    material_capacity::maximum_slots-material_capacity::original_slots);
            }
        }
        if(!strcmp(last,"ready")) {
            if(debug_front)log("MATERIAL EXPANSION debug: extended IDs used first=%d capacity=%u",front?1:0,expanded_materials.storage.capacity());
            log("MATERIAL EXPANSION ready instructions=%zu original_slots=%u maximum_slots=%u",expanded_materials.edits.size(),
                material_capacity::original_slots,material_capacity::maximum_slots);
            return;
        }
        Sleep(10);
    }
    log("MATERIAL EXPANSION unavailable (%s); native %u kept",last,material_capacity::original_slots);
}
// Optional engine correction: streamed images left with no parts by missing
// XPAK data are no longer requested (see empty_image_requests.hpp). Guards
// cover each complete native routine with a site; other components' owned edits
// are presented as their original bytes.
empty_image::State empty_images;
void activate_empty_image_requests(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!empty_images.prepare(base,legacy)){log("EMPTY IMAGES unavailable: near code could not be prepared; native requests kept");return;}
    } catch(const std::exception& error) {log("EMPTY IMAGES unavailable: %s; native requests kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("EMPTY IMAGES unavailable: %s; native requests kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,manifests,read);
    };
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!empty_images.quiescent(threads)){last="quiescence";}
        else if(!empty_images.apply(guard_read,read,write)) {
            last=empty_images.failed_guard?"native code changed":"patch";
            log("EMPTY IMAGES refused guard=%x error=%d rva=%x rollback_ok=%d",empty_images.failed_guard,
                static_cast<int>(empty_images.transaction.error),empty_images.transaction.failed_rva,empty_images.transaction.rollback_ok);
            break;
        } else {
            log("EMPTY IMAGES ready instructions=%zu",empty_images.edits.size());
            return;
        }
        Sleep(10);
    }
    log("EMPTY IMAGES unavailable (%s); native requests kept",last);
}
// Optional engine correction: the XPAK reindex's temporary candidate list
// moves to owned rows sized for the expanded image and mesh pools, so a large
// stack's candidates no longer overrun the reindex's file controls (see
// xpak_candidates.hpp). The guard covers the complete reindex routine.
xpak_candidates::State xpak_candidate_rows;
void activate_xpak_candidates(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!xpak_candidate_rows.prepare(base,legacy)){log("XPAK CANDIDATES unavailable: owned rows or near code could not be prepared; native list kept");return;}
    } catch(const std::exception& error) {log("XPAK CANDIDATES unavailable: %s; native list kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("XPAK CANDIDATES unavailable: %s; native list kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,manifests,read);
    };
    auto absolute=[&](uintptr_t address,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),out,size,&count) && count==size;};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!xpak_candidate_rows.idle(absolute)){last="reindex running";}
        else if(!xpak_candidate_rows.quiescent(threads)){last="quiescence";}
        else if(!xpak_candidate_rows.apply(guard_read,read,write)) {
            last=xpak_candidate_rows.failed_guard?"native code changed":"patch";
            log("XPAK CANDIDATES refused guard=%x error=%d rva=%x rollback_ok=%d",xpak_candidate_rows.failed_guard,
                static_cast<int>(xpak_candidate_rows.transaction.error),xpak_candidate_rows.transaction.failed_rva,xpak_candidate_rows.transaction.rollback_ok);
            break;
        } else {
            log("XPAK CANDIDATES ready rows=%u->%u instructions=%zu",xpak_candidates::original_rows,xpak_candidates::maximum_rows,
                xpak_candidate_rows.edits.size());
            return;
        }
        Sleep(10);
    }
    log("XPAK CANDIDATES unavailable (%s); native list kept",last);
}
// Optional engine correction: same-named zone infos (every mod's core_mod /
// zm_mod) share one slot of the native 65-entry zone-info table instead of
// leaking one per displaced duplicate (see zone_info_table.hpp). Guards cover
// both hooked routines and the native table routines.
zone_info::State zone_infos;
void activate_zone_info_table(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!zone_infos.prepare(base,legacy)){log("ZONE INFO unavailable: near code could not be prepared; native table kept");return;}
    } catch(const std::exception& error) {log("ZONE INFO unavailable: %s; native table kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},
        capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{zone_infos.edits,&zone_infos.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("ZONE INFO unavailable: %s; native table kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,manifests,read);
    };
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!zone_infos.quiescent(threads)){last="quiescence";}
        else if(!zone_infos.apply(guard_read,read,write)) {
            last=zone_infos.failed_guard?"native code changed":"patch";
            log("ZONE INFO refused guard=%x error=%d rva=%x rollback_ok=%d",zone_infos.failed_guard,
                static_cast<int>(zone_infos.transaction.error),zone_infos.transaction.failed_rva,zone_infos.transaction.rollback_ok);
            break;
        } else {
            size_t used{};
            for(size_t i=0;i<zone_info::slots;++i)if(zone_infos.table[i])++used;
            log("ZONE INFO ready slots=%zu/%zu",used,zone_info::slots);
            return;
        }
        Sleep(10);
    }
    log("ZONE INFO unavailable (%s); native table kept",last);
}
// Optional engine correction: the asset collector that runs after each zone
// unload also marks the references of stashed (overridden) revisions, so an
// asset only a stashed revision uses is not freed under it (see
// stash_marks.hpp). Guards cover the collector, Mark_XAsset and the reference
// callback's lookup.
stash_marks::State stash_mark_pass;
void activate_stash_marks(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!stash_mark_pass.prepare(base,legacy)){log("STASH MARKS unavailable: near code could not be prepared; native mark pass kept");return;}
    } catch(const std::exception& error) {log("STASH MARKS unavailable: %s; native mark pass kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},
        capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction},
        capacity_guard_read::Manifest{zone_infos.edits,&zone_infos.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{stash_mark_pass.edits,&stash_mark_pass.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("STASH MARKS unavailable: %s; native mark pass kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,manifests,read);
    };
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!stash_mark_pass.quiescent(threads)){last="quiescence";}
        else if(!stash_mark_pass.apply(guard_read,read,write)) {
            last=stash_mark_pass.failed_guard?"native code changed":"patch";
            log("STASH MARKS refused guard=%x error=%d rva=%x rollback_ok=%d",stash_mark_pass.failed_guard,
                static_cast<int>(stash_mark_pass.transaction.error),stash_mark_pass.transaction.failed_rva,stash_mark_pass.transaction.rollback_ok);
            break;
        } else {
            log("STASH MARKS ready");
            return;
        }
        Sleep(10);
    }
    log("STASH MARKS unavailable (%s); native mark pass kept",last);
}
// Optional: names of the database's fallback (default) assets live in owned
// storage instead of the script-string table (see asset_name_lifetime.hpp).
// Each request for an asset no loaded zone has creates one fallback entry, and
// the native code interns its name as a script string (user 4). A large stack
// asks for tens of thousands of missing assets (other modes' cosmetics, other
// mods' references), filling the finite 65,535-entry table: "exceeded maximum
// number of script strings". Owned names are released after the native
// collector, once a complete walk of active and stashed entries no longer
// references them; an incomplete walk keeps everything.
asset_name_lifetime::State database_names;
asset_name_storage::Store database_name_storage;
const char* retain_database_name(const char* name,const AssetEntry* entry) noexcept {
    // No C++ lock or destructor scope stays open across the native fallback,
    // which may raise an engine error through longjmp.
    const auto retain=[&]() -> const char* {
        asset_name_lifetime::Entry header{};
        if(!database_names.active || !read_memory(reinterpret_cast<uintptr_t>(entry),&header,sizeof(header)) ||
            !database_names.accessors.eligible(base,header.type,read_memory))return nullptr;
        char text[4096]{};
        size_t used=0;
        while(used<sizeof(text)) {
            const auto at=reinterpret_cast<uintptr_t>(name)+used;
            const auto count=std::min<size_t>({64,sizeof(text)-used,4096-(at&4095)});
            if(!read_memory(at,text+used,count))return nullptr;
            if(const auto end=static_cast<const char*>(memchr(text+used,0,count)))
                return database_name_storage.intern(std::string_view(text,static_cast<size_t>(end-text)));
            used+=count;
        }
        return nullptr;
    };
    if(const auto owned=retain())return owned;
    // The original call pair: SL_GetStringOfSize(name, user 4, type 8), then its text.
    const auto id=reinterpret_cast<unsigned(*)(const char*,unsigned,int)>(base+0x12d7b40)(name,4,8);
    return reinterpret_cast<const char*(*)(unsigned)>(base+0x12d7180)(id);
}
void collect_database_names() noexcept {
    if(!database_names.active)return;
    size_t released{},remaining{};
    const auto okay=database_name_storage.collect([&](const auto& mark) {
        uint32_t allocated{};
        const auto slots=expanded_entries.storage.base()?expanded_entries.storage.slots():asset_entry_storage::native_slots;
        if(!read_memory(base+asset_entry_expansion::allocated_rva,&allocated,sizeof(allocated)) || allocated>=slots)return false;
        return asset_name_lifetime::enumerate(base,allocated,database_names.accessors,asset_entry_address,read_memory,mark);
    },released,remaining);
    if(released || !okay)log("ASSET NAMES native sweep complete=%d released=%zu retained=%zu",okay,released,remaining);
}
void activate_asset_names(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!database_names.prepare(base,legacy,reinterpret_cast<uintptr_t>(&retain_database_name),
            reinterpret_cast<uintptr_t>(&collect_database_names))) {
            log("ASSET NAMES unavailable: near code could not be prepared; native script-string names kept");return;
        }
    } catch(const std::exception& error) {log("ASSET NAMES unavailable: %s; native script-string names kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){return read_memory(base+rva,out,size);};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    // The collector also carries the stash-mark edit; every other component's
    // owned edits are presented as their original bytes to these guards.
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},
        capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction},
        capacity_guard_read::Manifest{zone_infos.edits,&zone_infos.transaction},
        capacity_guard_read::Manifest{stash_mark_pass.edits,&stash_mark_pass.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{database_names.edits,&database_names.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("ASSET NAMES unavailable: %s; native script-string names kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](unsigned rva,void* out,size_t size) {
        return capacity_guard_read::original(rva,out,size,manifests,read);
    };
    if(!database_names.supported(guard_read) || !database_names.accessors.capture(base,read_memory)) {
        log("ASSET NAMES unavailable: native code differs at rva=%x; native script-string names kept",database_names.failed_rva);
        return;
    }
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    bool refused=false,ready=false;
    while(GetTickCount64()<deadline && !refused && !ready) {
        {
            // Nothing logs while threads are paused.
            native_compat::PausedThreads threads;
            if(!threads.pause(true)){last="pause";}
            else if(!database_names.quiescent(threads)){last="quiescence";}
            else if(!database_names.supported(guard_read) || !database_names.accessors.matches(base,read_memory)) {
                last="native code changed";refused=true;
            } else if(!database_names.transaction.apply(database_names.edits,read,write)) {
                last="patch";refused=true;
            } else {
                database_names.active=true;ready=true;
            }
        }
        if(!refused && !ready)Sleep(10);
    }
    if(ready) {
        log("ASSET NAMES ready: fallback asset names use owned storage; native collection and script IDs kept");
        return;
    }
    if(refused)log("ASSET NAMES refused (%s) guard=%x error=%d rva=%x rollback_ok=%d",last,database_names.failed_rva,
        static_cast<int>(database_names.transaction.error),database_names.transaction.failed_rva,database_names.transaction.rollback_ok);
    log("ASSET NAMES unavailable (%s); native script-string names kept",last);
}
// Optional: 32 client systems instead of the native eight. Each mod that
// registers a client system (util::registerClientSys: health bars, waypoints,
// vision sets) takes a slot; with enough mods the ninth registration returns -1
// and every later "ClientSysSetState - state index (-1) out of bounds (0 - 8)"
// aborts the calling script. Overflow IDs keep the native eight configstrings:
// their names share those info dictionaries, so native replication, late join
// and map teardown own them (see client_systems.hpp).
client_system_expansion::State expanded_client_systems;
// Called from engine code: an exception becomes BO3's ERR_DROP error flow.
template<class Action> auto metadata_call(Action action) -> decltype(action()) {
    char message[256]{};
    try {return action();}
    catch(const std::exception& error) {snprintf(message,sizeof(message),"Native metadata could not load: %.205s",error.what());}
    // Owned staging is destroyed before BO3's ERR_DROP flow can longjmp.
    load_error(message);
    if constexpr(std::is_same_v<decltype(action()),const char*>)return "";
}
void finish_client_system_registration(int instance,int id,const char* name) {
    metadata_call([&]{expanded_client_systems.runtime.finish_registration(instance,id,name);});
}
void server_client_system_name(int index,char* out,int bytes) {
    metadata_call([&]{expanded_client_systems.runtime.server_name(index,out,bytes);});
}
const char* client_client_system_name(int index) {
    return metadata_call([&]{return expanded_client_systems.runtime.client_name(index);});
}
void activate_client_systems(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_client_systems.prepare(base,legacy,{reinterpret_cast<uintptr_t>(&finish_client_system_registration),
            reinterpret_cast<uintptr_t>(&server_client_system_name),reinterpret_cast<uintptr_t>(&client_client_system_name)})) {
            log("CLIENT SYSTEMS unavailable: near code could not be prepared; native eight kept");return;
        }
    } catch(const std::exception& error) {log("CLIENT SYSTEMS unavailable: %s; native eight kept",error.what());return;}
    expanded_client_systems.runtime.report=[](int id,const char* name) {
        log("CLIENT SYSTEM registration id=%d capacity=%d name=%.160s",id,client_systems::capacity,name);
    };
    auto read=[&](unsigned rva,void* out,size_t size){return read_memory(base+rva,out,size);};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const std::array manifests{
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},
        capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction},
        capacity_guard_read::Manifest{zone_infos.edits,&zone_infos.transaction},
        capacity_guard_read::Manifest{stash_mark_pass.edits,&stash_mark_pass.transaction},
        capacity_guard_read::Manifest{database_names.edits,&database_names.transaction}};
    for(const auto& other:manifests) {
        const std::array pair{capacity_guard_read::Manifest{expanded_client_systems.edits,&expanded_client_systems.transaction},other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("CLIENT SYSTEMS unavailable: %s; native eight kept",capacity_guard_read::conflict(pair).c_str());
            return;
        }
    }
    auto guard_read=[&](unsigned rva,void* out,size_t size) {
        return capacity_guard_read::original(rva,out,size,manifests,read);
    };
    if(!expanded_client_systems.capture(guard_read)) {
        log("CLIENT SYSTEMS unavailable: native code differs at rva=%x; native eight kept",expanded_client_systems.failed_rva);
        return;
    }
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    bool refused=false,ready=false;
    while(GetTickCount64()<deadline && !refused && !ready) {
        {
            // Nothing logs while threads are paused.
            native_compat::PausedThreads threads;
            if(!threads.pause(true)){last="pause";}
            else if(!expanded_client_systems.quiescent(threads)){last="quiescence";}
            else if(!expanded_client_systems.capture(guard_read)){last="native code changed";refused=true;}
            else if(!expanded_client_systems.transaction.apply(expanded_client_systems.edits,read,write)){last="patch";refused=true;}
            else ready=true;
        }
        if(!refused && !ready)Sleep(10);
    }
    if(ready) {
        log("CLIENT SYSTEMS ready logical=%d configstrings=%d edits=%zu",client_systems::capacity,client_systems::native_count,
            expanded_client_systems.edits.size());
        return;
    }
    if(refused)log("CLIENT SYSTEMS refused (%s) guard=%x error=%d rva=%x rollback_ok=%d",last,expanded_client_systems.failed_rva,
        static_cast<int>(expanded_client_systems.transaction.error),expanded_client_systems.transaction.failed_rva,
        expanded_client_systems.transaction.rollback_ok);
    log("CLIENT SYSTEMS unavailable (%s); native eight kept",last);
}
// Optional: up to 65,535 meshes and 65,280 images (native 35,840 / 49,152;
// a large stack can exceed the image limit, a fatal "Exceeded limit of 49152
// 'image' assets" while loading). Both components relocate their streaming
// tables and widen one shared native stack frame, so they apply in one pause:
// meshes first, then images, and a refused image transaction restores the mesh
// edits while the same threads remain paused. Other components' owned edits
// inside the complete routine guards are presented as their original bytes.
std::atomic<bool> mesh_image_retry_pending{false};
unsigned mesh_image_retry_attempts{};
ULONGLONG mesh_image_retry_at{};
// Every other component whose owned edits may lie inside the mesh/image
// routine guards; presented as original bytes while each is still ours.
extern xpak_slots::State expanded_xpak_slots;
std::array<capacity_guard_read::Manifest,19> mesh_image_others() {
    return {
        capacity_guard_read::Manifest{expanded_models.edits,&expanded_models.transaction},
        capacity_guard_read::Manifest{expanded_weapons.edits,&expanded_weapons.transaction},
        capacity_guard_read::Manifest{expanded_menus.edits,&expanded_menus.transaction},
        capacity_guard_read::Manifest{expanded_bg_cache.edits,&expanded_bg_cache.transaction},
        capacity_guard_read::Manifest{expanded_fx.edits,&expanded_fx.transaction},
        capacity_guard_read::Manifest{expanded_hunks.edits,&expanded_hunks.transaction},
        capacity_guard_read::Manifest{expanded_stream_files.edits,&expanded_stream_files.transaction},
        capacity_guard_read::Manifest{expanded_sound_allocations.edits,&expanded_sound_allocations.transaction},
        capacity_guard_read::Manifest{expanded_sound.state.edits,&expanded_sound.state.transaction},
        capacity_guard_read::Manifest{expanded_materials.edits,&expanded_materials.transaction},
        capacity_guard_read::Manifest{empty_images.edits,&empty_images.transaction},
        capacity_guard_read::Manifest{xpak_candidate_rows.edits,&xpak_candidate_rows.transaction},
        capacity_guard_read::Manifest{zone_infos.edits,&zone_infos.transaction},
        capacity_guard_read::Manifest{stash_mark_pass.edits,&stash_mark_pass.transaction},
        capacity_guard_read::Manifest{database_names.edits,&database_names.transaction},
        capacity_guard_read::Manifest{expanded_client_systems.edits,&expanded_client_systems.transaction},
        capacity_guard_read::Manifest{expanded_xpak_slots.edits,&expanded_xpak_slots.transaction},
        capacity_guard_read::Manifest{expanded_zones.edits,&expanded_zones.transaction},
        capacity_guard_read::Manifest{expanded_scrvars.edits,&expanded_scrvars.transaction}};
}
// One paused attempt: meshes, then images; a refused image transaction
// restores the mesh edits before any thread resumes. Logging waits until every
// thread is resumed.
WeaponPass mesh_image_pass(const char*& last) {
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto others=mesh_image_others();
    std::array<capacity_guard_read::Manifest,std::tuple_size_v<decltype(others)>+1> mesh_peers{},image_peers{};
    std::copy(others.begin(),others.end(),mesh_peers.begin());
    mesh_peers.back()=capacity_guard_read::Manifest{expanded_images.edits,&expanded_images.transaction};
    std::copy(others.begin(),others.end(),image_peers.begin());
    image_peers.back()=capacity_guard_read::Manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    auto mesh_read=[&](uint32_t rva,void* out,size_t size) {
        return capacity_guard_read::original(rva,out,size,mesh_peers,read);
    };
    auto image_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,image_peers,read);
    };
    auto& mesh_pool=reinterpret_cast<asset_capacity::Pool*>(base+game_build::addresses.asset_pools)[5];
    DWORD rejected_thread{};const char* rejected_source="none";uintptr_t rejected_address{},rejected_location{};
    enum class Failure {none,mesh,image} failure{};
    bool mesh_restored{};
    WeaponPass result=WeaponPass::transient;
    {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_meshes.quiescent(threads) || !expanded_images.quiescent(threads)) {
            last="quiescence";
            rejected_thread=threads.rejected_thread;rejected_source=threads.rejected_source;
            rejected_address=threads.rejected_address;rejected_location=threads.rejected_location;
        }
        else if(!expanded_meshes.apply(mesh_pool,mesh_read,write,expanded_images.validate_guards(image_read))) {
            failure=Failure::mesh;result=WeaponPass::refused;
        }
        else if(!expanded_images.apply(image_read,read,write,expanded_meshes.active.load(std::memory_order_acquire))) {
            mesh_restored=expanded_meshes.restore(read,write);
            failure=Failure::image;result=WeaponPass::refused;
        }
        else result=WeaponPass::ready;
    }
    if(result==WeaponPass::ready)
        log("MESH/IMAGE EXPANSION ready instructions=%zu+%zu meshes=%u->%u images=%u->%u mips=%u",expanded_meshes.edits.size(),
            expanded_images.edits.size(),model_mesh_mesh_storage::original_slots,model_mesh_mesh_storage::slots,
            image_capacity::original_images,image_capacity::maximum_images,image_capacity::maximum_mips);
    else if(failure==Failure::mesh) {
        last=expanded_meshes.failed_guard || expanded_images.failed_guard?"native code changed":"patch";
        log("MESH/IMAGE EXPANSION refused mesh guard=%x image guard=%x error=%d rva=%x rollback_ok=%d",expanded_meshes.failed_guard,
            expanded_images.failed_guard,static_cast<int>(expanded_meshes.transaction.error),expanded_meshes.transaction.failed_rva,
            expanded_meshes.transaction.rollback_ok);
    } else if(failure==Failure::image) {
        last=expanded_images.failed_guard?"native code changed":"patch";
        log("MESH/IMAGE EXPANSION refused image guard=%x error=%d rva=%x rollback_ok=%d mesh_restored=%d",expanded_images.failed_guard,
            static_cast<int>(expanded_images.transaction.error),expanded_images.transaction.failed_rva,
            expanded_images.transaction.rollback_ok,mesh_restored);
    } else if(rejected_thread) {
        // Kept for the timeout report: the last rejection only.
        static thread_local char detail[160];
        const bool image=rejected_address>=base && rejected_address<base+0x20000000;
        snprintf(detail,sizeof(detail),"quiescence: thread %lu%s %s %s%llx at %llx",rejected_thread,
            rejected_thread==initialize_thread.load()?" (waiting in BO3Stack_Initialize)":"",rejected_source,image?"rva ":"",
            static_cast<unsigned long long>(image?rejected_address-base:rejected_address),static_cast<unsigned long long>(rejected_location));
        last=detail;
    }
    return result;
}
void activate_mesh_image_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_meshes.prepare(base,legacy) || !expanded_images.prepare(base,legacy)) {
            log("MESH/IMAGE EXPANSION unavailable: storage or near code could not be prepared; native %u meshes and %u images kept",
                model_mesh_mesh_storage::original_slots,image_capacity::original_images);
            return;
        }
    } catch(const std::exception& error) {
        log("MESH/IMAGE EXPANSION unavailable: %s; native %u meshes and %u images kept",error.what(),
            model_mesh_mesh_storage::original_slots,image_capacity::original_images);
        return;
    }
    const auto manifests=mesh_image_others();
    const capacity_guard_read::Manifest mesh_manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    const capacity_guard_read::Manifest image_manifest{expanded_images.edits,&expanded_images.transaction};
    for(const auto& own:{mesh_manifest,image_manifest})for(const auto& other:manifests) {
        const std::array pair{own,other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("MESH/IMAGE EXPANSION unavailable: %s; native %u meshes and %u images kept",capacity_guard_read::conflict(pair).c_str(),
                model_mesh_mesh_storage::original_slots,image_capacity::original_images);
            return;
        }
    }
    if(const std::array pair{mesh_manifest,image_manifest};!capacity_guard_read::disjoint(pair)) {
        log("MESH/IMAGE EXPANSION unavailable: %s",capacity_guard_read::conflict(pair).c_str());
        return;
    }
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        const auto result=mesh_image_pass(last);
        if(result==WeaponPass::ready)return;
        if(result==WeaponPass::refused)break;
        Sleep(10);
    }
    if(strcmp(last,"pause") && strncmp(last,"quiescence",10)) {
        log("MESH/IMAGE EXPANSION unavailable (%s); native %u meshes and %u images kept",last,
            model_mesh_mesh_storage::original_slots,image_capacity::original_images);
        return;
    }
    // A streaming worker can stay inside the guarded image routines for the
    // whole startup window. Retry from idle frontend frames, before a stack
    // loads enough images to reach the native limit.
    log("MESH/IMAGE EXPANSION deferred (%s); retrying at the next idle frontend frame",last);
    mesh_image_retry_at=GetTickCount64();
    mesh_image_retry_pending.store(true,std::memory_order_release);
}
void retry_mesh_image_expansion() {
    const auto now=GetTickCount64();
    if(now<mesh_image_retry_at)return;
    const char* last="none";
    const auto result=mesh_image_pass(last);
    ++mesh_image_retry_attempts;
    if(result==WeaponPass::ready) {
        mesh_image_retry_pending.store(false);
        log("MESH/IMAGE EXPANSION ready after %u frontend retries",mesh_image_retry_attempts);
        return;
    }
    if(result==WeaponPass::refused || mesh_image_retry_attempts>=240) {
        mesh_image_retry_pending.store(false);
        log("MESH/IMAGE EXPANSION unavailable (%s) after %u frontend retries; native %u meshes and %u images kept",last,
            mesh_image_retry_attempts,model_mesh_mesh_storage::original_slots,image_capacity::original_images);
        return;
    }
    mesh_image_retry_at=now+250;
}
// Optional: 128 XPAK files open at once instead of 64 ("no free xpak slots
// loading pak ..." with large stacks; the base game holds 38). See
// xpak_slots.hpp. Applied with every engine thread paused outside the XPAK
// module and the stream reader, and no reindex running; a streaming worker
// that keeps one of them busy defers the switch to idle frontend frames.
xpak_slots::State expanded_xpak_slots;
std::atomic<bool> xpak_slots_retry_pending{false};
unsigned xpak_slots_retry_attempts{};
ULONGLONG xpak_slots_retry_at{};
// Every other component, meshes and images included (without itself).
std::array<capacity_guard_read::Manifest,20> xpak_slot_others() {
    const auto others=mesh_image_others();
    std::array<capacity_guard_read::Manifest,20> result{};
    std::copy(others.begin(),others.begin()+16,result.begin());
    result[16]=others[17];
    result[17]=others[18];
    result[18]=capacity_guard_read::Manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    result[19]=capacity_guard_read::Manifest{expanded_images.edits,&expanded_images.transaction};
    return result;
}
WeaponPass xpak_slots_pass(const char*& last) {
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    WeaponPass result=WeaponPass::transient;
    {
        native_compat::PausedThreads threads;
        if(!threads.pause(true))last="pause";
        else if(!expanded_xpak_slots.quiescent(threads))last="quiescence";
        else if(!expanded_xpak_slots.idle(read))last="reindex running";
        else if(!expanded_xpak_slots.apply(read,write)) {
            last=expanded_xpak_slots.failed_rva?"native code changed":"patch";result=WeaponPass::refused;
        } else result=WeaponPass::ready;
    }
    if(result==WeaponPass::ready)
        log("XPAK SLOTS ready slots=%u->%u edits=%zu table=%p",xpak_slots::original_slots,xpak_slots::slots,
            expanded_xpak_slots.edits.size(),expanded_xpak_slots.table);
    else if(result==WeaponPass::refused)
        log("XPAK SLOTS refused (%s) rva=%x error=%d failed=%x rollback_ok=%d",last,expanded_xpak_slots.failed_rva,
            static_cast<int>(expanded_xpak_slots.transaction.error),expanded_xpak_slots.transaction.failed_rva,
            expanded_xpak_slots.transaction.rollback_ok);
    return result;
}
void activate_xpak_slots(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_xpak_slots.prepare(base,legacy)) {
            log("XPAK SLOTS unavailable: storage or near code could not be prepared; native %u kept",xpak_slots::original_slots);
            return;
        }
    } catch(const std::exception& error) {
        log("XPAK SLOTS unavailable: %s; native %u kept",error.what(),xpak_slots::original_slots);return;
    }
    const capacity_guard_read::Manifest own{expanded_xpak_slots.edits,&expanded_xpak_slots.transaction};
    for(const auto& other:xpak_slot_others()) {
        const std::array pair{own,other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("XPAK SLOTS unavailable: %s; native %u kept",capacity_guard_read::conflict(pair).c_str(),xpak_slots::original_slots);
            return;
        }
    }
    auto read=[&](unsigned rva,void* out,size_t size){return read_memory(base+rva,out,size);};
    if(!expanded_xpak_slots.supported(read)) {
        log("XPAK SLOTS unavailable: native code differs at rva=%x; native %u kept",expanded_xpak_slots.failed_rva,xpak_slots::original_slots);
        return;
    }
    const auto deadline=GetTickCount64()+3000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        const auto result=xpak_slots_pass(last);
        if(result==WeaponPass::ready || result==WeaponPass::refused)return;
        Sleep(10);
    }
    log("XPAK SLOTS deferred (%s); retrying at the next idle frontend frame",last);
    xpak_slots_retry_at=GetTickCount64();
    xpak_slots_retry_pending.store(true,std::memory_order_release);
}
void retry_xpak_slots() {
    const auto now=GetTickCount64();
    if(now<xpak_slots_retry_at)return;
    const char* last="none";
    const auto result=xpak_slots_pass(last);
    ++xpak_slots_retry_attempts;
    if(result==WeaponPass::ready || result==WeaponPass::refused) {
        xpak_slots_retry_pending.store(false);
        if(result==WeaponPass::ready)log("XPAK SLOTS ready after %u frontend retries",xpak_slots_retry_attempts);
        return;
    }
    if(xpak_slots_retry_attempts>=240) {
        xpak_slots_retry_pending.store(false);
        log("XPAK SLOTS unavailable (%s) after %u frontend retries; native %u kept",last,xpak_slots_retry_attempts,xpak_slots::original_slots);
        return;
    }
    xpak_slots_retry_at=now+250;
}
// Optional: up to 16,384 xmodel headers (native 11,264; a large stack fails
// with "Exceeded limit of 11264 'xmodel' assets"). See model_mesh_expansion.hpp:
// 23 index conversions, eight streaming-metric
// accesses, the metric clears/loop and the LOD refresh scratch array change
// together; the pool grows only once all of them are active.
std::atomic<bool> model_retry_pending{false};
unsigned model_retry_attempts{};
ULONGLONG model_retry_at{};
// Every other component, meshes and images included (without itself).
std::array<capacity_guard_read::Manifest,20> model_others() {
    const auto others=mesh_image_others();
    std::array<capacity_guard_read::Manifest,20> result{};
    std::copy(others.begin()+1,others.end(),result.begin());
    result[18]=capacity_guard_read::Manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    result[19]=capacity_guard_read::Manifest{expanded_images.edits,&expanded_images.transaction};
    return result;
}
// Every other component, models, meshes and images included (without itself).
std::array<capacity_guard_read::Manifest,20> zone_others() {
    const auto others=mesh_image_others();
    std::array<capacity_guard_read::Manifest,20> result{};
    std::copy(others.begin(),others.begin()+17,result.begin());
    result[17]=others[18];
    result[18]=capacity_guard_read::Manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    result[19]=capacity_guard_read::Manifest{expanded_images.edits,&expanded_images.transaction};
    return result;
}
// Optional capacity component: BO3's four zone tables move to owned storage
// with 65,535 slots, every native zone-index reader/writer (byte at entry
// +0x10) moves to the entry's padding dword at +4, and live entries migrate,
// all under one pause while no zone load, unload or worker job is running.
// Any refused guard, migration or patch leaves the native 64-slot layout.
void activate_zone_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    zone_expansion::Quiescence quiescence;
    try {
        if(!expanded_zones.prepare(base,legacy)) {
            log("ZONE EXPANSION unavailable: storage or near code could not be prepared; native 64 zones kept");return;
        }
    } catch(const std::exception& error) {log("ZONE EXPANSION unavailable: %s; native 64 zones kept",error.what());return;}
    if(!quiescence.prepare(base,legacy)) {log("ZONE EXPANSION unavailable: database worker code differs; native 64 zones kept");return;}
    const capacity_guard_read::Manifest own{expanded_zones.edits,&expanded_zones.transaction};
    const auto others=zone_others();
    for(const auto& other:others) {
        if(other.transaction==own.transaction)continue;
        const std::array pair{own,other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("ZONE EXPANSION unavailable: %s; native 64 zones kept",capacity_guard_read::conflict(pair).c_str());return;
        }
    }
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    auto zone_read=[&](unsigned rva,void* out,size_t size){return capacity_guard_read::original(rva,out,size,others,read);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    DWORD rejected_thread{};uintptr_t rejected_address{};
    while(GetTickCount64()<deadline) {
        if(!quiescence.idle()){last="database busy";Sleep(10);continue;}
        {
            native_compat::PausedThreads threads;
            if(!threads.pause(true))last="pause";
            else if(!quiescence.paused_idle(threads)) {
                last="quiescence";rejected_thread=threads.rejected_thread;rejected_address=threads.rejected_address;
            } else if(!expanded_zones.capture(base,zone_read))last="capture";
            else if(!expanded_zones.transaction.apply(expanded_zones.edits,zone_read,write))last="patch";
            else if(!expanded_zones.activate(base)) {
                last="migration";
                expanded_zones.transaction.restore(expanded_zones.edits,zone_read,write);
            } else last="ready";
        }
        if(!strcmp(last,"ready")) {
            log("ZONE EXPANSION ready capacity=%u instructions=%zu migrated=%zu initial_loaded=%u",zone_expansion::capacity,
                expanded_zones.edits.size(),expanded_zones.migration.entries().size(),expanded_zones.initial_loaded);
            return;
        }
        if(!strcmp(last,"patch") || !strcmp(last,"migration")) {
            log("ZONE EXPANSION refused stage=%s error=%d rva=%x rollback_ok=%d",last,static_cast<int>(expanded_zones.transaction.error),
                expanded_zones.transaction.failed_rva,expanded_zones.transaction.rollback_ok);
            return;
        }
        Sleep(10);
    }
    log("ZONE EXPANSION unavailable (%s) rejected_thread=%lu rejected_address=%p; native 64 zones kept",last,rejected_thread,
        reinterpret_cast<void*>(rejected_address));
}
WeaponPass model_pass(const char*& last) {
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto others=model_others();
    auto model_read=[&](uint32_t rva,void* out,size_t size) {
        return capacity_guard_read::original(rva,out,size,others,read);
    };
    auto& pool=reinterpret_cast<asset_capacity::Pool*>(base+game_build::addresses.asset_pools)[4];
    // Diagnostic: with debug_models_extended_first next to this DLL, ordinary
    // stacks load into the extended indices. Checked before pausing threads.
    std::wstring self(32768,L'\0');std::error_code missing;
    const auto self_len=GetModuleFileNameW(module,self.data(),static_cast<DWORD>(self.size()));
    const bool debug_front=self_len && self_len<self.size() && (self.resize(self_len),
        std::filesystem::exists(win_paths::extended(std::filesystem::path(self).parent_path()/L"debug_models_extended_first"),missing));
    WeaponPass result=WeaponPass::transient;
    {
        native_compat::PausedThreads threads;
        if(!threads.pause(true))last="pause";
        else if(!expanded_models.quiescent(threads))last="quiescence";
        else if(!expanded_models.apply(pool,model_read,write)) {
            last=expanded_models.failed_guard?"native code changed":"patch";result=WeaponPass::refused;
        } else {
            result=WeaponPass::ready;
            if(debug_front && expanded_models.models.grow_front(pool))last="debug extended-first";
        }
    }
    if(result==WeaponPass::ready && !strcmp(last,"debug extended-first"))
        log("MODEL EXPANSION debug: extended indices %u-%u are used first",model_mesh_storage::original_models,
            model_mesh_storage::model_slots-1);
    if(result==WeaponPass::ready)
        log("MODEL EXPANSION ready instructions=%zu models=%u->%u",expanded_models.edits.size(),
            model_mesh_storage::original_models,model_mesh_storage::model_slots);
    else if(result==WeaponPass::refused)
        log("MODEL EXPANSION refused (%s) guard=%x error=%d rva=%x rollback_ok=%d",last,expanded_models.failed_guard,
            static_cast<int>(expanded_models.transaction.error),expanded_models.transaction.failed_rva,
            expanded_models.transaction.rollback_ok);
    return result;
}
void activate_model_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_models.prepare(base,legacy)) {
            log("MODEL EXPANSION unavailable: storage or near code could not be prepared; native %u kept",
                model_mesh_storage::original_models);
            return;
        }
    } catch(const std::exception& error) {
        log("MODEL EXPANSION unavailable: %s; native %u kept",error.what(),model_mesh_storage::original_models);return;
    }
    const capacity_guard_read::Manifest own{expanded_models.edits,&expanded_models.transaction};
    for(const auto& other:model_others()) {
        const std::array pair{own,other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("MODEL EXPANSION unavailable: %s; native %u kept",capacity_guard_read::conflict(pair).c_str(),
                model_mesh_storage::original_models);
            return;
        }
    }
    const auto deadline=GetTickCount64()+3000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        const auto result=model_pass(last);
        if(result==WeaponPass::ready || result==WeaponPass::refused)return;
        Sleep(10);
    }
    log("MODEL EXPANSION deferred (%s); retrying at the next idle frontend frame",last);
    model_retry_at=GetTickCount64();
    model_retry_pending.store(true,std::memory_order_release);
}
void retry_model_expansion() {
    const auto now=GetTickCount64();
    if(now<model_retry_at)return;
    const char* last="none";
    const auto result=model_pass(last);
    ++model_retry_attempts;
    if(result==WeaponPass::ready || result==WeaponPass::refused) {
        model_retry_pending.store(false);
        if(result==WeaponPass::ready)log("MODEL EXPANSION ready after %u frontend retries",model_retry_attempts);
        return;
    }
    if(model_retry_attempts>=240) {
        model_retry_pending.store(false);
        log("MODEL EXPANSION unavailable (%s) after %u frontend retries; native %u kept",last,model_retry_attempts,
            model_mesh_storage::original_models);
        return;
    }
    model_retry_at=now+250;
}
std::atomic<bool> scrvar_retry_pending{false};
unsigned scrvar_retry_attempts{};
ULONGLONG scrvar_retry_at{};
std::array<capacity_guard_read::Manifest,20> scrvar_others() {
    const auto others=mesh_image_others();
    std::array<capacity_guard_read::Manifest,20> result{};
    std::copy(others.begin(),others.begin()+18,result.begin());
    result[18]=capacity_guard_read::Manifest{expanded_meshes.edits,&expanded_meshes.transaction};
    result[19]=capacity_guard_read::Manifest{expanded_images.edits,&expanded_images.transaction};
    return result;
}
WeaponPass scrvar_pass(const char*& last) {
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto others=scrvar_others();
    auto guard_read=[&](uintptr_t address,void* out,size_t size) {
        if(address<base || address-base>UINT32_MAX)return false;
        return capacity_guard_read::original(static_cast<uint32_t>(address-base),out,size,others,read);
    };
    DWORD rejected_thread{};const char* rejected_source="none";uintptr_t rejected_address{},rejected_location{};
    WeaponPass result=WeaponPass::transient;
    {
        native_compat::PausedThreads threads;
        if(!threads.pause(true))last="pause";
        else if(!expanded_scrvars.quiescent(threads)) {
            last="quiescence";
            rejected_thread=threads.rejected_thread;rejected_source=threads.rejected_source;
            rejected_address=threads.rejected_address;rejected_location=threads.rejected_location;
        }
        else if(!expanded_scrvars.apply(guard_read,read,write,scrvar_extended_first)) {
            if(expanded_scrvars.stage==scrvar_expansion::Stage::pool_uninitialized) {
                last="pool uninitialized";
            } else {
                last=expanded_scrvars.stage==scrvar_expansion::Stage::guards?"native code changed":
                    (expanded_scrvars.stage==scrvar_expansion::Stage::pool_invalid?"native pool changed":"patch");
                result=WeaponPass::refused;
            }
        } else {
            result=WeaponPass::ready;
        }
    }
    if(result==WeaponPass::ready && scrvar_extended_first)
        log("SCRVAR EXPANSION debug: extended variable IDs %u-%u are used first",scrvar_expansion::original_slots,
            scrvar_expansion::expanded_slots-1);
    if(result==WeaponPass::ready)
        log("SCRVAR EXPANSION ready instructions=%zu server_slots=%u->%u client_slots=%u->%u hash_buckets=%zu->%zu pool=%p client_pool=%p hash_pool=%p client_hash_pool=%p near_bitmap=%p near_thunks=%p remapped_sentinels=%zu+%zu",
            expanded_scrvars.edits.size(),scrvar_expansion::original_slots,scrvar_expansion::expanded_slots,
            scrvar_expansion::client_original_slots,scrvar_expansion::client_expanded_slots,
            scrvar_expansion::original_hash_buckets,scrvar_expansion::expanded_hash_buckets,
            expanded_scrvars.pool,expanded_scrvars.client_pool,
            expanded_scrvars.hash_pool,expanded_scrvars.client_hash_pool,
            expanded_scrvars.near_bitmap,expanded_scrvars.near_thunks,
            expanded_scrvars.remapped_sentinels,expanded_scrvars.client_remapped_sentinels);
    else if(result==WeaponPass::refused)
        log("SCRVAR EXPANSION refused (%s) guard=%x error=%d rva=%x rollback_ok=%d",last,expanded_scrvars.failed_guard,
            static_cast<int>(expanded_scrvars.transaction.error),expanded_scrvars.transaction.failed_rva,
            expanded_scrvars.transaction.rollback_ok);
    else if(rejected_thread) {
        static thread_local char detail[160];
        const bool in_image=rejected_address>=base && rejected_address<base+0x20000000;
        snprintf(detail,sizeof(detail),"quiescence: thread %lu%s %s %s%llx at %llx",rejected_thread,
            rejected_thread==initialize_thread.load()?" (waiting in BO3Stack_Initialize)":"",rejected_source,in_image?"rva ":"",
            static_cast<unsigned long long>(in_image?rejected_address-base:rejected_address),static_cast<unsigned long long>(rejected_location));
        last=detail;
    }
    return result;
}
void activate_scrvar_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    std::wstring self(32768,L'\0');std::error_code missing;
    const auto self_len=GetModuleFileNameW(module,self.data(),static_cast<DWORD>(self.size()));
    scrvar_extended_first=self_len && self_len<self.size() && (self.resize(self_len),
        std::filesystem::exists(win_paths::extended(std::filesystem::path(self).parent_path()/L"debug_scrvars_extended_first"),missing));
    try {
        if(!expanded_scrvars.prepare(base,legacy)) {
            log("SCRVAR EXPANSION unavailable: pools, hash tables, near bitmap, or near thunks could not be prepared; native %u kept",
                scrvar_expansion::original_slots);
            return;
        }
    } catch(const std::exception& error) {
        log("SCRVAR EXPANSION unavailable: %s; native %u kept",error.what(),scrvar_expansion::original_slots);return;
    }
    const capacity_guard_read::Manifest own{expanded_scrvars.edits,&expanded_scrvars.transaction};
    for(const auto& other:scrvar_others()) {
        const std::array pair{own,other};
        if(weapon_patch::Transaction::valid(other.edits) && !capacity_guard_read::disjoint(pair)) {
            log("SCRVAR EXPANSION unavailable: %s; native %u kept",capacity_guard_read::conflict(pair).c_str(),
                scrvar_expansion::original_slots);
            return;
        }
    }
    const auto deadline=GetTickCount64()+3000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        const auto result=scrvar_pass(last);
        if(result==WeaponPass::ready || result==WeaponPass::refused)return;
        Sleep(10);
    }
    log("SCRVAR EXPANSION deferred (%s); retrying at the next idle frontend frame",last);
    scrvar_retry_at=GetTickCount64();
    scrvar_retry_pending.store(true,std::memory_order_release);
}
void retry_scrvar_expansion() {
    const auto now=GetTickCount64();
    if(now<scrvar_retry_at)return;
    const char* last="none";
    const auto result=scrvar_pass(last);
    ++scrvar_retry_attempts;
    if(result==WeaponPass::ready || result==WeaponPass::refused) {
        scrvar_retry_pending.store(false);
        if(result==WeaponPass::ready)log("SCRVAR EXPANSION ready after %u frontend retries",scrvar_retry_attempts);
        return;
    }
    if(scrvar_retry_attempts>=240) {
        scrvar_retry_pending.store(false);
        log("SCRVAR EXPANSION unavailable (%s) after %u frontend retries; native %u kept",last,scrvar_retry_attempts,
            scrvar_expansion::original_slots);
        return;
    }
    scrvar_retry_at=now+250;
}
void activate_hunk_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_hunks.prepare(base,legacy,reinterpret_cast<uintptr_t>(&hunk_begin),
            reinterpret_cast<uintptr_t>(&allocate_package_overflow),reinterpret_cast<uintptr_t>(&retire_package_overflow))) {
            log("HUNK EXPANSION unavailable: storage or near code could not be prepared; native records and package arena kept");
            return;
        }
    } catch(const std::exception& error) {log("HUNK EXPANSION unavailable: %s; native records and package arena kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_hunks.quiescent(threads)){last="quiescence";}
        else if(!expanded_hunks.capture(read)){last="native code changed by another runtime";break;}
        else if(!expanded_hunks.transaction.apply(expanded_hunks.edits,read,write)) {
            last="patch";
            log("HUNK EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_hunks.transaction.error),
                expanded_hunks.transaction.failed_rva,expanded_hunks.transaction.rollback_ok);
            break;
        } else {
            log("HUNK EXPANSION ready records=%u package_overflow=1 instructions=%zu",hunk_storage::maximum_records,expanded_hunks.edits.size());
            return;
        }
        Sleep(10);
    }
    log("HUNK EXPANSION unavailable (%s); native records and package arena kept",last);
}
// Only its allocator hook changes behavior, and only once the native free list
// is empty; no instruction is patched. Capture checks the native pool is
// initialized and its free list is still inside the original pool.
void activate_entry_expansion() {
    auto read=[&](uintptr_t rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    if(!expanded_entries.capture(read)) {
        log("ASSET ENTRIES unavailable: native pool not initialized or changed; native %u entries kept",asset_entry_storage::native_slots);
        return;
    }
    expanded_entries.active.store(true);
    log("ASSET ENTRIES ready original_slots=%u index_bits=31 base=%p",expanded_entries.storage.slots(),
        reinterpret_cast<void*>(expanded_entries.storage.base()));
}
// Optional capacity component: its allocator and every bounded reader of the
// streaming-file array are replaced together, or nothing changes.
void activate_stream_file_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        if(!expanded_stream_files.prepare(base,legacy,reinterpret_cast<uintptr_t>(&allocate_stream_file))) {
            log("STREAM FILES unavailable: storage or near code could not be prepared; native 128 kept");return;
        }
    } catch(const std::exception& error) {log("STREAM FILES unavailable: %s; native 128 kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_stream_files.quiescent(threads)){last="quiescence";}
        else if(!expanded_stream_files.apply(read,write)) {
            last=expanded_stream_files.failed_guard?"native code changed":"patch";
            log("STREAM FILES refused guard=%x error=%d rva=%x rollback_ok=%d",expanded_stream_files.failed_guard,
                static_cast<int>(expanded_stream_files.transaction.error),expanded_stream_files.transaction.failed_rva,
                expanded_stream_files.transaction.rollback_ok);
            break;
        } else {
            expanded_stream_files.publish();
            log("STREAM FILES ready instructions=%zu original_slots=%u maximum_slots=%u storage=%p",expanded_stream_files.edits.size(),
                stream_file_storage::native_slots,stream_file_storage::maximum_slots,reinterpret_cast<void*>(expanded_stream_files.storage.extra()));
            return;
        }
        Sleep(10);
    }
    log("STREAM FILES unavailable (%s); native 128 kept",last);
}
// Optional capacity component. Every refusal leaves BO3's native table in use;
// startup always continues. Activation waits for a moment when no game thread
// is inside (or holds pointers into) the code and data it changes.
void activate_sound_expansion(const game_build::Profile& profile) {
    const bool legacy=&profile==&game_build::legacy;
    try {
        sound_bank_runtime::tie_rank.store(&sound_bank_position,std::memory_order_release);
        if(!expanded_sound.prepare(base,legacy,&load_error)){log("SOUND EXPANSION unavailable: storage or near code could not be prepared; native 32-bank table kept");return;}
    } catch(const std::exception& error) {log("SOUND EXPANSION unavailable: %s; native 32-bank table kept",error.what());return;}
    auto read=[&](unsigned rva,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+rva),out,size,&count) && count==size;};
    auto read_address=[&](uintptr_t address,void* out,size_t size){SIZE_T count{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),out,size,&count) && count==size;};
    auto write=[&](unsigned rva,const unsigned char* bytes,size_t size){return native_compat::write(base+rva,bytes,size);};
    const auto deadline=GetTickCount64()+5000;
    const char* last="none";
    while(GetTickCount64()<deadline) {
        native_compat::PausedThreads threads;
        if(!threads.pause(true)){last="pause";}
        else if(!expanded_sound.quiescent(threads)){last="quiescence";}
        else if(!expanded_sound.validate_native(read_address)){last="native state";break;}
        else if(!expanded_sound.state.transaction.apply(expanded_sound.state.edits,read,write)) {
            last="patch";
            log("SOUND EXPANSION refused error=%d rva=%x rollback_ok=%d",static_cast<int>(expanded_sound.state.transaction.error),
                expanded_sound.state.transaction.failed_rva,expanded_sound.state.transaction.rollback_ok);
            break;
        } else {
            expanded_sound.active.store(true,std::memory_order_release);
            log("SOUND EXPANSION ready instructions=%zu original_slots=32 maximum_slots=%u",expanded_sound.state.edits.size(),sound_bank_storage::maximum_records);
            return;
        }
        Sleep(10);
    }
    log("SOUND EXPANSION unavailable (%s, guard=%x collector=%x); native 32-bank table kept",last,expanded_sound.state.failed_guard,expanded_sound.collector.failed_guard);
}
DWORD WINAPI start(void*) {
    // Keep the handles alive for the process lifetime so repeated launches can
    // distinguish ready from a DLL that loaded but failed to initialize.
    static stack_status::Signals signals(GetCurrentProcessId());
    static stack_status::SharedDetails details(GetCurrentProcessId());
    struct ReportFailure { bool ready=false;~ReportFailure(){if(!ready && signals.failed)SetEvent(signals.failed);} } report;
    const auto fail=[&](LONG code,const std::string& message){details.publish(code,message);log("REFUSED code=%ld %s",code,message.c_str());return static_cast<DWORD>(code);};
    try {
    if(!signals)return fail(12,"Windows could not create startup signals. Restart BO3 and try again.");
    std::wstring module_path(32768,L'\0');
    const auto module_len=GetModuleFileNameW(module,module_path.data(),static_cast<DWORD>(module_path.size()));
    if(!module_len || module_len>=module_path.size())
        return fail(13,"Cannot locate bo3_stack.dll's installed folder. Restart BO3 and try again.");
    module_path.resize(module_len);
    const auto log_path=std::filesystem::path(module_path).parent_path()/L"bo3_stack.log";
    const auto ext_log_path=win_paths::extended(log_path);
    uintmax_t rotated{};
    if(!logfile) {
        // A log from earlier sessions over 16 MiB becomes bo3_stack.previous.log
        // (replacing the older one), so the folder keeps two bounded files.
        std::error_code error;
        const auto existing=std::filesystem::file_size(ext_log_path,error);
        if(!error && log_limits::should_rotate(existing)) {
            const auto previous=win_paths::extended(log_path.parent_path()/L"bo3_stack.previous.log");
            std::filesystem::remove(previous,error);
            std::filesystem::rename(ext_log_path,previous,error);
            if(!error)rotated=existing;
        }
        logfile=_wfsopen(ext_log_path.c_str(),L"a",_SH_DENYNO);
    }
    if(!logfile)return fail(13,"Cannot write bo3_stack.log in the loader's installed folder. Check that this folder is writable, then restart BO3.");
    base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    log("VERSION %s",stack_status::version);
    if(rotated)log("LOG previous sessions (%llu MiB) moved to bo3_stack.previous.log",static_cast<unsigned long long>(rotated>>20));
    // Identify the mapped game image, not the launcher: community clients
    // start their own executable and then map BlackOps3.exe.
    const auto game_path=engine_image::path(base);
    const auto launcher_path=engine_image::launcher();
    if(game_path.empty())return fail(1,"Cannot locate the running BO3 executable file. No game patches were applied.");
    const auto observed_hash=build_identity::sha256(game_path);
    if(observed_hash.empty())
        return fail(1,"Cannot read the running BO3 executable file to verify its build ("+win_paths::utf8(game_path)+
            "). No game patches were applied. Check file permissions and path access, then restart BO3.");
    const auto profile=game_build::find(observed_hash);
    std::error_code same_file;
    const bool client=!launcher_path.empty() && !std::filesystem::equivalent(win_paths::extended(launcher_path),win_paths::extended(game_path),same_file);
    if(client)log("CLIENT launcher=%s sha256=%s engine=%s",win_paths::utf8(launcher_path).c_str(),
        build_identity::sha256(launcher_path).c_str(),win_paths::utf8(game_path).c_str());
    log("BUILD SHA-256=%s profile=%s",observed_hash.c_str(),profile?profile->steam_build:"unsupported");
    if(!profile)return fail(1,game_build::unsupported_message(observed_hash)+(client?
        "\n\nThis game was started through a community client. Workshop Stack works under a client only when it runs one of "
        "the supported Steam executables above, unmodified.":""));
    // Co-op players must run the same game: same Steam build and same client.
    running_build=std::string(profile->steam_build)+(client?"+client-"+build_identity::sha256(launcher_path).substr(0,8):"");
    const auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 || dos->e_lfanew>0x800)
        return fail(1,"The loaded executable DOS header is invalid. No game patches were applied.");
    const auto pe=reinterpret_cast<IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    log("START stack extension base=%p checksum=%x",reinterpret_cast<void*>(base),pe->OptionalHeader.CheckSum);
    if(pe->Signature!=IMAGE_NT_SIGNATURE || pe->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 ||
       pe->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
       !game_build::matches_image(*profile,pe->OptionalHeader.CheckSum,pe->OptionalHeader.SizeOfImage))
        return fail(1,"The loaded executable header does not match its supported Steam build profile. No game patches were applied. Restart BO3 using the supported executable.");
    game_build::addresses=profile->addresses;
    compatibility_profile=profile;
    asset_zone_name=reinterpret_cast<AssetZoneName>(base+game_build::addresses.asset_zone_name);
    // Validate the extra native calls as well as all detour entry points.
    const std::array reload_calls{
        HookSpec{game_build::addresses.mod_assets_busy,"\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20",10,nullptr,nullptr},
        HookSpec{game_build::addresses.asset_zone_name,"\x0f\xb6\x41\x10\x84\xc0",6,nullptr,nullptr},
        HookSpec{game_build::addresses.lua_to_string,"\x40\x53\x57\x41\x56\x48\x81\xec\x50\x01\x00\x00",12,nullptr,nullptr},
        HookSpec{game_build::addresses.lua_load_buffer,"\x40\x53\x48\x81\xec\x70\x01\x00\x00",9,nullptr,nullptr},
        HookSpec{game_build::addresses.lua_pcall,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18",10,nullptr,nullptr},
        HookSpec{game_build::addresses.game_error,"\x4c\x89\x4c\x24\x20\x55\x53\x56\x57\x41\x54",11,nullptr,nullptr}
    };
    const auto image_end=base+pe->OptionalHeader.SizeOfImage;
    // Another runtime patcher (T7, CleanOps, a client) may already detour an
    // entry. Its jump leaves the game image; MinHook copies that jump into our
    // trampoline, so both hooks run in a chain. Anything else still refuses.
    const auto entry_ok=[&](const HookSpec& entry,const char* kind) {
        const auto address=base+entry.rva;
        if(!memcmp(reinterpret_cast<void*>(address),entry.bytes,entry.length))return true;
        const auto detour=foreign_detour::inspect(address,base,image_end);
        if(detour.recognized) {
            log("CHAINED %s rva=%llx foreign detour target=%p module=%s",kind,static_cast<unsigned long long>(entry.rva),
                reinterpret_cast<void*>(detour.target),foreign_detour::module_name(detour.target).c_str());
            return true;
        }
        log("REFUSED %s bytes differ rva=%llx",kind,static_cast<unsigned long long>(entry.rva));
        return false;
    };
    for(const auto& entry:reload_calls)if(!entry_ok(entry,"native call"))
        return fail(2,"Another native patch changed a native function needed by Workshop Stack. See bo3_stack.log and restart BO3 after changing the patch setup.");
    mod_assets_busy=reinterpret_cast<bool(*)()>(base+game_build::addresses.mod_assets_busy);
    mod_load_state=reinterpret_cast<const int*>(base+game_build::addresses.mod_load_state);
    registered_weapon_count=reinterpret_cast<unsigned*>(base+game_build::addresses.weapon_count);
    registered_weapons=reinterpret_cast<weapon_registry::Header**>(base+game_build::addresses.weapon_registry);
    const std::array hooks{
        HookSpec{game_build::addresses.menu_set_mod,"\x48\x83\xec\x28\x48\x8b\x51\x50",8,reinterpret_cast<void*>(&menu_mod_hook),reinterpret_cast<void**>(&menu_set_mod)},
        HookSpec{game_build::addresses.check_mod_changes,"\x48\x83\xec\x28\x85\xc9\x75\x78",8,reinterpret_cast<void*>(&mod_change_check_hook),reinterpret_cast<void**>(&check_mod_changes)},
        HookSpec{game_build::addresses.load_assets,"\x4c\x8b\xdc\x56\x48\x81\xec\x60\x0d\x00\x00",11,reinterpret_cast<void*>(&assets_hook),reinterpret_cast<void**>(&load_assets)},
        HookSpec{game_build::addresses.try_load,"\x48\x89\x5c\x24\x20\x55\x56\x57",8,reinterpret_cast<void*>(&try_hook),reinterpret_cast<void**>(&try_load)},
        HookSpec{game_build::addresses.zone_path,"\x48\x89\x6c\x24\x10\x48\x89\x7c\x24\x18",10,reinterpret_cast<void*>(&path_hook),reinterpret_cast<void**>(&zone_path)},
        HookSpec{game_build::addresses.menu_info,"\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18",10,reinterpret_cast<void*>(&info_hook),reinterpret_cast<void**>(&menu_info)},
        HookSpec{game_build::addresses.draw_mod_label,"\x48\x89\x5c\x24\x20\x56\x48\x81\xec\x90\x00\x00\x00",13,reinterpret_cast<void*>(&mod_label_hook),reinterpret_cast<void**>(&draw_mod_label)},
        HookSpec{game_build::addresses.link_asset,"\x48\x89\x5c\x24\x18\x89\x54\x24\x10",9,reinterpret_cast<void*>(&asset_hook),reinterpret_cast<void**>(&link_asset)},
        HookSpec{game_build::addresses.asset_priority,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10",10,reinterpret_cast<void*>(&priority_hook),reinterpret_cast<void**>(&native_asset_priority)},
        HookSpec{game_build::addresses.package_require,"\x4c\x8b\xdc\x55\x53\x56\x41\x55\x41\x57",10,reinterpret_cast<void*>(&require_hook),reinterpret_cast<void**>(&package_require)},
        HookSpec{game_build::addresses.allocate_asset,"\x40\x57\x48\x83\xec\x30",6,reinterpret_cast<void*>(&allocate_hook),reinterpret_cast<void**>(&allocate_asset)},
        HookSpec{game_build::addresses.prepare_zones,"\x4c\x89\x44\x24\x18\x55\x53\x57",8,reinterpret_cast<void*>(&prepare_hook),reinterpret_cast<void**>(&prepare_zones)},
        HookSpec{game_build::addresses.schedule_zones,"\x48\x89\x5c\x24\x18\x48\x89\x6c\x24\x20",10,reinterpret_cast<void*>(&schedule_hook),reinterpret_cast<void**>(&schedule_zones)}
        ,HookSpec{game_build::addresses.zone_dependency,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10",10,reinterpret_cast<void*>(&dependency_hook),reinterpret_cast<void**>(&zone_dependency)}
        ,HookSpec{game_build::addresses.open_sound_bank,"\x48\x89\x5c\x24\x20\x55\x56\x57",8,reinterpret_cast<void*>(&sound_bank_hook),reinterpret_cast<void**>(&open_sound_bank)}
        ,HookSpec{game_build::addresses.script_error,"\x48\x89\x5c\x24\x10",5,reinterpret_cast<void*>(&script_error_hook),reinterpret_cast<void**>(&script_error)}
    };
    std::vector<HookSpec> active_hooks(hooks.begin(),hooks.end());
    bool field_registration_verified=false;
    for(const auto& candidate:clientfield_registration_profile::profiles)if(candidate.game==profile->sha256) {
        field_registration_verified=true;
        for(const auto& range:candidate.ranges) {
            std::vector<unsigned char> bytes(range.size);
            if(!read_memory(base+range.rva,bytes.data(),bytes.size()) || build_identity::sha256(bytes)!=range.sha256) {
                field_registration_verified=false;log("CLIENTFIELD sharing skipped: changed native range=%x",range.rva);break;
            }
        }
    }
    if(field_registration_verified) {
        active_hooks.push_back(HookSpec{0x135d70,"\x44\x89\x44\x24\x18\x55\x56\x57\x41\x55\x41\x56\x48\x83\xec\x50",16,
            reinterpret_cast<void*>(&register_clientfield_hook),reinterpret_cast<void**>(&register_clientfield)});
    }
    // Weapon guard and expansion hooks are optional: a changed entry keeps the
    // native registry behavior instead of refusing startup.
    const std::array weapon_hooks{
        HookSpec{game_build::addresses.register_weapon,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83\xec\x20\x8b\xda",28,reinterpret_cast<void*>(&register_weapon_hook),reinterpret_cast<void**>(&register_weapon)},
        HookSpec{game_build::addresses.clear_weapons,"\x40\x56\x48\x8b\x44\x24\x10",7,reinterpret_cast<void*>(&clear_weapons_hook),reinterpret_cast<void**>(&clear_weapons)},
        HookSpec{game_build::addresses.reset_bg_cache,"\x48\x83\xec\x38\x48\x63\xc9",7,reinterpret_cast<void*>(&reset_bg_cache_hook),reinterpret_cast<void**>(&reset_bg_cache)},
        HookSpec{game_build::addresses.free_hunk_allocation,"\x48\x63\x01\x4c\x8d\x04\x80",7,reinterpret_cast<void*>(&free_hunk_allocation_hook),reinterpret_cast<void**>(&free_hunk_allocation)}
    };
    const bool weapon_hooks_ok=std::all_of(weapon_hooks.begin(),weapon_hooks.end(),[&](const auto& h){return entry_ok(h,"weapon function");});
    if(weapon_hooks_ok)active_hooks.insert(active_hooks.end(),weapon_hooks.begin(),weapon_hooks.end());
    else log("WEAPON guard unavailable: a weapon function changed; native registry behavior kept");
    // Same RVAs and entry bytes on both Steam profiles. Optional: without them
    // the original menu rows are not mirrored for runtimes that read them.
    bool fx_checksum_hooked=false;
    bool page_owner_ok=false;
    bool entries_ok=false;
    bool scrvar_hooks_ok=false;
    if(profile->has_steam_capacity_tables) {
        const std::array menu_hooks{
            HookSpec{0xa3dd0,"\x40\x53\x48\x83\xec\x30\x4c\x63\xc1\x48\x8b\xda",12,reinterpret_cast<void*>(&register_menu_hook),reinterpret_cast<void**>(&register_menu)},
            HookSpec{0xa3e30,"\x40\x53\x48\x83\xec\x30\x48\x63\xd9",9,reinterpret_cast<void*>(&unregister_menu_hook),reinterpret_cast<void**>(&unregister_menu)},
            HookSpec{0xa42d0,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57",16,reinterpret_cast<void*>(&register_lui_menu_hook),reinterpret_cast<void**>(&register_lui_menu)},
            HookSpec{0xa4390,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20",20,reinterpret_cast<void*>(&unregister_lui_menu_hook),reinterpret_cast<void**>(&unregister_lui_menu)}
        };
        if(std::all_of(menu_hooks.begin(),menu_hooks.end(),[&](const auto& h){return entry_ok(h,"menu registration");}))
            active_hooks.insert(active_hooks.end(),menu_hooks.begin(),menu_hooks.end());
        else log("MENU mirror unavailable: a menu registration function changed");
        // Optional: the fx expansion needs the BG-cache checksum entry and the
        // engine hash its first loop calls (same call site, build-specific target).
        if(weapon_hooks_ok) {
            std::array<unsigned char,fx_capacity::hash_call_context.size()> context{};
            std::array<unsigned char,4> hash_entry{};
            int32_t displacement{};
            const HookSpec checksum{fx_capacity::checksum_rva,fx_capacity::checksum_entry,fx_capacity::checksum_entry_size,
                reinterpret_cast<void*>(&bg_checksum_hook),reinterpret_cast<void**>(&native_bg_checksum)};
            const auto target=read_memory(base+fx_capacity::hash_context_rva,context.data(),context.size()) &&
                read_memory(base+fx_capacity::hash_call_rva+1,&displacement,4)?fx_capacity::hash_target(base,context.data(),displacement):0;
            if(!target || target<base || target>=image_end || !read_memory(target,hash_entry.data(),hash_entry.size()) ||
               hash_entry!=std::array<unsigned char,4>{0x48,0x63,0xd2,0xe9})
                log("FX EXPANSION unavailable: the BG-cache checksum hash call changed");
            else if(entry_ok(checksum,"BG-cache checksum")) {
                engine_hash=reinterpret_cast<EngineHash>(target);active_hooks.push_back(checksum);fx_checksum_hooked=true;
            }
        }
        // Optional: needs the promotion pass entry and the complete reindex helper.
        {
            const HookSpec promote{stream_reindex::promote_rva,stream_reindex::promote_signature,stream_reindex::promote_signature_size,
                reinterpret_cast<void*>(&promote_assets_hook),reinterpret_cast<void**>(&promote_assets)};
            std::array<unsigned char,82> helper{};
            std::array<unsigned char,stream_reindex::section_end.size()> end{};
            std::array<unsigned char,stream_reindex::zones_idle.size()> zones{};
            const auto& expected=stream_reindex::reindex_sync_bytes(profile==&game_build::legacy);
            if(entry_ok(promote,"promotion pass") && read_memory(base+stream_reindex::reindex_sync_rva,helper.data(),helper.size()) &&
               helper==expected &&
               read_memory(base+stream_reindex::branch_target(expected,stream_reindex::end_jump),end.data(),end.size()) &&
               end==stream_reindex::section_end &&
               read_memory(base+stream_reindex::zones_idle_rva,zones.data(),zones.size()) && zones==stream_reindex::zones_idle) {
                namespace sr=stream_reindex;
                const auto at=[&](size_t offset){return base+sr::branch_target(expected,offset);};
                stream_reindex_sequence={reinterpret_cast<void(*)()>(at(sr::begin_call)),reinterpret_cast<void(*)(void*)>(at(sr::lock_call)),
                    reinterpret_cast<bool(*)()>(at(sr::busy_call)),reinterpret_cast<void(*)(int)>(at(sr::sleep_call)),
                    reinterpret_cast<void(*)()>(at(sr::reindex_call)),reinterpret_cast<void(*)(void*)>(at(sr::unlock_call)),
                    reinterpret_cast<void(*)()>(at(sr::after_call)),reinterpret_cast<void(*)()>(at(sr::end_jump)),
                    reinterpret_cast<void* const*>(base+sr::lock_global(expected)),
                    reinterpret_cast<const volatile long*>(base+sr::section_count_rva),
                    reinterpret_cast<const volatile int*>(base+sr::pending_zones_rva)};
                std::array<unsigned char,stream_reindex::dirty_sort.size()> dirty{};
                if(read_memory(base+stream_reindex::dirty_sort_rva,dirty.data(),dirty.size()) && dirty==stream_reindex::dirty_sort)
                    material_dirty_sort=reinterpret_cast<void(*)()>(base+stream_reindex::dirty_sort_rva);
                else log("MATERIAL SORT after promotion unavailable: the dirty-sort function changed");
                active_hooks.push_back(promote);stream_reindex_ready.store(true,std::memory_order_release);
            } else log("STREAM REINDEX unavailable: the promotion pass or reindex sequence changed");
        }
        // Optional: the complete owner lookup must match; otherwise page-pool
        // package blocks keep the native out-of-memory behavior.
        static constexpr auto page_owner_current=page_arena::lookup(false),page_owner_legacy=page_arena::lookup(true);
        const auto& page_owner_bytes=profile==&game_build::legacy?page_owner_legacy:page_owner_current;
        page_owner_ok=!memcmp(reinterpret_cast<void*>(base+page_arena::lookup_rva),page_owner_bytes.data(),page_owner_bytes.size());
        if(page_owner_ok)active_hooks.push_back(HookSpec{page_arena::lookup_rva,reinterpret_cast<const char*>(page_owner_bytes.data()),page_owner_bytes.size(),
            reinterpret_cast<void*>(&lookup_page_owner_hook),reinterpret_cast<void**>(&lookup_page_owner)});
        else log("PAGE ARENA overflow unavailable: page owner lookup changed");
        {
            auto read=[&](unsigned rva,void* out,size_t size){return read_memory(base+rva,out,size);};
            try {entries_ok=expanded_entries.prepare(base,profile==&game_build::legacy,read);}
            catch(const std::exception& error) {log("ASSET ENTRIES unavailable: %s",error.what());}
            const HookSpec entry_allocator{asset_entry_expansion::allocator_rva,"\x40\x57\x48\x83\xec\x30",6,
                reinterpret_cast<void*>(&allocate_entry_hook),reinterpret_cast<void**>(&allocate_entry)};
            if(!entries_ok)log("ASSET ENTRIES unavailable: native code differs at rva=%x; native %u entries kept",
                expanded_entries.failed_rva,asset_entry_storage::native_slots);
            else if(entry_ok(entry_allocator,"asset entry allocator"))active_hooks.push_back(entry_allocator);
            else entries_ok=false;
        }
        const HookSpec scr_init_vars{scrvar_expansion::init_variables_rva,scrvar_expansion::init_variables_entry,
            scrvar_expansion::init_variables_entry_size,reinterpret_cast<void*>(&init_variables_hook),reinterpret_cast<void**>(&native_init_variables)};
        if(entry_ok(scr_init_vars,"script variables init")) {
            active_hooks.push_back(scr_init_vars);
            scrvar_hooks_ok=true;
        } else log("SCRVAR EXPANSION unavailable: Scr_InitVariables entry changed");
        const HookSpec scr_term_err{scrvar_expansion::terminal_error_rva,scrvar_expansion::terminal_error_entry,
            scrvar_expansion::terminal_error_entry_size,reinterpret_cast<void*>(&terminal_error_hook),reinterpret_cast<void**>(&native_terminal_error)};
        if(entry_ok(scr_term_err,"script terminal error"))active_hooks.push_back(scr_term_err);
        else log("SCRIPT TERMINAL ERROR guard unavailable: Scr_TerminalError entry changed");
        {
            namespace str=script_terminal_recovery;
            const bool legacy_rec=profile==&game_build::legacy;
            const auto& rec=str::profile_for(legacy_rec);
            auto read_rec=[&](uint32_t rva,void* out,size_t size){return read_memory(base+rva,out,size);};
            uint32_t failed_rec_rva=0;
            const HookSpec sv_frame_spec{rec.sv_frame_rva,str::sv_frame_entry,str::sv_frame_entry_size,
                reinterpret_cast<void*>(&sv_frame_hook),reinterpret_cast<void**>(&native_sv_frame)};
            const HookSpec com_frame_spec{rec.com_frame_try_block_rva,str::com_frame_try_block_entry,str::com_frame_try_block_entry_size,
                reinterpret_cast<void*>(&com_frame_try_block_hook),reinterpret_cast<void**>(&native_com_frame_try_block)};
            if(!str::verify_call_targets(legacy_rec,read_rec,&failed_rec_rva)) {
                log("SCRIPT TERMINAL RECOVERY unavailable: native call target changed at rva=%x",failed_rec_rva);
            } else if(entry_ok(sv_frame_spec,"SV_Frame") && entry_ok(com_frame_spec,"Com_Frame_Try_Block")) {
                native_sys_is_main_thread=reinterpret_cast<str::SysIsMainThreadFn>(base+rec.sys_is_main_thread_rva);
                native_tls_get=reinterpret_cast<str::TlsGetFn>(base+rec.tls_get_rva);
                native_unwind_scoped_cs=reinterpret_cast<str::UnwindScopedCsFn>(base+rec.unwind_scoped_cs_rva);
                native_longjmp=reinterpret_cast<str::NativeLongjmpFn>(base+rec.native_longjmp_rva);
                active_hooks.push_back(sv_frame_spec);
                active_hooks.push_back(com_frame_spec);
                script_terminal_recovery_ready.store(true,std::memory_order_release);
                log("SCRIPT TERMINAL RECOVERY ready sv_frame=%x com_frame_try_block=%x",rec.sv_frame_rva,rec.com_frame_try_block_rva);
            } else {
                log("SCRIPT TERMINAL RECOVERY unavailable: SV_Frame or Com_Frame_Try_Block entry changed");
            }
        }
    } else {
        wire_protocol_expanded.store(false,std::memory_order_release);
    }
    const HookSpec lua_diagnostic{game_build::addresses.lua_pcall,"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18",10,
        reinterpret_cast<void*>(&lua_pcall_hook),reinterpret_cast<void**>(&native_lua_pcall)};
    if(entry_ok(lua_diagnostic,"Lua diagnostic"))active_hooks.push_back(lua_diagnostic);
    const HookSpec error_diagnostic{game_build::addresses.game_error,"\x4c\x89\x4c\x24\x20\x55\x53\x56\x57\x41\x54",11,
        reinterpret_cast<void*>(&game_error_hook),reinterpret_cast<void**>(&native_game_error)};
    if(entry_ok(error_diagnostic,"error diagnostic"))active_hooks.push_back(error_diagnostic);
    const HookSpec print_diagnostic{game_build::addresses.print_error,"\x48\x89\x5c\x24\x20\x55\x56\x57\xb8\x30\x10\x00\x00",13,
        reinterpret_cast<void*>(&print_error_hook),reinterpret_cast<void**>(&native_print_error)};
    if(entry_ok(print_diagnostic,"error diagnostic"))active_hooks.push_back(print_diagnostic);
    if(profile->has_steam_capacity_tables) {
        const HookSpec clientfield_diagnostic{0x843fe0,"\x40\x53\x48\x83\xec\x20\x8b\xd9",8,
            reinterpret_cast<void*>(&clientfield_check_hook),reinterpret_cast<void**>(&native_clientfield_check)};
        if(entry_ok(clientfield_diagnostic,"error diagnostic"))active_hooks.push_back(clientfield_diagnostic);
    }
    // Optional: needs the verified registrar/lookup above plus the complete
    // finalize, checksum and string routines; otherwise native behavior.
    bool ui_models_verified=false;
    if(field_registration_verified)for(const auto& candidate:clientfield_ui_models::profiles)if(candidate.game==profile->sha256) {
        ui_models_verified=true;
        for(const auto& range:candidate.ranges) {
            std::vector<unsigned char> bytes(range.size);
            if(!read_memory(base+range.rva,bytes.data(),bytes.size()) || build_identity::sha256(bytes)!=range.sha256) {
                ui_models_verified=false;log("CLIENTFIELD UI MODEL sync unavailable: changed native range=%x",range.rva);break;
            }
        }
    }
    const HookSpec ui_model_finalize{clientfield_ui_models::finalize_rva,"\x40\x53\x48\x83\xec\x20",6,
        reinterpret_cast<void*>(&clientfield_finalize_hook),reinterpret_cast<void**>(&native_clientfield_finalize)};
    if(ui_models_verified) {
        // The verified convert routine's `mov rax,[rip+disp32]`: the string table pointer.
        int32_t displacement{};
        if(read_memory(base+clientfield_ui_models::convert_string_rva+7,&displacement,sizeof(displacement)))
            fault_string_table=base+clientfield_ui_models::convert_string_rva+11+displacement;
    }
    if(ui_models_verified && entry_ok(ui_model_finalize,"clientfield finalize"))active_hooks.push_back(ui_model_finalize);
    else ui_models_verified=false;
    // Optional: scriptmover clientfield capacity needs the registry
    // initializer's entry and its four-word bank-8 line exactly as inspected.
    bool scriptmover_hooked=false;
    for(const auto& candidate:scriptmover_capacity::profiles)if(candidate.game==profile->sha256) {
        std::array<char,scriptmover_capacity::bank_site.size()> site{};
        const HookSpec init_clientfields{scriptmover_capacity::init_rva,scriptmover_capacity::init_entry.data(),
            scriptmover_capacity::init_entry.size(),reinterpret_cast<void*>(&init_clientfields_hook),reinterpret_cast<void**>(&native_init_clientfields)};
        if(!read_memory(base+scriptmover_capacity::bank_site_rva,site.data(),site.size()) ||
           std::string_view(site.data(),site.size())!=scriptmover_capacity::bank_site)
            log("SCRIPTMOVER CLIENTFIELDS unavailable: changed native bank line");
        else if(entry_ok(init_clientfields,"clientfield initializer")) {
            active_hooks.push_back(init_clientfields);scriptmover_lookup_rva=candidate.lookup_rva;scriptmover_hooked=true;
        }
    }
    // Optional: toplayer clientfield capacity also needs that initializer,
    // its five-word set-5 line, the change check and the player-state copy
    // exactly as inspected, plus near code for the change-check thunk.
    bool toplayer_hooked=false;
    if(scriptmover_hooked) {
        namespace tc=toplayer_capacity;
        toplayer_legacy=profile==&game_build::legacy;
        std::array<unsigned char,tc::bank_site.size()> site{};
        std::array<unsigned char,0x2e> check{};
        std::array<unsigned char,tc::copy_entry.size()> entry{};
        std::array<unsigned char,tc::copy_store.size()> store{};
        const HookSpec copy{tc::copy_rva,reinterpret_cast<const char*>(tc::copy_entry.data()),15,
            reinterpret_cast<void*>(&copy_player_state_hook),reinterpret_cast<void**>(&native_copy_player_state)};
        if(!read_memory(base+tc::bank_site_rva,site.data(),site.size()) || site!=tc::bank_site ||
           !read_memory(base+tc::check_rva,check.data(),check.size()) || check!=tc::check_bytes(toplayer_legacy) ||
           !read_memory(base+tc::copy_rva,entry.data(),entry.size()) || entry!=tc::copy_entry ||
           !read_memory(base+tc::copy_store_rva,store.data(),store.size()) || store!=tc::copy_store)
            log("TOPLAYER CLIENTFIELDS unavailable: changed native set line, change check or player-state copy");
        else {
            try {
                if(!toplayer_code.prepare(base))throw std::runtime_error("near code could not be prepared");
                const auto thunk=toplayer_code.function(tc::check_thunk(base+tc::memcmp_rva(check)));
                if(!toplayer_code.seal())throw std::runtime_error("near code could not be sealed");
                const auto delta=static_cast<int64_t>(thunk)-static_cast<int64_t>(base+tc::call_rva+5);
                if(delta<INT32_MIN || delta>INT32_MAX)throw std::runtime_error("thunk out of reach");
                auto& edit=toplayer_edits[0];
                edit.rva=tc::call_rva;edit.size=5;
                std::copy_n(check.begin()+tc::call_offset,5,edit.original.begin());
                edit.replacement=edit.original;
                const auto relative=static_cast<int32_t>(delta);
                std::memcpy(edit.replacement.data()+1,&relative,4);
                if(!weapon_patch::Transaction::valid(toplayer_edits))throw std::runtime_error("invalid change-check edit");
                if(entry_ok(copy,"player-state copy")){active_hooks.push_back(copy);toplayer_hooked=true;}
            } catch(const std::exception& error) {log("TOPLAYER CLIENTFIELDS unavailable: %s",error.what());}
        }
    }
    const HookSpec lua_chunks{game_build::addresses.lua_load_buffer,"\x40\x53\x48\x81\xec\x70\x01\x00\x00",9,
        reinterpret_cast<void*>(&lua_load_buffer_hook),reinterpret_cast<void**>(&native_lua_load_buffer)};
    if(entry_ok(lua_chunks,"Lua diagnostic"))active_hooks.push_back(lua_chunks);
    if(profile->has_steam_capacity_tables) {
        // Optional: the mod preview's $black fallback must load the verified
        // slot; otherwise the engine function stays unhooked.
        {
            namespace mp=mod_preview_fallback;
            const auto function=mp::function_rva(profile==&game_build::legacy);
            std::array<unsigned char,mp::fallback_pattern.size()> site{};
            const HookSpec preview{function,mp::entry_signature,mp::entry_size,
                reinterpret_cast<void*>(&mod_preview_hook),reinterpret_cast<void**>(&native_mod_preview)};
            if(!read_memory(base+function+mp::fallback_offset,site.data(),site.size()) || !mp::fallback_verified(site.data(),function))
                log("MOD PREVIEW guard unavailable: the $black fallback changed");
            else if(entry_ok(preview,"mod preview"))active_hooks.push_back(preview);
        }
        // Optional: the effect-atlas copy must jump to the verified copy that
        // reads both textures; otherwise it stays unhooked.
        {
            namespace ac=atlas_copy_guard;
            std::array<unsigned char,ac::tail.size()> tail{};
            std::array<unsigned char,ac::reads.size()> reads{};
            const HookSpec atlas{ac::function_rva,ac::entry_signature,ac::entry_size,
                reinterpret_cast<void*>(&atlas_copy_hook),reinterpret_cast<void**>(&native_atlas_copy)};
            if(!read_memory(base+ac::tail_rva,tail.data(),tail.size()) || !ac::tail_verified(tail.data()) ||
               !read_memory(base+ac::reads_rva,reads.data(),reads.size()) || !ac::reads_verified(reads.data()))
                log("ATLAS COPY guard unavailable: the effect-atlas copy changed");
            else if(entry_ok(atlas,"effect atlas copy"))active_hooks.push_back(atlas);
        }
        // Optional: the zone page budget grows only through BO3's own verified
        // page routine and lock.
        {
            namespace pb=page_budget;
            const auto& p=pb::profiles[profile==&game_build::legacy?1:0];
            decltype(p.add_bytes) add{};
            decltype(p.insert_bytes) insert{};
            std::remove_const_t<decltype(pb::index_bytes)> index{};
            decltype(p.commit_bytes) commit{};
            if(read_memory(base+p.add,add.data(),add.size()) && read_memory(base+p.insert,insert.data(),insert.size()) &&
               read_memory(base+p.index,index.data(),index.size()) && read_memory(base+p.commit,commit.data(),commit.size()) &&
               pb::verified(p,add.data(),insert.data(),index.data(),commit.data()))
                native_page_budget_add=reinterpret_cast<PageBudgetAdd>(base+p.add);
            else log("PAGE BUDGET unavailable: the zone page routines changed");
        }
    }
    // Optional: per-mod loadout saves need the storage-context lookup exactly
    // as verified, calling the expected check and scanning the slot table.
    bool provider_storage_hooked=false;
    {
        const auto& a=game_build::addresses;
        const auto address=base+a.storage_context;
        std::vector<unsigned char> code(provider_storage::pattern_size(provider_storage::lookup_pattern));
        const auto targets=a.storage_context && address+code.size()<=image_end && read_memory(address,code.data(),code.size())?
            provider_storage::lookup_targets(code.data(),address):std::nullopt;
        const HookSpec storage_lookup{a.storage_context,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10",10,
            reinterpret_cast<void*>(&storage_context_hook),reinterpret_cast<void**>(&native_storage_context)};
        if(!targets || targets->available!=base+a.storage_available || targets->table!=base+a.storage_slots)
            log("STORAGE private saves unavailable: native storage lookup changed");
        else if(entry_ok(storage_lookup,"storage lookup")){active_hooks.push_back(storage_lookup);provider_storage_hooked=true;}
    }
    // Optional: per-mod gametype settings need both getgametypesetting
    // builtins and every native they call exactly as verified.
    bool gametype_settings_hooked=false;
    if(const auto builtins=prepare_gametype_settings(image_end)) {
        const std::array setting_hooks{
            HookSpec{(*builtins)[0]-base,"\x40\x53\x48\x83\xec\x20",6,
                reinterpret_cast<void*>(&server_gametype_setting_hook),reinterpret_cast<void**>(&native_server_gametype_setting)},
            HookSpec{(*builtins)[1]-base,"\x40\x53\x48\x83\xec\x20",6,
                reinterpret_cast<void*>(&client_gametype_setting_hook),reinterpret_cast<void**>(&native_client_gametype_setting)}};
        gametype_settings_hooked=entry_ok(setting_hooks[0],"gametype setting") && entry_ok(setting_hooks[1],"gametype setting");
        if(gametype_settings_hooked)active_hooks.insert(active_hooks.end(),setting_hooks.begin(),setting_hooks.end());
    }
    for(const auto& h:active_hooks) if(!entry_ok(h,"function")) {
        return fail(2,"Another native patch has changed a game function needed by Workshop Stack. This combination is not supported. See bo3_stack.log for the conflicting function. Restart BO3 after changing the patch setup.");
    }
    {std::lock_guard lock(stack_lock);seed_locked();}
    if(profile->pre2023_arxan) {
        if(!pre2023_compat::apply(base,pe->OptionalHeader.SizeOfImage)) {
            const auto& result=pre2023_compat::transaction;
            log("COMPAT pre2023 refused error=%d rva=%x rollback_ok=%d",static_cast<int>(result.error),result.failed_rva,result.rollback_ok);
            return fail(6,"The game's native patch state could not be verified. Only original or recognized compatible patch bytes are accepted. See bo3_stack.log for details, then restart BO3.");
        }
        log("COMPAT pre2023 verified %zu sites; applied=%zu reused=%zu",pre2023_compat::site_count,
            pre2023_compat::transaction.applied,pre2023_compat::transaction.reused);
    } else {
        if(profile->sites.size()!=std::size(compat_sites))
            return fail(6,"The build profile's native compatibility site table is incomplete. No game patches were applied.");
        const std::span<const CompatSite,std::size(compat_sites)> sites(profile->sites);
        if(!native_compat::apply(base,sites)) {
            const auto& result=native_compat::transaction;
            log("COMPAT refused error=%d rva=%x rollback_ok=%d",static_cast<int>(result.error),result.failed_rva,result.rollback_ok);
            return fail(6,"The game's native patch state could not be verified. Only original or recognized compatible patch bytes are accepted. See bo3_stack.log for details, then restart BO3. If using T7, let it finish loading before activating Workshop Stack.");
        }
        log("COMPAT verified %zu sites; applied=%zu reused=%zu cleanops=%zu foreign=%zu first_foreign=%x",sites.size(),native_compat::transaction.applied,
            native_compat::transaction.reused,native_compat::transaction.cleanops,native_compat::transaction.foreign,native_compat::transaction.first_foreign_rva);
    }
    const auto rollback=[&]() {
        const bool ok=profile->pre2023_arxan?
            pre2023_compat::restore(base,pe->OptionalHeader.SizeOfImage):
            native_compat::restore(base,std::span<const CompatSite,std::size(compat_sites)>(profile->sites));
        log("COMPAT rollback owned changes only: %s",ok?"ok":"incomplete; restart required");
    };
    if(MH_Initialize()!=MH_OK){rollback();return fail(9,"The native hook library could not initialize. Restart BO3 before retrying.");}
    for(const auto& h:active_hooks) {
        const auto status=MH_CreateHook(reinterpret_cast<void*>(base+h.rva),h.hook,h.original);
        if(status!=MH_OK){log("ERROR native hook %s",MH_StatusToString(status));MH_Uninitialize();rollback();return fail(10,"A native game hook could not be created. See bo3_stack.log for the hook error, then restart BO3.");}
    }
    if(MH_EnableHook(MH_ALL_HOOKS)!=MH_OK){MH_DisableHook(MH_ALL_HOOKS);MH_Uninitialize();rollback();return fail(11,"A native game hook could not be activated. Restart BO3 before retrying.");}
    const bool t7_notify_ok=t7_adapter.start();
    if(!t7_notify_ok) {
        if(win_paths::is_wine()) {
            log("T7 COMPAT DLL load notifications unavailable under Wine; continuing without Scroptss 3.04 repair");
        } else {
            MH_DisableHook(MH_ALL_HOOKS);MH_Uninitialize();rollback();
            return fail(14,"Windows could not register native-module compatibility notifications. Restart BO3 before retrying.");
        }
    }
    page_owner_hooked.store(page_owner_ok,std::memory_order_release);
    report_t7();
    if(MH_CreateHookApi(L"kernel32","ExitProcess",reinterpret_cast<void*>(&exit_process_hook),reinterpret_cast<void**>(&native_exit_process))==MH_OK &&
       MH_CreateHookApi(L"ntdll","NtTerminateProcess",reinterpret_cast<void*>(&terminate_process_hook),reinterpret_cast<void**>(&native_terminate_process))==MH_OK &&
       MH_EnableHook(MH_ALL_HOOKS)==MH_OK)log("EXIT diagnostic ready fault_logger=%d",AddVectoredExceptionHandler(0,&fault_logger)!=nullptr);
    else log("EXIT diagnostic unavailable");
    if(field_registration_verified) {
        clientfield_sharing.store(true,std::memory_order_release);
        log("CLIENTFIELD sharing ready: server registrar, lookup, builtin and context policies verified");
    }
    // The network table itself is swapped at the next idle frontend frame.
    if(scriptmover_hooked)scriptmover_pending.store(true,std::memory_order_release);
    if(toplayer_hooked)toplayer_pending.store(true,std::memory_order_release);
    if(ui_models_verified) {
        ui_model_sync.store(true,std::memory_order_release);
        log("CLIENTFIELD UI MODEL sync ready: finalize, checksum and string routines verified");
    }
    if(gametype_settings_hooked) {
        gametype_settings_ready.store(true,std::memory_order_release);
        log("GAMETYPE SETTINGS per-mod values ready: both builtins, their natives and the gametype dvar verified");
    }
    if(provider_storage_hooked) {
        provider_storage_ready.store(true,std::memory_order_release);
        log("STORAGE per-mod loadout saves ready: storage lookup verified");
    }
    if(profile->has_steam_capacity_tables) {
        activate_sound_expansion(*profile);
        activate_stream_file_expansion(*profile);
        if(weapon_hooks_ok)activate_weapon_expansion(*profile);
        if(weapon_hooks_ok)activate_menu_expansion(*profile);
        if(weapon_hooks_ok)activate_bg_cache_expansion(*profile);
        if(weapon_hooks_ok && fx_checksum_hooked)activate_fx_expansion();
        activate_hunk_expansion(*profile);
        activate_sound_allocation_expansion(*profile);
        activate_material_expansion(*profile);
        activate_empty_image_requests(*profile);
        activate_xpak_candidates(*profile);
        activate_zone_info_table(*profile);
        activate_stash_marks(*profile);
        activate_asset_names(*profile);
        activate_client_systems(*profile);
        activate_mesh_image_expansion(*profile);
        // Before entry expansion: the migration covers only the native entry pool.
        activate_zone_expansion(*profile);
        if(entries_ok)activate_entry_expansion();
        activate_xpak_slots(*profile);
        activate_model_expansion(*profile);
        if(scrvar_hooks_ok)activate_scrvar_expansion(*profile);
        sync_wire_protocol();
    }
    capture_stock_objectives();
    capture_stock_gametype_settings();
    log("HOOKS ready with native compatibility; T7 load notifications %s",t7_notify_ok?"active":"unavailable (Wine)");
    details.publish(1,"BO3 Workshop Stack is ready.");
    report.ready=true;SetEvent(signals.ready);
    return 0;
    } catch(const std::exception& error) {
        return fail(1,std::string("Unexpected startup exception: ")+error.what());
    } catch(...) {
        return fail(1,"Unexpected startup exception.");
    }
}
}
// HavokScript's package.loadlib calls this only after the user's mod activation.
// Return no values on failure; the Lua bootstrap reports it without touching an
// unverified VM layout. The existing EXE can still use the ready/failed events.
extern "C" __declspec(dllexport) int BO3Stack_Initialize(void* vm) {
    stack_status::Signals signals(GetCurrentProcessId());
    stack_status::SharedDetails details(GetCurrentProcessId());
    const HANDLE events[]{signals.ready,signals.failed};
    initialize_thread.store(GetCurrentThreadId());
    // Startup normally takes 1-3 s but can take over a minute on a busy CPU;
    // timing out leaves a dialog (often behind the game) while startup finishes.
    const auto result=signals?WaitForMultipleObjects(2,events,FALSE,180000):WAIT_FAILED;
    initialize_thread.store(0);
    if(result!=WAIT_OBJECT_0) {
        const auto message=result==WAIT_OBJECT_0+1?details.message():std::string();
        const auto fallback=result==WAIT_TIMEOUT?"Startup timed out. Restart BO3; if using T7, wait until it is fully loaded before activating Workshop Stack. See bo3_stack.log in this mod's folder.":"Startup failed before diagnostic details were available. Restart BO3 and check bo3_stack.log in this mod's folder.";
        // A Windows dialog works even on a rejected/downpatched executable,
        // where calling hard-coded Lua functions or writing VM objects is unsafe.
        win_paths::show_error_box(message.empty()?fallback:message.c_str(),"BO3 Workshop Stack - startup failed");
        return 0;
    }
    *lua_runtime::top(vm)++=lua_runtime::Object{1,0,1};
    return 1;
}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH) {
        module=instance; DisableThreadLibraryCalls(instance);
        const auto thread=CreateThread(nullptr,0,start,nullptr,0,nullptr);
        if(thread) CloseHandle(thread);
    }
    return TRUE;
}
