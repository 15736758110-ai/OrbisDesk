# Playden's GOG protocol code

These files are copied from [Playden for PS5](https://github.com/leolobato/playden-ps5) (GPL-3.0-or-later),
commit `9658855`, folder `src/gog`:

- sign-in and the account: `gog/auth.*`, `gog/user.*`, `gog/http.*`, `gog/client_config.h`
- the library and a game's builds: `gog/api.*`, `gog/content.*`, `gog/art_url.h`, `gog/product_id.h`, `gog/languages.*`
- the installer: `gog/installer.*`, `gog/chunk_fetch.*`, `gog/depot_reader.*`, `gog/manifest_v1.*`, `gog/inflate.*`,
  `gog/hash.*`, `gog/plan_file.*`, `gog/path_rules.*`, `gog/update_diff.*`
- after the download: `gog/info_file.*` (the play tasks), `gog/install_script.*` (registry and INI steps) and
  `gog/dependencies.*` (redistributables and DOSBox or ScummVM)
- `stores/gog_update.*` (from `src/stores`), which puts a staged update in place

Not copied: `gog/session.*`, `gog/session_store.*`, `gog/product_cache.*` and `gog/account_key.h`. OrbisDesk keeps the
session and the library itself (`native/gog`), as it does for Epic. Playden's are built on a newer `Storage` than
OrbisDesk's Playden copy has.

Nor is what Playden's Play does with the redistributables `gog/dependencies.*` lists (`src/runtime/redist_install.*`,
`msi_package.*`, `burn_bundle.*`, `RuntimeHost::GogRedistStep`). The PS5 can't start installers, so Playden installs
Windows Installer packages into the bottle itself. OrbisDesk's Wine can start them: `native/gog/gog_redist.h` chooses
which run, and steam-open runs them on the first Play.

`native/gog/shim` has OrbisDesk stand-ins for two headers the copied files include:
- `gog/session.h` holds only `AccessToken`; the installer gets its tokens through `Installer::Options::token`.
- `stores/game_details.h` holds only `LaunchOption`, which `gog/info_file.h` returns.

The rest of OrbisDesk's Playden code is the older pinned commit `fb74dbf` (`upstream/playden-ps5`). The installer streams
each chunk to disk as it arrives, through `HttpRequest::body_sink` and `stall_timeout_ms`, which that copy's HTTP client
didn't have. `native/steam/patches/0015-http-stream-body.patch` adds them from the same Playden commit. It also adds
`lookup_failed` and `timing.connected`, which the GOG code reads; OrbisDesk's resolver never sets `lookup_failed`.

One OrbisDesk change, in `gog/installer.cpp` (`ChunkFile`, `BlockClaims`): every write covers whole 64 KiB blocks. On
the PS4's internal drive, a write that starts inside a 64 KiB block of a file can come back damaged: from the write's
start to the block's end, the file reads back other bytes. Playden writes each chunk as it arrives, in small pieces. Here
a file is sized in full when first opened. Each chunk is kept in memory until 1 MiB has arrived, then written up to its
last whole block, with the file's own bytes around it read back and written again. A write holds its blocks, so two
workers never write the same block at once. The Epic installer follows the same rules
(`native/epic/playden/epic/installer.cpp`). Keep this change when updating from Playden.

Another, in `gog/content.cpp` (`ParseMeta`, 2026-12-17): a build's meta without `buildId` still parses. Older gen 2
builds have none (Fallout 3 GOTY's only one, published in 2017), and Playden rejected the whole meta, so the install
stopped with `result=protocol`. Nothing reads `Meta::build_id`: the install records the build list's `build_id`
(`BuildChoice`). A `buildId` that is present must still be an ID. Keep this change when updating from Playden.

Updates keep OrbisDesk's own install record, `.orbisdesk-gog`, where Playden keeps `.playden-install.json`, as the
Epic updates do (`native/epic/playden/SOURCE.md`):
- `gog/installer.h`: `kInstallRecordName` is `.orbisdesk-gog`, so `GogInstaller::Stage` finds the record an update
  needs;
- `stores/gog_update.*`: the record is read through `ReadGogUpdateRecord` and named by `kGogGameRecordName`, which
  `native/gog/gog_install.cpp` defines over OrbisDesk's record, and `DiscardGogUpdate` deletes the work folder itself
  (Playden calls `steam::DiscardManagedUpdate`, which this Playden copy doesn't build).
The update's state file and phases are the pinned Playden copy's (`installs/install_record.*`), which the build copies.
OrbisDesk's update runner (`RunUpdate` in `native/gog/gog_install.cpp`) follows Playden's `GogInstallRunner::Update`
(`src/stores/gog_install.cpp`, not copied) without its DLC choice: OrbisDesk installs every owned DLC, so an update
writes no `dlc` sidecar and leaves none out. Keep these changes when updating from Playden.

`web/` is Playden's small HTTP server, its router, its GOG relay (`http`, `router`, `server`, `gog_relay`) and the phone
page (`web/page/gog.html`). The console serves the page for signing in from a phone (`native/gog/gog_signin.cpp`).
The wording names the PS4 and OrbisDesk instead of the PS5 and Playden. The page's `@font-face` lines are removed,
because the console serves no fonts. The build turns the page into `web/gog_page.inc`.

`tests/gog` holds Playden's GOG test stubs (`gog_stub_transport.h`, `gog_cdn_stub.h`, `gog_synthetic_game.h`) and five of
its fixtures (`fixtures/gog`), from the same commit. They are synthetic data, except `dependencies-open-link.json`: GOG's
public, unsigned answer naming the dependency store's CDN addresses, with no account data. `tests/gog_host.cpp` runs
against them.

`tools/build-steam-hosted.py` copies this folder and the stand-ins into its Playden build tree and compiles the `.cpp`
files with the Steam client.

To update them, copy the same files from a newer Playden commit, keep the changes above, change the commit above, and run
`tests/test_gog_host.py`.
