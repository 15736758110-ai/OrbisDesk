# Disc images and Add/Remove Programs

[English](DISC_IMAGES.md) | [Español](DISC_IMAGES-es.md)

Status: added on 2026-12-05. The copy mount was run on the console on 2026-12-05 (05.13: a 615 MB `.iso` became M: and its setup ran). Since 2026-12-06 (05.18) an image is read in place instead of copied, and `.cue`/`.bin` and `.img` are accepted. On the PC: the reader (`tests/test_disc_image_host.py`), the in-place reads (`tools/check-wine-fs.py`), and `disc-image.exe` under the PC's Wine on an `.iso`, a raw `.bin` and a `.cue` whose data track follows a pregap, with every file read back byte for byte through `pw_wine_fs.c`. The in-place mount is not yet run on the console.

## What the user gets

- **Add/Remove Programs → Install...** (Start → Control Panel) lists installers (`*instal*.exe`, `*setup*.exe`, `*.msi`) and disc images (`*.iso`, `*.cue`, `*.img`). The chosen file opens as any file does: an installer runs, and a disc image is mounted.
- **Disc images:** `.iso` and `.img` (2048-byte sectors, or raw 2352-byte CD sectors, found by their sync pattern), `.cue` with its `.bin` (the first data track: `MODE1/2048`, `MODE1/2352`, `MODE2/2352` or `MODE2/2336`, at its `INDEX 01`; audio tracks are skipped), and a raw `.bin` alone. Any size: nothing is copied.
- **Mounting** (from Install..., by opening the image in File Manager, or with Start → System Tools → **Mount Disc Image**): its files become drive **M:**, a CD-ROM with the disc's own label, read from the image where it is. When the disc has a setup program (`autorun.inf`'s `open=`, or `setup.exe`, `install.exe`, `autorun.exe` at its root), OrbisDesk offers to start it.
- **Ejecting** (Start → System Tools → **Eject Disc Image**): M: goes away. The image file itself is kept. Keep the image where it was while it is mounted: M:'s files are read from it.
- One image at a time. Mounting another one asks before replacing the current one.
- **Big Picture** (2026-12-05): Settings → **Install a program or disc image** does what Install... does, from the controller UI, and **Eject disc image** is there while M: holds a disc. Games installed either way join Big Picture's library by themselves, from their Desktop and Start shortcuts ([Steam Big Picture](STEAM_BIG_PICTURE.md#non-steam-games)).

## How it works

The console gives a title no loop device and no kernel file system for ISO 9660 or UDF, and a `.bin`/`.cue` could not be kernel-mounted anyway (raw sectors, audio tracks). Wine's `mountmgr` does not run in OrbisDesk's single process. So the loop device is made in Wine's file layer: M:'s folders are real folders, each file is a sparse placeholder of its real size (it takes no space), and every read of a placeholder is served from the image. Until 05.18 mounting copied the files out instead, which a large image could not afford.

