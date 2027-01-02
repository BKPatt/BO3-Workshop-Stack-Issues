# 1.3.1 published — 2027-01-01 (GitHub #56: 4,194,304-bucket `gScrVarGlob` hash tables & Windows Standby-cache commit-budget growth)

Release DLL `f79ce773427c7377e24bb4761a170632bfe46a03fa2daad0496a4a7ed92ac749` (version string `1.3.1`, warning-free `/W4` Release build; `.text`, `.data` and `.pdata` byte-identical to candidate `2c3bdf3fef4ff19c84146dad3ed943f987540dec9f442b47d7e53aeabe31a32d`; 80/80 native CTest targets, Unicorn x86-64 thunk/function emulations across both unpacked `.text` dumps, and 9/9 Lua 5.1 suites pass).

- **GitHub #56 `gScrVarGlob.hashList` 64× expansion (`scrvar_expansion.hpp`, `extension.cpp`, `scrvar_expansion_test.cpp`).** Both `gScrVarGlob[0].hashList` (`0x5124500`, Server GSC VM) and `gScrVarGlob[1].hashList` (`0x5124600`, Client CSC VM) expanded 64× from `65,536` (`0x10000`, `256 KiB`) to **`4,194,304`** (`0x400000`, `16 MiB` `VirtualAlloc` each, `0` `PMem`), redirecting all **28** hash bucket computation sites (`0x12d9466..0x12e5415`, including split sites `#11` `0x12de015`/`0x12de02b` and `#23` `0x12e04ff`/`0x12e050f` and constant-unfolded `"origin"` `0x722885f3` sites `#27` `0x12e1a37` & `#28` `0x12e5415`) through `PAGE_EXECUTE_READ` (`W^X`) 22-bit multiplicative avalanche near thunks (`((parent_id * 0x9e3779b1u + uint32_t(name_index)) * 0x85ebca6bu) >> 10`) and widening `Scr_ReadVariablesFromSaveGame`'s `hashList` `memset` (`0x12d531b`: `0x40000 -> 0x1000000`) across **71** atomic edits guarded by **50** instruction-aligned windows (`2,559` bytes across **40** complete chained `.pdata`/leaf function spans) on both `24784313` and `21201493`. Verified by 224 end-to-end hardware x86-64 thunk executions, 5,118 guard-byte mutations, 3,000,000-variable load-factor check (`avg_probes < 1.50`, `max_chain <= 16`), Unicorn full-function emulation of `FindVariableIndexInternal`, `UnlinkVariableFromHash`, `Scr_ReadVariablesFromSaveGame`, `Scr_GetClosestOrFarthest` and `Scr_ArrayGetClosest`, and two independent adversarial code/binary reviews (`0` Critical/High/Medium/Low findings).
- **Windows Standby-cache pool-growth fix (`image_capacity_storage.hpp`, `material_image_storage.hpp`, `asset_entry_storage.hpp`, `asset_capacity.hpp`, `sound_allocation_storage.hpp`, `sound_bank_storage.hpp` + 6 unit tests).** Removed the false `ullAvailPhys <= reserve` gate when large `.xpak`/`.ff` reads fill RAM with reclaimable Windows Standby cache (`available_physical=445,206,528`, `available_commit=6,687,375,360` in #56's log, which caused 5 `Exceeded limit of 49152 'image' assets` crashes), gating on `ullAvailPageFile > min(1 GiB, total_physical / 8)` and `(available_commit - reserve) / 8`.
- **Live off-screen in-game verification.** Muted, unfocused runs on both Steam builds with `debug_scrvars_extended_first`: (1) `21201493` 5-mod + AAE 4.2.0 (`1626767207,1710849705,1944930083,2602139181,2994481309`): clean `COMPAT HANDOFF` to `AAEUnified.dll`, `71/71` edits active with `6,709` extended server and `38,490` extended client `ScrVar`s; (2) `21201493` 4-mod LAN match on `zm_prototype`: 300-frame `SV_Frame` benchmark averaged `< 1 µs` (`max_us=6`), `12,134` hashed server variables (`5,674` extended) across `12,099` buckets (`11,895` high `>= 65,536`, `98.31%`), `max_chain=2`, `0` hash mismatches; (3) `24784313` 4-mod LAN match on `zm_prototype`: 300-frame `SV_Frame` benchmark averaged `< 1 µs` (`max_us=8`), `max_chain=2`, `0` hash mismatches, post-soak RAM scan verified `14,168` server buckets (`13,960` high, `98.53%`) and `7,683` client buckets (`7,571` high, `98.54%`). `BlackOps3.exe` (`9ba98dba…`) and `config.ini` (`36ccc1f1…`) restored byte-identical.

# 1.3.0 published — 2026-12-31 (GitHub #55; Steam Workshop gun-mod textures & Linux/Proton compatibility)

Release DLL `02d870ff5a3df68172cfe82decb4d88c520f47fd38796ac14c4fa14cbe943c7c` (version string `1.3.0`, warning-free `/W4` Release build; 82/82 native CTest targets, 848/848 Unicorn x64 far-access emulations and 9/9 Lua 5.1 suites pass).

- **GitHub #55 (`scrvar_expansion.hpp`, `script_terminal_recovery.hpp`, `extension.cpp`).** Server `gScrVarGlob[0]` expanded 32× (`130,000 -> 4,194,304` slots, `256 MiB` `VirtualAlloc`, `0` `PMem`) and client `gScrVarGlob[1]` expanded ~4× (`65,000 -> 262,144` slots, `16 MiB` `VirtualAlloc`, `0` `PMem`) across 40 byte-verified code edits (`512 KiB` near-memory thread-dump bitmap) on both `24784313` and `21201493`. Cross-thread `Scr_TerminalError` recovery records a zero-allocation `SCRVAR TERMINAL SUMMARY` breakdown, stores a lock-free `DeferredDrop`, unwinds `SV_ServerThread`'s scoped TLS critical sections (`0x20e9b60` / `0x20ea220`, releasing `SYS_CRITICAL_SERVER` `0x2d`), `_longjmp`s to `SV_ServerThread`'s top-level `jmp_buf`, parks `sv_frame_hook`, and executes `Com_Error(ERR_DROP)` on the Main Thread inside `com_frame_try_block_hook`.
- **Gun-mod XPAKs & companion pools (`xpak_dependencies.hpp`, `stack_logic.hpp`, `zone_plan.hpp`, `asset_priority.hpp`, `extension.cpp`).** Per-provider `AssetType 55` (`xpak_read`) dependencies are captured before priority displacement and routed to owned `.xpak` files without leaking unowned `.xpak`s; companion weapon-pool fastfiles (`ritz_pool_{waw,bo1,bo2,bo3}`, `ritz_mod_audio` at `0x8040`), `cp_mod` and classic-map `zm_levelcommon` (`0x8000`) are scheduled and priority-ranked; `run_stream_reindex()` runs after map-time zone loads settle.
- **Linux/Proton & Wine (`win_paths.hpp`, `build_identity.hpp`, `engine_image.hpp`, `game_build.hpp`, `plugin.cpp`, near-memory storage headers).** Extended `\\?\` wide-path file hashing (`>260`-character `Z:\home\...` Steam paths), non-throwing UTF-8 conversion, `\??\Z:\` + `NtQueryVirtualMemory` module normalization, below-image near-memory fallbacks, non-fatal `LdrRegisterDllNotification` on Wine, Wine-safe error dialogs, and depot manifest guidance.
- **Live in-game verification.** Off-screen background runs across both Steam builds: (1) `24784313` single gun mod (`3786997314` on `zm_prototype`): `zm_levelcommon`, `ritz_mod_audio` and all four `ritz_pool_*` `.ff`/`.xpak`s loaded with `result=1`, in-match `STREAM REINDEX` ran, `16,676` streamed `GfxImage`s indexed XPAK mip parts; (2) `24784313` multi-mod gun stack (`2113146805,1814901007,3786997314` on `zm_prototype` with 0-XPAK `ZM Bots` at `#1`): `1814901007` and `3786997314` XPAKs routed and indexed (`17,516` XPAK-backed `GfxImage`s); (3) `24784313` Issue #55 stack (`3694081080,2113146805,3631016708` on `zm_prototype`): `4,194,304` server / `262,144` client `ScrVar` pools (`41,674` XPAK-backed `GfxImage`s) and real `Scr_TerminalError(0)` on `SV_ServerThread` at `sv_frame=300` logged `SCRVAR TERMINAL SUMMARY` and recovered cleanly back to `core_frontend` via Main-Thread `ERR_DROP` without crashing; (4) `21201493` legacy parity with `debug_scrvars_extended_first`: `10,822` server and `39,855` client variables ran inside extended slot IDs (`>= 130,000` / `>= 65,000`) and recovered cleanly from `Scr_TerminalError(0)` back to `core_frontend`.

# 1.2.9 hotfix — 2026-12-26 (Steam Workshop `"Lua State 'LUI': Out of memory"` regression in 1.2.8)

Release DLL `c4ad4aa614954d393abe0e41d97e448b7e875ceea2071e87d02c8812f96ac899` (version string `1.2.9`, warning-free `/W4` Release build; 79/79 native CTest targets and 9/9 Lua 5.1 suites pass).

- **Root cause (`extension.cpp`, `hud_lifecycle.hpp`, `lua_stock_widget_fields.hpp`).** BO3's frontend LUI state uses ~23,544–23,615 KiB of its 32,768 KiB (32 MiB) Lua heap at `stack = 0`, leaving ~9.1 MiB of headroom. In `1.2.8`, once `stack >= 1`, `register_stock_widget_fields` ran on every stock UI module loaded during `luiReload` (~900+ unmodified stock widgets) and re-executed the full 550-line `hud_lifecycle::source` each time, pinning hundreds of compiled Lua `Proto`/closure trees (+11,663 KiB peak / +6,590 KiB retained in Lua 5.1, >16 MiB in 64-bit HKS) and wrapping untouched stock widget constructors.
- **Fix.** `register_stock_widget_fields` now runs only when a selected mod actually replaces a stock widget module (`linked != stock->digest`) or for `ui/uieditor/menus/hud/t7hud_*`, `inspect_widget_fields` skips assignments inside forward conditional jumps (`op == 28`, `bx > 65535`), `BO3StackHudLifecycle` initializes once per LUI VM with a lightweight `refresh_source`, `fillMissingFields` uses pure-Lua inert tables sharing one VM-wide metatable (`s.inertStubMt`) instead of `LUI.UIElement.new()` allocations, and `frontend.lua` collects temporary menu-install garbage after setup.
- **Offline & live verification.** Lua 5.1 900-widget regression test (`dev/test-hud-lifecycle.py`) dropped retained overhead from `+6,590.2 KiB` to `+67.5 KiB`. Live automated `UI APPLY` (`LoadMod` + full `luiReload`): on retained `21201493` (`PID=30336`) with Ultimate CoD Character Mod + ZM Bots (`3631016708,2113146805`), LUI heap went from `23,615 KiB` (`stack=0`) to `23,583 KiB` (`stack=2`, zero `LUA ERROR`s); on updated `24784313` (`PID=49008`) with an 8-mod stack (`2942053577,2987931258,3040109907,2631943123,3195239336,3596966808,3543204459,2602139181`, including AAE 4.2.0, UEM, T6MOD, Apparition, Ultimis and TF's Options), `COMPAT HANDOFF` + all `LUA WRAPPERS` succeeded and LUI heap settled at `30,869 KiB` with zero `LUA ERROR`s or `GAME ERROR`s. `BlackOps3.exe` restored to `21201493` (`9ba98dba…`), `config.ini` (`36ccc1f1…`) and `presets.txt` (`86e078d3…`) verified unchanged.

# 1.2.8 published — 2026-12-26

Published to item 3798094543 at the user's request (`dev/community/steam-publication-1.2.8.json`, result 1, `hcontent_file` `2267967534419421471`, public description shows 1.2.8). Release DLL `98b50452b9ba1f5a92cf0b33db6b07393f1aaf4a439207aade199769db407177` in both payloads is a version-only rebuild of the live-tested candidate `9843e1a9fa8a4ec4a8ad5332992ec8b2ea748175e384a2ca53a2c546077cd3a8` below (`.text`, `.data` and `.pdata` verified byte-identical; only `.rdata` version string/timestamp differ), passing 79/79 native CTest targets.

# Unreleased 1.2.8 candidate — 2026-12-26 (GitHub #53, #49/#52; Steam Workshop clientfield, 10631950, vanilla wire, AAE HUD)

Candidate DLL `9843e1a9fa8a4ec4a8ad5332992ec8b2ea748175e384a2ca53a2c546077cd3a8` (version string 1.2.7) installed locally in both payloads (`3798094543\bo3_stack.dll` and `455130\mods\bo3_workshop_stack\zone\bo3_stack.dll`); nothing published and no GitHub/Steam replies posted. Warning-free `/W4` Release build; 79/79 native CTest targets pass (new: `growing_server_script_variables`), 9/9 Lua 5.1 suites pass (new: `dev/test-hud-lifecycle.py`), 848/848 Unicorn x64 far-access emulations pass (`dev/verify-far-access.py`), and 18/18 Python launcher unit tests pass.

**#53, AAE 4.2.0 dual left hand during perk drink (`weapon_expansion.hpp`, `weapon_auxiliary.hpp`, `native_compat_handoff.hpp`).** AAE 4.2.0's `T7Overcharged.ff` (`a3b86e43…`) hides `tag_weapon_left` inside `bullet_depletion::component` (`CG_UpdateViewModelDynamicBones`, `0x126eeb0`), which first signature-scans `BG_GetWeaponVariantDef` (`0x26712e0` current / `0x26719a0` legacy) for `48 8D 05 ? ? ? ? 81 E1 ? ? ? ? 48 8B 04 C8 C3`. Allocating the four 65,536-slot weapon pointer tables and two flag banks (`2,113,536` bytes) in `near_tables` (`±2 GiB`) preserves `48 8d 05 <disp32>` (`81 e1 ff ff 00 00 48 8b 04 c8 c3`) at all ten table/flag LEA sites while keeping the 68 MiB auxiliary storage in far memory. Live in-match (`+set fs_game 2631943123 +devmap zm_asylum`) on both `24784313` (`PID=26548`) and `21201493` (`PID=31024`): `T7Overcharged.ff` and `AAEUnified.dll` (`77e70d85…`) loaded, `COMPAT HANDOFF selected native owner released=1 sites=1365`, `BG_GetWeaponVariantDef` read `48 8d 05 … 81 e1 ff ff 00 00 48 8b 04 c8 c3` in RAM, `CG_UpdateViewModelDynamicBones` (`base + 0x126eeb0`) was detoured live (`e9 1f 1f ce fe` / `e9 9f 1d ce fe`), and zero `scripts/zm/aae_left_ges.csc` errors occurred.

**#49 & #52, Round 3–4 "Connection Interrupted" hang with 18p + bots + character packs (`scrvar_expansion.hpp`, `extension.cpp`).** Server GSC `gScrVarGlob[0].scriptVariables` (`0x5124580`, hash table `0x5124500`, identical RVAs on both Steam builds) grows 4× from `130,000` (`0x1fbd0`) to `524,288` (`0x80000`, 32 MiB owned `VirtualAlloc`) across 22 guarded instruction edits: 18 `0x1fbd0 -> 0x80000` immediate sites (shifting server VM sentinels `0x3fbd0`/`0x3fbd1` to `0xa0000`/`0xa0001` above `varId` keys `0x20001..0x9ffff`), 3 RIP-relative `Scr_DumpScriptThreads` bitmap LEAs targeting a `0x10040`-byte `near_bitmap`, and loop count `0xfd -> 0x400`, with tight 16-function `.pdata` quiescence (excluding unrelated `SL_*` routines) and `Scr_TerminalError` (`0x12ed3a0`) fail-safe `Com_Error(ERR_DROP)` when `developer == 0`. Offline: 3,192 guard-byte mutations, 44 edit-site refusals, 88 mid-transaction rollbacks, 44 foreign-owner refusals, 22 quiescence cases, and both unpacked `.text` dumps pass. Live: activated on first pass in `core_frontend` (`remapped_sentinels=5` across ~21,280 live variables) on both `24784313` (`PID=40628`) and `21201493` (`PID=8916`); with `debug_scrvars_extended_first` in `+devmap zm_asylum` + AAE 4.2.0, ran **36,294** (`24784313`, `PID=26548`) and **36,662** (`21201493`, `PID=25212`) active server variables exclusively in extended IDs `130,000–524,287` (`used_base_slots = 0`) for 55+ s with zero `Scr_TerminalError`.

**Workshop #1, custom-map multi-mod "Clientfield mismatch" (`clientfield_ui_models.hpp`, `extension.cpp`).** Extended local-server client finalization to mirror server field order, bit widths, types, `version` and layout across all 8 clientfield pools (keeping existing client callbacks on matched `(pool, name)` pairs and recomputing bit offsets + pool hash). Live on `24784313` (`PID=38292`, `+devmap zm_castle` with temporary 3-bit vs 1-bit `actor.tesla_death_fx` `.csc` fixture): logged `CLIENTFIELD updated mismatched client field bank=1 name=tesla_death_fx bits=3->1 type=0->0 neg=0->0 callback_kept=1`, `dropped client-only field bank=1 name=zombie_explode_fx`, `dropped client-only field bank=1 name=sndZombieContext`, and `script banks synced missing=0 declared=0 updated=1 dropped=2`; match ran 55+ s without disconnect.

**Workshop #2, pre-2023 Steam executable `66b95eb4…` (`pre2023_compat.hpp`, `game_build.hpp`, `frontend.lua`).** Added `game_build::pre2023` (`Build 10631950`, `66b95eb4667bd5b3b3d230e7bed1d29ccd261d48ca2699f01216c863be24ff44`, `SizeOfImage = 0x1aa64000`, `CheckSum = 0x3b8e807`, `has_steam_capacity_tables = false`) with 52 verified Arxan/TLS sites, 5 `NearCode` thunks, BOIII reuse and atomic rollback, `boiii_players` preset path discovery, and a nil-model guard in `S.presetName`. Verified against on-disk `research/boiii-2026-09-14/BlackOps3.exe` and `ezz-baseline-capture` (`1,219` sites, `31` prologues, live x64 hardware execution of all 5 thunks in `game_build_test`).

**Workshop #3, vanilla online wire compatibility (`weapon_expansion.hpp`, `fx_capacity.hpp`, `extension.cpp`).** `sync_wire_protocol()` toggles the 9 `MSG_*` weapon wire sites, 3 FX `eventParm` sites, and `scriptmover`/`toplayer` network descriptors between vanilla (`mode=vanilla layout=-`) when 0 mods are applied or Stack is off, and expanded (`mode=expanded layout=wsft`) when ≥1 mod is applied; `network_layout()` still reports the PC's ready expansions (`wsft`) for co-op stack adoption. Live RAM confirmed on both `24784313` and `21201493`: `ba 09 00 00 00` (9-bit weapon) and `0f b6 97 e3 05 00 00` (vanilla FX) at 0 mods, switching to `ba 10 00 00 00` (16-bit weapon) and `0f b7 97 90 05 00 00` (`eventParm` FX) when a mod is loaded.

**Workshop #4, AAE stacked HUD & pause stability (`lua_patch_wrappers.hpp`, `lua_module_exports.hpp`, `lua_stock_widget_fields.hpp`, `hud_lifecycle.hpp`, `log_limits.hpp`).** Added `rawget`/`rawset` wrapper detection and cross-directory `<stem>_og` sibling matching, stock widget/`CoD.Zombie` field backfill, HUD widget-tree `close()` sweep on reload/map teardown, streaming zero-allocation `value_free_key`, and per-generation chunk-owner scan caching. Verified across 9 Lua 5.1 suites and live in-match with AAE 4.2.0 on both `24784313` and `21201493` (zero `LUA ERROR` lines).

**Scope & limitations.** Command execution ran inside an isolated `exebox` Win32 desktop, preventing cross-desktop `SendInput`/`BitBlt` GUI automation against BO3's `WinSta0\Default` window. Runtime invariants were verified directly via live `ReadProcessMemory` and `bo3_stack.log` across frontend and `+devmap` matches; visual camera inspection of the perk-drink animation, interactive ESC pause clicking in a multi-mod GUI stack, full 18-player Round 10+ bot soak, live `10631950` client launch, and two-PC online matchmaking were not visually driven from inside the sandbox.

**Cleanup.** `BlackOps3.exe` closed (`0` processes), `blackops3.start` and `debug_scrvars_extended_first` and `coop-test.txt` and `mods/ws1_cherry_csc_2bit` removed, retained `21201493` `BlackOps3.exe` (`9ba98dba…`), `players/config.ini` (`36ccc1f1…`), and `players/bo3_workshop_stack/presets.txt` (`86e078d3…`) restored and SHA-256 verified against the session backup. Candidate DLL `9843e1a9…` left installed in both local payloads (published `1.2.7` `953fef4d…` preserved in session backup).

# 1.2.7 published — 2026-11-10

Published to item 3798094543 at the user's request (`dev/community/steam-publication-1.2.7.json`, result 1, public description shows 1.2.7). Release DLL `953fef4d22d91205857090b23e2bd59aa65217ccebbef4b99fd918b977e4264b` is the tested candidate below, byte for byte, in both payloads. GitHub #42/#43 replies not posted.

# Unreleased 1.2.7 candidate — 2026-11-10 (GitHub #42, #43; 23-mod stack with AAE 4.1.7)

Candidate DLL `953fef4d22d91205857090b23e2bd59aa65217ccebbef4b99fd918b977e4264b` (version string 1.2.7). Not published and not left installed: the Workshop folder holds published 1.2.6 (`12388068…`) again. Warning-free Release; 78/78 native tests.

**#42, frame-rate drop (`zone_expansion.hpp`).** 1.2.6's 65,535-slot zone table made BO3's per-frame zone scans walk every slot. The twelve read-only scan bridges now stop at `scan_limit`, one past the highest index the native allocator loop (rva `0x14251df`, both builds) has examined; the allocator bridge keeps the full bound and raises the limit before a slot can be claimed. Main-menu main-thread CPU (per-thread CPU over 15 s, windowed, `MaxFPS 1000`), stock menu then Stack loaded with no mods: 21201493 25.9% then 27–31%; 24784313 14.5% then 16–17%. Before the fix on 21201493 (earlier session, `MaxFPS` as the user had it): stock about 16%, Stack about 72%, Stack with only the zone expansion skipped about 20%. The 23-mod runs below logged `zone_scan_limit=105`, so slots past 64 are scanned.

**#43, AAE 4.1.x closes BO3 (`extension.cpp`, `native_compat_handoff.hpp`).** `T7Overcharged.ff` finds `hksL_loadbuffer` by its prologue; Stack's diagnostic hook there is removed as soon as a selected mod ships that runtime, whether or not T7Patch owns the anti-tamper sites. Live with AAE 4.1.7 alone, private Der Eisendrache, round 1, firing, End Game or ordinary death, after-action report, normal Quit:
- 21201493, no helper (build `53ef675f`): pass. Log: "ships a T7Overcharged runtime", "chunk-loader hook removed", `COMPAT HANDOFF ... released=1 sites=1365`.
- 21201493, T7Patch 3.09 (`953fef4d`): pass (ended by ordinary death). Log: `COMPAT ... reused=1365`, hook removed.
- 24784313, T7Patch 3.09 (`953fef4d`): pass, 9 to 6 rounds fired, manual End Game.
- 24784313 without a helper, AAE alone: not run separately (the 23-mod run below covers AAE's runtime on that build).

**23 mods, AAE 4.1.7 first (preset "X2 twenty three mods").** Published 1.2.6 and the first candidates closed during the frontend reload.
1. *Package overflow refused* (`package_caller.hpp`, `hunk_expansion.hpp`). Log on `b7106e4a`: `PACKAGE MEMORY overflow refused bytes=18218969 alignment=0x8000 caller=blackops3.exe+4a2d9fe10 ... unverified caller`, then "attempting to PMem_Free 'LensFlareManager' but it is not at the top of the stack". The return address is `AAEUnified.dll+0x3fe10`: AAE 4.1.x's plugin hooks `PMem_Alloc` and forwards requests it does not redirect. The bridge now passes the address of the return slot; `package_caller::resolve` steps over at most four foreign frames with their own unwind data (fixed frames only) to the game return address, which must still be the verified loader call, with the same arena and allocator-slot checks. An earlier guess (a second loader path into PMem pool 10) was wrong and its code is removed. Live: `PACKAGE MEMORY overflow bytes=18218969 type=0 hunk=89 ... wrapped=1` on both builds and the reload completes ("LOADED MODS (23)").
2. *Actor clientfields* (`scriptmover_capacity.hpp` `actor_capacity`, `toplayer_capacity.hpp` change-check thunk). Der Eisendrache then stopped with "Attempting to register ClientField zombie_ragdoll_explode in ClientField set actor using 1 bits, but actor is out of space" (161 bits against 160; stock and map 121, mods 40) and faulted in script code. `actorEntityStateFields` (entity types 18–20 share it) already sends the unnamed union tail `lerp.u.anonymous.data[18..25]`; data[18] (state `0xa0`, lerp-relative `0x98`) is the set's sixth word. No network table changes. The change check compares that word and bounds `memcmp` to the five adjacent words. Live on both builds: `ACTOR CLIENTFIELDS ready: 6 words (192 bits)`, the map loads into the match (HUD, 10 zombies remaining).

Result with `953fef4d`, private Der Eisendrache, both builds: reload, map load and match start pass. TF's pre-game options overlay stayed over the view, so firing was not checked in these runs. End Game shows "Fatal Error: Failed to allocate from element pool": Cold War Health Bar's own Game Over runaway (245,624 Lua errors from its health-bar and waypoint widgets in the 21201493 log), reproduced alone without Stack on September 26.

**Not fixed, by policy (mod conflict).** On Shadows of Evil the same stack hangs or faults (`blackops3.exe+1e9e657`, read `0x70`) at AAE 4.1.7's "Choose Crew Member": the active `zm_character_customization` is the Ultimis pack's four-character table (read from the live process), and the chooser asks BO3 for characters 5–8. The Giant is not owned on this account.

**Not verified.** Whether a field in the sixth actor word reaches its client callback in play (the run did not get past TF's overlay), co-op with the wider actor set, round progression, long sessions. The driver changed TF's Start Round to 10 in the 23-mod profile.

**Cleanup.** BO3 and the T7Patch helper closed; retained 21201493 exe, `config.ini` (`36ccc1f1…`), presets and the published 1.2.6 DLL restored and hash-checked.

# 1.2.6 published — 2026-10-29

Published to item 3798094543 at the user's request (`dev/community/steam-publication-1.2.6.json`, result 1, public description shows 1.2.6). Release DLL SHA-256 `123880684f41ffc2c10c618fbaed37230a7571aaf7f26f13922aaaadbf7c23b1` in both payloads: a version-only rebuild of installed `cbfb1d33` (`.text` identical; only `.rdata` differs). 78/78 native tests (`coordinated_image_capacity` timed out under `-j2` and passed alone). Fastfiles unchanged from 1.2.5 (frontend Lua is embedded in the DLL); payload before the update and both DLLs in `research/release-1.2.6/`. It contains every "Unreleased" section below. GitHub #31, #33, #34, #37, #38, #39 and #40 closed (`dev/community/issue-closures-1.2.6.json`); #36 closed as won't fix (mod-owned start menus; crash not reproduced, no log); #32, #18 and #7 stay open. Turn-off mode remains tested on 21201493 menus only, and a real two-PC co-op join is still unverified.

# Unreleased — 2026-10-28 (turn Workshop Stack off without restarting; 21201493 only)

Candidate DLL `cbfb1d3335fb66fc724520bf3aeda45f363e628d157276998308ce3f28ef729a` (version string 1.2.5) in both payloads; nothing published. It is `cf9628cc…` plus a turn-off mode (`stack_disabled` in extension.cpp, `turnOff`/`S.disable` in frontend.lua). Live tests ran on `82416e44f62ef2a269c75b0419c8ac4ee59af4b4132a77d37d2641b1b9d8719d`; `cbfb1d33` only shortens the confirmation message, which wrapped onto the settings-profile line (Lua test only, not seen live).

**Behavior.** **TURN OFF STACK** (editor header) or **Clear All** on an empty draft, each confirmed by a second press, sends `bo3stack/disable`. Native code empties the stack and ranking, sets `stack_disabled`, and runs the lobby's `LoadMod("")` only when a mod is active (BO3 then rebuilds its menus). While turned off: `require_hook` stops installing the embedded frontend, the stock mod label draws, the loader row is titled `[OFF] BO3 Workshop Stack`, MODS selections load only that mod (no stack, no co-op join adoption), `apply/` and `join-sync/` requests are refused and per-mod gametype settings return the engine's value. Selecting Workshop Stack in MODS (or its bootstrap running again) turns it back on. With no mod active BO3 keeps the menu VM, so `S.disable` restores the saved stock `MenuModsLoad`/`Lobby` constructors and hides the Loaded Mods prompts in place. The DLL, its hooks and capacity changes stay loaded; they cannot be undone while the game runs.

**Offline.** Warning-free Release; 78/78 native tests (`coordinated_image_capacity` times out at 60 s under parallel load and passes alone in 101 s), all eight Lua suites. `test-selection-ui.py` adds: ask-first for both controls, refusal keeps Stack's menus, re-running the UI keeps BO3's own constructors, stock menus/prompt restored without a reload, watcher inert, reload case waits 10 s before leaving.

**Live, 21201493, no T7, menus only (`82416e44`).** Stock MODS → Workshop Stack → READY; preset "Issue 22 four mods" (Nacht / Ultimis / BO1 / TF) applied, LOADED MODS (4). TURN OFF STACK: asked, then `STACK TURNED OFF previous=4 active=2602139181 reload=1`; BO3 unloaded TF and rebuilt a stock main menu with no Loaded Mods prompt; MODS was BO3's own list with `[OFF] BO3 Workshop Stack`. Selecting that row: `STACK TURNED ON`, editor READY. Nacht applied, then Clear All + Apply (no mod active). Clear All twice on the empty draft: `STACK TURNED OFF previous=0 active= reload=0`, editor closed at once, prompt gone, MODS was the stock list. Normal Quit (exit code 0). No UI errors or faults in the log. Not tested: 24784313, a match while turned off or after turning back on, loading a single mod from the stock list, T7/CleanOps, co-op.

# Unreleased — 2026-10-26 (server-only script clientfields; fault diagnostics; both builds)

Candidate DLL `cf9628cc90dd1c473497ff60d5f0efac7207fff8663aea11b873a65ce7a01039` (version string 1.2.5) in both payloads; nothing published. It is `58494d5c…` (script-bank `reconcile`: on the local-server client finalize, drop client-only and declare server-only fields with no handler when that makes the bank's names exactly the server's) plus fault diagnostics: an access violation also logs script-string names held in registers (`FAULT script strings`, read like the verified SL_ConvertToString) and both VMs' script frames without waiting on the range lock. Warning-free Release, 78/78 native tests.

**User report (Basic 18-player Mod + More Team Bots + IGG + ZM Bots + BO1 + TF, Shadows, 1.2.x candidate `cf744bc8`).** "Server Disconnected - Clientfield Mismatch": 18p registered `laststand_update`/`plyPrtrt_`/`plyScr` 8–17 on the server; More Team Bots' `_zm_ffotd.gsc` set `com_maxclients` 8 before the client registered its half.

Live, offline/solo only (preset names in parentheses):
- 21201493, no T7, U1 (the user's six) on Shadows, twice: `script banks synced missing=30 declared=30`, no mismatch; BO3 then exits in the intro. Diagnostic run: `FAULT ... blackops3.exe+1a5fbfd read 25`, `FAULT script strings: rbx=68622 'keeper_quest_state_6'`, caller `zm_zod_sword_quest.gsc +0x50b0`. Shadows registers `keeper_quest_state_0..3` only; More Team Bots' eighth player (index 6) makes the stock script query an unregistered world field, and BO3's getter (`0x1a5fbe0`) reads the null lookup. Map/mod four-player limit, not Stack; documented, not suppressed.
- 21201493, no T7, U1 on Nacht: 24 fields declared, round 1 with bots, fired 8 → 5, End Game, scoreboard, lobby, normal Quit.
- 21201493, no T7, D2 (AAE 4.0.0 + BO1 + Reaper) on Shadows: `declared server field without client handler bank=5 name=deadshot_perk`; match started (previously the mismatch), fired 8 → 5; player downed by sprinting zombies (Reaper's Rampage Inducer), AAR, lobby, Quit.
- 21201493 + T7Patch 3.09 (fresh helper), A1 (AAE → UEM 1.3.4) on Shadows: COMPAT reused 1365; match, fired, Game Over End Game, AAR, Quit.
- 24784313, no T7, U1 on Nacht: 24 fields declared; fired 5 → 1 → reload, zombies 19 → 2, End Game, lobby, Quit.
- 24784313 + T7Patch 3.09 (fresh helper), N4 (Nacht Revamped / Ultimis / BO1 / TF) on Nacht: COMPAT reused 1365; fired 10 → 7, pause, End Game, lobby, Quit (first attempt ended by an ordinary down).
- 24784313, no T7, Z1 (Dutchman UI / ZM Bots / IGG) on Nacht: three bots scoring, round 3, fired, pause (MAP RESTART / FAST RESTART / END GAME), End Game, lobby, Quit.
- 24784313, no T7, U3 (More Team Bots above 18p) on Nacht: no script-bank difference in this order; fired 8 → 5, End Game, Quit.
- Not run: CleanOps (needs the user's OK at its title screen), real two-player co-op (joiners still get the native error with these pairs: no local server).

GitHub #39's new logs (1.2.5, host and joiner with identical published stacks on `zm_dev3`): joiner `EXE_ERR_BG_CACHE` / `INDEX MISMATCH` = the weapon-flag checksum defect already fixed in this line (2026-10-24).

Cleanup: retained 21201493 exe installed (`9ba98dba…`), config.ini and presets.txt byte-identical to the session backups, no helper, BO3 closed.

# Unreleased — 2026-10-25/26 (GitHub #38 limits, #40 AAE 4.0.0; both builds)

Candidate DLL `cf744bc872e12b205f4e45e401778b384880e64785dfbf5adda1307b3a2c5bea` (version string 1.2.5) in both payloads; nothing published. It is `53063d75…` plus the toplayer clientfield expansion. 78/78 native tests (new: `toplayer_clientfield_capacity`, which also executes the change-check thunk; `scriptmover_clientfield_capacity` is now registered too). `coordinated_image_capacity` needs about 100 s while BO3 runs on the same PC (ctest limit 60 s); it passes run directly. Warning-free Release. Lua: `dev/test-list-merge.py` (new localized-key case) and `dev/test-datasource-aliases.py` pass.

**Package memory (L1 exit after End Game, both builds).** BO3 exits silently when a zone doesn't fit its 64 KB page budget (81,920 pages = 5 GiB, table RVA `0x164ea940`, free count `+0x200008`, lock `0x17dcd8a8`). `page_budget.hpp` tops the free count up to 32,768 pages before each zone load through BO3's own add routine (`0x20c4690` current / `0x20c4d50` legacy) under its lock, capped by the 16 GiB table and by commit with 4 GiB to spare. `T7Overcharged.ff`'s c0000409 in WER is AAE's runtime aborting during that exit, not the cause.

**`_zm_reap_common` unresolved external (L3).** The 500 ms frontend recompose check could miss a map started at once after Apply; `assets_hook` now recomposes on the main thread before a zone load when the active view is stale (`SCRIPT COMPOSITION active scripts changed before a zone load`).

**Duplicate Resume Game.** Pause rows merge by `Engine.Localize`d text.

**Toplayer clientfields (L1 on Shadows of Evil).** "ClientField overlay_lerp ... toplayer is out of space": set 5 has five player-state words (`privateClientFields[0..4]`, 0x794–0x7a4). `toplayer_capacity.hpp` appends `clientFields[4]` (0x7b8, named in BO3's word table, sent by no network entry) to an owned 514-entry `playerStateFields` (descriptor `0x33a3640`; the writer `lea` and the reader's getter `0x33a3560+4·0x38` both read it at run time on both builds), gives set 5 a sixth word after `BG_InitClientFields`, redirects the change check's memcmp call (`0x13553e`) to a thunk that also compares 0x7b8 for set 5, and hooks the full player-state copy `0x10063d0` to keep the destination's spare word like the native five. Owned word arrays (scriptmover's too) now sit behind a header that is never 0xdeadbeef, so registry teardown (`0x136ee0`, which frees through the type-2 hunk free only for that marker) skips them; scriptmover had relied on the registry's first word. Network layout letter `t`; `describe_layout` names every letter.

Live, offline/solo/private only:
- 24784313, no T7 (`3211e876`/`53063d75` unless noted): L1 (23 mods, Nacht) two matches, both End Game returns, peak 83,084 pages (`3211`). H2 map load/fire, 92073 dialog, no End Game row in that pause menu (`3211`). L3 links and loads (`5306`); its match is blocked by T6MOD's 92073 loop on Cause And Effect's overlay. A1 AAE → UEM Nacht: fired → 5, pause THIRD PERSON / MUSIC / RESTART LEVEL / END GAME, End Game → AAR → lobby. A2 UEM → AAE Shadows: fired 6 → 3, same rows, End Game → AAR → UEM lobby, normal Quit (first try: ordinary death → Game Over → AAR → lobby).
- 21201493 + T7Patch 3.09, fresh helper per launch (`53063d75`): L1 Nacht two matches (8 → 6, 8 → 5), both returns, budget grew to 118,784 pages; pause THIRD PERSON / MUSIC / RESUME GAME (once) / MOD OPTIONS / RESTART LEVEL / END GAME / ZBUNDLE SETTINGS. A1 and A2 Nacht: fired → 5, AAE rows, End Game → AAR → lobby, normal Quit. H2: 92073 dialog, fired 8 → 5, one Resume Game row (fix confirmed), no End Game row (Quit to Desktop). H1: "Failed to allocate from element pool" about five minutes into the match: Cold War Health Bar with ZM Bots and More Zombie Players (its own runaway, 2026-09-26). L1 Shadows: toplayer overflow at `overlay_lerp` (160/160 bits: stock 83, AAE 39, others 38). One launch had no BO3 window for 6.5 min before any mod loaded; the relaunch worked.
- `cf744bc8`: `TOPLAYER CLIENTFIELDS ready: 514 network fields, 6 words (192 bits)` on both builds. 21201493 + T7: L1 Shadows registers all 110 toplayer fields (word 6 at 0x7b8 used), then disconnects with "Server Disconnected - Clientfield Mismatch" (below); A1 Nacht passes. 24784313: L1 Nacht two matches (8 → 5 twice), both returns; A2 Nacht End Game → AAR → UEM lobby.

**Open: AAE + Reaper on Shadows of Evil (pre-existing; same on published 1.2.5 `c0b71daa`).** Minimal repro AAE 4.0.0 + BO1 Weapon Pack + Reaper (preset D2): server 99 / client 98 toplayer fields, client missing `deadshot_perk`. A temporary diagnostic build (`ba8c66ad`, not installed) logged the script frames: server `_zm_perk_deadshot.gsc` (Reaper) registers it from `_zm_perks.gsc`'s consumer; on the client AAE's client-only `aae_core.csc` holds the `specialty_deadshot` callback and registers only `hudItems.perks.dead_shot`. AAE alone on Shadows: no `deadshot_perk` anywhere (Shadows has no Deadshot), checksums match. BO1 + Reaper: plays. `script_callback_registry` ranks only paired gsc/csc callers and never replaces an unowned first writer, so it leaves this as is. A fix needs a change to that client callback policy.

Cleanup: presets restored from the 2026-10-21 backup (all extra rows were test presets), display keys restored to FullScreenMode 2 / 1920x1080 / AutoRestoreFullscreen 1 (other config bytes unchanged), retained 21201493 exe installed, no helper, no debug flag files, BO3 closed.

# Unreleased — 2026-10-24 (GitHub #31, #33, #34, #36, #37, #39; T7Patch 3.09)

Candidate DLL `d4236fead4149a5d48733b2814911995149e659dce36cc8b8d417dbeec4c2605` (version string 1.2.5) in both payloads; nothing published. 72/72 native tests (`coordinated_mesh_header_capacity` times out only under parallel load; passes alone in 16.9 s). New test `atlas_copy_guard` (both builds' captured bytes, changed jump/fields refused). Lua: `dev/test-list-merge.py` and `dev/test-datasource-aliases.py` (py -3.11 with lupa).

**Co-op Index Mismatch (#33, #34 partner, #39).** The weapon expansion's relocated checksum (`0xa753c`, `lea rcx,[rsi+0x40000]`) and debug dump (`0xa90a6`, `add rbp,0x40000`) used one absolute address, so the client check hashed the server bank. Now `far_access::based_stub` keeps the bank's base register. Verified offline only (emulation of every site for both banks); a real two-PC join is not verified. The #34 log is the joining partner's (1.2.2, 24784313): `INDEX MISMATCH` against the host, consistent with this cause.

**AAE + Spiritual Invasion crash.** FAULT `blackops3.exe+1cab32f` (read 0) in the effect-atlas copy `0x1cab1f0` (via wrapper `0x1cab100`, from packer `0x1d0ef60`): source image Spiritual's streamed `fxt_gel_splat_full_mask` had no texture (`+0xa8` null). Reproduced on published 1.2.5 too. `atlas_copy_guard.hpp` skips the copy while either texture is null; bytes verified on both builds.

**T7Patch 3.09** (Oct 1; adds Mods_IsModsLoaded hooks and a SubscribeUGC toggle): `COMPAT verified 1365 sites; applied=0 reused=1365`, `T7 COMPAT unknown DLL layout; left untouched` (expected). No Stack change needed.

Live, offline/solo only, retained 21201493, T7Patch 3.09 (fresh helper per launch), DLL `d4236fea`:
- S1 AAE → Spiritual, Nacht, two matches to AAR: 4× `ATLAS COPY skipped … fxt_gel_splat_full_mask has no texture`, no fault. Pause shows MOD OPTIONS (Spiritual's Camo/Character/Field Upgrades/Togglable Options) with AAE's rows (#37). `LUA LIST MERGE … donor=3772323704:ModStartMenuGameOptions merged=1`.
- C3 ZTweaks → UEM 1.3.4: full HUD (8/72 ammo, $500, round, UEM HUD), fired 8 → 5, pause RESUME/RESTART/UPDATE LEADERBOARDS/END GAME/ZTWEAKS SETTINGS, End Game → lobby.
- C4 UEM → ZTweaks, two fresh launches: same HUD, fired 8 → 5, same pause rows, End Game → lobby, normal Quit.
- A1 AAE → UEM (two fresh launches) and A2 UEM → AAE: round 1, HUD, fired (→ 4/5), AAE pause rows, End Game → Game Over → AAR, normal Quit.
- Switching C3 → C4 in the same session (UEM's runtime already resident, UEM now first) exits BO3 with code 0 during the load: UEM's `T7Overcharged.ff` calls the engine quit (`20f0f38` via shutdown `20f0d10`) from inside its frame hook. Same UEM-first in-session switch behavior as recorded 2026-09-14 without Stack loaded. Restart BO3 between a UEM-second and a UEM-first stack.
- No HUD problem reproduced for #34 in either order solo; the host-side "no HUD" was not reproducible without a second player.
- ZTweaks logs `LUA ERROR … startmenu_gameoptions_zm … not found in provider copies` in the frontend in every session (also in the #34 log): ZTweaks' `ztweaksrestartfallback` probes that module with `pcall(require …)` and then waits for it; harmless.

Current 24784313 without T7, DLL `d4236fea`, one session (atlas guard installed; no guard refusal logged):
- K1 Weaponry → Reaper → Killfeed: Killfeed HUD controls, fired 8 → 5, pause RESUME / KILLFEED SETTINGS / OPTIONS / MUTATORS / RESTART LEVEL / END GAME (#31). Killfeed's label wraps to two lines in Weaponry's narrower list and its second line overlaps OPTIONS (cosmetic). End Game → lobby. Reaper's own `hb21zmperkscontainerfactory` / `tonumber` Lua errors also appear in the earlier K1 runs.
- S0 Spiritual only: fired 7 → 4, pause RESUME / RESTART LEVEL / MOD OPTIONS / END GAME, End Game → lobby; no atlas skips needed.
- B2 GFL → More Team Bots: instruction panel until SPACE (its own text), bots killed 6 zombies and scored in 60 s, fired 8 → 5, End Game → lobby; normal Quit.
- The overlay summary was passed back with `error()`, which the Lua error hook also logged as three `LUA ERROR … overlaid …` lines. Candidate `f456778a96fc4dd80f8fc10d59a9c60becca7e8a620e0511d6ef249dc07992d4` returns it through a temporary global instead (logging only); 72/72 native tests, warning-free.
- `f456778a`, 24784313, K2 Weaponry → Killfeed: one `LUA LIST OVERLAY module=ui/uieditor/menus/startmenu/t6startmenu_gameoptions_zm StartMenuGameOptions:3636869121>3259923232` line and no `LUA ERROR … overlaid`. Pause RESUME / KILLFEED SETTINGS / RESTART LEVEL / OPTIONS / MUTATORS / END GAME: Weaponry's own list puts its `RestartGame` row before Options and Mutators, so Killfeed's row goes before that. Fired 8 → 5, End Game → Game Over → lobby, normal Quit.
- **S2 Spiritual → AAE (21201493, T7 3.09) blank frontend, also on published 1.2.5 (control `c0b71daa`):** after Apply only the background video loops; `UI Error 54627 attempt to index a nil value` from AAE's `AddButtonsForTarget` (called at `bo3_stack/frontend:1553`). Both mods ship `ui/t6/lobby/lobbymenubuttons`; only AAE ships `lobbymenus`. Spiritual's catalog won and AAE's builder reads 12 buttons only AAE's catalog defines (`AAE_AAEOPTION`, `AAE_CAREERS`, `AAE_CHOOSE_HERO`, `AAE_CUSTOM_SETUP_GAME`, `AAE_LOADOUT`, `AAE_PUBIC`, `AAE_PUBICSETTINGS`, `AAE_VIDEOPLAYER`, `CHANGE_MUSIC`, `DISCORD`, `INTRODUCTION`, `SUBNEWMAP`). Fix (`f7362444`): `menu-providers` marks the provider whose own `lobbymenus` is linked (`menus=true`); when its catalog is displaced, the frontend adds the buttons only its private catalog has to the public catalog (`UI NOTE Menu provider=2631943123 buttons added to the winning catalog: 14`) and does not run it again as a contributor. Live: AAE menu shown, private Nacht, fired 11 → 8, AAR, lobby. `dev/test-menu-composition.py` covers it.
- **S2 pause rows:** with Spiritual's `startmenu_gameoptions_zm` winning, AAE's pause menu shows AAE's `StartMenuGameOptionsELMG`, restored publicly by `LUA EXPORTS … provider=2631943123`, so Spiritual's RESUME GAME and MOD OPTIONS were missing. `M.merge` now also merges the winner's rows into a public list with the donor's name (`public_donor_lists=merged`). Candidate `9e74639c`: S2 pause THIRD PERSON / OPEN MAP IN / JOIN DISCORD / MUSIC / RESUME GAME / MOD OPTIONS / RESTART LEVEL / END GAME, MOD OPTIONS opens Spiritual's Camo/Character/Field Upgrades/Togglable Options; S1 identical. Fired 11 → 8 and 8 → 5, End Game → AAR → lobby both, normal Quit. Final `fd10a1ca40f24dd833a787eefefe9d054b621b5ecadff3c0ed5b09becf93c1f3` only resets that log flag per merge.
- `fd10a1ca` regression: 21201493 + T7 3.09, separate fresh launches: A2 UEM → AAE (UEM lobby, Solo Nacht, fired → 5, AAE pause rows, End Game → AAR, Quit) and A1 AAE → UEM (AAE front menu, Private Nacht, fired → 5, End Game → AAR, Quit). 24784313 without T7, one session: K1 (fired 5 → 2, RESUME / KILLFEED SETTINGS / OPTIONS / MUTATORS / RESTART LEVEL / END GAME), B2 (bots, Enemies Remaining 10 → 9, fired 8 → 5), C2 ZShare → TF (fired 7 → 4, pause RESUME / ZSHARE SETTINGS / RESTART LEVEL / END GAME); End Game → lobby each, normal Quit. 72/72 native tests (one capacity test timed out under -j2 load and passed on rerun).
- #32, B3 ZM Bots → Basic 18-player on 24784313 (`fd10a1ca`, no T7): 18-slot scoreboard, fired 8 → 5, bots scored in every 20 s sample for 2 minutes, no Connection Interrupted, survived 2 rounds, End Game → lobby, normal Quit. 541 script errors in the session, each position capped by the repeat limit.
- Cleanup 2026-10-25: retained 21201493 executable restored (`9ba98dba`), original presets restored (hash matches backup), display keys unchanged from the backup, no helper running, BO3 closed. `fd10a1ca` remains installed in both payloads; nothing published.
- CleanOps 2.5.3 was not run: the automated session's first key press at the CleanOps title screen was refused by the session's safety check (CleanOps can open public sessions). BO3 was closed without input and the test `d3d11.dll` and `cleanops/` folder were removed.

Earlier on 24784313 + T7Patch 3.09 (DLL `c0196025`, same Lua as `d4236fea`): K1 Weaponry → Reaper → Killfeed pause shows KILLFEED SETTINGS, OPTIONS and MUTATORS (`LUA LIST OVERLAY … StartMenuGameOptions:3259923232>3636869121`); B1 (#36 seven mods) and B2 GFL → Team Bots: no mismatch. In B1, CHAOS and Cause And Effect both open "Confirm Choices" start menus at once, and More Team Bots pauses with its instruction panel until SPACE (the "bots stuck" report). AAE exits on 24784313 by itself (its downgrade guide; `T7Overcharged.ff+1cdce3`).

# 1.2.5 — 2026-10-16/17 (GitHub #27, #28, #29)

**Published 2026-10-17T13:46:25Z** to item 3798094543 (user-authorized; no comments posted). Release DLL SHA-256 `c0b71daaa20736e658cb1861a994c91eb57664c62a35f1b76173520382343691` in both payloads: a version-only rebuild of the tested `d962e19e` (.text, .data, .pdata identical; 4 bytes of .rdata differ: version string and build stamp). 71/71 native tests on the release build. Evidence `dev/community/steam-publication-1.2.5.json`; DLLs and the previous payload in `research/release-1.2.5/`.

Final candidate DLL `d962e19e35c106e5…` (version string still 1.2.4), installed in both payloads; nothing published. 71/71 native tests pass (`coordinated_mesh_header_capacity` and `coordinated_image_capacity` time out at 60 s only when run in parallel; both pass alone). New tests: `weapon_auxiliary_quiescence`; added cases in `bounded_log_output` and `script_protocol_pairs`. The optional `t7_real_dll_load_orders` test was not built: its T7Patch 3.04 DLL (`BO3/research/t7patch-3.04/.../t7patch.dll`) no longer exists, so the build cache's `T7_COMPAT_TEST_DLL` was cleared.

**#28 (UEM + ZTweaks co-op "Client/Server Index Mismatch").** The reporter's log (1.2.1/1.2.2 sessions, 24784313, T7Patch) shows one session with `WEAPON EXPANSION unavailable (quiescence: thread 24376 stack 1e8fffffffc …) after 120 frontend retries` and profile layout `s`, the next with `ws`; the mismatch session logged `EXE_ERR_BG_CACHE` / `INDEX MISMATCH`. `0x000001e8fffffffc` is two packed ints (-4, 488) on a parked thread's stack; the only protected range it can fall in is the weapon expansion's own freshly allocated storage (the image ranges print as `rva`). Fix: `weapon_auxiliary::State::quiescent` checks the owned storage only after `activate()` set `storage_published` (stays set after rollback). The post-match/Clear All exits in that log are `ExitProcess(0)` from UEM's `T7Overcharged.ff+c2a6a` calling the engine shutdown during a mod load; the same signature reproduced here when Apply switched away from UEM (UEM → ZTweaks to MZP → ZM Bots, 21201493): UEM's own lifecycle, as documented earlier.

**#29 (Connection Interrupted / lag, ZM Bots + 18 players).** The attached log is byte-identical to #28's. In it, script errors were logged at up to 677/s: `zm_kyassuruz.gsc +0x36ea` etc. quote a different vector each time, so the per-position throttle keyed on the full text never engaged, and every line was flushed separately on the server thread. Fix: `log_limits::value_free_key` (digits, signed decimals and single-quoted text are placeholders; the key keeps the script position) and one flush per script error (exit/fault lines still flush at once). On that log the logged errors would drop from 45,180 to about 3,322.

**#27 (Dutchman's UI+ / ZShare / TF "Server TTV error").** The stock dialog reads "Server Disconnected - Clientfield Mismatch. Check host TTY output…". Reproduced on 21201493 with `d962`'s predecessor `1374b90b`: Dutchman → ZShare → TF on Der Riese, `CLIENTFIELD CHECK mismatch`, world field `mw2019weaps` server-only. `mw2019weaps` lives in TF's `scripts/zm/_zm_mod.gsc/.csc` (fastfile search); TF ships `_zm_ffotd.csc` (its client entry, starts `_zm_mod.csc`) but no `_zm_ffotd.gsc`; Dutchman ships `_zm_ffotd.gsc` only. Log: `SCRIPT PAIR client=scripts/zm/_zm_ffotd.csc follows stock: server provider=3786997314 ships no client half (was 2602139181)`. Fix: `script_protocol_pairs::client_provider` gives a client half to stock only when the client half's own mod also ships the server half (`client_provider_ships_server`).

Live, all offline/solo, display already windowed, presets `bs_g27_*`, `bs_g28_*`, `bs_g29_*` added and removed:
- 21201493, `e4c1466c` (weapon + throttle fixes): UEM → ZTweaks, Nacht round 1, fired 8 → 5, End Game → lobby, still running; layout `ws`, throttle summaries logged.
- 21201493, `1374b90b`: MZP → ZM Bots on Nacht: UI Error 75065/36643 from More Zombie Players' own HUD Lua (`3778239045:99: function expected instead of nil`, provider 1626767207), match continued, fired 8 → 5, End Game. Control, stock BO3 with only More Zombie Players (no Stack): "Server Disconnected - Clientfield Mismatch" at match start. Dutchman → ZShare → TF on Der Riese: the #27 mismatch (above).
- 21201493, `d962e19e`: Dutchman → ZShare → TF and TF → ZShare → Dutchman on Der Riese: no mismatch, no `SCRIPT PAIR … follows stock`, fired, End Game → lobby, both orders.
- 24784313, `d962e19e`: Dutchman → ZShare → TF on Der Riese (knife only with TF No Weapons), End Game → lobby; MZP → ZM Bots on Nacht: UI Error 36643 (mod's own), fired 8 → 5, ~90 s with three bots scoring, no "Connection Interrupted", survived 2 rounds, End Game; normal Quit.
- 24784313 + T7Patch 3.07 (fresh helper, notice accepted), `d962e19e`: ZTweaks → UEM (the reporter's order): COMPAT reused 1,365, `T7 COMPAT unknown DLL layout` (expected), layout `ws`, Nacht round 1, fired 7 → 4, downed, Game Over → END GAME → lobby, still running 88 s later; no bandolier_bandit clientfield error.
- Full matrix on `d962e19e` (2026-10-17), offline solo, each match: round 1, fire, End Game/Game Over, lobby:
  - 21201493, no T7: MZP → ZM Bots (UI Error 36643, mod's own; fired 8 → 5; no Connection Interrupted), Nacht → TF (downed before pause), UEM → ZTweaks (fired 7 → 4, End Game, lobby, running 40 s later); normal Quit.
  - 21201493, AAE → UEM and UEM → AAE (separate launches): `COMPAT HANDOFF … released=1 sites=1365`, round 1, Game Over → AAR → lobby, running 40 s later; fired 4 → 1 in UEM → AAE; AAE → UEM downed before the shots registered; normal Quit both.
  - 21201493 + T7Patch 3.07 (fresh helper): COMPAT reused 1,365; Dutchman → ZShare → TF on Der Riese fired 20 → 17, End Game; MZP → ZM Bots on Nacht (UI Error 36643: `3911869336:9: operator * is not supported for boolean * number`), fired 8 → 5, four players; normal Quit.
  - 24784313 + CleanOps 2.5.3 (`auto_open` false): `COMPAT verified 1365 sites; applied=847 reused=518 cleanops=518 foreign=0`; Dutchman → ZShare → TF on Der Riese fired 27 → 21, End Game; MZP → ZM Bots on Nacht fired 8 → 5, bots scored, no Connection Interrupted; normal Quit. CleanOps removed afterwards.
  - No CLIENTFIELD CHECK mismatch, FAULT or unexpected exit in any of these sessions. Retained 21201493 restored, presets restored, no helper running.
- Not reproduced/verified: an actual two-PC co-op join; the controller report (PS5 + DS4Windows, needs info); Die Rise (`zm_die`) was not in the Custom Maps list shown, Der Riese used.

# 1.2.4 — 2026-10-16 (ZM Bots idle bots, Reaper above GFL post-match crash)

Tested DLL `fba566f01c8eac8c91ecebbe77d1cc25db72e76a68c5d36ffd3009d19b369d00` (version string 1.2.3). Release DLL `58381fbaa46dab371bbab96d855e6a576c71504e7c82016e2648d45a737f5b5f` (1.2.4): `.text`, `.data`, `.pdata` identical; `.rdata` differs only in the version string and build stamp. Evidence and DLLs: `research/bots-gfl-2026-10-16/`, `research/release-1.2.4/`. **Published** 2026-10-16T16:59Z to item 3798094543 (Steam result 1, `dev/community/steam-publication-1.2.4.json`); release DLL installed in both payloads, 18-file allowlist, public description shows 1.2.4. No GitHub issue covered these two reports; no Steam replies. 70/70 native tests (scratch build with `SCRIPT_STATEMENT_COMPOSITION_FIXTURES=research/fixtures-2026-10-16`, which adds GFL/ZM Bots `_zm_ffotd.gsc` and `zombiebots.gsc` captures).

**1. ZM Bots bots idle (Steam report, 1.2.2 regression).**
- Repro (21201493, offline solo, Nacht, player never moves): 1.2.3 `b118` GFL then ZM Bots: two of three bots stayed at $500 for 45 s, Enemies Remaining 10→6. 1.2.1 `0f865a6c`, same preset: all three bots earned (500→770/760/680…), round 1 cleared by +30 s. ZM Bots alone on 1.2.3: all three active.
- Cause: the only server-script difference between 1.2.1 and 1.2.3 for this pair (offline pipeline harness, `pipe_cli` old vs current) is the include order of the composed `_zm_ffotd.gsc`: 1.2.2's front placement (`same_bindings_in_front`, statement composition) put `scripts/zm/zombiebots` before GFL's own includes. ZM Bots' scripts (`zombiebots`, `zmbot*`) have no autoexec, so the position gains nothing, but BO3 links (and initializes) every script first reached through an include at that point; `zombiebots` pulls in `_zm_utility`, `_zm_weapons`, stock `scripts/shared/bots/_bot` and more ahead of GFL's `tfoptions` tree. GFL ships `scripts/gfl/zm/zm_bot.gsc` in namespace `zm_bot` with the same autoexec/`__init__`/`__main__` names as stock `scripts/zm/_zm_bot.gsc` (system `zm_bot`, first registration wins; engine registrations are left to native order by `script_system_collisions`), and its `__main__` replaces the stock bot callbacks (`onbotspawned`, `botidle`, `botthreatengage`, `botgetthreats`, `botprecombat`, `getbotsettings`, …) when `tfoption_bot` is set. The changed link order changes these first-writer outcomes; the exact winning registration was not sampled live.
- Fix (`script_statement_composition.hpp`): an added call-dependency include goes in front only if it, or a script of the same provider reachable through its includes, has an autoexec of that provider; others are appended as in 1.2.1. Initializer includes (`script_initialization_includes.hpp`) are unchanged.
- Harness, current vs fixed: GFL/ZM Bots and the #25 seven-mod stack change only `_zm_ffotd.gsc` (`zombiebots` last again, identical to 1.2.1's order). WaW HUD then Nacht and WaW HUD then Verrückt change only `zclassic.gsc` (two non-initializing includes, `callbacks_shared` and `zm_flamethrower`, move behind the winner's; Nacht's initializing includes stay in front). The TF/Ultimis/Nacht/BO1/T6 five-mod stack changes only `_zm_ffotd.csc` (non-initializing `_zm_mod` moves back). Nacht then HUD, Verrückt then HUD, #23, ZShare/TF and ZTweaks/UEM (both orders): no output change.
- Test: `script_statement_composition_test` composes the captured GFL/ZM Bots `_zm_ffotd.gsc` (fails on 1.2.3: `zombiebots` first) and, with an autoexec flag set on a `zombiebots` export, still places it first.

**2. Reaper above GFL post-match crash (`+20cad57` / `+20cb417`).**
- `Engine.UpdateModPreviewImage` → `0x20cac20` (24784313) / `0x20cb2e0` (21201493) falls back to `[exe+0xf463990]+0xa8` (builtin `$black`'s texture), AddRef through its vtable, no null check. Both mods ship `$black` (GFL core_mod, Reaper core_mod and zm_mod), whose header contents are swapped into the builtin. In the 1.2.3 crash log the texture went null at the post-match level-zone free batch (`free=2008a00`), about 8 s before Reaper's lobby call.
- Fix (`mod_preview_fallback.hpp`, `extension.cpp`): a hook on the function runs it only while `$black` has a texture; otherwise the latest name is kept and replayed from the frontend frame check (`mod_change_check_hook`, main thread, idle frontend, no level). Installed only if the entry bytes and the fallback site (`test rbx,rbx; jne; mov rax,[rip+…]` resolving to `0xf463990`; `mov rbx,[rax+0xa8]`) match; otherwise `MOD PREVIEW guard unavailable`. Test: `mod_preview_fallback_test` (captured code of both builds, mutations refused).

**Live (offline solo, Haiku-driven, never online; no T7 unless stated):**
- 21201493, `fba566f0`: GFL then ZM Bots on Nacht: all three bots earned within 15 s ($790/$630/$640), Enemies 10→1 by +45 s while the player stood still. Reaper then GFL: Nacht, fire 8→5, End Game, lobby returned; log `MOD PREVIEW deferred name=` then `replayed name=MENU_MAP after 156 ms`, no fault. WaW HUD then Nacht: blood-swatch score HUD, no mismatch, End Game → lobby (ammo change not confirmed). #25 seven mods on Kino: UI Error 36643 (as on 1.2.1/1.2.3), spawn, no mismatch; the standing player died within 30 s twice, so bot scores were not captured there. GFL then Reaper: menu with buttons, Nacht fire 5→2, End Game, lobby, normal Quit. ZShare then TF: lobby rows TF's Zombie Options + ZShare Settings, Nacht fire 12→9, pause row ZShare Settings, End Game → lobby. AAE 3.9.5 then TF: AAE frontend with TF's Zombie Options row, offline Nacht (AAE's Play Offline), fire and reload (points 500→750), AAE pause End Game → AAR → lobby, normal Quit.
- 24784313, `fba566f0`: Reaper then GFL: Nacht, End Game, lobby returned (1.2.3: 5/5 crashes); `MOD PREVIEW deferred` / `replayed name=MENU_MAP after 203 ms`, no fault. GFL then ZM Bots: all three bots earned, round 1 cleared by +30 s. #25 seven mods on Nacht: UI Error 36643 and the CHAOS settings overlay (mods' own), player died at 0:48, bots not observed. WaW HUD then Nacht, GFL then Reaper (fire 8→5), ZShare then TF (lobby rows TF + ZSHARE SETTINGS, fire 10→7, pause ZSHARE SETTINGS): lobby return each time, normal exit.
- 24784313 + T7Patch 3.07 (helper first): first attempt hung on the Nacht load with BO3's main thread blocked inside `t7patch.dll+0x12c35` called from game code (no Stack frame); killed and rerun. Rerun: COMPAT 1365 verified, `T7 COMPAT unknown DLL layout` (expected), Reaper then GFL fire 8→5, End Game, lobby (`MOD PREVIEW replayed` after 172 ms); GFL then ZM Bots bots earned; normal exit.
- 24784313 + CleanOps 2.5.3 (`d3d11.dll` `417ee566…`, `auto_open` false): `COMPAT verified 1365 sites; applied=847 reused=518 cleanops=518 foreign=0`. Reaper then GFL: Nacht fire 7→4, End Game, Game Over, lobby, still running 35 s later (no deferral was needed in this run). GFL then ZM Bots: bots $650/$650/$500 at +20 s and $860/$760/$750 at +40 s, Enemies 10→4 with the player idle; End Game, lobby, normal Quit. CleanOps files removed afterwards.
- 21201493 + T7Patch 3.07 (helper first, Accept): `COMPAT verified 1365 sites; applied=0 reused=1365`, `T7 COMPAT unknown DLL layout; left untouched` (expected). Reaper then GFL: Nacht fire 7→4, End Game, lobby, still running 30 s later. GFL then ZM Bots: Enemies 10→4 in ~30 s with the player idle, bots $790/$750/$800. Normal Quit; helper stopped.
- Not covered: two-player co-op, UEM 1.3.4 (separate Arxan conflict), long sessions. In the #25 seven-mod stack the player died quickly on both builds and bot movement there was not observed.
- Softlock reports ("main menu with no UI", Steam, 05:22 and 07:11 UTC) predate 1.2.3's publication (09:01 UTC) and match the 1.2.2 #26 symptom fixed in 1.2.3.

# 1.2.3 published — 2026-10-16 (GitHub #25, #26)

Published to item 3798094543 at the user's request (`dev/community/steam-publication-1.2.3.json`, result 1). Release DLL SHA-256 `b118f82fd134e4223e8b02a8d4492cb33e4e31657eb2ceb169e870f2820d6f67` in both payloads (`.text`/`.data`/`.pdata` identical to live-tested `f8186ad3`; only the version string in `.rdata` differs); fastfiles unchanged; payload copy in `research/release-1.2.3/payload/`. #25 and #26 closed (`dev/community/issue-closures-1.2.3.json`). Evidence logs and every tested DLL: `research/issue-26-2026-10-16/`.

**Causes (all 1.2.2 regressions except 4):**
1. Girls' Frontline's `ui/t6/codbase_og` (a copy of stock codbase) ran under 1.2.2's per-mod storage scope with a scoped `Engine`; its `setmetatable(Engine, {__index = LUI_NULL_FUNCTION handler})` replaced the proxy's forwarding, so every `Engine` call returned nil (`Engine.DvarInt` → "operator < ... number < nil" in `CoD.ParseKnownDLC`), codbase stopped and the frontend had no buttons. Fix: `BO3StackStorageGlobals` forwards `setmetatable/getmetatable/rawget/rawset/next/pairs` on a scoped Engine to the real one; `<module>og`/`<module>_og` copies of stock modules keep the live save (`stock_module_copy`).
2. Scoped `require` returned `true` instead of the module result (Reaper's `ui/uied/zm_unlockall_kits` returns a table) → "attempt to index a boolean value", no menu with Reaper above GFL. Fix: `finish_scoped_require` sets `package.loaded` and returns the result (storage and objective scopes).
3. Client pairing's cycle check counted includes pairing had just added, so `_zm_aat_dead_wire.csc` → `_zm_lightning_chain.csc` was skipped; `lc_fx`/`lc_death_fx` became server-only → Clientfield Mismatch on Kino (#25). Fix: only a script's own includes count.
4. Same-settings-mod apply: BO3's lobby could ignore the second LoadMod while finishing the unload → "Could not find zone 'en_zm_mod'". Fix: retry after 4 s, up to four times, else clear the stack.

**Tests:** 67/67 native (scratch build dir; the repo build dir cannot reconfigure while Defender quarantines a T7 fixture), all seven Lua suites, new regressions in `dev/test-provider-storage.py` and `script_composition_test.cpp` that fail on 1.2.2's code.

**Live, offline solo, no T7, Haiku-driven, private only:**
- Control 1.2.2 on 21201493: #26 reproduced (GFL splash, no buttons, same codbase_og error).
- 21201493, f818/1.2.3: GFL→Reaper and Reaper→GFL menus work, Nacht match, fire, End Game; #25 seven mods on Kino spawn (no clientfield mismatch), End Game → lobby; WaW HUD + Nacht with WaW HUD; warm GFL+Reaper → Reaper alone via the retry, match passes; ZShare→TF (TF options, ZShare pause row, ZShare's own save, match, End Game); AAE→TF offline Nacht: spawn, fire 30→25, End Game, AAR, lobby, normal Quit.
- 24784313, 1.2.3: GFL→Reaper menu buttons, Nacht, fire 5→2, End Game, lobby; warm switch to Reaper alone (retry logged, `ok=1`), match passes; Reaper→GFL menu buttons, match, fire; #25 seven mods on Kino spawn (UI Error 36643 popup, also on 1.2.1), kills and reserve ammo 32→16, End Game → lobby; WaW HUD then Nacht spawn/fire/End Game; ZShare then TF (TF and ZShare lobby rows, ZShare pause row, fire 94→91, End Game).

**Known limits (not fixed in 1.2.3):**
- Reaper **above** GFL: after End Game the return to the lobby crashes (21201493 `+20cb417`, 24784313 `+20cad57`; 5/5 on 24784313). GFL alone (no Stack) and Reaper alone return normally. This order never worked in a published build (1.2.1 UI Error 25557 entering Zombies, 1.2.2 no menu). Findings so far (24784313; evidence `diag-9ba2-24784313-m7.log`, `defimg-m8.txt`, `nullwatch-n1.txt`, `dbloop-n2.txt`):
  - The faulting code is the engine's `Engine.UpdateModPreviewImage` (Lua C function at `0x1fc6780` → `0x20cac20`). It loads `usermaps/.../previewimage.png` into the image asset `img_t7_mod_preview` (`exe+0x74ba140`); when the file does not exist it gives that image `$black`'s texture (`[exe+0xf463990]` = builtin `$black`, `+0xa8`) and calls through it without a null check.
  - Diagnostic `9ba202be` (Lua wrapper, not released): building the lobby (Reaper ships the only `ui/uieditor/menus/lobby/lobby.lua`) calls it with `"MENU_MAP"` (not a map) on every lobby build; GFL's `MapNameToMapImage` makes the same call for any name that is not a stock map. Map datasource callbacks also call it with `""`.
  - Read-only memory sampling: `img_t7_mod_preview` is its own asset in both orders and aliases `$black`'s texture after each failed call. `$black`'s own texture changes whenever mod fastfiles link (both orders, consistent with a mod-shipped `$black` replacing the header contents). With GFL last it is briefly **null** when the Zombies lobby opens (05:41:42) and during the post-match frontend reload (05:33:53 / 05:43:49); the main thread was running Lua at that moment. A `"MENU_MAP"` call in that window dereferences null → crash.
  - Not fixed in 1.2.3: the only remaining fix is a null check inside the engine's fallback (keep the old/empty texture when `$black` has none). That is a guard in BO3's own code, so it waits for the user's decision.
- AAE quit: two faults on a worker thread during quit (`+21f8de5` write, then write 0 at `+212c1d0`), then a normal ExitProcess (code 0) through AAE's `T7Overcharged.ff`. Published 1.2.2 shows the identical pair on 21201493 (`control-1.2.2-21201493-aae-quit-q1.log`), so it is not a 1.2.3 change.
- CleanOps 2.5.3 on 24784313 (after publication, same DLL): `COMPAT verified 1365 sites; applied=847 reused=518 cleanops=518 foreign=0`; GFL→Reaper Nacht fire 8→5, End Game, lobby; seven-mod #25 stack loaded and spawned on Nacht (UI Error 36643 popup); the player was then downed, Apparition's end screen and the lobby returned; normal Quit. CleanOps files removed afterwards.
- T7Patch 3.07 (fresh helper per launch, started before BO3; its "new version available" notice accepted): 24784313: COMPAT reused 1,365 sites, `T7 COMPAT unknown DLL layout` (expected for 3.07); GFL→Reaper Nacht fire 8→5, End Game, lobby; ZShare→TF lobby TF and ZShare rows, Nacht fire 10→7, ZSHARE SETTINGS in pause, End Game, lobby; normal Quit. 21201493: the first launch hung without a window (T7Patch `errors.txt` exception 43 in its protection update, as on 2026-10-02); helper and BO3 closed, fresh helper, relaunch, Safe Mode declined. Then COMPAT reused 1,365 sites; GFL→Reaper Nacht fire 8→5, End Game, lobby; seven-mod #25 stack on Kino spawned twice (no Clientfield Mismatch; UI Error 36643 `operator * is not supported for boolean * number` in a mod's Lua, as on 1.2.1), the player was downed both times before firing; normal Quit.
- Not run: T7Patch 3.04 (Defender quarantined its `t7patch.dll`), t7x, AAE + UEM (blocked by the known UEM 1.3.4 / Stack Arxan conflict), co-op.

# 1.2.2 published — 2026-10-15

Published to item 3798094543 at the user's request (`dev/community/steam-publication-1.2.2.json`, result 1). Release DLL SHA-256 `7c537d149d809e65833465d4442e6adfc2a84493311713040ff685199ecad06d` in both payloads; fastfiles unchanged from 1.2.1; payload copy in `research/release-1.2.2/`. GitHub #21–#24 closed (`dev/community/issue-closures-1.2.2.json`). It contains every "Unreleased" section below plus two fixes found in the pre-release check:
- **Startup timeout.** With the CPU saturated by other processes (97% of 24 cores), startup took 66 s (normally 1–3 s; 31 s once earlier today). After 15 s `BO3Stack_Initialize` showed "Startup timed out" in a task-modal dialog behind the game window; BO3 sat on a black frontend until it was closed, then loaded normally. This was also the "310 s stall" below. The wait is now 180 s.
- **Per-mod saves were inactive.** `provider_storage_folder` used `WorkshopData.content_directory`, which does not name the Workshop folder, so every mod logged "keeps the live save" (seen live on `e3b0666f` with ZShare then TF). It now tries content, zone and the zone's parent folder, and logs the folder used.
- Live on `7c537d14`, retained 21201493, no T7, offline solo, CPU still loaded: activation in about 11 s, no dialog. ZShare then TF: both lobby pages open (TF Starting Points 750); ZShare used `players/311210/3802815009` (`STORAGE private ... source=own save`, `saved`); TF's live save stayed byte-identical. Nacht: 750 points, TF's random start weapon, fired 30→25, pause menu has ZSHARE SETTINGS, End Game → lobby, normal Quit. Earlier on `e3b0666f` (same code as `5f8bb6ff` apart from the version string): same menus and 750-point spawn.
- Not live-checked: WaW then TF in a match, two-player co-op, Nuketown (#24's map; not installed).
- Tests: 69/70 native (`coordinated_image_capacity` passes alone in 3 min under the CPU load; `t7_real_dll_load_orders` fails because Defender quarantined its fixture), `provider_storage_test` after the fix, all seven Lua suites.
- Afterwards: the user's presets and ZShare's save restored from `scratchpad live/backup`; 1.2.2 stays installed.

# Unreleased: HUD priority, scriptmover capacity, ZTweaks + UEM — 2026-10-15

**1. Lower-priority startup includes initialize first** (`script_dependencies.hpp` `merge(front)`, `script_composition.hpp` `same_bindings_in_front`, `script_initialization_includes.hpp`, `script_statement_composition.hpp`).
- Cause of the open HUD finding below: includes added to the winning script for a displaced provider (initializer includes, and statement composition's call dependencies) were appended. The engine links and initializes direct includes in table order, so the displaced provider's autoexecs ran last. Both HUD mods set the HUD menu in their client `__init__`, so the last one won.
- Change: added includes go in front of the script's own, one donor group at a time, so the lowest priority initializes first and the winner's own includes last. Front placement is used only when every import of the script binds to the same export as with the additions appended (native binding: self, then direct includes in table order); otherwise the old order is kept and a `follow the winner's` diagnostic is logged.
- Offline harness: no such diagnostic, and no other diagnostic change, over eight stacks (HUD/Nacht both orders, HUD/Verrückt, #23, a 5-mod and a 7-mod TF/BO1/WaW/T6 set, ZShare/TF, the three character mods); 2–13 outputs per stack change include order only.
- Tests: `script_dependencies_test` (front order, unchanged bytes, idempotence), `script_lifecycle_test` (front placement; a competing export keeps the appended order with the diagnostic).
- Live, DLL `584d8f7b798b153d…`, retained 21201493, no T7, offline solo (`c1-`/`c2-` screenshots): WaW HUD then Nacht on Nacht shows the WaW HUD (red tally, blood swatch); Nacht then WaW HUD shows Nacht's HUD (white round number, helmet portrait). Both spawned, fired (8→5) and ended normally. Scriptmover usage on that stack: 44 of 128 bits.

**2. Scriptmover clientfields 128 → 160 bits** (`scriptmover_capacity.hpp`, `extension.cpp`, `stack_share.hpp`). Steam comment: "Attempting to register ClientField powerup_fx in ClientField set scriptmover using 3 bits, but scriptmover is out of space" (mods not named).
- Native: BG_InitClientFields (`0x1343c0`, same entry on both builds) sizes each set from `clientFields[n]` netfield words: set 8 (scriptmover) gets four. The registrar (`0x135d50`) refuses a field when the set's bits plus the new field exceed words×32. Entity-state network layouts are per entity type (descriptors at `0x33a2fe0`, 25 × 0x38, same RVA on both builds; `scriptMoverStateFields` = type 6, 120 fields, sends `lerp.clientFields[0..3]` at 0xc4–0xd0). `lerp.clientFields[4]` (0xd4) exists in every entity state but only `actorEntityStateFields` sends it; no table uses 0xd4 otherwise (checked live). The snapshot writer (`0x2129b40`) and reader (around `0x2104f9f`) read the descriptor's table pointer and count at run time; theater demo playback of older versions uses separate descriptors.
- Change: at the first idle frontend frame, the type-6 descriptor gets an owned table: the native 120 entries plus the actor table's own `lerp.clientFields[4]` entry (pointer written before the count). After each BG_InitClientFields, set 8 of that registry gets a fifth word (lerp offset 0xcc) if it is the untouched native four-word set. Guards: the bank-8 line and hook entry bytes, the `clientFields[0..4]` word table (per-build RVA), descriptor names, entry offsets/sizes/bits, no overlap with 0xd4. Any mismatch keeps 128 bits and logs `SCRIPTMOVER CLIENTFIELDS unavailable`. The startup netfield checksum is not recomputed; co-op peers need the same layout, reported as network layout `s` (`ws` with weapons).
- When a server registration would still exceed its set, `CLIENTFIELD SPACE` lines list the set's bits by provider and each field.
- Tests: `scriptmover_capacity_test.cpp` (built with `cl` directly; see the T7 note below).
- Live: DLL `f8e0746d…` refused the actor table (a sanity bound of < 127 entries also applied to `actorEntityStateFields`, which has 128) and kept 128 bits. Fixed in `5053f0a4af8cb367…`; on its one cold start the log shows `SCRIPTMOVER CLIENTFIELDS ready: 121 network fields, 5 words (160 bits)`.
- Live d1/e1/e2 (`5053f0a4` and `5f8bb6ff`, UEM then ZTweaks, Shadows of Evil): every start logged `ready`. A read-only registry sample (`live/cfsample.py`) shows set 8 with 5 words / 160 bits at the frontend, and 58 fields using 106 bits in the match. Spawned, fired 8→5, no Clientfield Mismatch. This stack stays under the native 128 bits, so registration past 128 bits on a real mod has not been exercised; the report named no mods.
- That cold start (13:30) took 310 s from `HOOKS ready` to the first frontend frame (every earlier start in the log: under 0.5 s), on a black screen. The expansion runs only after that first frame, so it is not the cause; the stall began when the user started using the PC for other games. The hang dump the driver took is readable only by Administrators (`live/c4b-hang-79464.dmp`). Not reproduced: the three later cold starts took 0.4 s from `HOOKS ready` to the frontend.

**3. ZTweaks (3814908789, Xep, updated 2026-10-15) + UEM 1.3.4 (2942053577).** Steam comment: "ztweaks and uem doesnt work together." Subscribed for testing.
- Offline: no shared GSC or Lua file names. ZTweaks overrides `scripts/zm/gametypes/_scoreboard.gsc` (includes `scripts/ztweaks/main.gsc`) and `ui/t7/utility/codutilityrequire.lua`. All 411 calls in `main.gsc` resolve against UEM's replacements in both orders; the pipeline gives no diagnostics.
- Live c3, DLL `f8e0746d`, cold start, ZTweaks then UEM: UEM's frontend loads; its Zombies lobby and pause menu list ZTWEAKS SETTINGS; Shadows of Evil spawned (about 150 s with the intro), fired 8→5, End Game returned to the lobby. ZTweaks' `ztweaksrestartfallback` requires the stock `startmenu_gameoptions_zm` widget inside a `pcall` at UEM's frontend (logged, handled). Many nonterminal script errors come from UEM's own scripts (`_zm_zombies_ultimate_hud`, `_zm_sphynx_leveling`).
- Live c4, warm: applying UEM then ZTweaks on top of that running stack exited BO3 about 8 s after Apply: `PROCESS EXIT via ExitProcess code=0x0` through `T7Overcharged.ff` and the engine shutdown `0x20f0d10`, then a fail-fast `0xc0000409`/7 (`abort`) in `T7Overcharged.ff+0x3ec88d` (WER dump `CrashDumps/BlackOps3.exe.52584.dmp`). The settings mod changed from UEM to ZTweaks; this is UEM's runtime quitting on a mod switch while it is resident (see the UEM LoadModById shutdown noted on 2026-09-14). The cold UEM-then-ZTweaks run (c4b) was stopped at the user's request before Apply.
- Live d1, DLL `5053f0a4`, cold, UEM then ZTweaks: UEM frontend in under 20 s, ZTWEAKS SETTINGS opens from the lobby and the pause menu, Shadows of Evil spawned and fired 8→7→5. The Game Over END GAME button took about 1 m 45 s to return, logging `LUA ERROR ... 4034492800:67: function expected instead of userdata` on each press (a chunk in no selected mod's readable Lua).
- Live e1, same DLL, ZTweaks STARTING POINTS 5,000: in the third Shadows run BO3 froze on the downed screen with the scoreboard open, then `Fatal error (0xC0000005)`: a null read at `blackops3.exe+0x221cec3` on the main thread. That is `strlen` inside the LUI text-element draw (`0x1f28860`, the "UI string" path called from `0x2793ea0`), so a text element on screen had no string (`minidumps/crash-2026-10-15-15-11-40.zip`).
- **Cause (Stack):** ZTweaks ships a copy of the stock `ui/uieditor/menus/hud/hud_zm_require.lua` with two extra requires (`ztweaksautorestarthud`, `ztweakscompat`). HUD widget binding treated it as a HUD built against stock widgets. Every menu defined while it loaded, including UEM's `T7Hud_zm`, was wrapped to build with the stock copies of the 18 widgets UEM replaces (scoreboard, score popups, cursor hints, center console, bubblegum). Log: `LUA HUD BINDING menu=ui/uieditor/menus/hud/hud_zm_require provider=3814908789 widgets=18 ... menus=33`.
- **Fix** (`hud_widget_bindings.hpp`, `extension.cpp`): inside a binding, each required module's new `LUI.createMenu` entries are attributed to the innermost module that defined them: own provider, stock, or another provider. Another provider's menus are never wrapped. If the HUD provider's own modules define no menu, nothing is wrapped. Tests: `hud_widget_bindings_test` and `dev/test-hud-bindings.py`, which runs the production Lua: a require list with a foreign and a stock menu wraps none; a provider HUD wraps its own and stock menus, not the foreign one.
- Live e2, DLL `5f8bb6ff1d3763c4fd3eddf86f65cd3d3c80336745d4f0cd0b19e51a9e779393`, cold, UEM then ZTweaks: `menus=0 foreign=15`. Shadows of Evil played two rounds (Score 1140, 6 kills). Game Over END GAME returned to the lobby within 2 s with no Lua error, and there was no fault. The driver missed the spawn frame (BO3 auto-paused behind another window).
- Still open: ZTweaks' COMPATIBILITY tab shows every row NOT REPORTED ("No gameplay compatibility report was received"), and STARTING POINTS 5,000 showed 500 on the HUD and scoreboard while alive. The extra 4,500 appeared only when the player went down (e1: 500→5000; e2: 1140→5640).
- Control f1, same DLL, ZTweaks alone (stock frontend): STARTING POINTS 5,000 shows 5000 at spawn on the HUD and the scoreboard; fired 8→5. The COMPATIBILITY tab is also all NOT REPORTED here, so that is ZTweaks' normal state, not a symptom. UEM's own leveling script has a starting-points system (`shop_starting_points_500`, `player_disable_shop_starting_points_500` in `_zm_sphynx_leveling.gsc`) and UEM replaces `_zm_score.gsc` and `_zm_laststand.gsc`. With UEM selected, UEM sets the starting score itself. That is the two mods' own rules conflicting, so Stack does not override it.
- Regression g1/g2, same DLL, AAE + UEM on Shadows of Evil (The Giant is not installed): both HUD bindings log `foreign=0` with unchanged menu counts (UEM `t7hud_zm` 16, `t7hud_zm_qol` 3; AAE `t7hud_zm` 1), so the change does not touch this pair. g2, AAE then UEM, cold: AAE frontend, private one-player game, AAE HUD and pause, fired 8→7, Game Over END GAME → AAR in about 20 s, no Lua error or fault. g1, UEM then AAE (warm from ZTweaks): first start played (AAE's HUD), and Game Over sat about 2 minutes before the AAR. The second start froze: no HUD, then UEM's `_zm_zombies_ultimate_hud.gsc` (+0x5276, called from +0x54c0) logged `undefined is not an array`/`cannot cast undefined to bool` 10,000+ times in one frame, and the server script thread went silent. Closed with WM_CLOSE.
- Control h1, the user's installed DLL `cabbafba`, UEM then AAE, cold: the same result. The first start played; the second froze with no HUD, the same UEM HUD script flood, and silence. **This hang predates this session's changes.** It is not investigated further here.

**Environment notes.** Windows Defender quarantined the T7Patch 3.04 test fixture (`research/t7patch-3.04/.../t7patch.dll`) at 12:39 on 2026-10-15, so `t7_real_dll_load_orders` fails and CMake cannot reconfigure (the cache's `T7_COMPAT_TEST_DLL` no longer exists); the new test is therefore not registered in CMake yet. The other 69 tests pass; under heavy CPU load the two coordinated capacity tests exceed their 30/60 s ctest timeouts and pass when run directly (44 s, 84 s).

# Unreleased: Clientfield Mismatch fixes (GitHub #23, WaW HUD + Revamped) — 2026-10-14

Built DLL SHA-256 `2cd65deff43fd20a…` (`native/build/Release`; includes the 2026-10-13 offline work below), **not installed and not live-tested yet**. 70/70 native tests (`ctest -j 4`; at `-j 8` the two capacity tests are load-sensitive and pass on rerun). Payloads hold `cabbafba` again. Version string 1.2.1; nothing published.

**Reproduced live on published 1.2.1 (`0f865a6c`), retained 21201493, no T7, offline solo, 2026-10-14:**
- #23 order Infinite Gobble Gum (1710849705) / Solo Easter Eggs (1944930083) / BO1 Weapon Pack (2987931258), Kino der Toten: "Server Disconnected - Clientfield Mismatch". Server-only fields: bank 1 `toggle_freezegun_crumple/iceover/shatter`, bank 11 `blundersplat_missile`. Log: `SCRIPT PAIR client=scripts/zm/_zm_ffotd.csc follows stock: server provider=1944930083 ships no client half (was 2987931258)` after `composed scripts/zm/_zm_ffotd.gsc 2987931258 ... statements=25`.
- CoD WaW HUD (3507219917) / Nacht Revamped (3596966808), Nacht der Untoten: the same disconnect (the Steam report calls it a loading-screen crash). Server-only field: bank 5 `aat_current`. All client AAT effect fields were registered; Kino in the run above had `aat_current` on both sides.
- Both runs also show bank 3 (client) vs bank 4 (server) holding the same 17 fields; unconfirmed whether that is a dump labeling difference (check on the fixed build).

**Causes and changes.**
1. #23 (`script_statement_composition.hpp`, `script_pipeline.hpp`, `script_protocol_pairs.hpp`, `extension.cpp`): statement composition now reports the providers it composed into each output (`Result::donors`). A composition pass that paired a client half with stock while that client half's provider donated to the active server half is discarded unpublished and rerun with the client half kept (`SCRIPT PAIR client=... keeps provider=...`; at most four passes).
2. WaW HUD + Nacht (`script_vm_pairing.hpp`): pairing added `#include scripts/zm/_zm` to stock `aat_shared.csc` (mirroring `aat_shared.gsc`). `_zm.csc` → `aats/_zm_aat_*.csc` → `aat_shared` closes a cycle. Server AAT scripts declare the `aat` system dependency; the client ones do not, so on maps where `aat_shared.csc` is linked first its AAT includes autoexec first, `aat::register` runs before `level.aat` exists, and `finalize_clientfields` sees one entry. A sibling whose closure already reaches the target is now refused ("cycle not added"). The offline harness refuses many such stock-to-stock cycles for both stacks.

Offline harness (scratchpad `pipe_cli` on the extracted mod scripts) confirms BO1 as the recorded donor of `_zm_ffotd.gsc` and the refused `aat_shared.csc` cycle.

**Live on `2cd65def`, 2026-10-15, retained 21201493, no T7, offline solo** (targeted runs only, at the user's request; screenshots `b1-`–`b6-` in the session scratchpad). Each run spawned, fired (ammo dropped), and returned through End Game/scoreboard to the offline lobby with no Clientfield Mismatch:
- #23 order on Kino der Toten. Log: `SCRIPT PAIR client=scripts/zm/_zm_ffotd.csc ... retried`, then `keeps provider=2987931258`.
- WaW HUD / Nacht on Nacht; Nacht / WaW HUD on Nacht; WaW HUD / Verrückt on Verrückt; Verrückt / WaW HUD on Verrückt; Nacht alone on Nacht (control). The log has 316 "cycle not added" lines per Nacht stack, no `CLIENTFIELD CHECK` lines and no terminal script errors.
- Nonterminal script errors appear in every run, including Nacht alone (e.g. "undefined is not an array, string, or vector").
- **Open (not a crash): the HUD shown follows the reverse of the load order.** With WaW HUD first, the map mod's own HUD shows; with WaW HUD second, the WaW HUD (red tally/blood swatch) shows. Both HUD systems load (include composition/pairing appends the displaced mod's `_zm_s2_hud`/`_zm_t4_hud` after the winner's includes, so its autoexec and `LuiLoad` run last). In 1.1.1 only the top mod's `zclassic` ran.

Payloads were restored to `cabbafba` and the user's presets afterwards; BO3 closed normally.

# Unreleased: per-mod saves, same-named custom scripts, replaced pause lists — 2026-10-13 (offline only)

Built DLL SHA-256 `73c1d1b4495ea7da9184ae1ea3c0a4d4dc6ddafa554c7949be2ea7ec9295faa9` (`native/build/Release`), **not installed and not live-tested**: the user asked not to run BO3 for now. Both payloads still hold `cabbafba` (section below). Version string still 1.2.1; nothing published. Warning-free Release; 70/70 native tests; all seven Lua 5.1 suites (`test-bootstrap`, `test-datasource-aliases`, `test-hud-bindings`, `test-menu-composition`, `test-provider-scope`, `test-provider-storage`, `test-selection-ui`) pass. Private fixtures are in `research/issues-2026-09-27/fixtures` (main repo); the offline pipeline harness and extracted scripts/Lua are in the session scratchpad.

**Requests.** Give each stacked mod its own save; fix the character-mod incompatibilities (ZShare's pause row, listed in the section below); fix WaW Weapon Pack above TF (TF's options do not apply in a match).

**1. Per-mod saves** (`provider_storage.hpp`, `extension.cpp`, `game_build.hpp`, `frontend.lua`).
- Cause: BO3 loads only the settings mod's `loadouts_zm_offline` save. TF, the character mods built on TF and ZShare keep their options in its custom-class fields, so the mods overwrote each other (see "Shared save storage" below).
- Change: storage calls made while a mod's own Lua runs (its modules execute in a scope that names the provider) get a private copy of the save context. The custom-class members (`customclass`, `customclassname`, killstreak/hero/cybercom class items) come from and are written to that mod's own `players/311210/<id>/loadouts_zm_offline_<n>.cgp`, the file BO3 uses when the mod runs alone. Every other field mirrors the live save.
- Guards: the layout is read from BO3's `zm_loadouts_offline.ddl` and the live save header must match, otherwise "STORAGE private saves unavailable" and the live save is used. The native storage-context lookup is pattern-checked (identical on both Steam builds apart from displacements); a mismatch disables private saves. A mod whose save folder cannot be determined keeps the live save.
- Mods shipping byte-identical storage modules share one store (the settings mod's live save if it is among them). Stock-path modules keep the live save.
- **Limit:** TF and the character mods ship the same HUDInject/SavingDataUtility. In a match, GSC `zmSaveData::getSaveData(i)` asks by index only and the first Lua answer wins, so their option spots (both start at spot 50) stay in one shared store and can still overwrite each other. ZShare and TF are now separate.
- Tests: `provider_storage_test.cpp` (storage lookup pattern and refusal, DDL layout and refusals, class data private and game data mirrored in both directions, save folders, file round trip); `dev/test-provider-storage.py` (scoped storage calls, save requests, failures, objective scopes underneath).

**2. WaW / BO1 / BO2 Weapon Pack above TF** (`script_statement_composition.hpp`, `script_arity.hpp`, `script_pipeline.hpp`).
- Cause: WaW (3450780956), BO1 (2987931258) and TF (2602139181) each ship a different `scripts/zm/_zm_mod.gsc/.csc`; only TF's registers the `mw2019weaps` clientfield and loads TF's options. Their `_clientids.gsc` initializer inserts the same statements, `zm_mod::init()` and `callback::on_spawned(&<spawn loader>)`. Composition dropped the lower mod's statements as already inserted by the winner, and the server/client pairing rule bound TF's client `zm_mod::main` to the winner.
- Change: when the stock script names are known, a winner statement only counts as the same when no instruction reaches a different target: a namespaced call that resolves to the lower mod's own copy of a custom script, or a local reference to a non-stock function that differs from the winner's. Such statements are composed. Differing local functions get private names (`bo3stack_private_<provider>_<symbol>`), and their calls are tagged with the lower mod so they run its own script copy. A client call to a custom script pair is copied only if the same mod's server half also gets its copy (iterated to a fixed point); otherwise it binds the winner with the existing diagnostic, so a clientfield is never registered on one side.
- Tests: 19 cases in `script_statement_composition_test.cpp`, including paired server/client copies (different → both copied; identical → refused) and the real TF/WaW `_clientids.gsc`/`_zm_mod.gsc` fixtures (2 runs composed, separate TF/WaW `init` imports, TF-tagged private spawn loader).
- Offline pipeline over the installed mods' extracted GSC (old vs new DLL logic): WaW,TF and TF,WaW and every BO1/WaW/TF order give each non-winner its own `init`, spawn loader and client `main`; no other output changes. In a nine-mod order (BO2 Character Mod with NSZ powerups, T5-like), TF's copied `init` also calls the `nsz_powerup_money` helper in the live NSZ script, which registers that powerup twice (not fatal; not seen live).

**3. Replaced pause lists (character mods, AAE Lite)** (`lua_datasource_aliases.hpp`, `extension.cpp`, `provider_lua.hpp`).
- Cause: the stock pause list widget binds `DataSources.StartMenuGameOptions` (defined in `datasources.lua`). BO1/BO2/Ultimate CoD Character Mod's replacement binds and defines `ModStartMenuGameOptions` instead (AAE Lite: `StartMenuGameOptionsELMG`), so rows other mods add to the stock source (ZShare's ZSHARE SETTINGS) never show.
- Change: Stack compares the stock and the winning widget's bytecode (`setDataSource` constants and the main chunk's `DataSources.X` assignments). With exactly one stock source dropped and one new source defined and bound, the stock source gets a pass-through base right after its defining module loads, before mods wrap it. The replacement's prepare then runs the stock source's wrapper chain with its own prepare as the base. If the chain fails or never reaches the base, the replacement's own list is used and the failure is recorded. Logs: `LUA DATASOURCE ALIAS planned`, `LUA DATASOURCE ALIAS X runs extensions of Y: linked/declined`.
- Over all installed mods (810 stock modules compared), only 3631016708, 3734916081 and 3751165475 (`ModStartMenuGameOptions`) and AAE Lite 2994481309/2631943123 (`StartMenuGameOptionsELMG`) alias. BO1/WaW redefine the stock source and are untouched.
- Tests: `lua_datasource_aliases_test.cpp` (captured stock, BO2 Character Mod and WaW widgets); `dev/test-datasource-aliases.py` (ZShare-shaped extension shows on the replacement list; failure, replaced list, no extension and late base fall back).
- To check live: that `datasources.lua` loads through Stack's require hook before ZShare wraps the source.

**Live checks pending** (when BO3 may run again; 21201493 then 24784313): TF + ZShare both orders (TF page 750 points, ZShare changes leave TF's file alone, "Options Loaded!" in a match); WaW then TF in a match (TF options, no Clientfield Mismatch); BO2 Character Mod + ZShare pause row; TF + a character mod; AAE + UEM, T7Patch, CleanOps and a T5-like set.

# Unreleased: ZShare with TF's Zombie Options (guarded require lists) — 2026-10-13

Installed DLL SHA-256 `cabbafba2e0fdacd24e31d289d3e8b23fc9bc089308e1d1e1accd96aa6759eb2` in both payloads (not published; version string still 1.2.1). Built on `6ddb98a1` (#22 above). Warning-free Release; 68/68 native tests; the four Lua 5.1 suites pass. Screenshots `v2_*`–`v4_*` and the extracted Lua are in the session scratchpad.

**Report.** ZShare (3802815009, v1.4) does not work with TF's Zombie Options (No Weapons) (2602139181).

**Cause.** Both mods replace `ui/t7/utility/codutilityrequire.lua`. Each copy is the stock list of requires, with the stock `if CoD.isPC then PCUtility, ModsUtility end` block. TF adds `TFPCUtility` inside the block; ZShare adds `ui.zshare.zsharesettings` after it. Workshop Stack restores a displaced file's requires only from the straight-line prefix before the first branch, so the losing mod's addition never loaded. Only ZShare's copy requires `zsharesettings` (checked in all its chunks).
- **Reproduced live (21201493, old DLL `6ddb98a1`, ZShare then TF):** TF'S ZOMBIE OPTIONS gave "UI Error 10148" (`LUA ERROR … attempt to index a nil value`, `CoD.TFPCUtil` missing). ZSHARE SETTINGS worked in that order.
- With TF first, the zsharesettings code never runs, so ZShare's lobby button, pause-menu row and settings page are missing. This follows from the bytecode; it was not observed on the old DLL.

**Change** (`lua_require_dependencies.hpp`, `extension.cpp`).
- **Recognition.** A require-list root may now contain unnested `if <global>.<field>… then <literal requires> end` blocks. The compiler emits these as `GETGLOBAL`, cached `GETFIELD` (two zero cache words), `TEST c=0` and a forward `JMP` over whole require calls. Each import keeps its guard, a checked identifier path. Anything else (negated test, else branch, statements in or after a block, jumps into a call or past the return) makes the module a non-list. The straight-line prefix used by other callers is unchanged.
- **Loading.** When every selected version is a list root, the displaced versions' requires load right after the winning list (in the `codutilityrequire` branch, before Stack's frontend installs), each under its own guard. They load lowest priority first, each in that version's order. Requires the winner already makes, unconditionally or under the same guard, are skipped, and the existing per-VM marker and cycle check still apply. Earlier, displaced list imports loaded before the winner. They now load after it, which matches how mods append their requires after the stock ones. ZShare's `Z.Hook` returns early if `CoD.LobbyMenus` does not exist yet.
- **Unchanged.** Modules with a body keep the prerequisite path (imports before the winner, `safe_prerequisites` for UI).
- **Offline check on the real captured chunks:**
  - ZShare first restores `CoD.isPC → ui/t7/utility/tfpcutility`; TF first restores `ui/zshare/zsharesettings`.
  - Over every installed mod's Lua, ZShare + BO2 Character Mod (TF-based) restores `tfpcutility`.
  - BO1 Character Mod + TF + ZShare restores `zsharesettings` plus TF's options menus and widgets (`core_frontend_patch_require`, `core_ui_require`).

**Live (21201493, no T7, DLL `cabbafba`; private/offline solo only).**
- **ZShare then TF:**
  - TF'S ZOMBIE OPTIONS opens (8 rows), and so does ZSHARE SETTINGS.
  - Solo Nacht showed "Loading TF Options!" and "Options Loaded!", and firing worked (10 → 7).
  - The pause menu shows ZSHARE SETTINGS. End Game and the AAR returned to the lobby.
  - `LUA REQUIRES consumer=ui/t7/utility/codutilityrequire after_winner=1 restored=1 total=1` appeared in the frontend, the match and the frontend again. There were no `LUA ERROR` or `GAME ERROR` lines.
- **TF then ZShare:** both pages open, firing worked (8 → 5), the pause menu has ZSHARE SETTINGS, and End Game returned to the lobby. The same restore line appeared with a different plan digest.
- **Current Steam build 24784313 (exe `51ca63bb`, same DLL):**
  - ZShare then TF: both pages open. The match showed "Loading TF Options!" then 750 points and an StG-44, firing worked (30 → 27), the pause menu has ZSHARE SETTINGS, and End Game returned to the lobby.
  - TF then ZShare: both pages open (lobby only).
  - The same restore lines appeared with the same plan digests as on 21201493. No `LUA ERROR` or `GAME ERROR`.
  - Afterwards the retained 21201493 exe was restored, BO3 was closed normally, and the presets file was restored. The display keys were already windowed and were not changed.
- **Regression on the changed list path:**
  - **WaW then TF** (`core_frontend_patch_require`, 8 imports restored after the winner): TF's page and its Player/Game Options pages open; a match was played (it ended after an ordinary down).
  - **TF, WaW, BO1:** TF's pages and BO1's MOD OPTIONS open.
  - **BO2 Character Mod then ZShare:** MOD OPTIONS (Ultimate Character Pack) and ZSHARE SETTINGS open; a match with End Game was played.
  - No Lua or UI errors in any of these.

**Not Stack defects (static analysis, both sides read).**
- **Shared save storage.** In a stack, both mods save their settings in the settings-profile mod's offline zombies loadouts (`STORAGE_ZM_LOADOUTS_OFFLINE`), and their fields overlap:
  - ZShare's marker `customclass[0].primaryattachment1` is TF's `more_powerups` low byte.
  - ZShare's slots 1, 2 and 11 are bytes of TF's `bigger_mule`, `every_box` and `open_all_doors`.
  - So saving settings in one mod can change the other's, and ZShare refuses to save over a foreign marker.
  - TF also reads zeros when the settings mod is not TF (0 starting points with ZShare or BO1 last). This is the existing settings-context behavior, not new in 1.2.1.
- **BO2 Character Mod pause list.** Its `StartMenu_GameOptions_ZM` lists `DataSources.ModStartMenuGameOptions`, while ZShare wraps the stock `DataSources.StartMenuGameOptions`. So ZShare has no pause-menu row there; its lobby row works.
- **WaW Weapon Pack and TF** both ship `scripts/zm/_zm_mod.gsc`, which has no stock base, so it is not composed. With WaW first, TF's `load_tf_options` does not run and the match starts with 500 points. TF first applies its options.

# Unreleased: invisible and wrong interaction prompts (GitHub #22) — 2026-10-13

Installed DLL SHA-256 `6ddb98a160e0f0f0deb9572e3fd000bc84621b4a65866838823f2bd9155fa93f` in both payloads (not published; version string still 1.2.1). The final source (comment edits only afterwards) builds `658047694f45c716fefe5952bc5935543290e5842d24292c7700cd8599ad8d4f`. Its `.text`, `.data`, `.pdata` and `.reloc` are identical to `6ddb98a1`, and 2 `.rdata` bytes of build metadata differ. Warning-free Release; 68/68 native tests; Lua 5.1 suites `test-selection-ui.py`, `test-menu-composition.py`, `test-provider-scope.py` and `test-hud-bindings.py` pass. Screenshots, the sampler and the check scripts are in `research/issue-22-2026-10-13/` and the session scratchpad.

**Report (#22).** 1.2.1, AAE full only, every stock map, current Steam build, English. In a match "the UI is invisible", and sometimes the Mystery Box shows "NEW" instead of the take-weapon prompt. It worked on 1.1.1, and the same thing happened before the Workshop item was reverted to 1.1.1 (that is, on 1.1.2–1.1.4). Loading mods also takes longer. No log.

**Reproduction (live, retained 21201493, no T7, AAE 3.9.5 alone, solo offline Nacht, round 1).**
- Old DLL `5cf0b40e`, which has the same BG-cache patch as published 1.2.1:
  - Right at the Quick Revive machine there was **no prompt at all**.
  - Right at the Sheiva wall buy, the prompt bar showed **only "New"**.
  - Points, health, ammo and the zombie counter were visible, and firing worked (11 → 8). The in-world wall label "Sheiva $500 - 10/100" is AAE's own label, not a hint string; the 1.2.1 check on 2026-10-12 had looked only at that label.
- A read-only sampler of the trigger (hint) string rows found 78 in use, all fixed localized names such as `ZOMBIE_PERK_QUICKREVIVE500`. So this is not the 255 one-byte limit below. The relocated rows held all 78. BO3's original rows, which the patch had moved away from, read empty in both banks.
- AAE 3.9.5 on 24784313 quits during Apply (it opens a Workshop page and `T7Overcharged.ff` faults at `+1cdce3` while exiting). This is the known limit of its 787 runtime on that build, recorded above, and has nothing to do with this change. The BG-cache code and addresses are identical on both builds.

**Fix verified (same setup, DLL `6ddb98a1`).**
- The wall buy shows "Hold F for Sheiva [Cost: 500]" with its description line.
- Quick Revive shows "Hold F for Revive [Cost: 500]", "Solo: Auto-revives." and "Co-op: Faster ally revives."
- The log confirms `BG CACHE EXPANSION ready client_fx=8191 instructions=15 … (string categories native)`. BO3's own rows hold the strings: 28 in the frontend and 79 in the match.
- The script-error kinds are the same as in the old-DLL session; only coordinates and timings differ.

**Cause.** The BG-cache expansion in 1.2.0 (and 1.1.2–1.1.4) moved the trigger-string rows to owned storage and shifted the localized and debug config strings (`0x2a9` → `0x3af`, `0xaa9` → `0xbaf`). With that layout, interaction prompts were blank or showed only "New" from round 1. The exact engine or AAE reader that still assumes the stock layout was not identified. Neither the only two code references to the trigger-row offset (`0xa9424`, `0xaa593`, both patched) nor any data table in the image explains it, and the one remaining unpatched `0x2a9` immediate (`0x1c5dddf`) is an unrelated argument. Restoring BO3's own layout fixes it.

**Second reason to keep the native size (static; identical on both builds).** `setHintString` (`0x1ab0000`) stores the hint number in one byte (`mov byte ptr [rdi+0x1eb], bl` at `0x1ab0150`), with `0xff` meaning "no hint" (`0x1ab00c3`; also read at `0x1ab1545` and `0x1b5d80b`). `SetHintStringForPerk` (`0x1ab15fd`) also stores a byte. So the category can never exceed 255 entries. The native bound is `cmp eax, 0xf9` at `0xaac27`, with the error "Too many different hint string values. Max allowed is %i". No documented stack needed more; the largest measured was 201 with six mods, and the user's own UEM + AAE game used 105.

**Change.** `bg_cache_capacity.hpp` now grows only the client FX table: 8 row relocations and 7 counts (15 edits, previously 57). Trigger, localized and debug rows, their counts and config-string ranges, and the checksum code stay native. The co-op profile layout is now only `w` or `-` (S2 is unpublished; a `bw` profile from `5cf0b40e` reads as the unknown layout "expansions bw" and counts as a mismatch). This also returns the localized and debug config strings to their stock positions, which the #21 entry below described.
- `bg_cache_capacity_test` asserts that no capacity component patches any former string-category site, the checksum producer/consumer (`0xa9e04`, `0xaac64`) or the client scan (`0xf83c28`), on both Steam profiles.
- All 15 kept sites were byte-compared against both executables (0 mismatches); `0xaac27` still reads `cmp eax, 0xf9` on both.

**Matrix (DLL `6ddb98a1`).**
- **AAE alone, 21201493:** the prompts above.
- **AAE then UEM, 21201493:**
  - Apply worked, as did the offline lobby and a solo Nacht match: HUD visible, firing, Game Over and AAR back to the lobby.
  - No close-up prompt was captured.
  - A warm second match had no HUD, with `LUA ERROR 3778239045:54` from AAE's chunk and a `weaponsmoketrails.csc` error flood. This is the known AAE-on-UEM warm-HUD limit (AAE's own `hud.lua:54` ordering) and is unrelated to this change. BO3 was closed normally.
- **UEM then AAE, 21201493:**
  - Apply worked, as did the offline lobby (UEM Public 1.3.4) and a solo Nacht match with HUD visible.
  - The user then took over and played through round 3 or later. They bought a weapon, ammo and Gambler.
  - The prompt text was not captured by the test. The sampler showed 105 hint strings in BO3's own rows.

**Not addressed or unverified.**
- A full-HUD disappearance, if "UI invisible" meant more than prompts. The reproduction showed only the prompts missing, and the reply asks.
- Slower loading (AAE Apply about 18 s on 1.2.1 against 11 s on 1.1.1, measured 2026-10-12) is unchanged.
- The Mystery Box prompt itself (not reached with 500 points). Co-op.

# Unreleased: co-op "Client/Server Index Mismatch" (GitHub #21) — 2026-10-13

**Partly superseded by #22 above:** the BG-cache string layout is stock again and layout `b` is no longer published. The weapon encoding (`w`) and the rest of this entry still apply.

Installed DLL SHA-256 `5cf0b40e9ceae1c260be2757a7826f65d19c6f095c6191ba0aa70c3eab6c2f9c` in both payloads (not published). The version string is still 1.2.1. The published `0f865a6c…` DLL, screenshots, bounded log excerpts and the independent `fingerprint.py` are in `research/issue-21-2026-10-13/`. A warning-free Release build of the final source reproduces this hash. 68/68 native tests pass, as do the Lua 5.1 suites `test-selection-ui.py`, `test-menu-composition.py`, `test-provider-scope.py` and `test-hud-bindings.py`.

**Report (#21).** A friend joining the reporter's private co-op game was kicked with "server index mismatch". The setup was current build 24784313 with T7Patch 3.05 and a stack of Solo Easter Eggs, Reaper's Collection and Vocaloids (also without Reaper's). No log was provided.

**Diagnosis (static, both builds).**
- The error is `EXE_ERR_BG_CACHE`, raised at `0xa7570`. That function compares the server checksum at `0x3ec4df0` (received in config string `0xca9`, decoded at `0xa9cb0`) with the client checksum at `0x3ec4df4`.
- `0xa71a0` computes the client checksum over bank 1. It hashes the name hash of every row of each BG-cache type table, including the trigger rows (`0xfa`, widened to `0x200` by Stack), the localized rows (`0x800` at `+0xe2f30`) and the debug rows (`0x200` at `+0x61f30`). Client FX is not included. The addresses and code are the same on both builds.
- The client fills the string rows from config strings. Stack's BG-cache expansion moves localized strings from `0x2a9` to `0x3af` and debug strings from `0xaa9` to `0xbaf`, so a client with the stock layout puts every localized string 262 rows later. Its checksum then differs even when the mods are identical.
- The weapon expansion also changes the network format of packed weapon values (WEAPON_EXPANSION_REPORT.md).
- Conclusion: every player in a match needs Workshop Stack with the same expansions, the same stack, and the same revisions of each mod. The README's earlier claim that joins to or from non-Stack players "keep stock behavior" was wrong for 1.2.x.

**Changes.**
- **S2 profile (`stack_share.hpp`).** The profile adds a `layout` field (`b` = BG-cache expansion active, `w` = weapon expansion active, `-` = neither) and one fingerprint per mod. A fingerprint is the FNV-1a hash of the sorted, lowercased `name:size;` list of the mod's `.ff` files. S1 profiles (1.2.0/1.2.1) still read, without layout or fingerprints.
- **Joiner decisions.**
  - A layout difference becomes `layout_mismatch` ("Network tables differ"), and the joiner loads only the lobby's mod.
  - A different installed revision still applies or keeps the host's stack, with a "Mod versions differ" notice that names the mods.
  - The missing-mods text now says the match will kick the player.
- **Host check.** The frontend watcher sends `self:<XUID>|<member XUIDs>`. The members come from `Engine.LobbyGetSessionClients(LOBBY_MODULE_HOST, lobby).sessionClients`, excluding the host and local players; `?` means the list could not be read. `member_sync` warns, using the Steam name, about a member with no profile or a different profile once that member has been present for 20 s.
- **After a disconnect.** `note_index_mismatch` runs from the engine error hook. It logs `INDEX MISMATCH server=… client=…` and, after a recent remote-host join, keeps an explanation in the frontend for ten minutes.
- **Publishing.** `COOP PUBLISH` logs the full profile text. The profile is rewritten as soon as it is missing from this player's own Steam status.
- **Test override.** `coop-test.txt` now takes `host <profile|none>` and `member <profile|none>` lines. A line without a prefix still means the host.

**Live checks, single PC, Play Offline only, no lobby joined.** Test preset (removed afterwards): Ultimis Character Pack / BO1 Weapons / TF Options (settings).
- **Profile on 24784313, no helper.**
  - Published: `S2|1.2.1|24784313|bw|2602139181|3543204459,2987931258,2602139181|v2|42e52394,65f9b60f,8ffcfdc4`.
  - The fingerprints equal an independent Python reimplementation's.
  - Readback 9/9, with no false "restoring" line.
- **Simulated lobby players.**
  - `member none`: warned 21.2 s after the override was read. Toast "Player not on your stack"; Loaded Mods shows the explanation.
  - `member` with an identical profile: no warning, and the explanation cleared.
  - `member` with one changed fingerprint: toast "Player's stack differs" and the text "a different revision of one or more mods".
- **Simulated hosts.**
  - Host with one changed fingerprint: toast "Mod versions differ". The viewer names "Black Ops 1 Zombies Weapon Pack (2987931258)", and no re-apply happened.
  - Host with layout `b`: toast "Network tables differ", with text "host: BG-cache expansion only; you: BG-cache and weapon expansions".
  - S1 host `1.2.0`: "The host uses Workshop Stack 1.2.0; you have 1.2.1."
- **Solo regression, 24784313.** Nacht round 1, M1911 fired 8 → 5/32, End Game → Yes, Game Over, offline lobby return. 0 game errors, 0 Lua errors and 9 non-terminal script warnings, the same kinds as earlier runs.
- **24784313 + T7Patch 3.07** (fresh helper started before BO3): COMPAT reused 1,365 sites; "unknown DLL layout; left untouched" is the expected note for 3.07. The profile was byte-identical to the earlier session (header `e1a0a494`). The `member none` warning came after 21.0 s, with the toast.
- **21201493, no helper.** COMPAT applied 1,365 sites. The profile carried build `21201493`, layout `bw` and the same fingerprints; readback 9/9. The `member none` warning came after 21.0 s, with the toast. In the solo Nacht game the M1911 fired 8 → 5/32; End Game returned to the offline lobby. 0 game errors, 0 Lua errors, 0 faults.
- **Afterwards.** BO3 quit normally (exit code 0) each time, and only the owned T7Patch helper was stopped. The retained 21201493 executable is reinstalled. `config.ini` is byte-identical to the pre-test backup, `presets.txt` is restored, and no override file remains.

**Not verified.**
- A real two-player join: Steam delivery of the S2 profile to a friend, the session-client list with a real second player, and the `INDEX MISMATCH` path, which cannot occur in a solo listen server.
- The reporter's three mods, which are not installed here.
- AAE + UEM and CleanOps on this DLL. The change touches only the co-op paths and logging.

# 1.2.1 published — 2026-10-12

Release DLL SHA-256 `0f865a6cfaccf9cc8e97cdf4679500a666b7efbe87c86b9cd56cde00a79a0943`, staged in both local payloads (18 files match) and published to item 3798094543 at the user's request (Steam result 1; public listing shows 1.2.1, updated 2026-10-12 14:43:58; evidence `dev/community/steam-publication-1.2.1.json`). GitHub #19 closed; no Steam replies (user request). Its `.text`, `.data`, `.pdata` and `.reloc` are byte-identical to reviewed candidate `c4e489d4`; `.rdata` differs by 3 bytes (version string, timestamp). 68/68 native tests, both Lua suites. A read-only code review agent approved with nits; the two low nits (fault-logger suppression for guarded reads, stale lobby row count) were fixed in `c4e489d4`.

Live, private/solo only, no T7:
- Weapon "no weapon" crash: current Steam 24784313, published-equivalent 1.2.0 `451ce6e3`, BO2 Grief Characters (3663172888) + ZM Bots (2113146805), Nacht: crash at ~80 s, `FAULT access violation at blackops3.exe+2670e61 read 18` (GetWeaponDef of index 0x1ff) via RadiusDamage builtin default `0x1aac73b`. Same setup on 1.1.1 `413ccc7f`: 6.5 min, no crash. Fixed `de1aadb2` (three sites): 7m45s, no crash, End Game returned to lobby, no FAULT. ZM Bots first on Shadows did not crash on 21201493 or 24784313 with 1.2.0.
- Slow load: AAE Apply 11 s on 1.1.1, 38 s on 1.2.0 (two ~11 s main-thread stalls in `lua_bindings::lookup`, captured with minidumps), ~18 s with the guarded lookup (`f59a11f5`); ~10 s on the Grief + Bots run.
- AAE lobby: AETHER STORY and DOWNLOAD FROM CLIPBOARD visible with `9b81c203` and later. AAE wall-buy label "Sheiva $500 - 10/100" present on both `451ce6e3` and the hotfix (English); the Steam report of missing wall text was not reproduced.
- #19: verified on `db06be10` with the character-mod presets.

Not live-tested on the final candidate: AAE + UEM, retained 21201493 gameplay, T7. Retained 21201493 executable, the three display keys and presets.txt were restored to their pre-test backups; BO3 is closed.

# 1.2.0 published — 2026-10-12

At the user's request this line (rebuilt from 1.1.1, developed as 1.1.5) was published as **1.2.0** to existing Workshop item 3798094543. Release DLL SHA-256 `e4928950cb1ca21384619cb79b66f86704b7868a40d6dd12aac46136e07e6bb8` is the version-string rebuild of live-tested `451ce6e37f84f2fcbad631ad4df146d742bcd5c192c8e11965c7006a5dec5c7d`: `.text`, `.data`, `.pdata` and `.reloc` are byte-identical; `.rdata` differs only in the version string and the debug timestamp. Warning-free Release, 67/67 native tests (89.8 s). The rebuild itself was not run live.

The 18-file allowlist is unchanged; the 13 fastfiles and three notice files keep their published 1.1.1 hashes, and only `bo3_stack.dll` and `workshop.json` (new description) changed. Both local payloads matched before upload. Steam returned result 1 (no legal agreement needed); the public item kept visibility 0 and shows the new description (`dev/community/steam-publication-1.2.0.json`). Its public `file_size` reads 0 or 2,130,396 depending on the cache node right after upload, as after 1.1.4. Backups of both prior payloads: `research/release-1.2.0/`. Change note: `workshop/update-notes-1.2.0.txt`. The main repo's 1.1.2–1.1.4 line is not part of this release and was not retested.

# Candidate rebuilt from 1.1.1 — 2026-10-02

At the user's request this candidate restarts from the published 1.1.1 source (commit 75439ce) instead of the 1.1.2–1.1.4 line. The version string is now 1.1.5 (branch `1.1.5`); the earlier working label 1.2.0 is unrelated to the 2026-09-09 provisional 1.2.0 evidence below. Nothing was published.

First live DLL SHA-256 `b1c9c0984e6cdfba2d2cadd9dd8f07442513484b2f7733c3b71a36cb67787605`; the installed DLL is now the version-only 1.1.5 rebuild `695ffe91a9e5bb8a88b6c0053baa5d47cda70fb278a008643b701e140316f6d7` of live-tested `6c39e53b58c534c903fda6aba2e4f3a0e56ec9dd542a06fae49ed4273949e039` (follow-ups below), matching the Workshop item folder and the Mod Tools zone. Branch `aae-uem-compat` has since installed `d31e55eb80edc5f24df0f3b479e2e38b167e9e987c72323124c326790eeb27b1` in both places (AAE + UEM follow-up below). Intermediate DLLs and the original 1.1.1 backups are in `research/live-1.2.0-2026-10-02/`.

Offline: warning-free Release, 37/37 native tests, Lua suites `dev/test-selection-ui.py`, `test-menu-composition.py`, `test-bootstrap.py` and `test-provider-scope.py`, and unicorn emulation `dev/verify-far-access.py` and `dev/verify-menu-capacity.py` (10 relocated menu-row sites, 112 cases: same far row address, registers, flags and stack).

General fixes exercised live (no mod IDs select them):

- `fs_game` writes that name a selected provider are normalized to the settings mod, the engine's own answer. This stops mods that assume they run alone from forcing a mod reload (AAE quit/reload loop).
- A widget a lower-priority provider ships only for its displaced menus follows the menu that requires it. The consumer's own copy, or stock, runs after the normal require. This fixes the blank AAE + UEM frontend (`FEFeaturedCardsContainer` nil index).
- Lobby rows from non-winning providers are merged into the winning menu (UEM Mutator Settings inside the AAE frontend; TF Zombie Options inside Nacht Revamped).
- Script-menu precache grows from 63 to 127 usable IDs per instance with far storage (22 coordinated edits), removing the `Exceeded '64' items for type 'menu'` fatal. Native capacity is kept if anything cannot be prepared.
- Bounded diagnostics: Lua pcall failures, engine `GAME ERROR` codes and `UI NOTE` menu-row merges.

Live on retained Steam 21201493 without T7, private/solo only:

- **Nacht Revamped → Ultimis → TF Options:** frontend showed TF Zombie Options merged. In solo Nacht, round 1 had six zombies, the HUD showed and TF options were active in game; the Kar98k fired 5→4. End Game/Yes returned to the Zombies frontend with the menus intact, then normal Quit. The bounded log segment has no `GAME ERROR` or Lua error, only non-terminal script warnings (undefined field/array, about 70 lines), also seen in the earlier run of the same stack.
- **AAE → UEM:** the frontend loads completely, with UEM's menu rows merged. **Gameplay fails:** the match ends at round 0 after about 19,568 script errors from the two overhauls' conflicting core GSC. This is a semantic script conflict, not a loader or capacity failure, and it is not fixed. AAE runs on UEM's T7Overcharged runtime here, because AAE skips its own runtime when `Axios` exists.

Live on current Steam 24784313 without T7 (user-authorized executable swap; 21201493 reinstalled afterwards):

- Startup: profile 24784313 selected; sound, weapon (65,534 usable, far storage) and menu (127) expansions ready; hooks ready. The DLL loaded from the Workshop item folder.
- **Nacht Revamped → Ultimis → TF Options:** TF Zombie Options merged into the Nacht menu. Solo Nacht reached round 1 with six zombies and the HUD; the Mosin-Nagant fired 5→4. Pause, End Game/Yes and return to the Zombies menu passed. No `GAME ERROR` or Lua error; the same non-terminal script warnings as on 21201493.
- **UEM → AAE:** the first frontend load raised Lua nil-index errors and UI Errors 7112/90208. A later frontend reload showed the AAE menu with two mods loaded, then BO3 hit a fatal access violation inside UEM's own `T7Overcharged.ff` native DLL (revision 794, image base 0x180000000). The user notes that AAE and UEM do not support the non-downpatched build, so this result is not attributed to Workshop Stack. Their pairing remains a 21201493-only scenario.

### Follow-up: client script halves follow their server half (DLL `531c6aeb80bf5dcd606795bce54a24bc1cfd6246dbafefe02406577678825267`)

Live UEM → AAE on 21201493 with b1c9: the UEM frontend loaded with AAE's rows merged, and widget-follows-menu kept UEM's lobby widgets. The solo Nacht match then disconnected at round 0 with engine error code 8, "Server Disconnected - Clientfield Mismatch". This is the cause the September 14 report identified. The server `clientfield_shared.gsc` comes from AAE (only AAE ships it), while the client `clientfield_shared.csc` comes from UEM (higher priority). AAE's server filters registrations that UEM's client makes unconditionally.

General fix (`script_protocol_pairs.hpp`, applied in `compose_scripts`): a script's `.gsc` and `.csc` halves form one network protocol. When the active client half comes from a different selected mod than the active server half, and the server half's mod ships the client half, that mod's fresh client half becomes active. The displaced half stays available to composition as a donor. Stock halves and same-provider pairs are untouched, and no mod IDs or hashes are involved. 38/38 native tests pass, including the new `script_protocol_pairs` test.

Live on 21201493 with 531c:

- **UEM → AAE:** `clientfield_shared.csc` followed AAE, and `_zm_powerups.csc` and `_zm_aat_turned.csc` followed UEM. **The clientfield mismatch is gone; no engine error.** The match still ends at round 0, with about 2,700 script errors (mostly client VM) and no disconnect.
- **AAE → UEM** (private Nacht): no pair changes were needed. It ends at round 0 with about 22,000 script errors, as before.
- Both orders share server errors in `_load.gsc` +0x56fe, `_zm_powerups.gsc` and UEM's Sphynx leveling scripts. The two overhauls' core scripts still conflict semantically; this is not fixed.
- **Regression, Nacht Revamped → Ultimis → TF Options:** round 1 with six zombies, the SVT-40 fired 10→9, End Game returned to the menu with TF Zombie Options merged. No `GAME ERROR` or Lua error, the same 34 non-terminal warnings, and the pair rule did not trigger.
- Applying a different stack while UEM was loaded made BO3 exit silently during the unload, with no dump and no Windows crash event. This matches the documented September 14 UEM mod-switch shutdown, which also happens without Stack. Restart BO3 before switching away from UEM.

### Follow-up: T7Patch and CleanOps on both Steam builds (2026-10-02/03)

Stack for every run: Nacht Revamped → Ultimis → TF Options, solo Nacht only, offline or private. CleanOps ran with `auto_open` false, and no server browser or lobby was opened. Each run checked READY, the TF rows merged into the Nacht menu, round 1, firing, End Game/Yes, the return to the Zombies menu and normal Quit. The bounded log was checked from the session offset. The helper was started before BO3, and a fresh helper process was used for every launch.

| Build | Helper | DLL | Result |
| --- | --- | --- | --- |
| 21201493 | T7Patch 3.04 | 531c | Pass. `T7 COMPAT` recognized Scroptss 3.04. 0 game/Lua errors, 34 non-terminal script warnings. |
| 21201493 | T7Patch 3.04 | 6c39 | Pass (re-run on the final code). Scroptss 3.04 recognized. 0 game/Lua errors, 34 warnings, no unresolved script owners. |
| 21201493 | T7Patch 3.07 | 531c | Pass. The first launch hung before a window appeared (T7Patch `errors.txt`: exception 43 in its protection update). It was killed, then relaunched with a longer helper delay and safe mode declined. |
| 24784313 | T7Patch 3.07 | 531c | Pass. |
| 24784313 | T7Patch 3.06 | 531c / 44e1 | 531c disconnected twice in one process with "Clientfield Mismatch" (see below). Diagnostic DLL 44e1 passed in a fresh process. |
| 24784313 | CleanOps | 6c39 | Pass. `COMPAT verified 1365 sites; applied=847 reused=518 cleanops=518 foreign=0`. 0 game/Lua errors, 34 warnings, no unresolved script owners. |
| 21201493 | CleanOps | — | CleanOps itself refuses the build ("Version Mismatch Detected", expects ~103,574 KB). "No" was answered so no update page opened, and BO3 exited before Stack loaded (0 new log bytes). Expected; CleanOps supports only the current executable. |

T7Patch 3.06 and 3.07 log `T7 COMPAT unknown DLL layout; left untouched`. Hooks still install and play works; only the recognized 3.04 layout receives the exception-continuation repair.

**Intermittent Clientfield Mismatch (current build + T7 3.06, DLL 531c).** Pre-apply logs, zone order and timing matched passing runs; only provider attribution differed. During composition some Nacht `zm_mod` scripts were attributed to `<engine>`, although the runtime inspector showed `zm_mod` owning those entries. VM pairing then mirrored server includes into client scripts, producing the mismatch. The fix records each provider-owned script buffer when its fresh source is captured, before the same-digest early return. Active-provider lookup then uses composition outputs first, then the buffer owner, then the entry rank. A bounded `SCRIPT OWNER unresolved` diagnostic (24 lines maximum) remains for any provider-less entry that still has a provider fresh source. No such line appeared in the 44e1 or 6c39 runs. Because the failure was intermittent, these passes reduce but do not exclude recurrence.

During one run a blind Enter on the main menu landed on STORE and opened the Steam DLC overlay. Nothing was selected or bought, and it was closed with Shift+Tab. The automation now takes a screenshot before every Enter on the main menu and after Apply.

Offline on 6c39 and 695f: warning-free Release, 38/38 native tests, the four Lua suites and both unicorn emulations. 695f differs from 6c39 only in the version string (1.1.5) and was not run live. The retained 21201493 executable is installed, with no helper running and no `d3d11.dll`/`cleanops` in the game folder. The three display keys are restored (`FullScreenMode=2`, `1920x1080`, `AutoRestoreFullscreen=0`).

Still not run on this candidate: BO1/BO2/WaW weapon packs, co-op and long sessions. AAE + UEM matches still ended at round 0 on this DLL; see the next follow-up for the fix.

During automation the Steam overlay opened once (closed) and Newton's Cookbook was entered once; nothing was distilled or spent. BO3 is closed and only the three display keys were restored from `research/live-1.2.0-2026-10-02/config.ini.before`; all other config lines match it.

### Follow-up: AAE + UEM play a match in both orders (branch `aae-uem-compat`, DLL `d31e55eb80edc5f24df0f3b479e2e38b167e9e987c72323124c326790eeb27b1`)

The round-0 end had two causes, both general.

1. **A cross-provider `system::ignore` placeholder read as a running system.** Stock `system::ignore(name)` records a disabled placeholder in `level.system_funcs[name]`. UEM's `_zm_playerhealth.gsc` tests `isdefined(level.system_funcs[name])` to detect a script injector it believes is loaded, and then ends the game. AAE ignores that system, so UEM saw AAE's placeholder. Alone, neither mod triggers this. `script_system_presence.hpp` runs as the last composition pass. When a different selected provider calls `system::ignore`, each presence test `[cached local][level.system_funcs][EvalArray][IsDefined]` in a provider's active script jumps to an appended stub. The stub also requires the record's `ignore` field to be unset or false. It skips the stock owner `system_shared`, stock scripts, same-provider-only stacks, keys that are not a plain cached local, and any test with a branch landing inside it. Opcode aliases come from `script_opcode_semantics.hpp` (generated from the reference opcode map). No mod IDs or fingerprints are involved.
2. **Hidden menus under a foreign menu-name getter.** AAE's and UEM's T7Overcharged runtime replaces the engine menu-name getter (`0xa7de0`) with code that reads the original SCRIPT_MENU rows directly. With the 127-menu expansion those rows were empty, so the match ran behind a black screen (the AAR then showed round 1, not 0). The four menu register/unregister functions (`0xa3dd0`, `0xa3e30`, `0xa42d0`, `0xa4390`; identical on both Steam profiles, entry-signature checked) are now hooked. After each call, IDs 0–63 are mirrored from far storage to the original rows. IDs 64–127 exist only in far storage. If any entry differs, mirroring is off and a `MENU mirror unavailable` line is logged.

The rewrite at first did not apply because the active `_zm_playerhealth.gsc` was attributed by zone metadata to `zm_patch` (DB header swaps move zone metadata). When the active-provider lookup finds nothing, composition now matches the unlinked buffer's digest and name against the fresh provider sources (`SCRIPT OWNER by content`). The pair rule uses the same fallback.

Intermediate DLLs on retained 21201493, AAE → UEM: `32bd…` (presence rewrite only) ran the match behind a black screen and logged walker refusals for unrelated scripts. `2df6…` (plus mirroring and a hash pre-scan) showed the menus, but the rewrite did not apply (attribution), and UEM ended the match in about 30 seconds.

Live on d31e, retained 21201493, no helper, private/solo Nacht only:

- **AAE → UEM:** `System presence tests honor ignore: scripts/zm/_zm_playerhealth.gsc sites=1`. Round 1 with UEM's HUD, firing, ordinary death, Game Over, End Game and AAR, then normal Quit.
- **UEM → AAE:** same rewrite line. Private Game from the AAE frontend: round 1 with UEM's HUD, fired 8 → 7, pause (AAE menu), End Game/Yes, the Game Over screen (UEM scoreboard with AAE's Safe Restart), End Game, the After Action Report (round 1), the UEM lobby with Loaded Mods (2), then normal Quit.
- **Regression, Nacht Revamped → Ultimis → TF Options:** READY 1.1.5, TF Zombie Options merged, round 1 with six zombies, the MG-42 fired 125 → 123, End Game/Yes returned to the Zombies menu, then normal Quit. 0 game/Lua errors, the same 34 non-terminal warnings, and no presence rewrite (no cross-provider ignore).

Remaining with AAE + UEM, all non-terminal: about 260,000 client script errors per short session. They come from AAE's `weaponsmoketrails.csc`, `aae_core.csc` and `_aae_zombie_health_bar.csc`; the AAE-only 572f baseline has none of them. `aae_core.csc` calls the custom builtin `getvieworigin` and receives an int, not a vector: AAE runs on UEM's T7Overcharged runtime because it skips its own when `Axios` exists. The two runtimes are different DLLs, and loading both was earlier seen to crash, so AAE's smoke trails and zombie health bars do not work in the pair. Server warnings in UEM's `_load.gsc` and `_zm_powerups.gsc`, `_zm_weapons` `level.weaponnone` ordering and Sphynx leveling also remain. Not tested: the current Steam build (AAE/UEM do not support it), T7Patch or CleanOps with this pair, co-op, long sessions and round progression beyond round 1.

Offline on d31e: warning-free Release and 39/39 native tests, including the new `script_system_presence` test (synthetic detector run in a small interpreter: missing → 0, registered → 1, enabled → 1, ignored → 0; branch-into-window refused; policy cases). `menu_capacity` adds mirroring of the native range only. The four Lua suites also pass. d31e is installed in the Workshop item folder and the Mod Tools zone. The retained 21201493 executable is installed, BO3 is closed and the three display keys are restored.

A second blind Enter during this work again landed on STORE and opened the Steam overlay. It was closed with Shift+Tab, and nothing was bought. Steps are now screenshot-checked one at a time.

### Follow-up: asset entry pool and private lobby catalogs (DLLs `9fb347cb…`, `b73aadbc…`, `0bc55022…`)

The user reported a fatal `Could not allocate asset - increase XASSET_ENTRY_POOL_SIZE` with BO2 Weapon Pack → T6MOD → TF Zombie Options (No Weapons) → Nacht Revamped → BO1 Weapon Pack, on d31e and retained 21201493. The bounded log shows the fatal while BO1's `zm_mod` was linking weapons, after the Zombies menu requested `zm_common`/`zm_mod`. The 1.1.1 line had no asset-entry growth. That session also logged `WEAPON EXPANSION unavailable (native layout)`; every other saved d31e session reached `ready`.

Fixes, all general:

1. **Growing asset entries.** Ported from the later line (`asset_entry_storage.hpp`, `asset_entry_expansion.hpp`, generated `asset_entry_profile.hpp`). It is optional: the 29 native entry functions on each Steam profile must match byte for byte (none overlaps the 1,365 compatibility sites) and the allocator entry signature must match. Only the allocator hook acts, and only when the native free list is empty. It then adds a segment inside the 32-bit index window, so existing pointers, hash chains, stashes and unload/reuse are unchanged. Stack's own script-asset lookups use the grown address map. The ported test runs the real allocator code of both executables through 1,048,576 allocations (10 growths), adapted to 1.1.1's byte zone field.
2. **Weapon guard gap on 21201493.** The current build already skipped four rewritten bytes in a non-function gap (`0x266e18a`). `.pdata` shows the same 6-byte gap on 21201493 at `0x266e84a`. Both builds now skip exactly that gap. Capture refusals now log their step and RVA (`WEAPON EXPANSION capture refused: …`). This is the likely cause of the one refusal but is unconfirmed: BO3 had closed before its memory could be read, and the refusal did not reproduce.
3. **Provider lobby code can no longer replace the public catalog.** Live bisection found UI Errors 59423/63283/38672 in Private Game and offline Zombies with just T6MOD + Nacht Revamped (T6MOD alone: no error). Nacht's displaced `lobbymenubuttons` wrapper, run in its private menu environment, requires `lobbymenubuttons_og`. That module is not displaced, so it ran through the public loader and reset `CoD.LobbyButtons` to stock. T6MOD's custom buttons disappeared ("CUSTOM GAMES" became stock "PRIVATE GAME") and its `AddButtonsForTarget` indexed nil. Now, after a provider environment's public `require`, any change to `LobbyBase`, `LobbyMenus` or `LobbyButtons` is moved into that provider's environment and the public tables are restored (`UI NOTE Menu provider=… kept private`). The recorded changes are copied to every other provider that requires the same module, because the loader runs a module once per VM (BO1 ships the same wrapper).

Live on retained 21201493, no helper, private/solo only, the user's five mods in their order:

- **9fb3:** `ASSET ENTRIES ready original_slots=156672`; weapon, sound and menu expansions ready. Entering the Zombies menu logged `ASSET ENTRIES grew=156672->235008 used=156671 segments=1 committed=2506752`, at the point of the user's fatal, with no fatal. The online Zombies lobby showed TF Zombie Options. Private Game and offline Zombies raised the UI errors above (fix 3).
- **b73a** (fix 3 without replay): `lobbymenubuttons_og kept private: LobbyButtons`. The Zombies lobby showed T6MOD's own rows (Custom Games, Theater, Weapon Kits) plus TF Zombie Options, Join Public Game, Nacht's Private Game and GobbleGum, with no UI Error. BO1's private catalog still failed inside its pcall (reported once, its rows skipped). Replay was added for this.
- **0bc5:** not yet run live. The PC was then in use through Chrome Remote Desktop, and input is sent only while BO3 is the foreground window.

Offline on 0bc5: warning-free Release, 41/41 native tests (new `growing_indexed_asset_storage`, `actual_indexed_entry_callbacks` and auxiliary guard-gap cases in `far_access`), and the four Lua suites. `test-menu-composition.py` adds replace and in-place-edit cases with two providers sharing one base module.

### Follow-up: the five-mod stack plays repeated matches (DLLs `6341cf13…`, installed `3520312b…`)

After the asset entry fix, the same five mods (BO2 Weapon Pack → T6MOD → TF Zombie Options (No Weapons) → Nacht Revamped → BO1 Weapon Pack, BO1 settings profile) reached a match but hit "Clientfield Mismatch" or crashed on later warm loads. Three more general fixes:

1. **Growing streaming-file slots** (`stream_file_expansion.hpp`, `stream_file_storage.hpp`, generated `stream_file_profile.hpp`). The native table has 128 active streaming-file slots. It now grows on demand in far storage. All guarded instructions must match on each Steam profile; otherwise native 128 is kept. Live: `STREAM FILES grew=128->256` during the first load.
2. **Recompose when the active scripts change after composition.** Linking a later zone (for example `zm_mod`) can replace active script entries after Stack composed them, leaving uncomposed scripts active. While the frontend or a load is idle (before the level zone is loaded), Stack compares the composed entries, headers and buffers with the active ones every 500 ms and recomposes if they differ. The cap is 8 refreshes per level load; it resets when the level unloads (`3520312b…`; `6341cf13…` counted across the whole session).
3. **Same-named system registrations follow the load order** (`script_system_collisions.hpp`). Stock `system::register` keeps the first registration of a name. When two providers ship different scripts that register the same system, the server and client VMs could keep different providers. With BO2's `_zm_perk_flopper` and BO1's `_zm_perk_phdflopper` (both `zm_perk_phdflopper`), the server and client registered different PHD clientfields, causing the mismatch (captured on test DLL `ea8fc02b…`). On each VM, the highest-priority provider's registration stays an autoexec. A lower-priority provider's pure registration autoexec (one `system::register` call with a constant name, no other work) stops being one; its functions stay defined. Engine registrations, same-provider pairs, winners that no active script includes, and autoexecs doing other work keep native first-writer behavior. Only the export's autoexec flag byte changes.

Live on retained 21201493, no helper, private/solo Nacht der Untoten (Classic), DLL `6341cf1383bc8c2eb1247d8b18c9c8c283d51a53df53cab60acb35b52a2abe86`:

- Log: `ASSET ENTRIES grew=156672->235008`, `STREAM FILES grew=128->256`. System registration keeps BO2 for `zm_perk_phdflopper` (.gsc and .csc), `zm_powerup_money` (.csc, over TF) and `free_packapunch` (.csc, over TF). One `recomposing` line per load. No `GAME ERROR`.
- Load 1: server and client clientfield registries matched (285/285 fields, read-only sampler). BO2's Set Game Options dialog, spawn, firing (8→6), End Game, scoreboard and return to the lobby passed.
- Load 2 connected and returned to the lobby.
- Loads 3, 4 and 5 (warm, same process): each reached the spawn Set Game Options dialog, then End Game/Yes returned to the offline Zombies lobby with Loaded Mods (5) and TF's Zombie Options shown. The earlier warm-load crash (engine `0x227cb40`, stale image entry, on loads 3–5) did not recur, and there was no mismatch.
- Normal Quit; the three display keys were restored.

Not verified: rounds past 1, co-op, T7/t7x, and current Steam 24784313 with this stack. The client-only `zm_powerup_money` and `free_packapunch` choices did not cause a mismatch, but their gameplay effect was not checked. T6MOD's own wallbuy script errors remain.

Offline on `3520312b771dd56df56e3754cbae87f72f20176d75b2a4221cbb150f7b8b2baa`: warning-free Release, 43/43 native tests (new `growing_native_streaming_files` and `same_named_system_registrations_follow_load_order`) and the four Lua suites. It differs from `6341cf13…` only in the per-load refresh reset and is installed in both payloads; it has not been run live.

### Follow-up: seven-mod Shadows of Evil load (installed `2f9051cc…`)

The user reported a crash with BO2 Weapon Pack → BO1 Weapon Pack → World at War Weapon Pack → T6MOD → Apparition → Nacht Revamped → TF Zombie Options (No Weapons), settings from TF, on Shadows of Evil (retained 21201493). The log stopped at `TRY zm_zod`. No dump, WER report or dialog appeared. A non-invasive watcher recorded exit code `0xffffffff` at about 11 GB private memory. A new diagnostic (`EXIT diagnostic`: logs the caller of `ExitProcess`/`NtTerminateProcess`, then exits unchanged) showed the database thread calling the arena allocator `0x20c5fb0` from `0x141f242`, then BO3's silent out-of-memory exit `0x2288870`.

Four fixes were ported from the later line. Each is optional, verifies every patched byte on its own Steam profile, and otherwise keeps native behaviour:

1. **DB package overflow** (`hunk_expansion.hpp`, `hunk_storage.hpp`, `hunk_profile.hpp`, `package_memory*.hpp`). When the permanent package arena is full, the verified DB CPU-block caller gets an owned, aligned block. It is released only after its native hunk is popped, and arena counters never move. Hunk tracking records also grow. Live: `PACKAGE MEMORY overflow bytes=356441466` and `bytes=165198592` for `zm_zod`.
2. **Sound heap overflow** (`sound_allocation_*.hpp`, `sound_heap_overflow.hpp`). The next failure was `SOUND: Allocation failed for 221663411 bytes (55682194 free)` for `zm_zod.all.sabl`, followed by an access violation. The first-fit native heap is kept; a bank that does not fit gets an owned block, released by exact pointer. Sound-allocation rows grow to 262,144. Live: `SOUND HEAP OVERFLOW allocate bytes=221655219`.
3. **Selected map entry** (`map_entry.hpp`, priority hook). Nacht Revamped ships a 94-byte compiler-generated empty `scripts/zm/zm_zod.gsc`. It displaced the stock map script, while the stock client half stayed active, giving `Couldn't find animtree 'bouncing_betty' on the server` and a frozen intro. A strict structural empty-program check now keeps the selected map's executable entry. Nonempty overrides, other maps and other scripts keep normal priority. Live: `MAP ENTRY preserved map=zm_zod script=scripts/zm/zm_zod.gsc`.
4. **BG cache** (`bg_cache_capacity.hpp`, 57 edits): 8,191 `client_fx` rows and 511 trigger strings, with every namespace still ending at native `0xca9`. It was ported first on the theory that `client_fx` overflowed. A read-only sampler then showed only 610 rows used, so this was not the cause here.

`bg_cache_capacity_test` also proves that the BG-cache, hunk, sound-allocation, menu, weapon, compatibility-site and reset-hook edits never share a byte on either build.

Live, private/offline on retained 21201493, DLL `2f9051ccf697efd72b8291e9e92a17f8ddcdc81df4f5498ba5094940fbbd77b4`: Stack READY with every expansion ready. Shadows loaded (`RESULT zm_zod result=1`), the intro played, and the spawn showed the HUD, Apparition prompts and BO2's Set Game Options. Start Game was selected; the M1911 fired 8→6; zombies spawned and attacked and kills scored; round 2 was reached. The user then played a couple of rounds themselves and ended the game. The bounded log shows the level unloading, `PACKAGE MEMORY retired bytes=521640058`, the sound overflow released to zero, and the frontend reloading with menu rows merged, with no `GAME ERROR` or process exit. Esc did not open the pause menu during that period; the cause is unknown and the input may have been mixed with the user's. T6MOD's `_wpn_optic_rangefinder.csc` client-script flood (about 20,000 non-terminal errors) is T6MOD's own, as recorded on September 26.

Offline: warning-free Release, 47/47 native tests (new `coordinated_bg_cache_capacity`, `growing_native_hunk_tracking`, `native_sound_allocation_ledger` and `empty_selected_map_entry`). Intermediate DLLs `e600aacc…` (BG cache only), `c54e0162…` (exit diagnostic), `8328ef12…` (package overflow) and `e064b530…` (sound overflow) reproduced the successive failures above. An earlier stuck test process was ended with taskkill.

### Follow-up: page-pool package overflow, Mob of the Dead (installed `86ba1b8d…`)

Next in the matrix, the same seven mods in reverse order (TF / Nacht / Apparition / T6MOD / WaW / BO1 / BO2) on the custom map Mob of the Dead (`zm_prison`, retained 21201493) failed in two steps:
- First, an access violation with an empty dump.
- Then, with the exit diagnostic, `ExitProcess(-1)` from the same DB CPU-block caller (`0x141f242`).

The caller has a second path: a type-2, 0x10000-aligned request that the 0x8000-only overflow refused. Mob of the Dead asks for one 6,000,104,816-byte type-2 block.

Read-only probes on the stock title screen showed:
- The permanent package arena's type-2 allocator is a kind-0 page-pool allocator over an 18 GiB reservation.
- 4.95 GiB of it is already used before any mods load, and 5.45 GiB with the seven mods applied.
- The next native arena starts immediately after it, so it cannot grow in place.

Kind-0 allocations only advance the cursor. BO3 later commits and decommits 64 KiB pages through a commit queue (`0x1c6ee7a`), using `VirtualAlloc` and a per-allocator page hash. The queue finds the owning allocator only through `0x1cf7ed0`, which searches a fixed four-entry registered list. The first type-2 overflow attempt used plain memory: it loaded, but the queue then dereferenced a null owner at `0x20c429f`.

`page_arena.hpp`:
- When that allocator is full, the verified caller's type-2 request is placed in a separate 24 GiB address reservation.
- The reservation carries a copy of the native allocator record: same kind, memory type and page pool, with its own base, capacity, empty page hash and zero committed count.
- A full-function-guarded hook extends `0x1cf7ed0` to return that record for addresses inside the reservation.
- The native records, cursors, registered list and page pool are never moved.
- Blocks follow the native hunk stack and are retired when their hunk is popped.
- The lookup bytes differ between the Steam builds only in the contains-check call; both profiles are pinned.
- The type-2 caller path (`0x141f1e6`) is now byte-checked as well.

Live, private/offline:
- Mob of the Dead with all seven mods loaded: `PACKAGE MEMORY page overflow bytes=6000104816`, then the type-0 and sound overflows.
- The map reached the same Afterlife spawn as the controls, and `page overflow retired` followed on unload.
- No faults were logged, and no engine error was stored.

Every run then returned to the lobby, and bisecting showed why:
- T6MOD alone (no overflow) spawns into Afterlife.
- Left idle, Afterlife ends at about 80 s, the player bleeds out, and solo Game Over returns to the lobby.
- The same happens with the six mods without T6MOD (overflow used) and with the three weapon packs alone (no overflow).
- With BO2 Weapon Pack, its Set Game Options dialog blocks input, so the test player could not act.
- Stock BO3 without Stack also spawned into Afterlife normally.

The return is therefore normal map behaviour for an idle player, unrelated to the overflow. Combat on Mob of the Dead with the full stack was not exercised.

Offline: warning-free Release and 48/48 native tests. New: `page_pool_package_overflow` covers the record copy, alignment, owner range, hunk retirement and reuse, refusals and the per-build lookup bytes. Updated: the hunk test (type-2 storage and caller-byte mutations) and the cross-feature overlap test (lookup hook). The intermediate `557156d3…` (plain type-2 block) reproduced the null-owner fault.

### Follow-up: material growth and empty-image requests (installed `d6624da9…`)

Preset T5 (nine mods: BO2 / BO1 / WaW / T6MOD / Apparition / Nacht / Ultimis / Sphynx / TF, settings TF) on Shadows of Evil stopped with the native fatal "Exceeded limit of 22528 'material' assets." on `86ba1b8d…`. The limit is reached on the frontend reload after a map, when the frontend packages load on top of the stack's packages.

`5b0eccdd…` ports the later line's coordinated material growth (`material_image_*.hpp`, 22,528 → 65,535 slots):
- 25 native readers are routed through bridges on both Steam builds.
- The original headers and IDs never move; extra headers live in one reservation and are published only after every reader is patched.
- `capacity_guard_read.hpp` presents other components' owned edits (weapon masks inside the graphics routines) as their original bytes, so the full-function guards still match.
- Material runs after the other patching components and refuses if any instruction edit overlaps.

Live: `MATERIAL EXPANSION ready instructions=25`, then `MEMORY pool=6 grew=22528->33792` on each frontend reload; the fatal did not recur.

Bisecting the following games found a second, independent defect. A warm switch (T5 game on Nacht, then preset T3, then Nacht again) crashed on the zone-loader thread:
- `FAULT access violation at blackops3.exe+227cb40 read ffffffffffffffff`, called from `DB_FindXAssetEntry` (`0x14229b1`) while comparing the name of a type-9 (image) entry.
- An image header's name had been overwritten. This is the engine defect the later line diagnosed: an image left with no parts by missing XPAK data is still requested at mip zero, the byte count wraps to 255 and a reindex overwrites neighbouring image headers.

`d6624da9…` adds `empty_image_requests.hpp`, a standalone port of that correction:
- Three call bridges at the request-quality predicate (`0x1d009cc`) and both demand producers (`0x1cfa250`, `0x1cfd776`). The RVAs are the same on both builds.
- An empty image (part count 0 at +0xa0) takes the branch each routine already uses to reject a request. Nonempty images keep the native comparison and flags.
- Nothing is written to headers, worklists, residency bits or progress.
- Guards cover the three complete `.pdata` functions on both builds; other components' owned edits are normalized as for material.

Live on `d6624da9…`, retained 21201493, private/offline:
- All components report ready (`EMPTY IMAGES ready instructions=3`).
- T5 on Nacht: spawn, Round 1, firing and return.
- The exact crash sequence (T5 Nacht game, warm switch to T3, Nacht) now loads `zm_prototype` and reaches the game: Round 1, firing 8 to 5, the Ultimis character HUD, then return to the lobby. No fault.

Correction (later the same day): these early downs were not idle deaths. The warm games' worlds were black and the player died before Round 1 ("You survived 0 round(s)"). The cause was the zone-info table leak described in the next section, which left the map's XPAKs unregistered. Ultimis alone on Shadows downing instantly is a separate defect of that mod and also happens without Stack.

Offline: warning-free Release and 50/50 native tests. New: `coordinated_material_capacity` and `empty_image_requests_rejected` (972 full-function guard mutations, refusals, rollbacks, foreign-owner cases, and 192 executions comparing each bridge with the native comparison on synthetic headers). The cross-feature overlap test includes both components' sites.

### Follow-up: zone-info table leak (installed `55c8713e�`)

Warm stack switches left later maps black, and the player died before Round 1. Cause, found on the live process (retained 21201493):
- BO3 keeps every loaded zone's info asset (type 0x37, the zone's dependency list including its `xpak_read` streaming packages) in one native table of 65 header pointers (`+0x16d7b3e0`, both builds).
- The post-load routine (`0x1426150`) adds the header the asset database links; the type's free callback (`0x141f390`) removes the header of the entry being unloaded.
- Every mod ships a `core_mod` / `zm_mod` zone, so their info assets share names. Each load adds the same linked header again, but a displaced duplicate is later freed with its own pool header, which the table never held. Each such load leaked a slot.
- After a few stack changes the table held 20 copies of `core_mod` and 11 of `zm_mod` and was full. The next map's `zm_prototype` / `zm_common` infos were dropped, so `0x25d4f60` acquired none of their XPAKs and the map's lighting images (probe volumes, reflection probes, skies: the 34 empty streamed images) stayed empty.

`zone_info_table.hpp` keeps the native table and lookup and makes each linked header occupy one slot, held by a count of the loaded zones that resolve to it:
- Two guarded edits: the post-load entry jumps to a handler that calls the native database add, and the free callback's call to the table remover is redirected.
- The post-load routine only sees the zone's stream copy of the header (one reused buffer), so a displaced duplicate is recognized when freed by its asset name; the database links one header per name and the freed header still holds its name. A first diagnostic build that matched by header address left stale pointers; the trace showed why.
- The slot is cleared when the last holder is freed. Headers seen before activation are seeded from the table; anything untracked keeps the native first-match removal; a full table keeps the native drop.
- Guards cover both hooked routines and the native table add/remove routines (`0x20fc570`/`0x20fc760` on 21201493, `0x20fbeb0`/`0x20fc0a0` on 24784313).

Live on retained 21201493, private/offline (`485a8234�` and the timestamp-only rebuild `55c8713e�`):
- `ZONE INFO ready slots=22/65`. After T5, T3, T4, T5, T3 and T2 applies in one session the table held only the current zones (22 on the frontend, 28 in a lobby, 26 in a game), each name once, with no stale pointers.
- Warm T4 (AAE / UEM / TF) Nacht after T5, T3 and T4 switches: lit world, `zm_prototype` XPAK registered. The player still died before Round 1; the log is dominated by UEM's `_zm_zombies_ultimate_hud.gsc` and AAE's `_zm.gsc` server errors, the documented AAE-on-UEM conflict.
- Warm T3 Nacht after a T5 game: lit, Round 1, firing 8 to 7, alive after a minute. This case was black and died before Round 1 before the fix.
- Warm T2 Nacht (third stack in the session): lit, Round 1, firing 8 to 7, alive after about a minute. End Game, lobby return and normal Quit.

Not fixed, not caused by this change: switching from T4 (AAE + UEM) to another stack crashes reproducibly (`FAULT ... write 7ff719b8001c`, exit through `T7Overcharged.ff+1b320b`). That is UEM revision 794's `LoadModById` callback shutting the engine down, recorded on September 14 as unresolved and reproduced without Stack.

Offline: warning-free Release and 51/51 native tests. New `zone_info_slots_shared`: 46 ledger sequences (both unload orders, promotions, mixed order, seeded duplicates, full table, untracked headers), 302 full-function guard mutations, refusals, rollbacks, foreign-owner cases and 960 calls through both bridges with a model of the stream-buffer copy. The cross-feature overlap test includes both sites.

### Follow-up: stale engine scripts and the online session (installed `1ce9d277…`)

All live checks below ran on current Steam 24784313, private/offline only.

**Engine scripts restored between stacks (DLL `40bf3b7b…`).** Stock zones stay loaded across stacks. Composition writes its output (with one stack's includes and client pairing additions) into engine-owned script headers, so the next stack read that output as the engine source. A warm AAE → T5 switch then failed to link `zm_prototype.csc`: `_burnplayer.csc` still included AAE's `_zm_sub.csc`. `engine_originals` maps each composed engine output to the engine bytes it replaced. Composition reads the original, and engine scripts that the new stack no longer composes, or an empty stack, get their original bytes back (`SCRIPT RESTORED`). Live: warm AAE → T5 Nacht linked and played; cold T5, Clear All → stock game, and AAE → Clear All also passed.

**Online session kept across applies (DLL `1ce9d277…`, 51/51 tests).**
- Symptom: after applying a stack whose settings mod was already active (for example T3 → T5, both TF last), Play Offline said "There was a problem connecting to Online" and Play Online failed until BO3 restarted.
- Cause: in that case Stack reloaded the mod with the native `LoadModById` outside the lobby's `LoadMod` process. The lobby skips a mod that is already loaded, so that process was never used.
- Reproduced without Stack: with stock BO1 Weapons loaded online, one character of the active mod's publisher id (`+0x1670dd20 + 0x84`) was changed in memory. The native per-frame check then reloaded the same mod and the same two failures followed. A stock mod switch while offline, through the lobby, kept the session.
- Fix: such an apply first asks the lobby to load the empty stack, the stock unload that Clear All uses. On the next frontend request, once BO3 has left that mod and is idle, it asks the lobby to load the new stack (`UI APPLY ... after unloading the active settings mod`, then `UI APPLY continued`). The direct reload and its native call are removed.
- Live: T3 → T5 ran both steps about 7 s apart and showed 9 mods. Play Offline said "You are playing offline". A solo Nacht game fired 8 to 7, End Game returned, Play Online reconnected (NAT type shown), and Clear All after the game reached the stock frontend with no fault.

Observed, not changed:
- With the BO2 Weapon Pack frontend, the main menu shows six rows after a game, so Store/MODS/Quit scroll below Play Online. They are still reachable with Down.
- TF's Zombie Options row was absent from the first offline Zombies lobby after a stack apply and present after the game.
- Earlier "corrupted character" reports in the lobby were BO3's materialize effect; the character renders normally after about 40 s.

Open at the time (fixed by `2653667c`, next section): Clear All after AAE only → T5 (direct) → solo game faulted twice at `blackops3.exe+1423c20`, inside the material texture release loop. Material `ei/gfx_smk_billow_whisp_anim_lit|dup` referenced a freed image slot. AAE → Clear All → T5 → game → Clear All, AAE → T5 → Clear All without a game, and cold T5 → Clear All did not fault.

### Follow-up: stashed revisions, composed-script priority and composed call providers (installed `312390aa…`)

Installed DLL `312390aae5703968f25d5fd49e8bdbbde6a7d9d09723afa39cbcf4ed04eefb17` in the Workshop item folder and the Mod Tools zone. Warning-free Release, 52/52 native tests. Private/offline only, no lobby joined.

**Stashed revisions keep what they reference (DLL `2653667c…`).** This is a BO3 defect, reproduced in stock BO3 with BO1 Weapon Pack alone through the stock MODS menu. After each zone unload BO3's collector (`0x1421590`) marks every asset a live entry references, then frees unmarked orphans. Its mark loop visits only the active entry of each hash chain, never the stash chain (`+0x1c`) holding revisions that a later zone overrode. An image that only a stashed stock material references is freed and its slot reused. When the overriding zone unloads, the restored material points at a freed slot (the `+1423c20` crash) or at an unrelated texture. `stash_marks.hpp` lets the same loop visit each stashed revision with the native filter and `Mark_XAsset` call. The loop is identical on both Steam builds; the rest of the collector is guarded per build, with rollback, and `STASH MARKS ready` is logged on both. Live: AAE only → T5 → solo game (fired 8 to 7) → End Game → Clear All, the sequence that faulted three of three times, completed without a fault; T2 then played normally.

**Composed scripts keep their base provider's priority (DLL `34b70fd2…`).** A composed output was treated as the top-priority copy of its script name, so composition based on a lower provider (BO2 Weapon Pack, #6 in B2) displaced Nacht Revamped's (#2) fresh `_zm_weapons.gsc/.csc`. A composed script now ranks as its base provider: a higher-priority fresh copy displaces a lower provider's output (recomposed at the next idle point), a lower one never displaces it, and outputs without a selected base provider (engine scripts) stay active.

**Composed calls keep their provider (DLLs `38c71e1c…`, `312390aa…`).** B2 (TF / Nacht / Apparition / WaW pack / BO1 pack / BO2 pack) disconnected at connect with "Clientfield Mismatch" on current 24784313: TF's `mw2019weaps` was registered by the server but not the client. A temporary current-build diagnostic on the native check (`0x843fe0`) dumps both clientfield registries on a mismatch and showed the missing field and the shifted bit offsets.
- Client `_zm_ffotd.csc` follows the server provider (WaW pack). TF's statements (its HUD `luiload` and `zm_mod::init()`) are composed into it. Composition merged TF's call into WaW's import record, so the provider-copy pass sent both calls to WaW's copy of the custom `_zm_mod.csc`. Donor calls now keep their own import record, tagged with their provider; the provider-copy pass uses the tag (`script_arity.hpp`).
- Both providers' `zm_mod::init` wait on the same level notify. TF registers before its wait, WaW waits first, so a TF run inserted after WaW's call missed the registration window. Each donor run is now its own function, started as a thread where its statements originally ran (the opcode is the one the loaded scripts of that VM use for `self thread`); without that opcode, runs stay inline. Several donors can compose into one function.
- A donated call runs its provider's copy only while that provider's script on the paired VM is the live one, or it ships none. T5 (nine mods) and T2/T3 lose TF's server `_zm_mod.gsc`; running TF's client init there registered `mw2019weaps` on the client only, so T5 hit "Clientfield Mismatch" on both builds with `38c7`. Such a call now binds normally (`donated call ... binds the winner`).
- New fixture cases in `script_statement_composition_test` (13 cases): separate tagged records, TF's run threaded before WaW's waiting call, both calls run, provider copy for WaW only, and both server-winner variants.

Live with `312390aa…`, solo Nacht, each with connect, Round 1, firing, pause, End Game/Yes and lobby return unless noted:

| Build | Stack | Result |
| --- | --- | --- |
| 24784313 | B2 | Pass (also passed on `38c7`: ~600 server script errors fell to 9). |
| 21201493 | B2 | Pass on `38c7` (TF tag kept; WaW gets its provider copy). |
| 24784313 | T5 cold | Pass (mismatch on `38c7` and before). |
| 21201493 | T5 cold | Pass (mismatch on `38c7`). |
| 21201493 | T1 warm after T5 | Pass. |
| 21201493 | T2 cold | Pass. |
| 21201493 | T3 warm after T2 | Pass. |
| 21201493 | T4 (AAE / UEM / TF) cold | Pass: Round 1 (31 max, 6 left), UEM 1911 fired, UEM Game Over → End Game → After Action Report. |
| 21201493 | T4 warm after T1 | Frontend and lobby loaded. |
| 24784313 | T4 | Frontend stays on the background cinematic (11 UEM Lua nil-index errors). UEM does not support this build; earlier records show UEM failing on it without Stack. |
| 21201493 | T4 → T5 warm | Crash, reproduced with and without a game in between (exit through `T7Overcharged.ff+1b320b`): UEM's documented mod-switch shutdown. Restart BO3 before leaving a UEM stack. |

Also observed: the second game in one process logged 122 `BG_Cache_RegisterWeapon unknown weapon` console errors while the frontend reloaded (none in the first game); nonterminal. Remaining nonterminal script errors include WaW's client init calling Nacht's `_zm_weapons.csc` (a same-script conflict between two mods) and `nsz_hitmarkers.gsc` / `_zm_weap_knockback.gsc` on world-attacker damage.

Diagnostics added: console errors from BO3's print-error path are logged (`CONSOLE ERROR`, 512 lines; channel 35 asset lookups separately, 64 lines) on both builds. The clientfield registry dump (`CLIENTFIELD DUMP`) is current-build only, prologue-guarded and runs only on a mismatch; names come from a lookup that is not reliable for every field.

Cleanup: BO3 closed normally, retained 21201493 executable installed (hash verified), three display keys restored, original `presets.txt` restored (hash verified). Nothing committed or published.

### Follow-up: co-op stack sharing (installed `e66a241f…`, single-PC live checks)

Installed DLL SHA-256 `e66a241fc3fe6d05965bfa28ce9268e344b77f3c3d4d66765b9fabeebaaa48ba` in both payloads; the loaded module hash was confirmed in the live process. No two-player join has been attempted. Remote hosts were simulated with a test-only override file, `players/bo3_workshop_stack/coop-test.txt`. Its first line is a host profile, or `none`. It is logged as `COOP TEST override`, and has been removed.

**Report and diagnosis (2026-10-08).** A Workshop comment (10-07) reported "playlist data is newer than the host's" in a private co-op match.
- On 21201493, BO3's host-side join check (`0x1ed2fa2`) rejects a joiner whose playlist version (`[+0x1796eac4]*10000+[+0x1796eb44]`) or FFOTD version (`[+0x117c2894]`) is higher than the host's. Both cases show that text.
- A per-executable network checksum (`0x2100a50`) is compared next, so players on different executables cannot join each other in any case.
- Live probe on 21201493 with `312390aa`: stock online gave 273920002 / FFOTD 2. The values stayed the same through Stack activation, an Apply, a forced same-mod direct reload (the published 1.1.1 path, reproduced with stock BO3) and hosting a private lobby.
- So Workshop Stack does not lower the host's versions. Likely causes are mismatched game builds or T7Patch settings.
- The real Workshop Stack gap: a joining player loads only the host's single advertised mod (its settings mod), not the stack.

**Implementation.**
- **Profile publishing:** `stack_share.hpp` holds the pure profile format: `S1|version|build|settings|ids|ranking`, split into checksummed Steam rich presence chunks (`bo3stack`, `bo3stack0`–`7`). It also holds XUID parsing, the join decision and the player messages.
- **Steam binding:** `steam_presence.hpp` binds BO3's own `steam_api64.dll` (SDK 1.37 flat API, `SteamFriends015`). Publishing runs from the per-frame mod check on the main thread. During the unload half of a same-settings Apply, the profile being applied is published, not "cleared".
- **Join interception:** the stock client path is LobbyVM `PlatformModsPump` → `OnModUpdate(ugcInfo)` → `LoadMod`, which reaches Stack's `menu_mod_hook`. There, in the calling VM, Stack reads the active lobby's host (`IsLobbyActive` / `IsLobbyHost` / `GetLobbyHostXuid`).
- **Join decisions:** Stack adopts the host's stack before the native load. If the joiner cannot match (missing items, a different Workshop Stack version, a different build), or the host shares no stack, only the lobby's mod loads, as in stock BO3.
- **Lobby watcher:** a 3 s frontend watcher (`join-sync`) covers a joiner whose active mod already equals the lobby's, so no lobby load happens. It uses the editor's Apply path, now shared as `apply_stack`. It shows a short toast (`CO-OP / SEE LOADED MODS` plus a headline of 24 characters or fewer); Loaded Mods shows the full explanation.

**Defects found live and fixed in this candidate.**
- BO3's HKS prints a XUID as `x64:0110000100000003`, which the parser rejected. It is now accepted (with a unit test). Live: `parses=yes steam_self=match` in both the frontend VM and the lobby VM.
- Refusing the lobby's `LoadMod` (returning 0) made BO3 retry it every 250 ms forever, behind a spinner (91 retries in about 23 s). A mismatch now loads the lobby's mod once (verified: a single `MENU select`).
- The toast cut long text off after about 24 characters ("The host runs BO3 build 2…"). It now shows a short headline, and the viewer shows every sentence (verified on screen).
- A same-settings Apply published "cleared" during its unload step. Verified fixed: the next profile was published directly.

**Live checks on `e66a241f…` unless noted (private/offline only, no lobby joined).**
- 21201493, no T7: Steam ready; the profile is published and read back with 9/9 keys matching. Override scenarios: a matching host stack was adopted through the lobby (`b88a0eff`, before these fixes); a host without a stack loaded only its mod. Missing-mod, version-mismatch and build-mismatch hosts produced the expected messages and a single load. Removing the override recovered.
- 21201493, T2 (Nacht / Ultimis / TF / BO1): offline Nacht round 1, fired 2 → 1, End Game, lobby return.
- 21201493 + T7Patch 3.04 (started before BO3): COMPAT reused 1,365 sites; the co-op XUID matched and the profile was published; T2 offline Nacht round 1, fired 5 → 4, End Game, lobby return.
- 21201493: full AAE alone loaded its frontend.
- 21201493 + T7Patch 3.07 (fresh helper started before BO3): B2 Six offline Nacht round 1, fired 15 → 12, End Game, lobby return; the profile was published (9/9) and the XUID matched. `T7 COMPAT unknown DLL layout; left untouched` is the expected note for 3.07.
- 24784313, no T7: Stack READY (applied 1,365 sites). B2 Six offline Nacht round 1, fired 30 → 25, pause, End Game, lobby return; profile 9/9.
- 24784313 + T7Patch 3.07 (fresh helper started before BO3): T5 Nine offline Nacht round 1, fired 8 → 5, End Game, lobby return; profile 9/9, XUID matched.
- 24784313 + CleanOps 2.5.3 (`auto_open` false; `d3d11.dll` `417ee566…`): COMPAT verified 1,365 sites (518 reused from CleanOps, 0 foreign). T2 offline Nacht round 1, fired MG-42 to 119, End Game, lobby return. A warm Apply to Coop Two (BO1 + TF) in the same process followed, then an offline Nacht round 1, fired 8 → 5, End Game and lobby return; the profile was republished for the new stack. The CleanOps files were then moved out of the game folder.
- No T7Patch 3.06 copy is kept locally, so 3.06 was not rerun on this DLL.
- Afterward: BO3 quit normally; the 21201493 executable, presets and the three display keys were restored (config.ini is byte-identical to the pre-test backup); no helper or override file remains.

**Found, not caused by co-op: UEM Public 1.3.4 Build-001 (updated 2026-10-08) cannot load while Stack is active.**
- UEM alone and T4 (AAE + UEM) exit about 30 s after Apply, both with `e66a241f` and with the pre-co-op `312390aa`.
- A minidump (stacks plus indirectly referenced memory) shows the cause. UEM's new `T7Overcharged.ff` (`a2a8d492…`) throws `arxan checksum patch found no sites (0/0/0), unsupported build` while it loads. Its handler then waits and calls `NtTerminateProcess(1)`.
- The cause: Stack's compat transaction has already rewritten all 1,365 Arxan checksum-compare sites with the same bytes UEM writes. UEM scans only for the original instructions.
- Stock UEM 1.3.4 works, as does UEM 1.3.4 with T7Patch 3.04 and no Stack, even though T7Patch writes identical bytes. So UEM recognizes T7Patch by something other than the site bytes.
- Not fixed. Every fix changes how Stack handles BO3's anti-tamper sites, so it is left for the user to decide.

**Offline checks.** Warning-free Release; 55/55 native tests; Lua 5.1 suites `test-selection-ui.py` (watcher, toast headline and viewer explanation), `test-menu-composition.py` and `test-provider-scope.py`.

**Still unverified.** A real two-player join (Steam rich presence delivery to a friend, the lobby VM path on a joining client), T7Patch 3.06, and AAE + UEM (blocked by UEM 1.3.4 above).

### Follow-up: bounded log (installed `baad667b…`, 2026-10-09)

Installed DLL SHA-256 `baad667bb59b593e6f50bebc8ea576ca8c143d4fb29d919548096de72ece9af6` in both payloads. At the user's request the 76.5 GB `bo3_stack.log` in the Workshop folder was deleted.

**Cause.** The log was opened in append mode for every session and never trimmed, and the script-error hook wrote every error plus all of its frame lines with no limit. AAE's bank check (above) and T6MOD's rangefinder each repeat one error 20 times a second for the whole match.

**Fix (`log_limits.hpp`).**
- **Repeats:** one script error at one script position (VM, message, raw position) is logged in full, with frames, 10 times. After that it is counted, with one `SCRIPT ERROR repeated N times` line at 100, 1,000, 10,000 and so on. Up to 4,096 distinct errors are tracked; further new positions share one counter with the same summaries. Terminal errors are always logged. BO3's own error handling is unchanged.
- **Session cap:** each process writes at most 64 MiB, then one `LOG LIMIT` line. `PROCESS EXIT`, `FAULT`, `REFUSED` and `ERROR` lines keep a 1 MiB reserve past the cap.
- **Rotation:** at startup, a log over 16 MiB is renamed to `bo3_stack.previous.log` (replacing the older one), and the session's log notes it.
- The existing per-process budgets for console, game, Lua and fault diagnostics are unchanged.

**Checks.** Warning-free Release; 56/56 native tests, including the new `bounded_log_output`. Lua suites `test-selection-ui.py`, `test-menu-composition.py`, `test-bootstrap.py` and `test-provider-scope.py` pass. Live on 21201493 without T7:
- A 17 MiB stand-in log was moved to `bo3_stack.previous.log` at activation, and the new log began with the `LOG previous sessions (17 MiB) moved` note.
- In an M9 (AAE / TF / Nacht) match, the AAE error at `zmsavedata.gsc` +0xfba produced 10 full entries and a `repeated 100 times` line, instead of about 1,000 per minute. AAE's health-bar error reached its `repeated 1000 times` line. The whole session logged 395 script errors in an 860 KB file.
- BO3 then quit with exit code 0.
- The stand-in file was removed afterwards. The display keys and presets were restored (config.ini is byte-identical to the backup).

### Follow-up: test matrix, weapon retry and lobby re-fit (installed `4b1673c8…`, 2026-10-09)

Installed DLL SHA-256 `4b1673c8adf653ee0078ffcd8cbf90fe05efe56d83e375dfbd294b7b57b6e746` in both payloads. Presets used (all private/offline, no lobby joined): M1 Nacht / Ultimis / TF / BO1; M2 B2 Six; M3 T5 Nine; M4 T5 Nine reversed; M5 T6MOD / Sphynx / BO2 / Ultimis / Apparition; M6 AAE Lite / BO1 / Ultimis / TF; M7 WaW / BO1 / BO2 weapon packs; M8 AAE alone; M9 AAE / TF / Nacht; M10 AAE Lite alone.

**Defects found and fixed.**
- **Weapon expansion sometimes stayed off for the whole session.** Startup logged `WEAPON EXPANSION unavailable (quiescence)` on some launches. The main thread is parked in `BO3Stack_Initialize` while the expansion runs, and stale stack words in it kept the full-stack scan refusing for all 5 s. Now one paused attempt is retried on idle frontend frames (every 250 ms, at most 120 tries) after a refusal that is not a layout or patch failure. The log gives the refusing thread, source and address. A test build that forced the deferral (`cc8f430c…`) logged `ready after 1 frontend retries` and registered 738 weapons in an M3 game.
- **Lobby rows overflowed after a match.** Back in the AAE lobby after an M9 game, all ten rows (TF Zombie Options merged) drew down over the map preview. The lobby is rebuilt before its container has a height, so the row-list fit measured nothing and the grid never laid out again. `S.boundMenuList` now also re-fits from a 500 ms timer on the owning menu; a list that already fits is unchanged. `test-selection-ui.py` covers both an unmeasured and a measured container.

**Live results.**
- `e66a241f`, 21201493, no T7: M1 round 1, SVT-40 fired 10 → 9, pause, End Game, lobby with the TF row merged. No game or Lua errors; 35 script errors. Quit with exit code 0.
- `cc8f430c` (forced deferral), 21201493, no T7: M3 round 1, M1911 fired 8 → 7, death, then lobby. 5,767 script errors, mostly from T6MOD's own `_wpn_optic_rangefinder.csc`. Warm M5 on the custom map Der Riese (T6MOD Change Map): lit, fired 8 → 7, Sphynx [DEV] tabs merged into the pause menu, End Game, lobby. Exit code 0.
- `9a660385…`, 21201493 + T7Patch 3.04: COMPAT reused 1,365 sites; the Scroptss 3.04 repair applied. M2 round 1, M1 Carbine fired 15 → 13, End Game, lobby with the TF row; 156 script errors. Warm M6: fired 8 → 7, death, AAR; the TF row was merged at the bottom of the scrolling list. Warm M10 showed the same AAE health-bar errors (about 3,500) and AAE's console-command banner as AAE Lite alone.
- `9a660385…`, 21201493 + T7Patch 3.07: M8 fired, End Game, AAR. Warm M9: mixed HUD, S&W fired 6 → 5, End Game, AAR.
- `4b1673c8`, 21201493, no T7: weapon expansion ready on the first pass. M9 round 1, Browning M1919 fired, AAE pause End Game. Lobby: six rows visible above the map preview, scrolling down reaches Aether Story, Download From Clipboard and TF's Zombie Options; nothing overlaps. Exit code 0.
- `4b1673c8`, 24784313, no T7: M4 round 1, fired 26 → 24, Sphynx [DEV] tabs, End Game, lobby. 9,127 script errors, 8,244 of them T6MOD's rangefinder. Warm M7: Nacht round 1, M1911 fired 8 → 7, 7 script errors, End Game, lobby. Exit code 0.
- `4b1673c8`, 24784313 + T7Patch 3.07 (fresh helper): COMPAT reused 1,365 sites, `T7 COMPAT unknown DLL layout` as expected. M2 round 1, M1911 fired 8 → 7, 18 script errors, End Game, lobby. A warm Apply to M6 ended the process (see AAE below).
- `4b1673c8`, 24784313 + CleanOps 2.5.3 (`auto_open` false): COMPAT verified 1,365 sites (847 applied, 518 reused from CleanOps). M5 in the T6MOD lobby: round 1, fired 8 → 7, 2,630 script errors (mostly the rangefinder), End Game, lobby. Clear All (press twice to confirm) then Apply returned to the stock frontend with zero loaded mods. Exit code 0. The CleanOps files were moved out afterwards.

**Not Stack defects (controls run without Stack).**
- **AAE's runtime on 24784313 + T7Patch 3.07.** After the warm M6 Apply, BO3 ran a `quit` from script, then AAE's `T7Overcharged.ff` faulted at +1cdce3 during exit. BO3's "Client ERROR" dialog reported `Fatal error (0xC0000005) at 0x00000001801CDCE3`. Loading AAE Lite alone through stock MODS, with no Stack, gave the same fault and dialog. This matches the earlier note that AAE's T7-787 runtime does not support 24784313.
- **AAE's runtime on shutdown, 21201493 + T7Patch 3.04.** One Quit after M10 crashed with 0xc0000409 at `T7Overcharged.ff+1a1497`. Stock MODS AAE Lite + T7Patch 3.04 without Stack crashed the same way. It is intermittent: a later Quit exited normally.
- **AAE + TF `zmsavedata.gsc` errors: an AAE script defect that TF triggers early.** M9 logs about 1,000 errors per minute at `zmsavedata.gsc` +0xfba ('undefined' compared with 120000); AAE + TF alone (M11) gives the same. Disassembly of AAE's `zmsavedata.gsc` (live dump, 2026-10-09):
  - Export `0x84aa3282` at 0xd38 is AAE's bank anti-cheat thread. If AAE's own TF-option dvars are active (`tfoption_*`), it calls a `banks` penalty function and returns. Otherwise a helper waits for the level notify `earned_points` and sets a level flag. From then on the thread polls every 0.05 s whether each player's field `0xe40938e9` is at least 120,000 (below round 7) or 1,000,000.
  - No loaded script, in either VM, ever writes field `0xe40938e9`: AAE alone, M9 and M11 were each scanned. It is not a native field either: the `score` hash appears six times in the engine image, this one nowhere, and nowhere in AAE's `T7Overcharged.ff`. The comparison therefore fails on every poll once the thread starts. The condition is false, so the penalty never fires.
  - TF loads its saved options through its own `zmSaveData` copy (Stack's provider copies) and then calls `zm_score::add_to_player_score(starting_points - 500)` for every player. Even 0 points fires `earned_points` at game start. Without TF, the loop should start on the first points a player earns. The automated AAE-only runs never earned points (0 kills), so that path is unverified live. Every earlier log cluster with this error (76 GB log searched) included TF.
  - The single `tfoption_start_points` error comes from the same function: AAE's bytecode compares the dvar name string with 500 before calling `getdvarint` (an AAE source typo). It runs only when AAE's TF-option dvars are set.
  - Not fixed in Stack: making the error stop means changing AAE's script logic (choosing a field AAE meant to read) or suppressing engine script errors, and repo policy rules out both. With provider copies disabled (test build `f7d3376b…`) TF instead called AAE's stubbed `getSaveData`, its option loading failed with `_zm_counter.gsc`/`_zm.gsc` errors, and `earned_points` never fired. So the provider copies are correct.
- **Open, cause unknown:** one AAE-only (M8) game on 21201493 without T7 crashed at game end after the player died. As zones unloaded, the server thread hit a write fault at `blackops3.exe+1d2a515` (script VM, target `1befe91fbb8`) 18 times in nested handlers. The process then died in `TextShaping.dll` while drawing the error dialog (dump `BlackOps3.exe.60084.dmp`, which has no code pages). Two other AAE-only games that session ended normally. Not reproduced, so it is not attributed to Stack or AAE.
- T6MOD's `_wpn_optic_rangefinder.csc` floods client script errors in every stack that includes T6MOD, as documented on September 26.
- Frontend `Could not find weapon/material/fx` console warnings after M4, M2 and M5 Applies also appeared in the same presets' earlier runs.

**Offline checks on `4b1673c8`.** Warning-free Release; 55/55 native tests; Lua 5.1 suites `test-selection-ui.py`, `test-menu-composition.py`, `test-bootstrap.py` and `test-provider-scope.py`. Earlier on `e66a241f`: `verify-far-access.py` (848 runs), `verify-menu-capacity.py` (112 cases) and 18 launcher tests.

**Cleanup.** BO3 closed; the 21201493 executable, presets and the three display keys were restored (config.ini is byte-identical to the pre-test backup); no T7Patch helper or CleanOps file remains.

## Zombies-button freeze: image pool exhaustion — 2026-10-09

**Report.** The user's eight-mod stack (UEM 1.3.4 included, Nacht Revamped as settings mod) froze with no dialog when they clicked **Zombies**.

**Cause.** Loading the Zombies frontend for that stack needs more than BO3's 49,152 image headers. The engine raised the pool-exhausted `Com_Error` on the database thread while UEM's T7Overcharged runtime held locks, so the error dialog never appeared and the process deadlocked (hang dump stacks in the private scratch capture).

**Fix.** The coordinated mesh (type 5, 35,840 → up to 65,535) and image (type 9, 49,152 → up to 65,280; mips up to 261,120) header expansions from the 1.1.2+ line are ported into this line (`model_mesh_mesh_expansion.hpp`, `image_capacity_expansion.hpp` and their storage, profile and bridge headers). They share the native streaming frame, are applied together in one paused, quiescence-checked pass, are disjoint from all eleven other owned manifests, and roll back the mesh edits if the image edits fail. The empty-image request/demand sites stay owned by `empty_image_requests.hpp`. Pools grow at the moment of exhaustion (`MEMORY pool=9 grew=…`). If BO3's threads are not quiet at startup, activation is retried on idle frontend frames, up to 240 times (one try every 250 ms). The clientfield-mismatch registry dump now runs on both Steam builds, because the routine and data are identical.

**Offline.** Warning-free Release; 59/59 native tests, including the new `coordinated_mesh_header_capacity` and `coordinated_image_capacity`, passed on intermediate `0d6e2310`. Final DLL `0c5c51445263b2c89dc4cc616364b63fc44e57f2280e2786746505bac39b122e` only adds the idle retry and the both-build diagnostic. It was built warning-free; the full suite was not re-run on it. It is installed in the Workshop item folder and the Mod Tools zone; both hashes match.

**Live, private/offline only.**
- 21201493, no T7, the user's exact eight-mod stack: MESH/IMAGE ready, and clicking Zombies loads the Zombies lobby. The image pool grew 49,152 → 65,280. The freeze is gone.
- Same stack, Start Game: **"Server Disconnected – Clientfield Mismatch"; not fixed.** The bank-7 dump shows the server registering 24 fields the client lacks (`PlayerList.client0-3.score_cf_{damage,death_head,death_melee,death_neck,death_normal,death_torso}`). Other bank-7/12 differences are bit shifts. UEM wins `_zm_score.gsc`, and T6MOD's 418-byte stub wins `_zm_score.csc`. No stock client script registers those names. The only client hit among installed mods is WaW's `_zm_t4_hud.csc`. The seven-mod stack without UEM has no mismatch.
- Seven mods without UEM, 21201493, no T7: Nacht round 1, fired 8 → 7, End Game, lobby.
- Same seven mods, 24784313 (temporary executable swap), no T7: MESH/IMAGE ready, Nacht round 1, fired 8 → 7, End Game, return to the Zombies offline lobby. No `GAME ERROR` in the bounded log.
- Not run on this DLL: T7Patch, CleanOps or AAE + UEM orders.

**Cleanup.** BO3 quit normally. The 21201493 executable (`9ba98dba…`), the three display keys and the original presets file (test presets removed) were restored.

## Eight-mod Clientfield Mismatch — 2026-10-09

**Causes.** Two separate defects produced the checksum difference at Start Game with the user's eight mods (UEM 1.3.4 included):
1. *Missing client UI-model fields.* UEM's `_zm_score.gsc` registers 24 bank-7 (`clientuimodel`) fields, `PlayerList.client0-3.score_cf_*`. On the client, stock `ui/uieditor/clientfieldmodels.lua` declares them, but T6MOD's replacement of that module omits them, so the client registry lacked them.
2. *Mismatched client half.* `_zm_magicbox.gsc` came from a mod that ships no `.csc`, while Nacht Revamped's `_zm_magicbox.csc` won the client half. Nacht's client half registers a field with 1 bit where the active server half uses 4.

**Fixes.**
- `clientfield_ui_models.hpp` adds a hook on client clientfield finalize (`0x133a30`, same RVA on both Steam builds). The hook acts only when all of these hold:
  - it is the client context;
  - the client registry is not yet finalized;
  - the server registry is finalized;
  - the server checksum equals the checksum the client received.

  It then declares, in server order, each bank-7 server field the client lacks: name interned through the engine string routine, same version/bits/type, no callback. It never adds fields on other banks, and it reports client-only fields without removing them. Five native ranges (finalize, checksum, string conversion, string interning, registration) are hash-guarded per build; if any differs, the sync is disabled and a log line says so.
- `script_protocol_pairs::client_provider`: when the selected mod that owns the active server half ships no client half and exactly one stock client half exists, the client half follows stock. The stock buffer is published like other composition outputs and tracked so later recomposition keeps it.
- `paused_threads.hpp`: a stack value equal to a primary `.pdata` function entry inside an owned *code* range no longer blocks quiescence (interior addresses and data ranges still do). Before this, a stale entry pointer made the mesh/image expansion use up all 240 retries.

**Offline.** Warning-free Release; 61/61 native tests passed. New tests: `client_ui_model_fields_follow_server`, `paused_thread_stack_entries`, and seven stock-follow cases. DLL `b084c0a5574d3fb4f24ddf4d2963f4ca9164cc7e0315a9a4f99fbfc610e373e6` is installed in the Workshop item folder and the Mod Tools zone.

**Live, private/offline only, no T7.**
- 21201493, the user's eight mods, both in their original order and with UEM above WaW:
  - No Clientfield Mismatch. 24 UI-model fields declared and the magic box client half follows stock.
  - The match loads, the world renders and the M1911 fires.
  - **UI Error 20775** at HUD creation (`3778239045:278: attempt to index a nil value`, from the stock `HUD_FirstSnapshot_Zombie` path). The HUD is missing; dismissing the dialog continues the game. It happens in both orders. Likely cause: a UEM/T6MOD HUD Lua conflict (UEM's `t7hud_zm` wins over T6MOD's). Not investigated; not fixed.
- 21201493, seven mods without UEM: stock-follow applied to `_zm_magicbox.csc`. HUD, round 1, fired 8 → 7, End Game, return toward the lobby; no errors.
- 24784313 (temporary executable swap):
  - UI-model sync and MESH/IMAGE expansion ready at startup.
  - The eight-mod stack cannot be tested there. UEM 1.3.4's T7Overcharged runtime exits with code 1 while loading, because the Arxan-site handoff (`native_compat_handoff.hpp`) only lists 21201493.
  - Seven mods without UEM: stock-follow applied, no mismatch, Nacht round 1, fired 8 → 7.
- Not run on this DLL: T7Patch, CleanOps or AAE + UEM orders.

**Cleanup.** BO3 closed normally. The 21201493 executable (`9ba98dba…`), the three display keys and the original presets file were restored.

## Many-mod combinations and warm reloads — 2026-10-10/11

**Goal.** Run many mod and component-ranking combinations and fix the defects that come from the combination itself (not single-mod bugs), with capacities that grow instead of hitting fixed limits.

**Fixes (general; no mod IDs select them).**
- *Client systems* (`client_systems.hpp`, `client_system_expansion.hpp`): BO3 registers at most eight client systems and returns -1 after that, which aborted a mod's script before cleanup. Up to 32 logical IDs now share the original eight configstring info dictionaries. Native indexes, replication, late join and map teardown are unchanged. Live on the twelve-mod G4 stack: IDs 8–14 registered, with no `ClientSysSetState(-1)` errors.
- *HUD widget bindings* (`hud_widget_bindings.hpp`, `dev/test-hud-bindings.py`): while a selected provider's HUD menu is built, each stock-named widget it requires that another provider replaced resolves to the HUD provider's own copy, else stock.
- *Empty-image requests* now cover all eight native request/demand sites with full-function guards on both builds (2,796 guard mutations, 512 executed decisions).
- *XPAK candidate list* (`xpak_candidates.hpp`): the stream reindex appends one candidate per streamed image part and mesh to a fixed 232,449-row list with no bound check. With expanded pools the overflow lands on the reindex's own file controls. Only the temporary list moves, to 343,039 owned rows; the full reindex routine is guarded and activation requires it idle.
- *Stream reindex after promotion* (`stream_reindex.hpp`): the cause of the warm second-game load that sat at the loading screen for 300 s or more. After the lobby zone batch, DB's promotion pass (0x1423dc0) swaps a later revision (Nacht's `zm_mod` copies of images also in its `core_mod`) into active headers *after* the batch's last reindex. Their parts have no XPAK location, the missing-data path empties them, and a later map's load progress never reaches 1.0. Nacht alone resolves; it only happens in combination. A promotion now marks a reindex pending, and the next settled frontend frame calls the engine's own reindex helper (0x14245f0, which the engine already calls after promotions outside loads; complete 82 bytes verified per build). Live: image `i_c_zom_dlchd_pro_zom_head_1_n` keeps four resolved parts across lobby and game returns.

**Offline.** Warning-free Release, 66/66 native tests. The matrix ran on DLL `fceebaa46212ab63a28768c4b9e21ce79b75ee8ae32b55dbb588769e81bca285`. After the temporary diagnostic was removed, the same source was rebuilt as `b47c700afff5d096609523326d12bb0b756d4fc196e3cda176d44300b766bef7`: 66/66 tests, READY on 21201493 with EMPTY IMAGES, XPAK CANDIDATES and STREAM REINDEX active. That rebuild was installed in the Workshop item folder and the Mod Tools zone. It has the reindex race described under "Custom-map follow-up" and is superseded by `3c6e58a1…`.

**Live, private/offline solo only.** Cold game = first game after Apply; warm = second game in the same process. Most runs used the reindex-fix DLLs `75654d29…`, `78e52a68…`/`4e4cf57e…` (temporary diagnostics only) and final `fceebaa4…`.
- 21201493, no T7:
  - G4, all twelve mods: frontend, cold Nacht round 1 with HUD, fired 8 → 7, AAR. **Warm game now loads (26–31 s; previously stalled).** In the warm game the HUD is missing and AAE's `ui_mp/t6/hud.lua` raises `3778239045:54: attempt to index a nil value` (see Limits).
  - AAE alone, AAE + Nacht, AAE + T6MOD: cold and warm games clean (HUD, no Lua errors). UEM + AAE (either order): cold game clean; warm game has the AAE-on-UEM HUD error below.
  - K5, BO2/WaW/BO1 packs + UEM with weapon and audio rankings: cold round 1, fired 8 → 7, End Game, lobby; warm loads in 47 s and fires 8 → 7. Only UEM's own HUD and leveling script errors.
  - K6, Nacht/T6MOD/Cold War HB with a data ranking: cold game fires 8 → 7 with no Lua errors, then Cold War HB's own element-pool fatal after Game Over (reproduced without Stack on 2026-09-26).
  - K7, all twelve with reversed script/rawfile rankings: Shadows of Evil round 1, fired 8 → 7, End Game, AAR. Warm Shadows loads and plays; same AAE HUD error as G4.
- 24784313 (temporary executable swap), no T7: nine mods without UEM, AAE or Cold War HB. EMPTY IMAGES/XPAK CANDIDATES/STREAM REINDEX ready. Cold Shadows fired 8 → 7, End Game, lobby; warm loads in 55 s and fires 8 → 7. No Lua errors.
- 21201493 + T7Patch 3.04 (fresh helper before BO3): Scroptss repair applied, UEM + AAE solo Nacht round 1 with HUD, fired.
- CleanOps 2.5.3 on 24784313: **not run.** Its `d3d11.dll` stopped BO3 at startup with "No valid DX11 video card found" before Stack or any mod loaded; it was removed again.

**Limits.**
- Warm-game HUD with AAE **and UEM** (an AAE-on-UEM limit, not a large-stack one):
  - AAE's `ui_mp/t6/hud.lua` subscribes to `hudItems.elmgplayerO2` (instruction 2532 of its HUD builder) *before* it creates `O2Text` (2533).
  - A subscription fires at once when the model already has a value. The callback's value-2 branch then indexes `self.O2Text` (pc 54, the logged `3778239045:54`), so the warm HUD is missing.
  - AAE's server script sets the model to 2 a few seconds into a game; the model is a plain controller model, not a clientfield. A temporary diagnostic DLL (`fdd39412…`) showed the cold HUD sees nil and the value becomes 2 about 4 s later. The warm game starts with the stale 2, even though the UI Lua state is rebuilt.
  - When AAE runs without UEM, the game ends through AAE's own flow and the next HUD is clean: AAE alone, AAE + Nacht, AAE + T6MOD, cold and warm.
  - With UEM loaded, UEM's Game Over flow runs and the error reproduces with just two mods, in both orders: UEM + AAE and AAE + UEM, warm, 2026-10-11.
  - The ordering bug is AAE's own. Not fixed; Stack does not reset mod model values.
- Earlier wording that UEM + AAE was clean warm was wrong: only its cold game had been run.
- Cold War HB's element pool, UEM's own script errors and AAE-on-UEM builtins remain as documented above.

**Custom-map follow-up — 2026-10-11 (21201493, no T7).**
- *Reindex race (fixed).* On `b47c700a…`, nine mods (C1: BO2/Sphynx/WaW/BO1 packs, T6MOD, Apparition, Nacht, Ultimis, TF Options), Play Offline → Zombies crashed: `FAULT access violation at blackops3.exe+25d5660`, called from the DB thread's zone-load reindex (return `0x13f0955`). Stack's idle-frame reindex (log `STREAM REINDEX ... run=4`) ran in the same millisecond as `PLAN requested=2`.
  - The DB zone loader (0x13ef6f0) holds the stream lock `[0x9391960]` while loading, but reindexes after releasing it. That reindex is still inside its stream section (0x1d03a10 … 0x1d039f0, count `[0x106980f4]`).
  - The engine never calls its locked helper during a zone load; Stack's frame could, because the level's zones are queued in the same frame the frontend settles.
  - `stream_reindex.hpp` now runs the helper's own sequence: enter the section, take the lock, and reindex only when no zone is queued (`[0x938d338]`, read by 0x13ef430) and no other thread is in a section. Otherwise the reindex stays pending for a later frame; a load that starts meanwhile blocks on the lock before it touches the index.
  - Call targets come from the verified 82 helper bytes. The section-end and zone-queue functions are byte-checked, with identical RVAs and structure on both builds.
- *DLL* `3c6e58a178624be127ed603be5372d76afd9a0b4cf0d04e412f99a680c97bf32` (race fix + the BG-cache diagnostic below): warning-free Release, 66/66 native tests, installed in both payloads.
  - Live: nine-mod C1 Play Offline → Zombies passed twice (it crashed before).
  - Warm reload regression: cold Nacht with HUD → End Game → AAR → lobby; the warm game loaded in 33 s with HUD and no errors. The reindex ran after each settled return.
- *fx limit (engine limit; diagnosed, not grown).* C1 on the custom map Town Reimagined (`zm_town`, 1624257987) stops at `BG_Cache_GetIndexInternal - Exceeded '256' items for type 'fx'`.
  - The new diagnostic logs the demand: 267 distinct fx. By list: core_patch 51, zm_levelcommon 52, zm_town 102, zm_patch 54, combined zm_mod 84, core_mod 9.
  - Of the zm_mod providers, T6MOD adds 38 fx no other mod has, BO1 Weapons 5 and Sphynx 4. Stock maps fit (frontend demand with all nine is 171).
  - 'fx' (type 0x18) is a 256-row table like client_fx, but its indexes are network values:
    - PlayFX's two producers store `index & 0xff` in the 57-bit eventParm.
    - Three producers (the 0x6b temp event and eTypes 8/9) store it in the one-byte `un1` entity field.
    - PlayFXOnTag sends it as three digits that the client limits to 256.
  - Widening would change the entity network format in several places, so it was not done. Remedy: drop a mod that adds many unique fx, or use a lighter map.
  - The log lines `BG CACHE LIMIT type=... lists:` and `... provider=... only_this_mod=...` appear on any BG-cache limit error.
- *Other custom maps with C1 on `3c6e58a1…`:*
  - FIVE: loaded and played, fired 8 → 7.
  - Mob of the Dead (`zm_prison`): cold and warm games loaded in 37–38 s and returned to the lobby. Standing idle in the afterlife intro ends the game with one down. T6MOD alone does the same, so this is the map's own behavior.
  - Stack-only script errors on MOTD are map-plus-one-mod interactions: Ultimis's `waw_characters.gsc`, and `_zm_afterlife.gsc` "SetCharacterBodyType invalid character body type index" (the afterlife body is missing with Ultimis' characters). Sphynx's name checker compares weapon names to weapon objects.
  - Nonterminal errors with C1, also on stock Nacht: `_zm_weapons.gsc` `pair '' and 'undefined'` and `Object must be an array` (10 each), called from T6MOD's wallbuy manager. Ranking T6MOD first for scripts (preset S9) makes T6MOD's own `_zm_weapons.gsc` active, and the same errors occur at the matching offset.
    - Cause (disassembled): `add_zombie_weapon` does `if ("" != force_attachments)` and then `strtok(force_attachments)`. T6MOD's wallbuy manager passes `force_attachments` undefined.
    - With T6MOD alone, the function returns earlier because the weapon is not in `level.zombie_include_weapons`. The weapon packs include it, which exposes T6MOD's own call. This is not a Stack priority defect.
    - S9 did remove most of T6MOD's wallbuy-manager errors (55 → 4) and the `zclassic.gsc` errors.
- *24784313 (temporary executable swap, restored afterwards)* on `3c6e58a1…`: READY, EMPTY IMAGES/XPAK CANDIDATES/STREAM REINDEX active. With C1: Play Offline → Zombies; cold Nacht fired 8 → 7, End Game, lobby; warm game loaded in 33 s and fired 8 → 7. No errors.
- *T6MOD alone on Town Reimagined*: Clientfield Mismatch. The server registers T6MOD's per-wallbuy field `t6_m14_(523.75, -1405.25, 191.75)`; the client does not. This is a single-mod + map defect, out of scope.
- *Lobby row hidden on first entry (fixed, `43a186be…`).* With nine mods, the first Zombies lobby after Apply could be measured while its container was still short. The list fitter then removed rows (TF'S ZOMBIE OPTIONS fell below the visible count), and it never gave them back. `S.boundMenuList` now also grows the list back, up to its native row count, once the rows fit. `dev/test-selection-ui.py` covers a short container (7 rows), then the 500 ms re-fit (8), then the full height (10). Live: the row was visible on first entry.
- *Displaced UI require lists (fixed).* With preset S9 (BO2 / Sphynx / WaW / BO1 / T6MOD / Apparition / Nacht / Ultimis / TF), every TF option page failed with `UI Error 34432`: `OpenPopup` read `menuName` from a nil popup.
  - WaW and BO1 ship identical `ui/uieditor/menus/core_frontend_patch_require.lua` lists (stock plus their own); TF's list adds its eight `ui.uieditor.menus.PC.TFOptions_*` pages. The earliest selected version wins, so TF's pages were never required.
  - The general prerequisite restore already handled this case for non-UI modules. For UI paths it accepted only declarative widgets, so require-list roots were skipped.
  - `lua_require_dependencies.hpp` now records whether a module is a pure require list: only literal `require` calls, then the final return. When every selected version (winner included) is one, the displaced imports load first through the ordinary loader, as if that version had won. Modules with any other body keep the declarative-widget rule.
  - Offline: `lua_require_dependencies_test` adds list detection and plan cases. On the three real files, the inventory plan restores exactly TF's eight pages.
  - DLL `5f4ddb0a5c4ef7bec9b70803c300a32e81f1245da3536f3eca7c500ffaed0642` (both fixes), installed in both payloads. Live S9: `LUA REQUIRES consumer=ui/uieditor/menus/core_frontend_patch_require restored=8 total=8`; Perk Options and Player Options opened. Solo Nacht loaded with HUD, fired 8 → 7 and returned through End Game to the lobby. After that warm return the restore ran again and Perk Options still opened. No Lua errors. The script warnings in that game are the mods' own, noted above; TF's hitmarker and knockback warnings also appeared on the previous DLL.
- *Gametype settings collide between mods (fixed).* Nine mods reversed (R9) and four weapon packs + T6MOD (P4) on Origins logged 12 `zm_tomb.gsc` errors (`level.machine_assets["specialty_additionalprimaryweapon"]` undefined) plus T6MOD perk and WaW ffotd errors.
  - Bisect: WaW alone, T6MOD alone and BO2 pack + T6MOD were clean. WaW (1) + T6MOD (2) alone reproduced all 12.
  - Cause: each mod ships `gamedata/gamesettings/zm/gamesettings_<gametype>.cfg` and reuses multiplayer settings as option storage. T6MOD reads `disableContracts`, `leaderBonus`, `hotpotato` and others as perk switches (`is_enabled = getgametypesetting(slot) == 1`; a disabled perk gets `system::ignore`, so its stock `__init__` never fills `machine_assets`), `destroyTime` as the perk limit and `scorelimit` as starting points. WaW's file sets the same slots to 0 for its mutators. BO3 executes only the winning file, so T6MOD saw WaW's zeroes. The values differ by mod, so no single file can be right.
  - Fix (`gametype_settings.hpp`): Stack records every provider's settings files and the base game's. `getgametypesetting` on both VMs is hooked: when the calling script belongs to a mod whose own files define the setting, that mod gets its own value (its gametype file, else the base game's gametype file; then its default file, else the base game's). Engine values stay when the setting was changed at runtime (live ≠ loaded), when the winning file does not explain the loaded value, for base-game scripts and for mods without settings files. The builtin records, their six helper natives and the `g_gametype` dvar are verified on both builds; anything unrecognized leaves the engine builtin alone. No mod IDs. Logged as `GAMETYPE SETTING provider=… name=… value=… engine=…` once per setting per stack.
  - 24784313: the builtin records (`0x32c7900`, `0x32634d0`) and the `g_gametype` pointer (`0x17960bd0`) keep their data RVAs; the helpers moved (`0x20e84c0`/`0x20e8680`/`0x20e8540`) and match the same patterns (measured live).
  - Offline: `provider_gametype_settings` covers parsing (CRLF, comments, `;`), per-mod lookups with base-game fallbacks, and the live builtin/helper bytes of both builds. 67/67 native tests.
  - Live 21201493, DLL `f97e5d4bcf43984effebdefe286b9127ea50d1a1b612c0c3fe3281b970ecf2da`, WaW + T6MOD on Origins: T6MOD got its 17 differing values (perk switches, box categories, `scorelimit` 0, `destroytime` 4). `zm_tomb` errors 12 → 0, T6MOD perk errors 9 → 3 (the same 3 as T6MOD alone), and the WaW ffotd error was gone. Round 1 HUD, fired 8 → 7, ordinary death, back to the offline lobby.
  - Live 24784313 (temporary executable swap), DLL `b64f04469d9c49d8f9af19598799a8a7c45bb2ebdc1d4a919f53292d6014daaf`: READY with `GAMETYPE SETTINGS per-mod values ready`; WaW + T6MOD on Origins got the same 17 values, round 1, fired 8 → 7, pause, End Game, Game Over, offline lobby; 0 `zm_tomb` errors. R9 on Origins: T6MOD got 2 values that differ from Nacht's winning file (`magic`, `loadoutkillstreaksenabled`); Nacht's options menu, round 1, then an idle death and Game Over.
  - Final DLL `451ce6e37f84f2fcbad631ad4df146d742bcd5c192c8e11965c7006a5dec5c7d` only adds clearing the once-per-setting log on a new stack (the R9 run above did not re-log values that WaW + T6MOD had already logged in the same session). 67/67. Live 21201493: UEM + AAE (UEM first), solo Nacht round 1, fired 8 → 7, AAE pause menu, End Game, UEM Game Over, AAR, lobby. Neither mod ships settings files, so no values changed; about 7,100 script errors, the same as earlier UEM + AAE runs (AAE's own errors under UEM's runtime). The reverse order was not rerun, because switching away from UEM closes BO3 (pre-existing, UEM's T7Overcharged).
  - Remaining, not Stack: with WaW + T6MOD, WaW wins `_zm_weapons.gsc` (both mods change it), and T6MOD's wallbuy manager and Origins code hit a few nonterminal errors in WaW's version. This is a same-file conflict that load order decides; rank T6MOD first for scripts to avoid it. With Nacht + T6MOD, T6MOD stores `destroyTime` (a float setting) in `level.perk_purchase_limit`, and Nacht's `_zm_s2_hud.gsc` passes it to an integer UI model: repeated nonterminal "type float is not an int, param 3". This appears in logs from before this fix as well.

**Cleanup.** The test BO3 processes were closed (force-closed after each run), the T7Patch helper stopped, CleanOps removed, the 21201493 executable (`9ba98dba…`) reinstalled, the three display keys restored (`config.ini` byte-identical to the backup) and the original presets file restored. After the gametype-settings runs, BO3 was quit normally, and the same restoration was repeated and hash-verified. Both payloads hold `451ce6e3…`.

# Current release: 1.1.1 — 2026-09-10

The user explicitly requested packaging and uploading the dual-build fix as 1.1.1. Earlier provisional evidence labeled 1.1.1 or 1.2.0 predates published 1.1.0; historical filenames and hashes continue to identify those earlier binaries.

## 1.1.1 release build and packaging

Release DLL SHA-256: `413ccc7f6439e657851537f0fedafcb9649a5806acb814227d241b9604a5d7c7`.
Optional helper SHA-256: `2fb940df5799ce4cc29d858b96ce1b04afef22fc81cad323b0e5ffe9de57fe0a`.

The only native source change from the live-tested compatibility candidate below is the version string, from 1.1.0 to 1.1.1. Both rebuilt binaries have byte-identical executable `.text` sections to that candidate. This comparison is recorded in `dev/release-version-validation-1.1.1.json`; it does not reattribute the earlier live sessions to a different binary hash.

All fourteen native tests passed again on the 1.1.1 Release build, including supported-build profiles, refusal, full-profile patch ownership/rollback, and both real-T7 DLL load orders. The existing CMake T7 configuration was preserved. Evidence: `dev/native-tests-release-1.1.1.log`.

Steam confirmed publication to existing Workshop item **3798094543** at **2026-09-10T17:54:32Z** with result 1, no API failure, and no legal-agreement requirement. The public description exactly matches the packaged metadata, and the browser renders the 1.1.1 change notes and both supported builds. The page shows 498.708 KB; public visibility, tags, title and preview are unchanged. Comments remain present and their settings were not modified. Evidence: `dev/community/steam-publication-1.1.1.json`. This verifies the submitted 18-file payload and public metadata, not an independent subscriber download or another gameplay run. The thirteen startup fastfiles are unchanged. `dev/package-verification-1.1.1.json` verifies both archive allowlists, all file hashes, generic archive aliases, installed Workshop equality, and exact equality to the published payload; the earlier provisional record was preserved as `dev/archived-candidates/package-verification-provisional-1.1.1.json`.

## September 10: dual Steam build gameplay validation before the version bump

The live-tested, unpublished candidate was labeled 1.1.0 and had DLL SHA-256
`0f96b0bb9bc9c211f3bea68b4a3c5a9ab725a4848918709201235742735811ee`.
Its optional helper is `3775116379ec8d6f89321ab62f9d9256326a461f7a31cd8c3c2adbc5fafe14e7`.
At the time of those tests, the public 1.1.0 payload was the D052 binary documented below.

Steam build 24784313 uses executable SHA-256
`51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323`.
Fourteen directly used engine/Lua functions moved; the other directly used
addresses remain unchanged. All 23 configured hook/call signatures and 1,365
native compatibility sites passed read-only verification in a fresh unhooked
process. The unchanged global addresses also have matching old/new native
references. Evidence: `dev/game-build-live-verification-24784313.json`,
`dev/game-build-verification-24784313.json`, and
`dev/game-build-global-references-24784313.json`.

The Release x64 build and all fourteen native tests passed, including both exact
game identities, wrong-profile refusal, full-profile original/T7/mixed patch
ownership and rollback, unknown-host diagnostics, production callbacks, and
both existing real-T7 load-order tests. Evidence:
`dev/native-tests-game-update-1.1.0.log`. The old executable profile and its
original patch table are retained; future updates must add supported builds
without dropping 21201493 for people downpatching for old T7. Unknown hashes
remain unsupported. This policy is also recorded in AGENTS.md and COMPATIBILITY.md.

On 24784313, a fresh windowed Steam session activated the candidate through
Workshop MODS, reached READY, applied Nacht Revamped (`3596966808`) followed by
Ultimis (`3543204459`), and entered a private one-player game on stock Nacht
(`zm_prototype`). Round 1 and Colt M1911 firing from 8 to 7 rounds were observed.
Normal End Game returned to the private lobby. The gameplay prompt was hidden;
the frontend showed both applied mods. Logs contain the 484-entry precache
union, including 35 weapon requests, and the fingerprinted startup adapter,
with no weapon-none errors. Some script-array warnings remain, as in prior
working controls. T7 was absent from this updated-build test.
Evidence: `dev/game-update-new-round1-1.1.0.json`, the matching screenshot/log,
`dev/game-update-new-exit-1.1.0.json`, and
`dev/game-update-new-gameplay-modules-1.1.0.json`. The manual helper also accepted
24784313 and detected this existing READY module; that check did not repeat
manual injection (`dev/game-update-new-bootstrap-1.1.0.log`).

The same candidate also reached READY on exact build 21201493 with the owned
Scroptss T7 v3.04 helper started first. It preserved all 1,365 preexisting native
patches (`applied=0 reused=1365`) and repaired the previously null continuation
pointer to the OS export. All 23 hook/call signatures had passed read-only
verification before Stack attached. The helper also recognized this existing
READY module. Evidence: `dev/game-build-live-verification-21201493-t7.json`,
`dev/game-update-old-t7-before-1.1.0.json`,
`dev/game-update-old-t7-ready-modules-1.1.0.json`, and
`dev/game-update-old-t7-ready-1.1.0.log`.

In that fresh 21201493/T7-first process, the reverse gameplay order (Ultimis,
then Nacht Revamped) reached round 1 on private stock Nacht and fired the
Colt M1911 from 8 to 7 rounds. Read-only gameplay snapshots confirmed 174
registered weapons, the 484-entry precache union with 35 weapon requests, and
the same candidate DLL plus repaired T7 pointer. Evidence:
`dev/game-update-old-round1-1.1.0.json`, the matching screenshot/log,
`dev/game-update-old-weapons-1.1.0.json`,
`dev/game-update-old-precaches-1.1.0.json`, and
`dev/game-update-old-gameplay-modules-1.1.0.json`.
The 174 registered weapon names/indices matched the prior Nacht control.
Normal End Game returned to the private lobby, captured in
`dev/game-update-old-exit-1.1.0.json` and its log.

These are brief solo/private checks: new build without T7 in forward order,
old build with T7 first in reverse order. They are not both-order gameplay
coverage on each build, a new late-T7 gameplay run, old T7 support on the new
executable, co-op coverage, full voice/character verification, or long-session
stability evidence. Existing diagnostic scripts retain their original hash
guards unless separately updated and verified; the older weapon/asset probes
were only used on 21201493.

Both test game processes were closed normally after returning to their lobbies.
The exact updated 24784313 executable was restored and its hash checked. Only
the three freshly saved display keys were restored (fullscreen 2, 1920x1080,
auto-restore 1); other current config text was preserved. The owned T7 helper
was stopped after checking its path and creation time. No test fixtures were
installed and no subscriptions were changed. Cleanup state is in
`dev/game-update-progress-1.1.0.json`.

Before the release version bump, that tested DLL and intended local Workshop metadata were installed in both the
actual Workshop item and Mod Tools candidate. All thirteen startup fastfiles
are unchanged. Manual and Workshop candidate archives plus generic aliases
pass exact allowlist/hash checks and installed Workshop equality in
`dev/package-verification-1.1.0.json`; `published` and
`matches_published_payload` are false. The earlier published archives were
preserved under ignored `dist/published-1.1.0`. Nothing was uploaded or posted during that earlier candidate step; the later 1.1.1 release is documented above.

## September 10: AAE / Apparition reproduction and Steam build change

The reported connection interruption was not reproduced on stock Nacht in a
private one-player match with Apparition, an owned round-completion fixture, and
AAE full v3.9.5. The fixture advanced the game through the normal death/round
logic to round 3; firing worked there. Reversing the two gameplay mods without
the fixture reached round 1. Both later runs used same-process reloads. Repeated
AAE health-bar script errors also appeared with Apparition removed. See
[AAE_APPARITION_REPORT.md](AAE_APPARITION_REPORT.md) for exact scope, hashes,
evidence, and unverified cases.

**Limitation at the time of this AAE test:** Steam installed build 24784313 during setup.
Published 1.1.0 refused its executable hash before applying patches. Gameplay
testing therefore used a temporary exact copy of supported build 21201493 from
Steam, with unchanged loader guards. The new executable and saved display keys
were restored afterward, and the owned test fixture was retired. The new Steam
build had not yet been validated or added to the supported builds. The later
dual-build candidate above adds that support without dropping 21201493.

## Historical 1.1.0 Workshop publication and community verification

Steam's Mod Tools SDK returned a successful `SubmitItemUpdateResult_t` (`EResult=1`, no API failure or legal-agreement requirement) at **2026-09-10 14:33:52 UTC** for the existing item **3798094543**, authenticated as its owner. The uploaded folder contained exactly the 18 allowlisted release files and DLL SHA-256 `d052b102e7c9779188aa977980a1eb9a11b4b56028a723882b0b06b90bcb6328`. No game/T7 binaries, downloaded mods, source, dumps, or research captures were included.

The public [Workshop description](https://steamcommunity.com/sharedfiles/filedetails/?id=3798094543) matched the then-current `workshop/description.txt` exactly through Steam's public metadata API at the 1.1.0 publication. The [change notes](https://steamcommunity.com/sharedfiles/filedetails/changelog/3798094543) render the full 1.0.0-to-1.1.0 update. The page shows its new update time and 483.489 KB size; its public visibility and tags are unchanged. Workshop comments remain present and enabled. Both GitHub and Patreon links resolve to the intended destinations. Evidence is in `dev/community/steam-publication-1.1.0.json`; this proves the submitted payload and public metadata, not a fresh subscriber download or another gameplay run.

[GitHub](https://github.com/BKPatt/BO3-Workshop-Stack-Issues) contains six documentation/issue-template files only, with bug, feature-request, and setup-support forms. No mod source code or binaries were uploaded. The [Patreon page](https://www.patreon.com/DejaBOOMcya) is published with $3/$8/$20 monthly tiers, a five-member focused-support cap, and a public welcome post. Support is best effort with no deadlines, monthly work quotas, or guaranteed fixes. Reports are directed to GitHub; Workshop comments stay open for discussion.

## Selection UI candidate: automated verification

DLL SHA-256 `d052b102e7c9779188aa977980a1eb9a11b4b56028a723882b0b06b90bcb6328` passed the Release x64 build and all thirteen enabled native tests. The selection test exercises the production deferred-reload callback: secondary clients, an unfinished mod transition and busy assets leave the request pending; an idle frontend consumes it exactly once and keeps the last provider as the settings context. It also covers atomic ordered replacement, removal, empty selection, invalid/duplicate IDs, 1,024 ordered fixture providers, Lua escaping, and HKS boolean union values with stale upper bytes.

`dev/test-selection-ui.py` passed against the production Lua with Lua 5.1. It checks batch toggles, bounded reordering, focus identity, matching child IDs for CoD.Menu navigation, pane switching, one-shot Apply, unchanged Apply, reset, staged Clear All, cancel, failed-Apply recovery, the read-only active viewer, and gameplay exclusion. It also checks that the generated C++ literals preserve the exact Lua source. These fixtures supplement live testing; they do not emulate the whole BO3 UI. Native evidence: `dev/native-tests-selection-ui-1.1.0.log`.

The UI is embedded in the DLL and installed only into the frontend VM after BO3 loads its menu definitions. Native requests independently check the frontend map. The stock last-mod draw is suppressed while the loader is active. Changed settings profiles use BO3's normal lobby LoadMod process; directly changing fs_game left lobby UGC state stale and restored the previous mod after clearing. Unchanged profiles use the guarded deferred reload. Reload detours and their native callees have verified signatures on the pinned Steam executable; hash checks and owned-patch rollback remain in place.

### Corrected selection UI: live menu verification and cleanup

The corrected DLL above loaded from the actual Workshop item and reached READY in a fresh windowed Steam session. A three-mod draft (Nacht Revamped, Ultimis, COLDWAR HEALTH BAR) stayed open through selection and applied as one batch. Reordering to Ultimis, Nacht, Health Bar with the same last provider completed exactly one deferred reload. Removing Health Bar then applied through the normal lobby transition. L opened the read-only viewer with Ultimis followed by Nacht, and L closed it. Left/Right pane focus preserved the selected mod. Finally, Clear All returned to the stock frontend and the viewer displayed zero gameplay mods; the old provider did not reappear.

The captured native log verifies the four applied orders, the single same-profile reload, an empty native stack after clearing, and no UI bridge/constructor/install errors. Evidence: `dev/selection-ui-ready-1.1.0.json`, `dev/selection-ui-1.1.0.log`, `dev/selection-ui-verification-1.1.0.json`, and the `selection-ui-editor`, `selection-ui-loaded`, and `selection-ui-cleared` screenshots in `dev/`. Native controller callbacks are exercised by the Lua fixture; a hardware controller was not tested. This corrected DLL's live checks cover the frontend; the preceding DLL's gameplay observations are identified below.

BO3 exited normally after desktop control reconnected. Only the three saved display keys were restored; all other current config bytes were preserved. No T7 helper was started and no game fixtures were installed for these UI checks. Evidence: `dev/selection-ui-cleanup-1.1.0.json`. The corrected DLL and updated usage metadata were installed in the local Workshop override and Mod Tools candidate. All thirteen startup fastfiles and the optional manual helper were unchanged. Local archive allowlists and installed equality are checked by `dev/verify-release-1.1.0.py`. Publication happened afterward, as recorded above.

### Earlier selection UI gameplay check (before lobby-state correction)

The preceding DLL `0d431596c9f1729c6999043233a103db73c1a1e7f53c9c6c3c7fbd85081321d9` passed live batch additions, mouse and keyboard reordering, same-profile reload, individual removal, Reset Changes and Cancel. Its main-menu and private-lobby viewer displayed Ultimis (`3543204459`) followed by Nacht Revamped (`3596966808`). A private match on stock Nacht reached round 1 with no top-right prompt or stock mod label; read-only snapshots confirmed 174 registered weapons and the 484-request union, including 35 weapon requests. The game returned to the private lobby.

The desktop-control tool reported `failed to activate captured window` during gameplay despite windowed mode. Firing, the in-game L key, and a deliberate End Game action were not verified for that run. T7 was absent. The ready snapshot's false continuation comparison reflects the absent T7 module, not a failed T7 repair. Evidence is in `dev/selection-ui-pre-lobby-fix-*`; these gameplay observations belong to the preceding DLL, not the corrected candidate above. Its Clear All check exposed the stale lobby-state defect and was not a pass.

## Prior priority candidate and automated verification (historical)

DLL SHA-256 `6d0092090aaa9aed2d96f625b3b39cd821fdeed7b370300fb7df621fc31d3a4d` passed the Release x64 build and all twelve native tests. The added production-comparator test covers first-selected priority, both comparison directions, cross-phase and localized names, clearing/reordering, native fallbacks, composed precaches/startup scripts, and sound ownership after native header swaps. Package-plan regression coverage includes an earlier Zombies provider followed by a core-only mod. Evidence: `dev/native-tests-priority-zone-fix-1.1.0.log`.

In a fresh Steam session with T7 v3.04 already running, normal Workshop activation reached READY, reused all 1,365 recognized native patch sites, and repaired the missing continuation pointer. Evidence: `dev/priority-zonefix-t7-ready-1.1.0.json`.

Two inert fixtures verified actual active raw-file definitions in both selected orders, through core loading and entry into Zombies. The first selected mod won both same-phase and cross-phase collisions. Clearing and rebuilding the stack reversed the winner. The B-first case also verified that an earlier Zombies package is restored when BO3 omits it because the last selected mod contains only a core package. All four live snapshots passed `dev/verify-priority-fixtures.py`; evidence is in `dev/priority-fixture-verification-1.1.0.json` and the `dev/priority-zonefix-*-passed-1.1.0.log` captures. All four snapshots use the current DLL.

Priority applies to duplicate definitions between selected gameplay mods, identified by ON number. Shared precache requests remain combined and deduplicated; supported composed initializers retain both routines. Native DB stashes, references, map/stock precedence and same-provider precedence remain intact. This is conflict selection, not physical removal of duplicate fastfile data or a guarantee that conflicting mod designs will work together.

## Prior priority candidate: real-mod gameplay and reload (historical)

The same current-DLL/T7 process passed private stock Nacht (`zm_prototype`) with Ultimis (`3543204459`) selected first and Nacht Revamped (`3596966808`) second. After U — Unload Mods, selecting Nacht first and Ultimis second also passed. Both reached round 1, fired the Colt M1911 from 8 to 7 rounds, and ended normally back to the private lobby.

Read-only snapshots in both matches confirmed the current DLL, the repaired T7 pointer, 28 loaded zones, and all 174 registered weapons matching the Nacht-only control by name and index. Both had 484 unique combined precache requests, including 35 weapon requests. Neither session contained the earlier weapon-none errors. Log captures confirm the guarded startup adapter and priority decisions for the first selected provider. Evidence: `dev/priority-t7-reverse-*`, `dev/priority-t7-forward-*`, and `dev/priority-gameplay-verification-1.1.0.json`; `dev/verify-priority-gameplay.py` checks the captured data and DLL identity.

These are brief solo/private startup, firing, exit and reload checks. Full character/voice behavior, co-op, long sessions and arbitrary character/weapon combinations remain unverified. The unnamed weapon mod cannot be reproduced exactly. Downpatched executables remain unsupported. The current priority binary's live tests used T7 already running; the earlier late-attachment/custom-map tests below identify their own binaries.

## Prior priority candidate installation and cleanup (historical)

The tested current DLL is installed in the local Workshop override and Mod Tools candidate. Version remains 1.1.0. The thirteen startup fastfiles and optional manual helper are unchanged. Release archives use explicit file allowlists and exclude test fixtures, third-party gameplay assets, research, dumps and logs. `dev/verify-release-1.1.0.py` verifies archived hashes, exact file lists, build identity, installed Workshop equality and the two generic archive aliases; its results are written to `dev/package-verification-1.1.0.json`.

BO3 exited normally after both matches. The owned T7 test helper was stopped, the three saved display settings were restored, and both inert priority fixtures were moved out of the game's MODS folder into `research/priority-fixtures-1.1.0-tested`. Other config text was preserved. Evidence: `dev/compatibility-cleanup-1.1.0.json` and `dev/priority-fixture-cleanup-1.1.0.json`. Nothing was published or posted to Steam; other subscribers still receive the published version.

## Pre-priority compatibility candidate (historical C6 binary)

The final Release x64 build and all eleven enabled CTest tests passed. The three added tests cover production streaming-resource callbacks, the guarded startup-script adapter, and the production mod-precache union. Existing capacity, patch ownership, unsupported-host refusal, continuation guards, and real-T7 DLL load-order checks also pass. Evidence: `dev/native-tests-final-1.1.0.log`. The startup adapter additionally passed structural checks against the two captured original scripts.

```text
db3ab9b55c9e0e009aee21c02c7d30c355c173aeaf9cb3b609d0dbe2b6ed2911  BO3Stack.exe
c6be1f09d7295477d5cd7437ff344111a4a1747e5801e955a69428467ac9e22f  bo3_stack.dll
```

### Historical C6 T7 gameplay and reload verification

A fresh Steam launch with Scroptss T7 v3.04 already running activated Workshop Stack through its normal MODS entry. It loaded the final DLL from Workshop folder `3798094543`, reached READY, preserved all 1,365 recognized patch sites (`applied=0 reused=1365`), and repaired the missing T7 continuation pointer. Read-only inspection confirmed the pointer equals the operating-system export.

Both selection orders passed a private match on stock Nacht (`zm_prototype`): Ultimis Character Pack with WaW Vox (`3543204459`) then Nacht der Untoten [REVAMPED] (`3596966808`), followed by U — Unload Mods and a rebuilt stack with Nacht first and Ultimis second in the same game process. Both reached round 1 and fired the Colt M1911, reducing ammunition from 8 to 7. This is the inspected preserved reupload of ImmaSqueeze's gameplay overhaul, not a separate custom-map package.

Both runs had the same 484-entry combined precache list, including all 35 weapon requests. All 174 registered weapons exactly matched the working Nacht-only control. The earlier eight server weapon-none errors disappeared. Both matches ended normally through End Game and returned to the private lobby. The loader retained both inspected startup routines and routed the secondary mod's XPAK and sound-bank files to their own provider. Zone count was 28 in both gameplay snapshots; asset-pool exhaustion did not cause the reported crash.

Evidence: `dev/final-t7-first-ready-1.1.0.json`, the `dev/final-t7-reverse-*` and `dev/final-t7-forward-*` logs and snapshots, and `dev/final-weapon-comparison-1.1.0.json`. STREAMING_FIX_REPORT.md explains the reproduced defects and their fixes.

### Historical C6 scope and local package

These are brief startup, firing and reload checks. Full voice/character behavior, co-op, long sessions, arbitrary character/weapon combinations, other native patch versions, non-English live launches and downpatched executables are not verified. Downpatched executables remain unsupported. The unnamed weapon-mod report cannot be reproduced exactly without its identity. Remaining game-script warnings also occur in the working control; the loader preserves native error handling.

The local Workshop override and Mod Tools candidate use the final DLL. The 13 startup fastfiles are unchanged from the preceding localized candidate. Release archives use explicit allowlists and exclude third-party gameplay assets, research files, dumps and logs; `dev/package-verification-1.1.0.json` records final archive and payload hash checks. Steam may replace the local override with the older published item. Other subscribers receive no changes until an update is published.

BO3 exited normally after the tests, the owned T7 helper was stopped, and only the three temporary display keys were restored to their saved values: fullscreen mode 2, 1920×1080, automatic fullscreen restoration enabled. Other configuration text was preserved. The game executable and T7 DLL on disk were not modified. Evidence: `dev/compatibility-cleanup-1.1.0.json`.

---

# Version 1.2.0 candidate verification — 2026-09-09

This historical candidate removed the four-mod policy cap and added dynamic package-preparation buffers plus demand-based raw-file and compiled-script header growth. At the time of these checks it was local only; the later 1.1.0 publication is recorded at the top of this file. See [CAPACITY_REPORT.md](CAPACITY_REPORT.md) for the implementation, remaining engine limits and inspection references.

## Automated checks — passed

The Release x64 build and all eight enabled CTest tests passed. Coverage includes 4,101 retained selections, package plans for 512 providers / 1,537 records, stable alias pointers, map isolation, pool exhaustion/reuse, low-memory and overflow guards, rollback, unsupported-host diagnostics and both real-T7 DLL load orders. The actual preparation/scheduling callbacks were exercised in an isolated executable with 34, 48 and 64 converted records; the original 32-record arrays remained untouched. The production allocation callback grew and reused both raw-file and script header pools without moving existing headers, and left unsupported pools unchanged. These fixture sizes are not supported in-game mod-count claims. Evidence: `dev/native-tests-1.2.0.log`.

## Live T7 and eight-mod raw-file pressure — passed

A fresh Steam session with Scroptss T7 v3.04 already running activated the normal Workshop item and loaded the 1.2.0 DLL from `steamapps/workshop/content/311210/3798094543`. It reached READY, reused all 1,365 recognized native patch sites and repaired T7's missing continuation pointer. The selected order was `stack_stress_1`, `stack_stress_2`, `stack_stress_4`, `stack_stress_3`, `stack_stress_5`, `stack_stress_6`, `stack_stress_10`, `stack_stress_11`. All eight stayed in the stack; selecting the fifth no longer replaced the fourth.

The six heavy fixtures supplied 6,000 unique raw files in total; the two light fixtures supplied one each. The raw-file pool grew from 5,000 to 7,500 and then 11,250 slots, with 8,657 allocated at the final snapshot. Its original base remained `0x7ff6363c4850`; extension headers came from separate retained allocations. The game remained responsive through repeated menu reloads. Final zone count was 36, and the largest conversion batch observed was 16 records. T7's existing crash log did not grow.

Evidence: `dev/capacity-1.2.0-t7-ready.json`, the first/five/eight-fixture capacity snapshots, `dev/capacity-1.2.0-eight-fixtures-game.log`, and `dev/capacity-1.2.0-crash-log-state.json`. The generated fixtures contain our own inert test data; they are not third-party gameplay compatibility tests and are excluded from release packages.

## Limits and cleanup

Desktop control repeatedly failed with `failed to activate captured window`, including after a fresh game launch. A generated 1,200-script fixture compiled successfully but was not loaded in game. Live script-pool growth, live preparation batches above 32 records, and fresh 1.2.0 custom-map gameplay remain unverified. Earlier version-specific gameplay results are retained below. Co-op, long sessions, non-English launches and arbitrary combinations also remain unverified.

The owned test game and T7 helper were stopped. All 19 generated fixture folders were removed from the game's MODS directory and preserved under `research/capacity-fixtures-1.2.0-tested`. Only the three temporary display settings were restored to their saved values. The local Workshop payload and Mod Tools candidate match by hash; all 13 fastfiles remain identical to 1.1.1. The game executable and T7 DLL on disk are unchanged. Prior local payloads are preserved, including `research/workshop-local-1.1.1-before-1.2.0`.

```text
9e9a940f16910e37ddfca245d461fc31e7bd4baa36e71d8303e151213fae34e7  BO3Stack.exe
407a60ced1b3b111201c5372e01367440a6ba9f6aa716bf71f6f6d04d787b9e0  bo3_stack.dll
```

The local Workshop override contains the tested DLL, but the published Steam item remains unchanged. Steam may replace the override when it refreshes the older published package.

---

# Previous version 1.1.1 candidate verification — 2026-09-09

This historical candidate fixed the late-T7 freeze from the preceding 1.1.0 test. At that test stage it was installed locally only and the public Workshop item was unchanged; the later 1.1.0 publication is recorded at the top of this file. The preceding local payload was preserved in `research/workshop-local-1.1.0-before-1.1.1`.

## Diagnosis and automated checks

The captured null call was through Scroptss T7 v3.04's uninitialized `Protection::ZwContinue` member. Version 1.1.1 identifies the tested handler and image layout, then atomically initializes only a null member to `ntdll!ZwContinue`. It handles both an already loaded T7 module and future loads synchronously. Unknown layouts and other non-null values are left untouched. See [T7_FIX_REPORT.md](T7_FIX_REPORT.md) for the source-backed diagnosis and implementation details.

The Release x64 build and all five enabled CTest tests passed: selection/routing, native patch coexistence/rollback, actual-DLL unsupported-host diagnostics, continuation guards, and real-T7 DLL load orders. The real-DLL fixture reproduces the original null member without invoking T7's game-patching exports, verifies an existing load plus three late loads, rejects an altered handler, and checks listener unregistration. Test evidence is in `dev/native-tests-1.1.1.log`.

## Workshop Stack first, then T7 — passed

A fresh Steam game process initially contained neither DLL. Activating the normal Workshop item loaded version 1.1.1 from `steamapps/workshop/content/311210/3798094543` and reached READY with `applied=1365 reused=0`. Starting the T7 helper afterward loaded the tested v3.04 DLL. The menu remained responsive, the log recorded the missing-pointer repair, and read-only inspection confirmed that the member matched the OS export.

COLDWAR HEALTH BAR was selected first, followed by TF's Zombie Options (No Weapons), then One Window Challenge through Zombies → Private Game. Round 1 began with 750 points, a randomized Argus (10/60), TF's options message, and `6 Zombies Left`. Firing reduced the magazine to 9. The log recorded both packages, the map, execution of both HUD providers, and `HUD combined successfully`. End Game returned normally to the private lobby. The existing T7 crash log did not grow.

Evidence: `dev/late-t7-1.1.1-before.json`, `dev/late-t7-1.1.1-stack-ready.json`, `dev/late-t7-1.1.1-attached.json`, `dev/late-t7-1.1.1-gameplay.json`, `dev/late-t7-1.1.1-game.log`, and `dev/late-t7-1.1.1-crash-log-state.json`.

## T7 first, then Workshop Stack — passed

In another fresh Steam process, read-only inspection found T7 loaded with its continuation member still null and no Workshop Stack DLL. Activating the normal Workshop item loaded 1.1.1 and produced READY with responsive menus. The log recorded `applied=0 reused=1365` and the continuation repair; inspection confirmed that the member now matched the OS export. This 1.1.1 check covered startup and menus. Full gameplay with T7 first was tested on 1.1.0 below; full 1.1.1 gameplay used the late-attachment order above.

Evidence: `dev/t7-first-1.1.1-before.json`, `dev/t7-first-1.1.1-after.json`, and `dev/t7-first-1.1.1-game.log`.

## Scope and binaries

The supported BO3 executable remains unchanged. The 12 localized startup fastfiles and core fastfile are identical to the 1.1.0 files verified below; this update changes the native DLL and documentation. Only the tested Scroptss v3.04 handler/layout receives the continuation repair. No T7 binary is distributed or changed on disk.

```text
4f7d4488ba41c522f6934295767f21c62c43aee4296691fd3d5b806aa1840465  BO3Stack.exe
1b716c1490c84394d3a74076a63f32454ce9ebbc1451fbfff6e9fb8845a63007  bo3_stack.dll
bc4c9e4edb895f237477a9074552a8186e69b7d36db4886d983dc13c143645c6  tested T7 DLL (not distributed)
```

Late attachment was tested at the main menu after READY. Attachment during an active match, long-session behavior, co-op, non-English launches, and arbitrary mod combinations remain untested. The health-bar mod's individual enemy indicator remains visually unverified. Steam may replace the local override when it refreshes the older published package.

---

# Previous version 1.1.0 candidate verification — 2026-09-09

The following is historical evidence. Its late-T7 failure and unsupported status are superseded by the 1.1.1 fix and tests above.

This is a local, unpublished candidate. The public Workshop upload was left unchanged. After testing, the local downloaded copy was backed up and replaced with the candidate for a final activation check; this is a local override, not a Steam update. No comments were posted. Tests used newly launched game processes after confirming BO3 was closed.

## Automated checks

Release x64 compilation succeeded with MSVC 19.44. All three CTest tests passed:

- `stack_selection_and_routing`: additive selection, repeated polling, four-slot replacement, clearing, ID/path validation, map isolation, and core/Zombies/MP aliases for all 12 language prefixes.
- `native_patch_coexistence_and_rollback`: all 16 original/prepatched arrangements of a four-site fixture spanning all three instruction forms, failures before/after copying at each write, exact rollback ownership, and refusal of unknown/unreadable bytes before any writes.
- `unsupported_host_diagnostic`: loaded the actual release DLL into a separate non-BO3 executable. It rejected that executable before accessing game addresses, signaled failure without signaling ready, and delivered the specific reason plus observed/expected hashes through the shared diagnostic channel.

The last test exercises the real DLL's startup rejection; it does not certify every Windows error-dialog path or a particular downpatched BO3 executable.

## T7 first, then Workshop Stack

Tested [Scroptss T7 v3.04 Windows Only](https://github.com/Scroptss/T7Patch/releases/tag/v3.04), released July 30, 2026. The helper was downloaded into the research folder and started before the test game. BO3 displayed the T7 3.04 version and community-patch window title. Module inspection confirmed the actual `t7patch.dll` and the candidate `mods/bo3_workshop_stack/zone/bo3_stack.dll` loaded together.

Before Workshop Stack, read-only inspection found all 1,365 compatibility sites already contained the recognized T7 bytes. Activation through MODS succeeded without the manual helper. The candidate logged:

```text
VERSION 1.1.0
COMPAT verified 1365 sites; applied=0 reused=1365
HOOKS ready with native compatibility
```

The MODS list displayed READY and both numbered entries after selecting COLDWAR HEALTH BAR (`2242220555`) first, then TF's Zombie Options (No Weapons) (`2602139181`). One Window Challenge (`771838448`, `zm_owchallenge`) was selected through Zombies → Private Game → Change Map.

The game reached round 1 with 750 points, a randomized Weevil (50/350), and `6 Zombies Left`. Firing reduced ammunition to 49. The log recorded successful map/mod fastfile loads, execution of both HUD providers, and `HUD combined successfully`. Read-only inspection during gameplay still found all 1,365 sites in the recognized state. End Game returned normally to the private lobby, then BO3 was closed.

This verifies native coexistence, Workshop-style activation, two gameplay packages, a custom map, round initialization and firing. The health-bar mod's individual enemy indicator remains visually unverified. No long-session, co-op, public match, or four-real-mod compatibility claim is made.

## Stack first, then T7 — failed

A separate fresh Steam process had neither DLL loaded and all 1,365 original instruction sequences. Workshop activation of the same candidate reached READY with `applied=1365 reused=0`, verifying standalone startup. The manual helper then recognized the already loaded candidate and reported ready without reinjecting.

Starting Scroptss T7 v3.04 afterward made the game unresponsive. Both DLLs were present; all 112 observed game threads were suspended. T7 wrote `crashes.log` with an exception at RIP zero and a return address in its DLL. These observations do not establish the underlying cause. The failed test process was stopped after preserving the log. Late T7 attachment is unsupported; the documented workflow requires T7 before BO3 and before Workshop Stack.

Evidence: `dev/stack-first-before-1.1.0.json`, `dev/stack-first-t7-late-1.1.0.log`, `dev/t7-late-failure-1.1.0.json`, and `research/t7-late-1.1.0-crashes.log`.

## Installed Workshop-path check

The original downloaded item was backed up to `research/workshop-public-1.0-before-local-1.1.0`. All 18 candidate payload files were copied into the local Workshop item folder and checked against the built payload by SHA-256. The duplicate local test mod was moved out of BO3.

A fresh Steam launch with Scroptss T7 v3.04 already running loaded the candidate by selecting the normal Workshop item in MODS. Module inspection confirmed `steamapps/workshop/content/311210/3798094543/bo3_stack.dll`, the log recorded version 1.1.0 with `applied=0 reused=1365`, and the menu displayed READY. No helper EXE was used for this activation. This final path check used the same DLL/fastfiles as the round-1 gameplay test above.

Evidence: `dev/local-candidate-install-1.1.0.json`, `dev/workshop-candidate-t7-modules-1.1.0.json`, and `dev/workshop-candidate-t7-1.1.0.log`. The public Steam item remains unchanged; Steam may replace this local override if it refreshes the old published package.

## Localized package

The official Mod Tools linker built `core_mod.ff` and 12 localized startup fastfiles: `bp`, `ea`, `en`, `es`, `fr`, `ge`, `it`, `ja`, `po`, `ru`, `sc`, and `tc` followed by `_core_mod.ff`. Each localized output is 896 bytes; the core output is 2,304 bytes. English startup and gameplay used this exact multi-language package. The Portuguese file that was missing from the original upload is now present.

Only English game data is installed on this PC. Non-English game launches were not performed; compilation, file presence, and all 12 routing prefixes were verified. Packaging a localized loader does not translate the loader's English labels or another creator's mod.

## Candidate binaries

```text
6a9121e7b423cfaf647ea2797905fe6160739ea5ca71d1e3ba0b0dad0d43ac4d  BO3Stack.exe
933696929a7b5b8bfdf2ff456eeb41808c8eef7181eb8e6504d233b8fda84f7b  bo3_stack.dll
bc4c9e4edb895f237477a9074552a8186e69b7d36db4886d983dc13c143645c6  tested T7 t7patch.dll (not distributed)
```

Local evidence: `dev/t7-before-stack-1.1.0.json`, `dev/t7-after-stack-1.1.0.json`, `dev/t7-first-modules-1.1.0.json`, `dev/t7-first-stack-1.1.0.log`, `dev/workshop-build-1.1.0.log`, and `research/t7-3.04-stack-1.1.0-round1.jpg`. Research, logs, other creators' mods, and T7 binaries are excluded from release archives.

---

# Previous public release verification — 2026-09-08

These checks apply to the native Workshop Stack implementation. The old Python one-mod-plus-map launcher and its 18 tests are not the implementation under test.

## Environment

- Windows x64, Steam app 311210, installed Steam build 21201493.
- In-game versions 101.22.7.125.0 and 101.22.7.129.0, with the same supported executable hash.
- Game executable SHA-256 remained `9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5` after development and game tests.
- Compiled with Visual Studio 2022 Build Tools, MSVC 19.44, Windows SDK 10.0.26100, CMake, static C/C++ runtime, Release x64.

## Automated and startup checks

- Native build succeeded.
- CTest `stack_selection_and_routing` passed. It checks repeated engine selection polling, keeping two selected IDs, deterministic fourth-slot replacement, clearing, invalid IDs, localized aliases, underscore-containing IDs, unrelated map names, and path traversal rejection.
- Running the bootstrap with BO3 closed reported that BO3 must be started first.
- Running the final packaged bootstrap with BO3 open reported **BO3 Workshop Stack is ready** after native initialization.
- Running it again reported the already attached DLL path and its ready status without reinjecting.
- All 1,365 native compatibility signatures matched the supported build before application; native hook prologues matched as well.
- The game executable on disk retained its original SHA-256.

Previous public release native binary hashes (Workshop DLL also includes its own executable hash check and native Lua entry point):

```text
77a416a1a9934c905087efd677c8414d03d41709f61ba6a3d2200b051bc9c282  BO3Stack.exe
1666b376dc8978794ba37cc46ddc071604c020f29f91130dd150e263b951678b  bo3_stack.dll
```

## In-game menu checks

- Two separate Workshop gameplay mods appeared as **[ON 1] COLDWAR HEALTH BAR** and **[ON 2] TF's Zombie Options (No Weapons)**.
- Selecting an already enabled mod retained both publishers and completed the normal game transition.
- Selecting the health-bar mod last retained/reloaded TF's core fastfile, although health-bar has no core fastfile itself.
- **U — Unload Mods** cleared the stack, unloaded the native mod state, and returned to the main menu; the refreshed list showed no active prefixes.
- Four-slot replacement was covered by the native test; only two real Workshop mods were used in-game.

## Workshop startup conversion

The official BO3 linker, with L3akMod 1.0.4 Lua support, built `core_mod.ff` and `en_core_mod.ff`. The package contains its own native DLL and license notices; it does not contain the helper EXE or other creators' mods.

A fresh Steam launch had no `bo3_stack.dll` loaded. Selecting the local Workshop Stack item in MODS loaded the DLL through the game's native Lua module API. The log confirmed the executable and all 1,365 compatibility sites, then reported **HOOKS ready**. The MODS list changed the loader entry to **[READY]**. Selecting Health and then TF retained **[ON 1]** and **[ON 2]**, with the loader still ready. No helper EXE was run for this test.

The official Mod Tools publisher uploaded item `3798094543`. Steam subscription downloaded all seven package files, including the DLL with the exact hash above. The local test mod was moved out of BO3 before testing the subscribed copy.

The subscribed-copy test also passed in a fresh Steam process. Before activation there was no loaded DLL and no Workshop log. Activating the item loaded `steamapps/workshop/content/311210/3798094543/bo3_stack.dll`; its log reported **HOOKS ready**. After activating Health and then TF, the MODS list showed **[READY] BO3 Workshop Stack**, **[ON 1] COLDWAR HEALTH BAR**, and **[ON 2] TF's Zombie Options (No Weapons)**. The stock label showed TF, demonstrating that the native loader survives replacement of its normal active-mod label. All seven downloaded files matched the uploaded files by SHA-256.

The same subscribed copy then reached round 1 on **One Window Challenge**, with **750 points**, a randomized **PPSh-41 (71/426)**, and **6 Zombies Left**. The native log confirmed both Zombies mod packages, the map package, execution of both HUD providers, and **HUD combined successfully**. This verifies Workshop activation through entry into gameplay; the health-bar mod's individual enemy indicator remains unverified.

The item was set to **Public** after these checks. Steam's owner control showed Public selected, and a separate unauthenticated HTTP request returned the item title and subscription control successfully (HTTP 200).

## Two mods plus a Workshop map

Mods: [COLDWAR HEALTH BAR](https://steamcommunity.com/sharedfiles/filedetails/?id=2242220555), publisher `2242220555`; [TF's Zombie Options (No Weapons)](https://steamcommunity.com/sharedfiles/filedetails/?id=2602139181), publisher `2602139181`.

Map: [One Window Challenge](https://steamcommunity.com/sharedfiles/filedetails/?id=771838448), publisher `771838448`, internal name `zm_owchallenge`.

The log recorded successful loading of both Zombies mod fastfiles and the map fastfile, including each mod's script assets. This was two gameplay mods plus a map, not the earlier one-mod-plus-map test.

Initially, TF froze round initialization because the two mods both supplied `ui/hudinject/hudinject.lua`. TF's copy was 5,546 bytes; health-bar's was 11,102 bytes. The loader now retains both copies and executes them through the game's Lua runtime, composing the HUD callbacks.

After that fix the log reported both providers executed and **HUD combined successfully**. The map displayed **Options Loaded!**, 750 starting points, a randomized Man-O-War, a six-zombie counter, and round 1. Firing reduced ammunition from 30 to 29 and then 28. Zombies spawned, the player was downed during the input test, and the game returned normally to the private lobby. This confirms round initialization and controls, not a successful full-length game.

The health-bar module's loading and Lua execution were verified. A visible health bar above an enemy was not captured during this custom-map test, so its complete gameplay effect is not certified by that test alone.

## Final-build built-in-map check

The final packaged DLL loaded both mod fastfiles and Shadows of Evil (`zm_zod`), and logged successful execution of both HUD providers. The game reached first-person gameplay and returned normally after End Game.

Reselecting COLDWAR HEALTH BAR last switched the saved-settings context: TF read unconfigured values (including zero starting points), so this particular run is not evidence of normal configured gameplay. For the known working setup, select TF last so it reads its configured mod profile. This context dependence is documented in the run instructions.

After selecting TF last again, the same final packaged build reached round 1 on Shadows of Evil with **Options Loaded!**, 750 points, a random VMP (40/240 ammunition), and the six-zombie counter. The player was subsequently downed while stationary. A visible enemy health bar was not captured, so that individual visual effect remains unverified.

## Limits

No full session, co-op, synchronization/host migration, public match, campaign, multiplayer, demo, four-real-mod stack, game update, or combination with another native injector was tested. Compiled script conflicts and arbitrary Lua global conflicts are not automatically merged. The conventional HUDInject adapter is a limited compatibility mechanism, not universal composition of all Workshop mods.
