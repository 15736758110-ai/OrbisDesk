# PS4 Home-screen tiles for games

[English](HOME_TILES.md) | [Español](HOME_TILES-es.md)

**Status (2026-12-01):** the first round works on the console. On 05.23 (PS4 Pro Baikal, firmware 12.50, GoldHEN), with GTA IV:
- **ADD TO PS4 HOME** installed the tile with BGFT;
- the tile started OrbisDesk directly in the game;
- the overlay's Exit went back to PS4 Home.

The user confirmed it, and the logs are in `reports/performance-05.21` to `05.23`. The rest of the acceptance round is still open: the game's own exit, a crash, the PS button and a tile deleted from Home. See [To check on the console](#to-check-on-the-console).

**Each tile is a package OrbisDesk makes on the console**, with the game's name and picture ([below](#the-tiles-package)). On 05.31, three tiles made this way (`ORBL00005` to `ORBL00007`) installed, showed the game's name and picture on Home, and opened their games. The user confirmed it, and the logs are in `reports/performance-05.31`.

## What it does

On an installed Steam game's page in Big Picture, **ADD TO PS4 HOME** installs a tile for that game on the PS4 Home screen, with the game's name and picture. Selecting the tile starts OrbisDesk directly in the game, without the desktop, and leaving the game goes back to PS4 Home. **REMOVE PS4 TILE** uninstalls it. Everything happens on the console: no PC, FTP or manual package installation.

The tile starts exactly what the game's desktop shortcut starts (`ShortcutLaunchEntry` in [steam_shortcut.cpp](../native/steam/steam_shortcut.cpp)):

- the program chosen with EXECUTABLE, or Steam's first usable entry, with its arguments and folder;
- `C:\orbis\steam-open.exe --play <app> --wait` for a SteamStub game or one set to start through the launcher (ColdClient), which runs Play's plan. GTA IV starts this way.

A game added to Big Picture that is not from Steam has the same action on its page. Its tile starts what that page's PLAY starts: the program, its launch options, and its START IN folder, or the program's own folder if none is set.
- **How it starts.** PLAY starts the program through Explorer, as a guest beside the desktop. The tile does the same through `C:\orbis\steam-open.exe --play <id> --wait`, like a Steam tile with a launcher. At each claim, OrbisDesk writes the launch plan `Z:\orbisdesk\steam\launch\<id>.plan` from the record, and steam-open starts it with `CreateProcessW`. 05.27 ran the program itself as the title's main program instead: Need for Speed: Most Wanted crashed there twice, right after its WGL context, while it runs from PLAY and from the desktop. The record still holds the program, so tiles made before keep working without being made again. steam-open registers no running Steam app for these IDs, as PLAY does.
- **Key.** Its record is keyed by the game's own ID (`NonSteamId(program)`, top bit set, which no Steam app ID has) and says `kind=nonsteam`. The parser refuses a record whose ID and kind disagree, so a non-Steam tile and a Steam tile can never be taken for each other. A Steam record has no kind line, as every record before this one, so existing records stay valid without migration.
- **Name and picture.** The name is the one the game has in Big Picture. The picture is the cover the user gave it there (its kept cover, scaled up); without one, the tile has OrbisDesk's icon. Steam's store is never asked for a non-Steam game.
- **REMOVE FROM LIBRARY** (OPTIONS on the game page) removes the game's tile too, after saying so in its confirmation. Otherwise the tile would outlive the only page that can remove it. The tile goes first; if the installer refuses, the game stays in the library and the message says why.
- **EDIT.** Choosing another program is refused while the game has a tile: its ID would change, and the tile would lose its page. Other edits are saved, and the message says the tile keeps what it was made with.
- **Epic and GOG games** (2026-12-17) get a tile from their page too. It starts `C:\orbis\steam-open.exe --store <id> --wait`, which hands the start to Big Picture, so the game starts as its PLAY does (Epic's sign-in, GOG's registry seed). Its ID is OrbisDesk's own store ID: an Epic one has the top bit, so its record says `kind=nonsteam`; a GOG one doesn't. Either way the record's `--store` command is run as it is, with no launch plan (`hl_is_store`).

## How

