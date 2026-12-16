# Installed programs' registry across updates

[English](REGISTRY_ACROSS_UPDATES.md) | [Español](REGISTRY_ACROSS_UPDATES-es.md)

Status: a fix in the launcher's installer and the FTP uploader, with a host test, 2026-12-07. Not yet confirmed on the console.

## The symptom

Programs installed through Add/Remove Programs' **Install...** (SeaMonkey, VLC, Soul Reaver) were gone from Add/Remove Programs after the next OrbisDesk package was installed. Their files were still there.

## The cause

Add/Remove Programs lists the `Uninstall` keys in `system.reg` (HKLM). A game's own keys are also in the registry: `system.reg` for HKLM, `user.reg` for HKCU.

- The launcher's installer (`native/hw_install.h`) copied `system.reg` like any other file of the package. On 05.28 (`run-0049.log`), the console's `system.reg` became the build's copy (3,395,003 bytes), replacing the console's (3,302,307).
- `user.reg` was merged, but only the console-owned keys (winecfg's per-program settings, theme, wallpaper) were kept. Everything else came from the build: on 05.28 the console's copy went from 29,547 to 21,584 bytes.
- The FTP uploader (`tools/upload-hardware.py`) did the same.

So every key a program's installer wrote on the console was lost at each update.

## The fix

Both files now start from the build's copy and then add the keys made on the console. A key made on the console is one that is in the console's copy, is not in the build's, and was not shipped by the last installed build either.

- **The build's keys win.** A key the build ships comes from the build, with the build's values. `user.reg`'s console-owned keys stay the console's, as before.
- **A key a build stops shipping goes away.** The keys each installed build shipped are recorded in `/data/orbisdesk/registry-shipped-system.txt` and `registry-shipped-user.txt`. On the next update, a console key in that list is the old build's, not the user's, and is left out.
- **First update with this change:** there is no record yet. For `system.reg`, the last build's `system.reg.build` (the same file as its `system.reg`, read before the update replaces it) stands in for the record. For `user.reg`, every console key the build doesn't have is kept.
- Keys are compared whole (a `[key]` block). A value a program added to a key the build also ships is not kept.
- A record that cannot be written is noted in the log and does not stop the update.

The launcher logs `PWINSTALL system_reg source=merged console_made=<n> previous=<record|system.reg.build|none>` and `PWINSTALL user_reg ... console_made=<n>`.

Programs installed before this change lost their keys at the update that installed it or earlier. Their installers have to be run again once.

`tests/test_registry_keep_host.py` checks both merges against a simulated package and console, with ASan and UBSan.
