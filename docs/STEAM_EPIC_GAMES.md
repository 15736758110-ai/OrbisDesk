# The Epic Games Store in Big Picture

[English](STEAM_EPIC_GAMES.md) | [Español](STEAM_EPIC_GAMES-es.md)

OrbisDesk's Steam client ([Big Picture](STEAM_BIG_PICTURE.md)) also signs in to an Epic Games account and lists its games. The Epic code is only in the client built inside OrbisDesk (`tools/build-steam-hosted.py`, `EPIC_STORE`). The standalone S4 title (`tools/build-steam-s4.py`) compiles it with stubs, with no Epic screens.

The Epic protocol files come from Playden PS5 (`native/epic/playden/`, see its `SOURCE.md`). OrbisDesk's own code is in `native/epic/`.

## Sign-in and library

- **Settings › Epic Games account** signs in with Epic's device code. A QR code and a short code are shown. Enter the code at epicgames.com/activate on a phone or in the console's browser. The screen moves on once Epic confirms. Circle cancels while the code is shown.
- The account's games show under **Library › Epic Games**, with Epic's covers and an EPIC chip. Triangle on that view asks Epic again. Unreal marketplace items, mods, DLC and add-ons are not listed.
- The sign-in is kept: on the next start the saved list shows at once while Epic is asked again. **Sign out** is on the same Settings row. It deletes the saved sign-in and the list from the console.
- Storage: `/data/orbisdesk/epic`. The refresh token is sealed with AES-GCM, as the Steam session is (`epic_session.cpp`, `steam_session.cpp` `SealedSave`). The game list is `library.txt` and the covers are in `art/`.
- **Privacy:** log lines (`PWEPIC`) carry only the step and its result. No token, code, display name or account ID is logged (`tests/test_epic_host.py` checks this).
- **One more step:** when Epic approves the code but wants something accepted on the account first (its terms or privacy policy), the console shows the QR code of Epic's page for it, with the name Epic gives. Accept it there with the same account, then press Cross to sign in again. The log keeps the name and the page address without its query (`PWEPIC device corrective action=`).

## Library by store

Since the Epic store came, the Library column is All Games, Installed, then one view per store (Steam, Epic Games, Local), Favorites and the drives. **Local** is what was called Non-Steam: games already on the console added by hand. Its chip is LOCAL. Square on the column cycles a store filter (ALL, STEAM, EPIC, LOCAL), shown beside SORT. The filter narrows All Games, Installed, Favorites and the drives.

Settings shows seven rows around the selected one, with a scroll bar and MORE marks, so the longer list fits above the explanation.

## Installing

- **INSTALL** on an Epic game's page installs it. It uses the default drive when one is set, otherwise the drive picker Steam's games use. The install runs under Downloads (one download at a time), with progress, speed and pause.
- **Where:** `/data/orbisdesk/epic-games/<catalog item ID>` on the internal drive, `<drive>/Epic Games/<id>` on a USB drive, beside the Steam folders, never inside them. `.orbisdesk-epic` in that folder records the installed build and how to start it (program, folder, arguments, prerequisite).
- **One language:** when the build's install tags name languages, only the language set in Settings › Steam language is installed.
- **Stopped installs:** STOP on the page (or Square on Downloads) pauses. A stopped install can go on, downloading only what is missing, or be deleted. A folder with files but no record is a stopped install: it shows under Downloads › Paused and as GO ON on its page. An install that can never go on (no Windows build, not owned, a partner launcher) and wrote no game file removes its folder, so the game reads as not installed.
- **Installed games** show under Installed and on their drive's view, with the drive letter. UNINSTALL (OPTIONS on the page) asks first and deletes the game's folder, its shortcuts and its PS4 tile.
- Each file is checked (SHA-1 and size) after it is written, and a damaged file is downloaded again. Writes cover whole 64 KiB blocks: the PS4's drive loses the part of a write that starts inside a block (`native/epic/playden/SOURCE.md`).
- On the console, `stat`/`fstat`/`lstat` in Playden's Epic files go through `sceKernelStat`/`sceKernelFstat` (`native/epic/shim/ps4_stat.h`): the SDK's `struct stat` is not the kernel's.

