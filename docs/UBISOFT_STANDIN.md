# Ubisoft launcher, offline stand-ins

[English](UBISOFT_STANDIN.md) | [Español](UBISOFT_STANDIN-es.md)

**Status:** the instrumented AC2 mission-resolver candidate passed the first Animus transition on a physical PS4 Pro Baikal, firmware 12.50, and the user continued playing (06.02 / run 0199). The cleaned production DLL still needs its own hardware acceptance. FC3's product-API candidate reached its logo, and a missing computer-name initialization was verified and corrected in a session; a later whole-title crash remains unresolved. These are partial results, not full-game acceptance. Blood Dragon remains unverified.

## Why, and the boundary

Some Steam games also need Ubisoft's launcher (Uplay, now Ubisoft Connect). On OrbisDesk the launcher itself does not run: its old build rejected Wine's system-call stub layout, and its sign-in UI needs a browser process with a GPU that the separate process lacks (hardware, 2026-11-25: "Error at hooking API NtProtectVirtualMemory", then the launcher exits with 0xdeadc0de). Ubisoft's API DLLs alone do not work either: without the launcher's pipe they never confirm the sign-in.

On 2026-12-03 the user approved an exception to the project's "no DRM bypass" rule for this, with this scope:

- **Only these Steam games:** Assassin's Creed II (33230), Far Cry 3 (220240) and Far Cry 3 Blood Dragon (233270). Steam still checks ownership: AC2 runs in Valve Steam (Online) mode ([STEAM_ONLINE.md](STEAM_ONLINE.md)), which uses Valve's own client.
- **Source-built stand-ins:** the two DLLs implement the documented launcher interfaces; the AC2 mission resolver includes an attributed MIT adaptation. No Ubisoft code or third-party binary is copied or downloaded. The stand-ins answer the game the way the launcher would after an offline sign-in.
- **No other game sees them:** every other game finds no launcher, as before.

Playden for PS5 (0.13.0-beta.2) takes the same approach for Far Cry 3 with a closed pack. OrbisDesk does not use that pack.

## What is installed

`tools/build-steam-hosted.py` builds two 32-bit DLLs with `i686-w64-mingw32-gcc` into `C:\orbis\ubisoft`:

| File | Source | Used by |
| --- | --- | --- |
| `ubiorbitapi_r2.dll` | [native/ubisoft/orbit_r2.c](../native/ubisoft/orbit_r2.c) | AC2, which resolves the `MgOrbitdll*` C exports by name from `<InstallDir>\ubiorbitapi_r2.dll` |
| `uplay_r1.dll` | [native/ubisoft/uplay_r1.c](../native/ubisoft/uplay_r1.c) | Far Cry 3 and Blood Dragon: the 113 `UPLAY_*` exports, the same names as the launcher's DLL |

Both share [native/ubisoft/ubi_common.c](../native/ubisoft/ubi_common.c): the log, the account names and the savegame files.

## How a game finds them

A game looks for the launcher in `HKLM\SOFTWARE\Ubisoft\Launcher` `InstallDir`, which a 32-bit game reads from `Wow6432Node`. `C:\orbis\steam-open.exe` writes that value right before each Play ([orbis_steam_open.c](../native/steam/orbis_steam_open.c), `register_ubisoft`):

