# Compatibility and reporting

Version 1.3.1, published January 1, 2027, supports Steam builds 24784313, 21201493, and pre-2023 10631950 on Windows and Linux (Steam Play / Proton & Wine). See VERIFICATION.md for exact binaries and checks.

## Game builds and downpatching

The loader selects separate native address and patch profiles by exact executable SHA-256:

| Steam build | Executable SHA-256 | Steam depot / notes |
| --- | --- | --- |
| 24784313 | `51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323` | Current unmodified Windows Steam release (no downpatch needed) |
| 21201493 | `9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5` | `download_depot 311210 311211 7651791086710252932` |
| 10631950 (pre-2023 executable for BOIII/Ezz setups; native table limits) | `66b95eb4667bd5b3b3d230e7bed1d29ccd261d48ca2699f01216c863be24ff44` | Pre-March-2023 executable (`10650222` / manifest `9084453472036406216` is **not** supported) |

Support for 21201493 is retained specifically for people downpatching for old T7. Future game updates must add profiles while preserving previously supported builds unless the user changes that policy. This is support for these exact executables; unknown hashes (such as the intermediate March 2023 build `10650222` used by older Linux downpatch guides) and alternative modified binaries remain unsupported. File identity, mapped-image headers, hook signatures and all native patch bytes are checked before initialization proceeds.

## Linux / Steam Deck (Proton) and macOS

- **Linux & Steam Deck (Steam Play / Proton):** Workshop Stack supports running the Windows Steam edition of BO3 under Proton (Proton 9+, Proton Experimental, or Proton-GE). Leave BO3 on the current unmodified Steam build (`24784313`) — do **not** apply older Linux guides that replace `BlackOps3.exe` with the unsupported March 2023 build (`10650222`, manifest `9084453472036406216`). If you explicitly want build `21201493`, use `download_depot 311210 311211 7651791086710252932`. Wine/Proton NT path resolution (`\??\Z:\...`), long Workshop paths (`> 260` characters), non-ASCII Linux home directories, fullscreen Gamescope/Wayland error dialogs, and below-image `near_memory` capacity relocations are supported natively. External Windows tools (such as T7Patch) are optional; if used on Linux, they must run inside the same Proton prefix (`STEAM_COMPAT_DATA_PATH`) as BO3.
- **macOS:** The native macOS App Store / Steam Aspyr port (depot `311216`) is a separate 64-bit Mach-O binary (`CoDBlkOps3`) that cannot load Windows `.dll` mods and is **not** supported. Running the Windows Steam edition of BO3 (`24784313` or `21201493`) inside CrossOver or Wine 9+ on macOS uses the same Wine compatibility paths as Linux/Proton (unverified locally).

## T7

The Scroptss T7 v3.04 compatibility results below apply to build 21201493. Start T7 first, start BO3 through Steam, and wait for its version to appear before activating Workshop Stack in MODS. Start a new game process when changing either native component. Retaining old T7 support on 21201493 does not mean that old T7 works on 24784313; that combination is unverified.

**Late attachment is fixed in this update:** Scroptss T7 v3.04 can now be started after Workshop Stack is READY at the main menu. The prior freeze was a null exception-continuation pointer inside T7; the loader initializes that missing pointer for the recognized module layout. The late-order test reached round 1 with two mods and One Window Challenge. See T7_FIX_REPORT.md. Attaching during an active match remains untested.

The previous loader rejected native compatibility bytes that T7 had already installed. Version 1.1.0 accepts the exact recognized bytes, leaves them untouched, and restores only changes it owns if initialization fails. Unknown bytes and changed hook functions still cause a refusal. Version 1.1.1 retains those protections separately for each supported build, including downpatching to 21201493.

See VERIFICATION.md for the exact T7 version, load order, and gameplay results tested. Other versions and native patch combinations need separate verification.

## Mod combinations

Workshop Stack has no fixed selection cap. Its buffers grow with the stack, and supported raw-file/script-header pools grow on demand. BO3’s zone, indexed-asset and memory limits remain; CAPACITY_REPORT.md describes the exact scope. Start with two mods that work independently, then add one at a time. A custom map can replace the same scripts, weapons, or HUD as a gameplay mod. Selecting fewer mods or changing order may help, but some combinations need changes by their authors.

Duplicate definitions between selected gameplay mods use the numbered selection priority: [ON 1] first, then [ON 2], and so on, across core/Zombies phases. Map and stock precedence still follows BO3. Combined precaches and supported startup adapters preserve both providers. This selects an active definition; it does not remove complete packages from memory or reconcile incompatible script logic. Clear the stack with U and select again to change priority.