## Playing

- **PLAY** on an installed game's page starts the program named in its install record (program, working folder, arguments) through Explorer, and waits until the game ends, as Play does for a Steam game.
- **Signed in to Epic:** before the start, OrbisDesk asks Epic for a one-time exchange code with the account's token and adds the arguments Epic's launcher gives a game (`-AUTH_LOGIN=unused -AUTH_PASSWORD=<code> -AUTH_TYPE=exchangecode -epicapp=… -epicenv=Prod -EpicPortal -epicusername=… -epicuserid=… -epiclocale=en -epicsandboxid=<namespace> -epicdeploymentid=…`). Epic Online Services start only with both the sandbox and the deployment id; the deployment id is asked once and kept in the install record. The locale is always `en` for now.
- **Ownership token:** a game whose catalog item has the `OwnershipToken` attribute (Death Stranding, Hogwarts Legacy) gets one, written 0600 to `/data/orbisdesk/epic/launch.ovt` and named by `-epicovt`. It is deleted when the game ends. Without it the game is not started.
- **No Epic connection:** a game that can run offline asks "Start it without Epic?". A game that can't is not started.
- **The exchange code is never logged:** Explorer's `PWLAUNCH`, kernelbase's process trace and `PWSEP` and `PWWOW` lines, and the title's `switch_program` lines show it as `-AUTH_PASSWORD=<hidden>`.
- Explorer's launch request holds 1023 characters of command line. A longer one (a very long path with many arguments) is refused with a message instead of starting the game with its sign-in cut off.
- The Epic Games Launcher's URL scheme key (`HKCR\com.epicgames.launcher`, both registry views) exists in the prefix with no handler: Fallout: New Vegas and other EOS titles exit at once without it. It opens nothing.
- Epic's in-game overlay is not set up (`EOS_NotConfigured`): in-game purchases and the social overlay are off.

## A game's page