```text
Big Picture: ADD TO PS4 HOME
  -> the picture (native/steam/steam_covers.cpp TileIcon): the game's art as a 512x512 icon0.png
  -> native/home_link_manager.c (in OrbisDesk's eboot)
     picks a free title ID (ORBL00005 on),
     makes the tile's package (native/home_link_pkg.c) as /data/pkg/OrbisDesk-Tile-<tile>.pkg:
       the forwarder's files, the game's name as TITLE, the picture as icon0.png,
     writes /data/orbisdesk/home-links/tiles/<tile>.txt,
     installs the package with BGFT as /user/data/pkg/OrbisDesk-Tile-<tile>.pkg,
     waits for AppInstUtil to list the title, then deletes the package
PS4 Home: the tile
  -> its forwarder (native/home_link_forwarder.c):
     reads its own title ID from /app0/home-link-tile.txt,
     writes home-links/request from the sandbox,
     jailbreaks with GoldHEN's SDK call, launches ORBW00002 with sceSystemServiceLaunchApp,
     and leaves with sceSystemServiceLoadExec("exit")
  -> the PS4 closes the forwarder and starts OrbisDesk (native/wine_hardware.c, home_link_claim):
     claims the request, checks it, resolves the game from tiles/<tile>.txt,
     writes next-context.txt and next.txt as a program started from the desktop does (W043, W262),
     and the session marker home-links/session
  -> the game runs as the main program; when it ends (or the overlay's Exit), the marker
     makes the title close instead of relaunching into the desktop: back to PS4 Home
```

- **Identity.** A tile is its own PS4 title: `ORBL` and a 5-digit number (`ORBL00005`…), with content ID `IV0000-ORBL0000N_00-ORBISDESKLK0000N` ([home_link_ids.py](../tools/home_link_ids.py), [home_link.h](../native/home_link.h)). The manager writes the ID into each package as `/app0/home-link-tile.txt`. On the console an app has no `/app0/sce_sys/param.sfo` (errno 2), so that file is only a fallback. OrbisDesk (`ORBW00002`), the probes (`ORBB`, `ORBP`) and commercial IDs are never tile IDs. Removal only uninstalls a title that OrbisDesk's own record names for that game.
- **Where the forwarder's files are.** They ship in OrbisDesk.pkg under `/app0/home-links/forwarder`. Every start is ROOT, and after GoldHEN's jailbreak `/app0` no longer resolves. The manager then reads them at the package's sandbox mount, `/mnt/sandbox/pfsmnt/ORBW00002-app0/home-links`.
- **Installing.** BGFT only accepts a package in the PS4's package folder: it rejects one under `/data/orbisdesk` with "invalid content_url" (0x80990004). The package is written to `/data/pkg/OrbisDesk-Tile-<tile>.pkg` and named to the installer as the system sees it, `/user/data/pkg/...`. A failed install removes the record and the package, so the ID is free again. The failed entry stays in the PS4's Downloads, and until the user deletes it there the system refuses that package (CE-38603-0); the message says so.
- **The forwarder.**
  - It loads libSceSystemService and libSceUserService from the sandbox's random word (`/<word>/common/lib`), as the other titles do; an app's `/system/common/lib` gives 0x80020002.
  - On 12.50 an app's lookup of `sceLncUtilLaunchApp` finds nothing, so it uses the public `sceSystemServiceLaunchApp`.
  - The launch service only takes a system process (0x8094000f), so the forwarder jailbreaks first.
  - The launch then returns 0x80940010: the system closes the forwarder, which is itself a big app, and then starts OrbisDesk. The request stays for OrbisDesk. Any other error removes it.
  - It never returns from `main`, which the system takes for a crash (CE-34878-0).
- **The request carries no game.** It only says which tile started (`version`, `request` ID, `tile`, `time`). OrbisDesk takes the game, the program, the arguments and the folder from its own record of that tile, so a forged request can at most start a game that already has a tile.
- **Once and fresh.** OrbisDesk renames the request before reading it, so each one is used once. It rejects, and logs why:
  - a malformed request;
  - one more than 120 s old, or 30 s ahead of its clock;
  - an unknown tile, or a record that no longer parses.

  It ignores a request while an internal program switch is pending. The claim runs before the first-start runtime install. On 05.23 the request was 7 s old when it was claimed.