| Combination | Evidence and current status |
| --- | --- |
| COLDWAR HEALTH BAR → TF's Zombie Options (No Weapons) + One Window Challenge | Locally tested in the previous release; both packages and HUD providers ran. See VERIFICATION.md for current release tests. |
| ZM Bots + Presidential Zombies + Director's Cut | One community report of three working together; not independently verified. The same report described crashes when adding more. |
| Bots + Nacht/Verruckt Revamped | Community report of working combinations; not independently verified. |
| Nacht Revamped (3596966808) + TameCoot Ultimis (3543204459) | Streaming, precache and inspected startup fixes were tested in earlier priority binaries in both orders with T7. The dual-build candidate reached round 1 and fired on stock Nacht: Nacht first on 24784313 without T7, and Ultimis first on 21201493 with T7 v3.04. See VERIFICATION.md for exact DLLs and scope, and STREAMING_FIX_REPORT.md for the original diagnosis. |
| Rogue Run / All Around Enhancement / AA Elite / Ultimate Character / UEM / Zombie Plus combinations | Community reports of crashes or lobby freezes; exact pairs, versions, and causes are not yet established. |
| T6MOD + Girls' Frontline or Cold War Health Bar (and large stacks containing them) | Known and non-fatal: "UI Error 92073" (88593 in large stacks) appears when a map starts or ends. T6MOD's HUD reads every waypoint objective in the match and fails on another mod's objective that it doesn't handle. Workshop Stack can hide another mod's objectives from T6MOD only when that mod lists them in its `objectives.json`. Girls' Frontline creates its objectives from script, and T6MOD's handler doesn't run in Workshop Stack's scoped environment. A fix is needed in T6MOD; until then, dismiss the dialog to continue. |
| AAE 4.0.0 + UEM 1.3.4 | They work together, in either order, when both are in the stack you apply after starting BO3. Adding UEM after AAE has already run in the same BO3 session, or switching to UEM first, closes BO3: each mod's runtime refuses edits the other has made. Restart BO3 first. |
| All-around Enhancement 4.0.0 + Reaper Collection Rebuilt on Shadows of Evil | Fixed in 1.2.6 (tested solo on build 21201493: the match starts); 1.2.5 returns to the lobby with "Server Disconnected - Clientfield Mismatch". Reaper adds Deadshot Daiquiri to Shadows of Evil. On the server, Reaper's Deadshot registers its `deadshot_perk` field; on the client, AAE's client-only `aae_core.csc` claims the Deadshot callback first and registers only its HUD field. The client now declares `deadshot_perk` without a handler, so the match runs, but Reaper's client-side Deadshot effect does not. Solo/host only: a co-op joiner has no local server to copy from. |
| Basic 18-player Mod + More Team Bots for ZM | Fixed in 1.2.6 (tested solo on Nacht on both Steam builds, both orders); before, the map returned to the lobby with "Clientfield Mismatch". More Team Bots sets `com_maxclients` (8) while the map loads, after Basic 18-player Mod's server scripts registered fields for 18 players, so its client scripts registered 8. The client now declares the other ten players' fields without a handler. More Team Bots' value still applies, so the game has at most 8 players. Solo/host only. **Shadows of Evil still closes BO3 during the intro** with more than four players (bots count): its sword quest has quest fields only for characters 0–3, and the fifth player's lookup (`keeper_quest_state_6` in the log) fails inside BO3. That is the map's own four-player limit; it happens without Workshop Stack too, and only a mod change can fix it. Use a map without per-character quests. |
| Basic 18-player Mod (3694081080) + ZM Bots (2113146805) + The Ultimate CoD Character Mod (3631016708) | High-round server/client script variable exhaustion and late-game slow-motion lag / high local ping fixed (GitHub `#49`, `#52`, `#55`, `#56`): server GSC variable capacity is expanded to 4,194,304 slots, client CSC variable capacity to 262,144 slots, and both server and client `gScrVarGlob` variable hash tables to 4,194,304 buckets (64× native, eliminating hash-chain degradation at million-variable scale), and off-main-thread terminal script errors unwind safely to a clean main-thread lobby drop instead of crashing the process. |
| Gun / weapon pack mods (single-mod or stacked, including multi-XPAK packs such as AAE custom weapon `.xpak`s, BO2/MW weapon packs below non-XPAK mods, and companion-pool mods such as Dutchman's Vanilla+ `ritz_pool_*` / `ritz_mod_audio`) | Fixed missing weapon textures: each provider's `xpak_read` table (`AssetType 55`) is captured before priority linking so custom and localized `.xpak`s load regardless of `[ON 1]`, companion `ritz_pool_*` / `ritz_mod_audio` fastfiles and `.xpak`s are scheduled on Zombies map loads with fallback-pool priority, and XPAK stream reindexing after asset promotion now runs during map loads rather than waiting until returning to the frontend. |
| Cold War Health Bar + bot mods (ZM Bots, More Zombie Players) | Known: "Failed to allocate from element pool" a few minutes into a match. Cold War Health Bar builds a health-bar widget for every enemy until BO3's 20,000-element UI pool is full; it does this alone without Workshop Stack too, and more bots and zombies reach the limit sooner. |
| Other character and weapon replacement mods | Community crash reports; arbitrary compiled scripts and assets are not automatically merged. |

Community reports come from the 26 comments reviewed on September 9, 2026. They are observations, not compatibility guarantees. No comments were answered. Creator support policies remain their own; Workshop Stack does not promise support from other mod authors.

The named-pair test uses the preserved Nacht Revamped reupload and the inspected Ultimis source fingerprints. Complete character/voice behavior, co-op and long sessions remain unverified. Ultimis's author describes the pack as intended for custom maps; this crash reproduction used stock Nacht with the Nacht overhaul. Shared precache requests are combined, but contradictory weapon definitions and arbitrary compiled scripts are not. The separate character-plus-weapon report did not identify the weapon mod, so its exact combination remains unverified.

## Useful bug report

Include all of the following so a failure can be reproduced:

- Workshop Stack version and whether it was activated through Workshop or the manual helper.
- Every mod's Workshop link, exact selection order, and the map's Workshop link.
- Solo/co-op, game mode, and the exact step where it fails.
- Game language, Steam build, and whether the executable is downpatched.
- T7 version and whether it finished attaching before Workshop Stack was activated; other native patches, if any.
- The complete error text and the relevant session from `bo3_stack.log` beside the loader DLL. It includes the executable hash, patch counts, selected IDs, and observed asset collisions.
- A crash dump if BO3 produced one. Review logs/dumps before sharing; dumps can include private process data.

For a crash involving several mods, first record whether each mod and the map work alone, then which smallest pair reproduces it. A `CONFLICT` log line identifies differing assets; it is not by itself proof of the crash's cause.