- An Epic game's page is drawn like a Steam game's: the cover, a status line, a facts table and a note.
- **Not installed:** the first time the page opens, Epic is asked in the background for the game's live build (`native/epic/epic_details.cpp`). Until it answers the facts say "Asking Epic…". The answer is kept for the session; a failed one is asked again the next time the page opens. The page shows the download and install sizes, measured over every file, so a game installed in one language takes less than shown.
- A game that can't be installed here (no Windows build, or a partner launcher in its catalog item) says so, and INSTALL is greyed out.
- **Installed:** size, location, program, version and Epic online needs come from the install record. When Epic's live build differs, VERSION adds `EPIC HAS <build>`.
- **EXECUTABLE** picks the program PLAY starts, as on a Steam or local game's page. The program and folder must be inside the game's folder. SAVE keeps the choice (`.orbisdesk-launch-exe.txt` in the game's folder), USE EPIC'S goes back to the manifest's program and arguments, CANCEL leaves it as it was. The chosen program still gets the sign-in arguments.
- The language comes from Settings › Steam language; the page has no choice of its own.
- **The page's controls** follow a Steam game's page: Left and Right choose an action, Cross runs it, Circle goes back (there is no BACK button), and OPTIONS uninstalls an installed game after asking.

## Shortcuts and PS4 tiles

- **Shortcuts:** an install writes the game's shortcut on the Desktop and in Start » Programs » Epic Games, as a Steam install does. Settings › Create shortcuts writes them again for every installed Epic game, beside the Steam games. UNINSTALL removes them; a shortcut of the same name that the user made is left alone. An update keeps them.
- **What they start:** `C:\orbis\steam-open.exe --store <app>`, with the game's program as the icon. steam-open hands the start to the title's Steam client, as for a Valve Steam (Online) game's shortcut: Big Picture opens (or comes back) and starts the game as PLAY does, with the Epic sign-in arguments and ownership token of that start. The program chosen with EXECUTABLE is followed without making the shortcut again. When the store is signed out, so the game isn't in the library, Big Picture says so.
- **PS4 tile:** ADD TO PS4 HOME on an installed game's page adds a Home tile that starts the same `steam-open.exe --store <app> --wait`; REMOVE PS4 TILE removes it, and UNINSTALL removes it too. The tile's picture is the game's saved cover, never Steam's art (see [PS4 Home-screen tiles](HOME_TILES.md)).

## Updates and DLC

- An installed game's page compares its record with Epic's live build. When Epic has another build of the game, or of a DLC the install holds, or a DLC the account owns that the install lacks, the page shows UPDATE AVAILABLE and offers **UPDATE** (VERSION reads `windows.1.0.4 · EPIC HAS windows.1.0.5`).
- UPDATE runs in the download slot like an install, with progress under Downloads and STOP UPDATE. While another game downloads, UPDATE, GO ON UPDATING and FINISH UPDATE are greyed out.
- Only changed files are downloaded: a file is unchanged when the installed plan has it with the same size and SHA-1 and it is on the drive at that size. The update keeps the language the game was installed in. Changed files go to a staging folder beside the game (`.playden-update/staging`, on the same drive, so files go in place by rename), with an `update.json` step record.
- Once everything is staged, the files are put in place, files the new build dropped are deleted, and the plan, file list and record move to the new build. Every step can run again after an interruption; nothing outside the game folder is touched and links are never followed.
- **The game is running:** if the game was started with PLAY from its page, the update waits when staging ends (UPDATE READY under Downloads); GO ON UPDATING on the page then puts the files in place without downloading again. OrbisDesk does not see a copy of the game started from the Windows desktop or the file manager: close the game before updating it.
- **Half in place:** while files are being put in place the page shows UPDATE HALF IN PLACE, PLAY is off, and FINISH UPDATE completes it (no network needed).
- **Stopped:** an update stopped while staging shows UPDATE STOPPED with GO ON UPDATING (keeps what was downloaded) or DISCARD UPDATE (deletes only the staging folder; the game stays as it was).
- **DLC:** the page lists the DLC an install takes (the Windows assets the game's catalog item lists, and owned items in its namespace that name the game as their main game), with their sizes. The install record keeps each DLC's id, app, namespace, build and manifest SHA-1. A game installed before DLC were recorded shows UPDATE AVAILABLE once when the account owns DLC; that update downloads only what is missing and fixes the record.
- Playden's apply leaves a 3-byte `.playden-files-changed` marker in the game folder; OrbisDesk doesn't read it, and UNINSTALL removes it with the folder.

## The download queue

- While another game downloads, an Epic game's INSTALL (or GO ON for a stopped download) is greyed out and **ADD TO QUEUE** is offered. A queued game shows "QUEUED · STARTS AFTER THE ACTIVE DOWNLOAD" and **REMOVE FROM QUEUE**.
- ADD TO QUEUE asks everything up front: where (a stopped download goes on in its own folder; otherwise the default drive, or the drive picker with "make it the default"), then a page with the download size, install size, free space on that drive, the folder and what it starts after. Cross queues it; the button reads QUEUE ANYWAY, with a warning, when the drive is short of space or can't be measured.
- **Its turn** (the queue's front when the active download ends, or Cross on it in Downloads) installs into the stopped download's folder or onto the drive it was queued with, asking nothing. A game that can't start is skipped with a line under FINISHED: signed out of Epic, its drive gone, or installed meanwhile.
- **At start** the queue waits while Epic's list is being read, rather than dropping an Epic game the library doesn't hold yet. When no list can come (signed in, no saved list, no network) it doesn't wait, so Steam games queued behind are not held.
- An Epic game's id in the queue has bit 30 set (`EpicAppId`), so it can't collide with a Steam app id in the queue's files. A build without Epic queueing drops such an entry.