- **A listed game:** `InstallDir` = `C:\orbis\ubisoft\` in both registry views.
- **Any other game, or no game:** the value is removed if it names `C:\orbis\ubisoft\`. A real Ubisoft Connect's value is left as it is.
- **If the DLLs are missing:** nothing is written, and the result says `missing`.

`--register <app>` (the other modes, run before every Play and when the client opens) does it with the rest of the Steam registration. Valve Steam (Online) games keep the Valve host's Steam registration, so Big Picture runs `--ubisoft <app>` for them instead (`ClaimSteamRegistration(app, true, true)` in [steam_bigpicture.inc.cpp](../native/steam/steam_bigpicture.inc.cpp)). The client's log line `PWSTEAM registry ...` ends with `ubisoft=standin|cleared|none|missing|failed`.

## What the stand-ins answer

**Orbit API r2 (AC2):**

- Every export is `__cdecl`. A listener is a game object whose vtable slot 0 is its one callback (`__thiscall`, the callee pops the arguments).
- `StartLauncher` returns false, which means attached, keep running. It takes the game's Uplay id for the save folder.
- `GetLoginDetails` answers in the next `Update` with the Windows user name, an empty password and no CD key.
- For AC2's Uplay product 4 and subservice 7, `GetOrbitServer` queues a real local named-pipe connection, delivered from the next `Update`. The game owns the overlapped server endpoint; the DLL owns the peer and pumps it from `Update`, without a worker or remote server. The bounded byte-stream parser handles fragmented and coalesced frames and closes malformed input. Known AC2 type-1 mission gates resolve active steps and return type 2 plus the original-pair type-4 acknowledgment; other requests remain unsupported. Other products and subservices still get `INVALID_HANDLE_VALUE` immediately. `GetNetworkTraffic` never answers, as the launcher's DLL does. `GetLocText` returns an empty string.
- Savegames work like the launcher's: successes are delivered from `Update`, failures at once with error 3. The list's `SavegameInfo` array has 4-byte elements and is freed right after the callback.

**Uplay API r1 (Far Cry 3):**

- `UPLAY_Start` and `UPLAY_Startup` return 0 (started), and `UPLAY_Init` returns 1.
- `UPLAY_USER_IsOwned` returns 1 and `IsInOfflineMode` returns 1. `IsConnected` returns 0.
- The user is the Windows user. The account id is a fixed placeholder, and the e-mail, password, ticket and CD keys are empty.
- Savegames complete at once (the launcher's DLL also does them locally). The overlapped result is written, then the completed flag.
- `UPLAY_PRODUCT_GetProductList` and `UPLAY_PRODUCT_ReleaseProductList` are exported for the installed FC3 loader. The catalog remains unsupported: the query clears its output, returns 0 and completes with connection error 2, or invalid-argument error 1 for a missing output. It does not manufacture a successful product list.
- **Needs Ubisoft's servers** (friends, party, overlay, achievements list, avatars, chat, store, installer chunks): answered as the launcher's DLL does when it cannot reach the launcher. The overlapped completes with 2 and the call returns 0.
- **Fire-and-forget calls** (earning an achievement, metadata, presence) succeed and are logged.

## Savegames

Savegames are in `%APPDATA%\OrbisDesk\Ubisoft\savegames\<uplay id>\<slot>.save`, in the launcher's file format:

1. a `uint32` header length (0x224 written; 0x204 and 0x404 read);
2. a `uint32` 0;
3. 32 opaque bytes, kept on rewrite;
4. the name, as 256 UTF-16 characters;
5. the game's bytes from offset 0x228.

A write goes to `<slot>.save.tmp`, which replaces `<slot>.save` when the game closes it. No cloud sync: the saves stay on the console.

## Diagnostics

The stand-ins append one line per call of interest to `Z:\orbisdesk\ubisoft-standin.log` (`/data/orbisdesk/ubisoft-standin.log` on the console), at most 1 MiB: `PWUBI orbit_r2 StartLauncher uplay_id=... -> attached (offline)`, `PWUBI uplay_r1 Start ...`, `save open ...`, and each offline-only call by name. Account data is never written there.

The AC2 transport logs mission identifiers and selected state values, without dumping full packet payloads or executable memory. No graphics probes, proxy DLLs or thread-dump changes are part of this fix.

On 2026-12-04, the user reported entering Story, seeing the laboratory and reaching the Animus with the transport candidate on OrbisDesk W303/05.64. The tested Orbit DLL SHA-256 was `44fe2d648352ff280519294e6200fd119956d590ed53b48af63e01518e9fe5ef`; matching logs also recorded local save reads and writes. That candidate included diagnostic capture, removed from the production change. The cleaned implementation requires its own package/console acceptance; the earlier result does not establish that it passes the Animus transition, shutdown or other games.

## FC3 startup prerequisites

The tested Steam copy starts `bin/FC3UpdaterSteam.exe` by default; that updater fails to load because `mfc100.dll` is unavailable. In the game's [EXECUTABLE setting](STEAM_BIG_PICTURE.md#choosing-the-executable), choose `bin/farcry3.exe`, start in `bin`, with empty launch options. This selection is a user setting, not an automatic executable replacement. The game's `upc_r1_loader.dll` then loads `uplay_r1.dll` from the registered Ubisoft directory. Physical evidence identifies Uplay product 46 and a null call to the previously missing product-list export. Adding those two exports allowed the game to progress to its logo.

Wine's `GetComputerNameW` reads `ActiveComputerName`, a volatile key normally initialized by wineboot from the configured `ComputerName`. The packaged prefix does not retain that volatile key. On the console, the API failed with error 2, and DxDiag initialization failed with `E_FAIL`, leaving no root container. Copying the existing configured name into a new volatile active key made the real computer-name call and DxDiag initialization/root-container queries succeed. No hardware values or successful API results were invented.

`steam-open.exe` now performs that initialization before dispatching its commands, including desktop registration and pre-game registration. The [initializer](../native/steam/steam_computer_name.h) preserves an existing active name, validates the configured value and does not replace a pending rename. The source header is included in the Steam build manifest. This integrates the initialization without a separate diagnostic program; acceptance of a package with the final startup integration is still pending. FC3 subsequently exited the entire title with `0xc0000005` during later startup; that failure is not fixed here. The no-GStreamer MP3 support is a separate [change](OBLIVION_MP3.md) already present in the `dev` source, not evidence of this console runtime being updated or of FC3 gameplay working.

### AC2 mission transitions

Type-1 ServerBox requests identify a scene/coordinator and an output pin, rather than the active mission step. [The resolver](../native/ubisoft/orbit_osi_resolve.h) enumerates the active `ServerBoxManager` subscribers and maps scene, coordinator and white-room activator outputs to their `MissionStep::GetID()`. Type 2 carries that step ID and state `3` (complete) or `4` (fail). Local checkpoint/start outputs are excluded; duplicate steps are removed. Type 4 then acknowledges the original request pair. When the known PC data has no matching step, the upstream fallback sends the incoming output ID with state `3`; this is logged as `matched=0`, not as a resolved subscriber.

The mapping is adapted from [zwaetschge's public AC2 runtime](https://github.com/zwaetschge/assassins-creed-2-android/commit/6c43065147e54043e8d3e34c9f61a84bee4a274d), copyright 2026 zwaetschge, under MIT. The notice is retained in the source, [AC2-Orbit-MIT.txt](../LICENSES/AC2-Orbit-MIT.txt), the Steam runtime and the package license folder. No Ubisoft binary or game data is included.

The version-specific layout targets the Steam EXE with SHA-256 `a4ba454b0e2a9190a42db631574b694cc0dbdcec750106c1b0364b70a6e4d17e`. Addresses are relative to the loaded module; PE architecture, image bounds and code signatures are checked before resolution, and memory spans are checked before reading objects and arrays. These guards identify the supported layout, not a full runtime hash. A different executable receives no mission reply. Only type 1 with flags zero and a 16-byte body is handled; other operations remain unsupported.

Replies use a bounded queue of persistent overlapped buffers, with up to 16 steps per request and 32 queued requests. A game that stops reading cannot block `Update` in a synchronous write; overflow or failed I/O closes the peer and cancels its pending write before releasing storage. The production implementation neither patches instructions nor wraps callback records and does not capture executable memory.

On 2026-12-10, physical PS4 Pro Baikal firmware **12.50**, OrbisDesk **06.02**, run **0199**, the user reported passing the Animus transition and continuing gameplay. FTP readback identified instrumented candidate `c4f636c4dbae7d401e4cbfc86d4a4a672ef8b9273fb56cc348ba521d710eed25`. Its logs map `70D4E505/70D4E546` to active step `70D4E55F`, state `3`, followed by white-room step `D97D1560` and further mission/save activity. The temporary observer recorded 59 original type-2 receiver entries and returns and 2596 consumed bytes, with none queued at collection. This is evidence for that candidate and the user's reported gameplay, not full-campaign or shutdown acceptance.

The earlier run 0198 consumed four responses echoing the incoming IDs with state `1` but remained white. The production change removes that policy and the temporary callback observer. The cleaned DLL and a package built from the final source still require their own hardware acceptance.

[tests/ubisoft_osi_resolve_test.c](../tests/ubisoft_osi_resolve_test.c) checks synthetic active subscribers, completion/failure/checkpoint outputs, deduplication, stripped outputs, copy-on-write storage, relocated signatures and unsupported images. [tests/ubisoft_osi_mission_test.c](../tests/ubisoft_osi_mission_test.c) checks real pipe responses, split/coalesced frames, multiple steps, the original-pair acknowledgment, backpressure, cancellation and reconnect. These are host reference tests, not game execution.

[tools/analyze-ac2-osi.py](../tools/analyze-ac2-osi.py) analyzes the saved legacy diagnostics (including run 0193), hashes inputs and compares complete snapshots using the recorded image base. It requires `--run-log`, `--ubi-log` and a new `--output` path, never contacts the console and does not interpret the newer mission-policy log format. Its regressions are in [tests/test_ac2_osi_analysis.py](../tests/test_ac2_osi_analysis.py).

`python3 tools/test-ubisoft-standin.py` (WSL, `--wine` names the host Wine when the checkout's `.deps` has none):

1. builds both DLLs as the hardware builder does;
2. checks that their exports match the `.def` files (24 Orbit names, 115 Uplay names);
3. runs [the Orbit API test](../tests/ubisoft_orbit_test.c), [Uplay API test](../tests/ubisoft_uplay_test.c), [local transport test](../tests/ubisoft_osi_test.c), [mission-reply test](../tests/ubisoft_osi_mission_test.c), [active-step resolver test](../tests/ubisoft_osi_resolve_test.c) and the [computer-name registry tests](../tests/steam_computer_name.c) in 32 and 64 bits under Wine.

The tests cover callback timing, sign-in, the save round trip at an offset, the file header, the list, removal, slot rules and an offline-only call. They also check the real server endpoint, unsupported products/subservices, byte framing at every split, payload bounds, 32 connection/disconnection cycles and teardown, without answering unsupported operations. Mission replies and executable guards have separate focused tests.

The product-list regression checks output clearing and real error completion. The registry tests use only a uniquely created HKCU test subtree; they check initialization, preservation of an active name across a configured rename, invalid configured data and missing keys. They never alter the host's machine-name keys.

The `--ubisoft` / `--register` registry behaviour was checked by hand under the host Wine: set for 33230, removed for another game, a real launcher's value kept, nothing written without the DLLs.

## FC3 CPU topology follow-up

The local CPU-topology follow-up from the fc3-dev-current worktree was carried onto dev commit `6bfad18` in a separate branch. It adds a PS4 implementation of Wine's logical processor topology, using the title-visible processor count and AMD Jaguar CPUID cache descriptors. It reports cores, package, NUMA node, processor group and cache sharing through Wine's existing record builders. Unknown CPU layouts return `STATUS_NOT_SUPPORTED`; it does not invent successful API results for them.

The canonical implementation is `platform/ps4/pw_cpu_topology.inc.c`, inserted by `tools/wine_cpu_topology.py` through `tools/prepare-wine-boot.py`. The host test `tools/test-cpu-topology.py` compiles Wine's actual record builders with synthetic CPUID inputs in 32 and 64 bits, checking masks, cache sharing, ABI sizes and unsupported inputs.

Earlier physical probes in the 05.71 investigation failed both logical-topology APIs before the change; afterwards the 32-bit and 64-bit probes returned six core records and successful sizing/buffer results. The implementation and transformer hashes match that candidate's source manifest. This establishes those API observations only: the new dev-based tree has not been packaged or deployed, and FC3 menu, gameplay and teardown remain unverified.

## Not verified yet

- AC2 full-campaign completion, safe shutdown and reopen. The instrumented candidate passed the first Animus transition and the user continued playing.
- The cleaned production DLL and a package built from the final PR revision on the console. The earlier instrumented candidate establishes only the limited progress described above.
- FC3 reaching its menu, gameplay and safe teardown after the startup prerequisites. Blood Dragon is not installed on the test console and remains unverified.
- An Online start from a PS4 Home tile runs one more `steam-open.exe` (`--ubisoft`) through the title's launch requests, as `--prepare-steam-host` does.
