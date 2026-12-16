# Playden's Epic Games Store protocol code

These files are copied unchanged from [Playden for PS5](https://github.com/leolobato/playden-ps5) (GPL-3.0-or-later),
commit `d963fbe12a517d011e7fe0f815a43aae826bcab8`:

- `epic/client_config.*`, `epic/http.*`, `epic/hash.*`, `epic/auth.*`, `epic/api.*` and `epic/art_url.h`
- the installer: `epic/manifest.*`, `epic/chunk.*`, `epic/chunk_fetch.*`, `epic/plan_file.*`, `epic/path_rules.*`,
  `epic/update_diff.*`, `epic/language_tags.*`, `epic/installer.*` and `epic/line_reader.h`
- `platform/secret.h`
- `stores/epic_update.*`, which puts a staged update in place (stage 4)

Only the protocol is taken from Playden: the device-code sign-in, token refresh, the library and catalog calls, and the
manifest location, and the installer that downloads a game's build and assembles its files. OrbisDesk keeps the
session itself (`native/epic/epic_session.cpp`, `native/epic/epic_account.cpp`) and its own Big Picture pages
(`native/epic/epic_ui.inc.cpp`).

The rest of OrbisDesk's Playden code is the older pinned commit `fb74dbf` (`upstream/playden-ps5`). These files need
two things from its HTTP client that it didn't have yet, an `HttpMethod::kDelete` and `HttpRequest::connect_timeout_ms`.
`native/steam/patches/0012-http-delete-and-connect-timeout.patch` adds both. The installer also needs
`IsEpicValue` from `library/store.h`, which `native/steam/patches/0013-library-is-epic-value.patch` adds.

One OrbisDesk change: a file never has a hole (`installer.cpp`, `TargetFilePool::WriteSlice` and the download loop;
`installer.h`, two counters in `Stats`). On the PS4's drive a slice written into a 64 KB block with a hole before it
comes back damaged once the hole is written: the rest of the block reads back as other bytes. Steam's chunks start at
1 MiB steps inside a file, so their holes are whole blocks; Epic's slices start anywhere. A slice past its file's end
first fills the gap with zeros, and a later slice writes over them. The chunks go in file order, then part order, so
few gaps need filling. A resume writes again, from the start, a file whose kept parts don't run unbroken from its
first. Keep this change when updating from Playden.

The installer includes two Playden headers that aren't copied here. `native/epic/shim` has OrbisDesk stand-ins for them:
`epic/session.h` holds only `AccessToken` (the installer gets its tokens through a callback; Playden's own session
needs a newer `Storage` than this Playden copy has), and `platform/owned_heap.h` reports no PS5 owned heap.

`tools/build-steam-hosted.py` copies this folder into its Playden build tree and compiles the `.cpp` files with the
Steam client.

To update them, copy the same files from a newer Playden commit, change the commit above, and run
`tests/test_epic_host.py`.

Updates (stage 4) keep OrbisDesk's own install record, `.orbisdesk-epic`, where Playden keeps `.playden-install.json`:
- `epic/plan_file.h`: `kInstallRecordName` is `.orbisdesk-epic`, so the installer finds the record an update needs;
- `stores/epic_update.*`: the record is read through `ReadEpicUpdateRecord` and named by `kEpicGameRecordName`, which
  `native/epic/epic_install.cpp` defines over OrbisDesk's record, and `DiscardEpicUpdate` deletes the work folder
  itself (Playden calls `steam::DiscardManagedUpdate`, which this Playden copy doesn't build).
The update's state file and phases are the pinned Playden copy's (`installs/install_record.*`), which the build copies.
Keep these changes when updating from Playden.
