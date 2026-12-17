# GOG in Big Picture

[English](STEAM_GOG.md) | [Español](STEAM_GOG-es.md)

OrbisDesk's Steam client ([Big Picture](STEAM_BIG_PICTURE.md)) also signs in to a GOG account, lists its games, and installs, updates and plays them. Games come from GOG's content system (build manifests and chunks, as GOG Galaxy downloads them), not from GOG's offline installers. The GOG code is only in the client built inside OrbisDesk (`tools/build-steam-hosted.py`, `GOG_STORE`). The standalone S4 title (`tools/build-steam-s4.py`) compiles it with stubs, with no GOG screens.

The GOG protocol, installer and phone page come from Playden PS5 (`native/gog/playden/`, see its `SOURCE.md`). OrbisDesk's own code is in `native/gog/`.

## Signing in from the phone

- GOG signs in only in a web browser. **Settings › GOG account** opens a small page that the console serves on the local network (ports 7031-7039) and shows its address as a QR code. The phone has to be on the same network. A console with no network address says so and the page does not open.
- The page links to GOG's login. After signing in there, copy the address of the page GOG opens next (it starts with `embed.gog.com` and can look empty), paste it into the console's page and send it. The console takes the one-time code from that address and trades it for a session. The screen moves on by itself. Circle cancels.
- The address in the QR code carries a one-time token that works for 10 minutes and for one code. A refused code gives the page a new token, and the QR code follows it. When the token runs out, the console says so and the sign-in has to be started again. The page server runs only while that screen is open.
- The password never reaches the console. What is kept in `/data/orbisdesk/gog` is `session.bin` (the user ID, username and refresh token, sealed with AES-GCM as the Steam session is, `gog_session.cpp`, `steam_session.cpp` `SealedSave`) and the game list, `library.txt`. Each token refresh gives a new refresh token, which is saved at once. An expired sign-in asks to sign in again.
- **Sign out** (on the same Settings screen, with REFRESH) deletes the saved sign-in and the game list from the console. GOG has no call that ends a session: the tokens are only forgotten here.
- **Privacy:** log lines (`PWGOG`) carry the step and its result. No token, code, pasted address, username or user ID is logged (`tests/test_gog_host.py` checks the tokens, codes and CDN signatures).

## Library › GOG and the store filter

- The account's games show under **Library › GOG**, with GOG's covers and a GOG chip. The GOG view appears while signed in, or while GOG games are listed. Hidden products, DLC and other non-game products are not listed.
- On the next start the saved list shows at once while GOG is asked again. Each game's details are kept for 7 days, then asked again with their ETag. The first read shows games as they arrive; a later read keeps the saved list until it ends. Triangle on the GOG view, or REFRESH in Settings, reads the list again.
- Covers are downloaded on a thread into Big Picture's cover folder (`/data/orbisdesk/steam/art/<app>.cov`). A cover GOG doesn't have is marked and not asked again; a network failure is asked again next time.
- The store filter (Square on the Library column) cycles ALL, STEAM, EPIC, GOG, LOCAL. GOG is in it while the GOG view is. The Storage screen counts GOG GAMES as its own part of each drive.
- A GOG game's app ID is in `0x20000000`-`0x3fffffff` (FNV-1a of the product ID, `GogAppId`): above Steam's, below Epic's and the local games'.

## A game's page

