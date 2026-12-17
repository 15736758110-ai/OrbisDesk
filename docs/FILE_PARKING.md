# File parking: games with many open files

[English](FILE_PARKING.md) | [Español](FILE_PARKING-es.md)

Status: 06.92 tested on the console in run-0538 (GoldHEN): GTA IV: The Ballad of Gay Tony loads and plays, with the live files at the budget of 48, more than 500 parks, the highest descriptor at 460 and no `EMFILE`. A game that writes while it runs, and one on a USB drive, are not tested yet. 2026-12-16.

Review changes (2026-12-17, not console-tested yet): the client may cache 64 files instead of 48, the separate-process client speaks protocol 963, and `tests/test_file_parking_host.py` checks the prepared overlay.

## The problem

Every Windows game, explorer, Steam and the in-process wineserver share one PS4 process, and the console refuses new opens with `EMFILE` long before `RLIMIT_NOFILE` (13952). The point moves: it has been seen between about 580 and 960 open descriptors ([SeaMonkey and the title's file descriptors](SEAMONKEY_DESCRIPTORS.md)).

GTA IV: The Ballad of Gay Tony (run-0527, 06.89, GoldHEN) reached it at `open=606`. Files were the largest group, at 304: about 241 held by the server and 64 client copies. The rest were 157 pipe ends, 120 sockets, 9 folders and 16 others. The game then crashed, and its handles leaked until 06.91.

## The change

The server keeps a file's descriptor open for as long as any handle to it exists. Four wineserver patches from leolobato/prospero-win, the Wine that Playden ships on the PS5, close ("park") descriptors of files that have not been used lately, and open them again by name when they are next used:

| Patch | What it parks |
|---|---|
| 0871 | folders, past the first 64 |
| 0993 | read-only files, past a budget: the client may cache 48 (64 in OrbisDesk, see below), and about 48 more stay open in the server |
| 1009 | files bound to an I/O completion port, like the others |
| 1021 | files open for writing or locked. A descriptor lent to the client is a loan, given back with the new `release_fd_loan` request when the client closes it, and a file with a loan out is never parked |

A file is opened again only if its name still leads to the same device and inode, and its position is restored. Otherwise the handle fails with `STATUS_FILE_DELETED`. When an open fails with `EMFILE`, every file that can be parked is parked, and the open is tried once more.

The patches are in [patches/wine/prospero](../patches/wine/prospero). [prepare-wine-boot.py](../tools/prepare-wine-boot.py) applies them after the pinned prospero-win patches, with `__PROSPERO__` read as `__ORBIS__`, as it does for those.

**What OrbisDesk changed:**
- 1021 was written on top of patch 1019 (watch many directories), which OrbisDesk does not carry. Its `server/fd.c` part is rebased onto 0871, 0993 and 1009: the `ps5_dir` and `ps5_watched` fields are not there, and `ps5_file_writable` reads only the open flags. Two ntdll hunks have new context lines, because OrbisDesk does not carry prospero-win's root-directory tracking. Their changes are the same.
- 1021 changes headers: `wine/server_protocol.h`, `server/request_handlers.h`, `server/request_trace.h` and ntdll's `unix_private.h`. [build-wine-ps4.py](../tools/build-wine-ps4.py) now puts the overlay's `include` folder, and its `server` or `dlls/ntdll/unix` folder, first in every recipe. The builders that compile copies from those recipes get the same headers. `server/trace.c` is compiled from the overlay so that it includes the new `request_trace.h`. [build-wow64-world-ps4.py](../tools/build-wow64-world-ps4.py) starts its `unix_private.h` from the overlay's copy.
- `release_fd_loan` is the last request, so the numbers of the others do not change. `get_handle_fd`'s reply gains `loan` in its padding and stays 32 bytes.
- `SERVER_PROTOCOL_VERSION` goes from 961 to 963. A separate process ([separate Windows processes](POP_SEPARATE_PROCESS.md)) joins the title's server, which refuses another version: `pop-wine-child.prx` must come from the same build as the package. [build-wine-hardware.py](../tools/build-wine-hardware.py) builds it from the same objects and [upload-hardware.py](../tools/upload-hardware.py) uploads it; a hand-made runtime delta must include `orbisdesk/pop-wine-child.prx`. The slim client's pin ([pop_wine_proto.h](../native/pop_wine_proto.h)) is 963, and [check-wine-proto-pin.py](../tools/check-wine-proto-pin.py) now reads the overlay's `server_protocol.h`, which the console builds from.
- Our client's fd cache ([wine_fd_pressure.py](../tools/wine_fd_pressure.py): 64 cached files, none above descriptor 512) still applies. The server offers the client as many files to cache as that budget (`PS5_CACHED_FILES` 64, prospero's is 48). With 48, files 49 to 64, which dev cached, were handed out for one call at a time, each call followed by a `release_fd_loan` request to the in-process server. When the server offers a file for caching and the client does not cache it, there is no loan. The server never parks a file it offered for caching, so that is safe.

**Log lines (new):**
- `PWPARK parked=N live=N limit=N writable=0|1 name=…`: the first parked file, then every 500th.
- `PWPARK reopen_failed errno=N name=…`: a parked file could not be opened again (the first 32).
- `PWPARK reopen_changed dev=…/… ino=…/… name=…`: it opened, but as a different file, so the handle failed (the first 32). `dev=0`/`ino=0` means `fstat` failed, and equal numbers mean the position could not be restored. This would show a file system whose inode numbers change between opens, for example on a USB drive or a disc image.

## Checks

- The overlay is prepared with every patch at zero fuzz, and every later text edit in `tools/` still finds its text (2619 checked).
- The server's `fd.c`, `request.c`, `trace.c`, `sock.c`, `process.c` and `thread.c`, and ntdll's `file.c`, `server.c`, `process.c`, `virtual.c`, `socket.c`, `cdrom.c`, `serial.c` and `tape.c` compile for the console target, with no new warnings. ntdll's `server.c` stops at `pthread_getthreadid_np` in this host check on dev too, so that is not this change.
- `test_fd_budget_host`, `test_server_kqueue_host`, `test_file_dates_host` and `test_guest_launch_compat_host` pass.
- [test_file_parking_host.py](../tests/test_file_parking_host.py) reads the prepared overlay: every ntdll unit that takes a descriptor from `server_get_unix_fd` closes it with `server_put_unix_fd`, the request and its handler are last, the client cache budget and the server's match, and the separate-process pin matches the overlay's protocol version. It does not run the parking code.
- Not run: prospero-win's own tests (`tests/test_wine_file_handles.py`, `tests/test_wine_written_files.py`), which need a host Wine built with the patches.

## Console test

1. GTA IV: The Ballad of Gay Tony, on GoldHEN, played past the first loading screen. Expect `PWPARK parked=` lines and no `PWFS open_failed errno=24`.
2. A game that writes while it runs (any save), then load that save.
3. One game from a USB drive. Look for `PWPARK reopen_changed`.
4. In `PWFS descriptor_kinds` and `descriptor_growth`, `files=` should stay near 100 rather than grow with the game.
5. A separate process: Prince of Persia's launcher starting `POP.exe`, and GTA IV with `SocialClubHelper.exe`. No `version mismatch` in `wine-child-*.jsonl`.
6. Regressions, since every file open, read, write and lock goes through this: a 32-bit game (wined3d) and a 64-bit one (DXVK) from the desktop, Big Picture and their tiles, a Steam game, SeaMonkey with YouTube (SQLite locks) and a WFM copy, rename and delete of a folder with many files. Compare loading and stutter with dev.
