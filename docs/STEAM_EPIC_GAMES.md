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