- **Leaving.** The session marker survives OrbisDesk's own relaunches while the game runs: a fixed-base relaunch, or `steam-open` handing over to the game. It is removed when the game ends and the title closes. A marker left behind with no program pending is removed at the next start, which is then an ordinary one: a crash, the PS button, a power cut.
- **`steam-open --wait`.** In a tile session `steam-open.exe` is the title's main program, and the title ends with it. Without the wait, GTA IV's ColdClient loader started, `steam-open` returned, and OrbisDesk went back to Home 5 s later. With `--wait` it waits for the plan's process, and then while any program runs other than Wine's service hosts and the desktop. `hl_next_files` adds `--wait` itself, so tiles made before that change need nothing new.
- **Why not `launch.txt` or `next.txt` from the forwarder.** A failed handoff must not change the user's next ordinary start. The forwarder only writes its own one-time request, and only OrbisDesk writes `next.txt`, from its validated record.
- **A tile deleted from Home.** Looking up a game's tile, or a free ID, asks AppInstUtil. A record whose tile is no longer installed is removed and logged (`reconcile`), so the game's page offers **ADD TO PS4 HOME** again and the ID is free. An unknown answer keeps the record.

## The tile's package

ADD TO PS4 HOME makes the tile's own package on the console. It has the game's name as its `TITLE`, the game's picture as its `icon0.png`, and a title ID of its own from `ORBL00005` to `ORBL00099`: the lowest one with no record that is not installed. The Home screen reads both from the install, as for any other title.

- **The generator.** [home_link_pkg.c](../native/home_link_pkg.c) builds the same fake PKG (volume type `pkg_ps4_app`) that OpenOrbis' PkgTool builds from `tools/orbis_package.py`'s gp4: `param.sfo` from the tile, the inner and outer PFS with their XTS encryption and block signatures, the PlayGo entries, `license.dat` and `license.info`, every digest, and the header signature. It needs only keys LibOrbisPkg publishes: the header signature is a public-key operation, and `license.dat` is signed with the published debug RIF key. It is a port of LibOrbisPkg, so the file is LGPL-3.0-or-later ([third party](../THIRD_PARTY.md)). It is plain C99 with its own SHA-256, HMAC, AES and RSA modular exponentiation, and it imports only libc. On 05.31 making a package took about 0.8 s, and BGFT installed its 6.6 MB in 2–3 s.
- **Its inputs.** `tools/build-home-forwarder.py` writes the forwarder's files (`eboot.bin`, `sce_module/libc.prx`, `sce_module/libSceFios2.prx`, `sce_sys/about/right.sprx`) and OrbisDesk's `sce_sys/icon0.png` to `out/home-forwarder/forwarder/`. `build-wine-hardware.py` bundles them at `/app0/home-links/forwarder/`. The manager adds `home-link-tile.txt` and the picture, and writes the package straight to the staging folder.
- **Picture.** Before the install, Big Picture looks for the game's full-size art as the covers do: the store's library cover, the fixed `library_600x900.jpg` paths, then the landscape header. It makes it into a 512x512 PNG: the art whole and centred over a dark blur of its own colours (`Covers::TileIcon`, encoded with stb_image_write). With no network, it uses the 144x216 cover Big Picture keeps, scaled up. A game with no art at all gets OrbisDesk's icon (`generate … icon=orbisdesk`).
- **Name.** The game's name in Big Picture. It is cut at a UTF-8 character boundary to the 127 bytes that `TITLE` holds.
- **When it fails.** There is no other way to make a tile. If the package cannot be made, nothing is installed, the message says why, and the log has `generate … ok=0 why=…`. With all 95 IDs in use, the message asks to remove a tile first.
- **Host test.** `tests/test_home_link_pkg_host.py` builds `ORBL00042` with a non-ASCII name from the forwarder's files. PkgTool's `pkg_validate` reports its 28 checks OK, `pkg_extract` returns every file byte for byte, and two builds are identical. `tools/orbis_package.py` packages the same files as `ORBL00001`; with PkgTool's timestamps, the generator gives that package byte for byte.

### The start screen from a tile

