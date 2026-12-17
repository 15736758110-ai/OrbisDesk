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
- **Installed games** show under Installed and on their drive's view, with the drive letter. UNINSTALL asks first and deletes the game's folder.
- Each file is checked (SHA-1 and size) after it is written, and a damaged file is downloaded again. Writes cover whole 64 KiB blocks: the PS4's drive loses the part of a write that starts inside a block (`native/epic/playden/SOURCE.md`).
- On the console, `stat`/`fstat`/`lstat` in Playden's Epic files go through `sceKernelStat`/`sceKernelFstat` (`native/epic/shim/ps4_stat.h`): the SDK's `struct stat` is not the kernel's.