- **Not installed:** the first time the page opens, the install is planned in the background into a scratch folder (`/data/orbisdesk/gog/measure`, `gog_details.cpp`): the builds, the build meta and every depot manifest of the game and its owned DLC, in the language an install would take. Until it answers, the facts say "Asking GOG…". The page then shows the download and install sizes, where it goes, the language, the build ("older GOG build" for a gen 1 build), the owned DLC and the developer. The answer is kept while the title runs; a failed one is asked again when the page next opens.
- A game with no Windows build, or not owned by the account, says so, and INSTALL is greyed out. A drive short of space shows a warning.
- **Installed:** SIZE, LOCATION, STARTS (the program Play runs), VERSION (`Build A · GOG HAS B` when GOG's live build differs), DLC (installed and owned), REGISTRY (how many values, and whether they are set at the next start) and REDISTRIBUTABLES (for example "1 installed · 1 failed · 1 at the next start · 1 not needed").
- **EXECUTABLE** chooses the program Play starts, its folder and its launch options, as on an Epic game's page. Only programs inside the game's folder can be chosen. SAVE keeps the choice in the game's folder (`orbisdesk::LaunchOverride`), USE GOG'S goes back to the play task. When the chosen program is gone, Play starts GOG's and the page says so.
- **The page's controls** follow a Steam game's page: Left and Right choose an action, Cross runs it, Circle goes back (there is no BACK button), and OPTIONS uninstalls an installed game after asking.

## Installing

- **INSTALL** uses the default drive when one is set, otherwise the drive picker, which shows each drive's GOG folder. The install runs under Downloads (one download at a time), with progress and STOP DOWNLOAD. Settings › Download connections sets how many chunks are fetched at once.
- **Where:** `/data/orbisdesk/gog-games/<product id>` on the internal drive, `<drive>/GOG Games/<product id>` on a USB drive, beside the Steam and Epic folders.
- **What is downloaded:** a gen 2 build as chunks, or an older gen 1 build as byte ranges of its `main.bin`, with every DLC the account owns. Every chunk's MD5 and every finished file's hashes are checked; a file that fails is downloaded again, and one still damaged after that stops the install. Free space is checked first. Writes cover whole 64 KiB blocks (`native/gog/playden/SOURCE.md`).
- **Language:** the one in Settings › Steam language, as GOG's nearest code. When the base depots don't carry it, English is installed. Steam's Arabic, Bulgarian, Thai and Vietnamese have no GOG code and install English.
- **After the files:** the base game's `goggame-<id>.info` gives the primary play task (program, working folder, arguments). Each product's `goggame-<id>.script` then runs once: `supportData` copies (never over a file already there, unless the script says to overwrite) and `setIni` values. The registry values become the game's `registry.seed` (see [Registry values](#registry-values)). The record, `.orbisdesk-gog`, is written last, and the installer's journal (`.playden-download`) is removed.
- **Stopped installs:** a folder without a record is a stopped install. It shows under Downloads › Paused and as GO ON and DELETE DOWNLOAD on its page. GO ON downloads only what is missing; the saved plan is reused, so a resume never moves to a newer build. An install that fails before writing anything (not owned, no Windows build, GOG not reached) removes its empty folder, so it is not listed as stopped.
- **UNINSTALL** (OPTIONS on the page) asks first and deletes the game's folder, its shortcuts and its PS4 tile. The game stays in the GOG library.

## Shortcuts and PS4 tiles

- **Shortcuts:** an install writes the game's shortcut on the Desktop and in Start » Programs » GOG, as a Steam install does. Settings › Create shortcuts writes them again for every installed GOG game, beside the Steam games. UNINSTALL removes them; a shortcut of the same name that the user made is left alone. An update keeps them.
- **What they start:** `C:\orbis\steam-open.exe --store <app>`, with the game's program as the icon. steam-open hands the start to the title's Steam client, as for a Valve Steam (Online) game's shortcut: Big Picture opens (or comes back) and starts the game as PLAY does, applying the registry seed and redistributables first. The program chosen with EXECUTABLE is followed without making the shortcut again. When the store is signed out, so the game isn't in the library, Big Picture says so.
- **PS4 tile:** ADD TO PS4 HOME on an installed game's page adds a Home tile that starts the same `steam-open.exe --store <app> --wait`; REMOVE PS4 TILE removes it, and UNINSTALL removes it too. The tile's picture is the game's saved cover, never Steam's art (see [PS4 Home-screen tiles](HOME_TILES.md)).

## The download queue

- While another game downloads, INSTALL (or GO ON) is greyed out and **ADD TO QUEUE** is offered, as for Epic games. ADD TO QUEUE asks where (a stopped download goes on in its own folder; otherwise the default drive, or the picker), then shows the sizes, the free space, the folder, and QUEUE ANYWAY when the drive is short of space or can't be measured.
- Its turn installs without asking anything. A game that can't start is skipped: installed meanwhile, or its drive gone. At start, the queue waits while the saved sign-in is checked and while a signed-in account has no GOG games listed yet.

## Playing

- **PLAY** starts the program of the primary play task (or the one chosen with EXECUTABLE) through Explorer, and waits until the game ends, as Play does for a Steam game. Paths in the play task are matched ignoring case.
- When the game has a registry seed to apply, or redistributables still to run, Play writes a launch plan and starts `C:\orbis\steam-open.exe --play <app>`. steam-open applies the seed, runs the redistributables, then starts the game.
- PLAY is off while an update is half in place. A game whose play task names no program asks for one with EXECUTABLE.

## Registry values

- Every install writes a seed in the game's folder ([registry seeds](STEAM_REGISTRY_SEEDS.md)), armed for the next start. It holds, in this order:
  1. GOG Galaxy's key for the game, `HKLM\Software\GOG.com\Games\<product id>`, with Galaxy's value names: `path`, `gameID`, `productID`, `gameName`, `buildId`, `langCode`, and, when the game has a play task, `exe`, `exeFile`, `workingDir`, `launchCommand` and `launchParam`. Some launchers read it (Diablo's reads `PATH` to find the game).
  2. Built-in defaults for a title whose script lacks values it needs. **The Witcher: Enhanced Edition** (`1207658924`): `InstallFolder` (the game's folder), `IsDjinniInstalled`=1 and `RegionVersion`=`WE` under `HKLM\Software\CD Projekt Red\The Witcher`; for an `en-US` install also `Language`=3 there and `TextLanguage`/`VoiceLanguage`=3 under `HKCU\Software\CD Projekt RED\Witcher\Settings`.
  3. The scripts' `setRegistry` values. The root can be `HKEY_LOCAL_MACHINE` or `HKLM`, `HKEY_CURRENT_USER` or `HKCU`. Only `string` and `dword` values are written; bare keys, binary values and unnamed (default) values are left out.
- A machine value goes to both registry views (`HKLM32` and `HKLM`); a user value to `HKCU`. A later value for the same name wins, so a script's own value overrides Galaxy's.
- When the seed is written again (install, update, or Play), it is generated anew. Of the old seed only values OrbisDesk does not generate are kept: in a seed OrbisDesk wrote (its first line says so), those under its "Kept from the previous seed" note; a seed written by hand is kept whole. A value OrbisDesk generated before and no longer does (another language's, one an update's script dropped) goes.
- Play also rebuilds the seed from the record and scripts (without running the scripts' copies again) and arms it when it changed, so a game an older OrbisDesk installed gets the values this one writes without a reinstall.
- An applied seed also goes to steam-open on every Play, which writes back any of its values the registry no longer has and leaves the others as the game changed them.
- A seed that fails to apply blocks that start, as for any seed.

## Updates and DLC

- An installed game's page compares its record with GOG's live build. When GOG has another build, or the account's owned DLC changed (one bought since, or one no longer owned), the page shows UPDATE AVAILABLE and **UPDATE**.
- UPDATE runs in the download slot with STOP UPDATE. Only changed files are downloaded, in the installed language, into `.playden-update` beside the game, so the game stays playable meanwhile.
- An update can't be queued: while another download runs, UPDATE, GO ON UPDATING and FINISH UPDATE are greyed out. Downloads lists an update as UPDATED, UPDATE READY, UPDATE STOPPED or NOT UPDATED, never as an install.
- **STOP:** an update stopped while downloading shows UPDATE STOPPED with **GO ON UPDATING** (downloads only what is still missing) or **DISCARD UPDATE** (deletes only the update's folder; the game stays as it was).
- **The game is running:** if PLAY started it, the update waits once everything is downloaded: the page shows UPDATE READY with **FINISH UPDATE** and DISCARD UPDATE. OrbisDesk does not see a copy started from the desktop or the file manager: close the game before updating.
- **Putting files in place:** the new record is written first, files go in place by rename, files the new build dropped are deleted, then the scripts run again and the seed is rebuilt and armed. This needs no network. An update stopped here shows UPDATE HALF IN PLACE; PLAY is off until **FINISH UPDATE** completes it.
- Every owned DLC is installed with the game, and an update adds or removes DLC with the owned list. There is no choice of DLC.

## Redistributables

- The installer downloads every `__redist` package the build names into `.playden-gog/redist/`, and the record lists them. Play runs the ones OrbisDesk's shared Wine prefix lacks (`ChooseRedist`):

| Package | What happens |
|---|---|
| MSVC2005, MSVC2008 (and `_x64`) | run (MSVC2005 with `/q`) |
| MSVC2010 to MSVC2026, DirectX, UE4REDIST | not run: Wine builtins cover them ("builtin") |
| dotNet35 to dotNet472, XNA | not run: Wine Mono ("mono") |
| dotNetCore, dotNetDesktopRuntime | run |
| PhysX, OpenAL | run |
| ISI | not run: OrbisDesk runs the scripts itself ("native") |
| anything else | not run, logged ("unknown") |

- steam-open runs them after the seed and before the game, each with GOG's silent switches (an `.msi` through `msiexec /i`), and stops one that runs longer than 10 minutes. Play writes `.orbisdesk-gog-redist.plan` beside the game; steam-open writes each result to `.orbisdesk-gog-redist.done` under the prefix's ID.
- Each package runs once per prefix. Only `busy` (1618) is tried again at the next Play. A failure is recorded and never blocks the game. A new prefix runs them all again.
- Logs: `PWGOG play redist …`, `PWSTEAM gog_redist …` and `Z:\orbisdesk\steam\gog-redist.txt`.

## Known limits

- Packages that are not run are still downloaded.
- A gen 1 build's support commands (GOG's Galaxy helper) are never run.
- The Witcher's defaults are written only for that product; its language values only for `en-US`.

## Where the code lives

- `native/gog/`: the account and sign-in (`gog_account`, `gog_session`, `gog_signin`, `gog_library`), the page details (`gog_details`), installs, updates and seeds (`gog_install`), redistributables (`gog_redist`), and the Big Picture screens (`gog_ui.inc.cpp`).
- `native/gog/playden/`: Playden's GOG code, web server and phone page; `native/gog/shim/`: stand-ins for two Playden headers. `SOURCE.md` lists the files and OrbisDesk's changes.
- `native/steam/orbis_steam_open.c`: seed apply and restore, and `run_gog_redists`. `native/steam/patches/0015-http-stream-body.patch`: the streaming HTTP body the installer uses.
- Tests: `tests/test_gog_host.py` (`tests/gog_host.cpp` against Playden's stub GOG and CDN in `tests/gog`, synthetic data only).