When OrbisDesk starts from a tile (a valid claim, or a relaunch in that tile's session), its start screen is the game's:
- the game's picture is where OrbisDesk's logo is, 235x235 pixels (the logo's height), centred on it, over black. Only the art is drawn: the blurred fill around it in the Home tile's picture is black here, like the background. The tile's PNG carries where the art is in a `tEXt` chunk (`OrbisDesk-art`, `x,y,w,h`), which leaves its pixels, and the Home tile, unchanged;
- "ORBISDESK" and the green bar with its percentage stay;
- the version, the stage text under the bar and the MANAGE INSTALLATION hint are not shown.

The picture is the one in the tile's package. The manager keeps it as `home-links/tiles/<tile>.png` when it makes the tile, and removes it with the tile. [home_link_cover.c](../native/home_link_cover.c) decodes it with the SDK's `stb_image` (PNG only, pinned by hash) and scales it. A tile without a picture of the game, or whose file is missing or does not decode, shows the logo. Tiles from builds up to 05.31 have the picture those builds kept there. An ordinary start is unchanged. `tests/test_home_link_cover_host.py` checks the scaling and the failures on the host.

### Tiles from builds up to 05.31

Builds up to 05.31 installed ready-made packages, `ORBL00001` to `ORBL00004`, named `OrbisDesk Link N` with OrbisDesk's icon. At each start they then wrote the game's name into the system's application database (`/system_data/priv/mms/app.db`) and its picture into `/user/appmeta/<tile>/`. That path is gone:
- OrbisDesk no longer opens `app.db` or writes `/user/appmeta`, and it ignores the `names-off`, `names-on` and `generate-on` files.
- Tiles installed then still open their games and can be removed, because their records and the claim are unchanged. They keep the name and picture the system has for them now.
- New tiles never take those four IDs.
- The copies of `app.db` made then stay in `home-links/appdb-copies/` until deleted by hand.

## Building

```sh
# the forwarder's files, into out/home-forwarder/forwarder/ with manifest.json
python3 tools/build-home-forwarder.py
# then the usual chain: build-steam-hosted.py (the Big Picture action) and build-wine-hardware.py,
# which bundles out/home-forwarder/forwarder/ at /app0/home-links/forwarder/ and records it in manifest['home_tiles']
```

The files add about 6.6 MB to OrbisDesk.pkg. Without `out/home-forwarder/manifest.json`, the build carries no tiles and Big Picture shows no action. A manifest from an older forwarder build, with ready-made packages, stops `build-wine-hardware.py`: run the forwarder builder again.

The CI product build (`tools/ci/build-product.py`) runs `build-wine-hardware.py --home-forwarder build`. A clean workspace has no earlier `wine.elf`, so the hardware builder makes the forwarder right after it links this build's `wine.elf`. It checks the forwarder's imports against that ELF and [home-forwarder-proven-imports.txt](../tools/home-forwarder-proven-imports.txt), the imports a tile already ran on the console (`_fcntl` comes from the SDK libc's `open()`, which `wine.elf` does not import). In that mode a missing forwarder stops the build. Dev 04.51 (run 47556799810) was built without it and offered no ADD TO PS4 HOME.

Host tests: `tests/test_home_link_host.py` (formats, IDs, the picture check), `tests/test_home_link_pkg_host.py` (the package), `tests/test_home_link_cover_host.py` (the start screen's picture) and `tests/test_steam_bigpicture_host.py` (the tile's picture).

## Limits of this version

- **GoldHEN is required.** The forwarder needs GoldHEN's jailbreak to launch OrbisDesk.
- **95 tiles.** The IDs are `ORBL00005` to `ORBL00099`. With all of them in use, the action says so, and removing a tile frees its ID.
- **A tile from builds up to 05.31** keeps the name and picture it has now. If the system rebuilds its database, it shows `OrbisDesk Link N` again. To give it a package of its own, remove it and add it again.
- **OrbisDesk open.** A tile is a big app like OrbisDesk, so with OrbisDesk open the PS4 closes OrbisDesk first. Anything unsaved in OrbisDesk is lost. This is not yet observed on the console.
- **A failed install.** The entry in the PS4's Downloads must be deleted by hand before trying again (CE-38603-0).
- **Busy screen.** The manager waits for the installer (up to 180 s) behind Big Picture's busy screen, instead of in the background.
- **A tile keeps what it was made with.** The record holds the program, options and folder at creation, and the package holds the name and picture. Changing a Steam game's EXECUTABLE, or a non-Steam game's options, folder, name or cover, is not followed: remove the tile and add it again.
- **Uninstalling the game does not remove its tile.** A tile whose game is gone logs the missing program at start.

## Logs

- `/data/orbisdesk/home-links/forwarder.log`, one `PWHOMELINK forwarder …` line per step:
  - `version=… start` and `module name=… rc=… path=/<word>/common/lib/…`;
  - `launch_lookup lnc=… public=… via=`;
  - `request tile=… request=… write=0 where=sandbox`;
  - `foreground_user`, `launch_jailbreak rc=0`;
  - `launch title=ORBW00002 request=… rc=`, then either `launch_after_close` (0x80940010, the normal case) or `launch_refused request_removed=`;
  - `end`.
- OrbisDesk's run log, `PWHOMELINK` lines:
  - `available=1 packages=…` the first time a game page asks, or `available=0 reason=no_forwarder` with each folder's errno;
  - `module`, `appinstutil_init`, `bgft_init`;
  - `generate appid=… tile=… ok=… icon=<game|orbisdesk> bytes=… ms=… why=…`, `stage tile=… file=… url=…`, `bgft_register`, `bgft_start`, `bgft_done`, `create tile=… installed=1`, or `bgft_progress rc=… error=…` for a failed install. 05.31 logged `bytes=12992` for a 6.6 MB package, because libc's `stat` read the wrong field; the line now uses the title's own;
  - `remove tile=… installed=…`, `uninstall tile=… rc=…`, `reconcile tile=… absent record_removed`;
  - at start, `screen tile=… cover=<0|1> why=…` when the start screen is the tile's (`cover=0`: the logo, with the reason), `claim request=… tile=… appid=… exe=… written=1 age_s=…`, or `request rejected=…`, `ignored=switch_pending`, `record=…`, `session_stale removed=…`;
  - `return_to_home session_removed=1` when the title closes, after `overlay_exit return_to_home` for the overlay's Exit.
- Big Picture's `PWSTEAM home_tile create app=… non_steam=… icon=<store|library|header|cover|none> bytes=… rc=…`, where the picture came from (a non-Steam game: `cover` or `none` only),
- `PWSTEAM home_tile remove app=… non_steam=… rc=…`, and for a ColdClient or SteamStub game `PWSTEAM play wait app=… done=… after_s=… last=… desktop_thread=… own=… pumped=…` when the wait ends (`own=1`: steam-open's thread owns the desktop window, and `pumped` counts the messages it dispatched while waiting).

## To check on the console

One console (PS4 Pro Baikal, GoldHEN, firmware 12.50).

Proven on 05.23 (and the fixes in 05.21–05.22), with GTA IV through ColdClient:

1. Install: `available=1` at the sandbox mount, `bgft_done … s=3`, `create … installed=1`, and the tile on Home.
2. Start from Home with OrbisDesk closed:
   - the forwarder writes its request from the sandbox, with no jailbreak needed for that;
   - its launch gives 0x80940010;
   - OrbisDesk claims the request (`age_s=7`) and starts in the game.
3. The overlay's Exit goes back to Home (`overlay_exit return_to_home`, `return_to_home session_removed=1`).

Proven on 05.31, with tiles made on the console:

4. ADD TO PS4 HOME for three games: `generate … ok=1 … ms=772` to `857`, `bgft_done … s=2` or `3`, `create … installed=1`, and tiles `ORBL00005` to `ORBL00007` on Home with the game's name and picture.
5. Remove: `remove tile=ORBL00001 …`, `uninstall … rc=0`, for tiles of the earlier builds.
6. A tile made on the console starts its game (`claim tile=ORBL00005 non_steam=1 plan_written=1`), and NFSMW fills the screen (`PWSINK fullscreen on`).

Still open:

7. The game's own exit goes back to Home (`PWSTEAM play wait`, then `return_to_home`), and the next ordinary start of OrbisDesk opens the desktop.
8. The tile with OrbisDesk open, and the tile twice in a row.
9. A game crash, and closing the title with the PS button: the next start is an ordinary one (`session_stale`).
10. A tile deleted from the Home screen: OrbisDesk reconciles it, and it can be added again.
11. The first build without the earlier path:
    - a tile from 05.31 or before (`ORBL00001` to `ORBL00004`) still opens and can be removed;
    - a game with no art gets OrbisDesk's icon (`generate … icon=orbisdesk`);
    - no `meta` or `sqlite` line at start;
    - the start screen from a tile shows the game's picture instead of the logo, the bar, no version and no stage text (`screen … cover=1`); an ordinary start is unchanged.
12. A non-Steam game with a cover:
    - ADD TO PS4 HOME (`create … non_steam=1 icon=cover`, `kind=nonsteam` in `tiles/<tile>.txt`);
    - the tile starts the game with its options and folder: `claim … non_steam=1 plan_written=1`, then `PWSTEAM url run via=shortcut app=<id> … launched=1` and `PWWOW guest32 launch`, with no `PWJB source=relaunch` into the game itself;
    - a game that sets its own display mode fills the screen as it does from PLAY, and STRETCH applies: after `PWSINK mode set`, a `PWSINK fullscreen on hwnd=…` line. 05.28 (run-0064): NFSMW set 1280x960 and stayed 4:3 over the wallpaper. Without explorer, the desktop window most likely belongs to steam-open's thread (`own=` in the wait line says so; not yet seen on the console), and win32u's desktop proc grows it to a new mode on `WM_DISPLAYCHANGE`. steam-open waited with `WaitForSingleObject`, so the desktop stayed 1280x720 and clipped the game's window. It now dispatches messages while it waits, but 05.29 (run-0076, run-0078) was still 4:3: the game's window kept the desktop's 1280x720, with its 1280x960 image fitted inside. The driver (ps5drv, [build-win32u-ps4.py](../tools/build-win32u-ps4.py)) now takes the highest window covering the desktop with its own Vulkan image, while a mode other than the desktop's is set, as full screen. Its image is the view, as in an emulated mode, and it logs `PWSINK fullscreen desktop_window hwnd=… mode=1280x960 image=1280x960 client=… at=…` before `PWSINK fullscreen on`. 05.30 (run-0081, run-0083) logged both lines, but the view stayed 1280x720 with the image at (160,0)-(1120,720), still 4:3. Without explorer's desktop, Wine emulates 1280x960 by scaling it into the 1280x720 screen, so the window's client is already (160,0)-(1120,720) and the bars lie outside it. The ESTIRAR step took an image that fills its client as having no bars. A window found by this rule now has its image as the view in any case, and the `fullscreen on` line should read `960x720 of 1280x720`. 05.31 confirmed it: NFSMW from its tile filled the screen. 06.28 (run-0314, its settings reset) set 640x480, smaller than the desktop: Wine emulated it the same way, the window covered the screen with its client at (160,0)-(1120,720), and the 640x480 mode became the view with that client drawn inside it, scaled twice (shifted right and cut off, ESTIRAR did not help). A client Wine centred inside the screen while a mode other than the desktop's is set now has its image as the view too, a smaller mode or a larger one: `PWSINK fullscreen scaled_mode hwnd=… mode=640x480 … client=160,0-1120,720`, then `fullscreen on … 960x720 of 1280x720`;
    - no desktop is seen: a tile's start logs `PWHOMELINK wallpaper none` and draws no wallpaper, so the screen is black until the game's window and around it. 05.28 showed the default `orbis-hills.bmp`, because explorer, which puts the user's own wallpaper over the default, does not run for a tile;
    - REMOVE FROM LIBRARY (OPTIONS) removes the tile, and the game leaves the library;
    - one without a cover gets OrbisDesk's icon and its name.

## Sources

The installer, uninstaller and launch interfaces are those PS4 homebrew uses:

- Itemzflow's [installer](https://github.com/LightningMods/Itemzflow/blob/4013e1ef188672db63346fef4221b1d8f4f13f02/itemzflow/source/installpkg.cpp) and [Launch_App](https://github.com/LightningMods/Itemzflow/blob/4013e1ef188672db63346fef4221b1d8f4f13f02/itemzflow/source/utils.cpp#L2042);
- the [OpenOrbis SystemService header](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/0a1aaf9dd4a92695538bdeb09fb056d06dd11725/include/orbis/SystemService.h).

The package format follows [LibOrbisPkg](https://github.com/maxton/LibOrbisPkg/tree/643477263b2644e0803e0f58b8726ea4e3f3b7d4) (LGPL-3.0), which `home_link_pkg.c` ports.

No code was copied from the other sources. The GoldHEN jailbreak call follows the [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK) (MIT), as in the existing probes.