| Part | What it does |
| --- | --- |
| [`native/disc_image/disc_image.c`](../native/disc_image/disc_image.c) | Reads the image: UDF 1.02–2.60 (type 1, sparable and metadata partitions) when the disc has it, otherwise ISO 9660 through its Joliet tree when there is one. The label and serial number are the ones Windows reports for the same disc, computed as Wine's `mountmgr` does. Not read: Rock Ridge, ISO 9660 interleaved files, packet-written (VAT) UDF. |
| [`native/disc_image/orbis_disc_image.c`](../native/disc_image/orbis_disc_image.c) → `C:\orbis\disc-image.exe` | Opens the image (a `.cue` names its `.bin`, track layout and start; otherwise raw sectors are found by their sync pattern) and reads it as 2048-byte sectors. Makes M:'s folders in `Z:\orbisdesk\discs\extracting`, and for each file a sparse file of its size (M: itself answers as read-only media), with a progress window (Cancel stops and deletes it). Writes `Z:\orbisdesk\discs\mounted.map` (the image's path, its sector layout, and for each file where its bytes are in the image) and `mounted.txt` (label, serial, file system, image path), then renames the folder to `mounted`, so M: never shows a partial disc. The few files the map cannot describe (UDF data embedded in its entry) are copied. `/eject` renames the folder away, deletes the map and the folder. A leftover folder whose files cannot be deleted is renamed to `stale-<n>` and deleted by a later mount. |
| [`platform/ps4/pw_wine_fs.c`](../platform/ps4/pw_wine_fs.c), [`pw_wine_posix.h`](../platform/ps4/pw_wine_posix.h), [`pw_wine_net.c`](../platform/ps4/pw_wine_net.c) | M: is always in the drive table, mapped to `/data/orbisdesk/discs/mounted`. It is listed while that folder exists (`GetLogicalDrives` tests each root, W105), so it appears and goes away with the mount; Explorer's drive watcher then sends `WM_DEVICECHANGE`. A descriptor of a placeholder is marked when it is opened, duplicated, or received from the in-process server (every client handle arrives that way); the map is read again when it changed. Wine's `pread`, `read` (not in the server, which only `pread`s files) and `mmap` go through `pw_wine_fs.c`: a marked descriptor reads from the image (a raw sector's 2048 data bytes), and its `mmap` fails with `ENODEV`, so ntdll and the server read it instead (`map_pe_header`, `map_file_into_view`). A mark carries the map's generation: after an eject or another mount an old descriptor reads nothing (`EIO`), never another file. `pw_wine_fs_disc_image_fd` tells whether a descriptor is on M:. |
| [`tools/build-wine-directory-ps4.py`](../tools/build-wine-directory-ps4.py) (ntdll `file.c`) | For a file or folder on M:, ntdll answers as Windows does for a CD-ROM: `FileFsDeviceInformation` is `FILE_DEVICE_CD_ROM_FILE_SYSTEM` on removable read-only media (`GetDriveType` gives `DRIVE_CDROM`), and the `mountmgr` query answers with the disc's label, serial number and file system (`CDFS` or `UDF`) from `mounted.txt`. Installers that check for their disc by label find it. |
| [`tools/build-guest-hw.py`](../tools/build-guest-hw.py) | Builds `appwiz.cpl` (64-bit) with `*.iso;*.cue;*.img` in Install...'s installer filter. |
| [`tools/build-wine-hardware.py`](../tools/build-wine-hardware.py), [`tools/make-start-menu.py`](../tools/make-start-menu.py) | Build `disc-image.exe` into `C:\orbis`, associate `.iso`, `.img`, `.cue` and `.bin` with it (`OrbisDesk.DiscImage`, "Mount", the optical drive icon) and add Mount/Eject Disc Image to System Tools. |

Mounting takes no space and little time: one placeholder per file. The log has one line per step, `PWDISCIMG open|mounted|eject|setup ...` (with OrbisDesk's traces on; `open` gives the layout, `mounted` the files read in place and copied), and every step is also in `Z:\orbisdesk\discs\disc-image.txt`. The title's log has `PWDISCIMG map loaded ...` when it first reads a map, or `PWDISCIMG map refused ...`.

## Console test

1. Start → Control Panel → Add/Remove Programs → **Install...**. Choose an installer `.exe`: it starts.
2. Install... again and choose an `.iso`: "… is now drive M:" within seconds, whatever its size, and the offer to start its setup program. The setup runs from M:.
3. File Manager shows M: with the disc's label; its files open and copy out with the right contents.
4. The same with a `.cue` (its `.bin` next to it).
5. Start → System Tools → **Eject Disc Image**: M: goes away; `Z:\orbisdesk\discs` has no `mounted` folder and no `mounted.map`.
6. The run log has `PWDISCIMG open ... layout=`, `PWDISCIMG mounted ... in_place=`, `PWDISCIMG map loaded` and `PWDISCIMG eject removed=1`.
