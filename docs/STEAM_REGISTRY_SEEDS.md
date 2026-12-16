# Per-title registry seeds

[English](STEAM_REGISTRY_SEEDS.md) | [Español](STEAM_REGISTRY_SEEDS-es.md)

Steam-installed and imported games share OrbisDesk's Wine prefix. Some games need title-specific registry values to
complete their first start. Put an optional seed in the title's game folder:

```text
<game install folder>/registry.seed
```

For a Steam install, create the file before starting the install. The installer preserves the sidecar and arms it for
that title's first launch. For an imported game, put the file beside the selected executable and OrbisDesk arms it
when you choose Play. For example, an imported game at
`D:\orbisdesk\Import\Sierra\Half-Life` uses
`D:\orbisdesk\Import\Sierra\Half-Life\registry.seed`. Keep this file visible to file-transfer tools.

A Steam install with no seed of its own writes one from the game's `installscript.vdf` "Registry" section, the values
Steam writes when it installs the game: `HKEY_LOCAL_MACHINE` keys go to `HKLM32` (Steam is a 32-bit program),
`HKEY_CURRENT_USER` keys to `HKCU`, and `%INSTALLDIR%` becomes the game's folder as Windows sees it. `string` and
`dword` values are written; a value with another `%...%` token is left out. Skyrim Special Edition's
`Installed Path` comes in this way. That seed is armed (`pending`) like one put there by hand.

## Format

The seed is UTF-8 text. Each section selects a registry hive and key. Each following line writes one string or DWORD
value. Blank lines and lines starting with `;` or `#` are ignored.

```ini
[HKCU\Software\Valve\Half-Life\Settings]
"Key"=string:"replace locally with your own CD key"

[HKLM32\Software\Example\Game]
"Example number"=dword:42

[HKLM32\Software\Bethesda Softworks\Fallout3]
"Installed Path"=string:"D:\\orbisdesk\\Import\\Fallout 3\\"

[HKLM32\Software\Electronic Arts\EA Games\American McGee's Alice\ergc]
@=string:"replace locally with your own CD key"
```

The Half-Life section and value name above match the existing Wine prefix. The value shown is only a placeholder; do
not commit or share a real key.

Supported sections are `HKCU`, `HKLM`, `HKCU32`, and `HKLM32`. The unsuffixed hives use the 64-bit registry view;
the `32` suffix selects the 32-bit view (the view shown as `WOW6432Node` by 64-bit Windows registry editors). String
values are quoted; `\\`, `\"`, `\n`, `\r`, and `\t` are the supported
escapes. DWORD values are decimal or hexadecimal (`dword:0x2a`). `@` in place of a quoted name sets the key's default
value, as `@=` does in a `.reg` file; some games keep a CD key there (`ergc`). The whole file is parsed before any value is written;
unsupported syntax and malformed files are rejected with a line number. The importer only creates keys and sets
values; it does not delete registry data or execute commands.

## When it runs

- A new install starts in `pending` only when the seed file exists at the install folder. An install without a seed is
  recorded as `none`.
- An update preserves the existing seed state. It never re-applies a seed that was already applied.
- An install record that predates this feature is treated as `legacy` and is not modified automatically.
- On the first launch of an armed title, `steam-open.exe` applies the entries through Wine's Win32 registry API, flushes
  the affected hives, and records `applied <id>`. Launches then use the normal route.
- The id names the Wine prefix the seed went into: a random value `steam-open.exe` keeps in
  `/data/wine-prefix/orbisdesk-registry-seed.id`. A game folder stays on its drive when OrbisDesk is installed again
  with its data deleted, but its registry does not; the new prefix has another id (or none yet), so the seed is
  applied again on that title's next launch. An OrbisDesk update keeps the prefix, its registry and its id.
- An imported game's first Play writes the same launch plan used by Steam-installed titles and routes through
  `steam-open.exe`; the imported executable starts only after its seed is applied. The mutable state sidecar is kept
  beside the seed, so the source folder must be writable for the first launch.
- A PS4 Home tile applies the seed as Play does. A Steam title's tile goes through `steam-open.exe` while its launch
  plan carries the seed; an imported game's tile already does, and `steam-open.exe` finds the `registry.seed` in the
  game's folder with the same rule. Desktop and Start menu shortcuts go through it too while the seed is armed.
- A parse or registry-write failure blocks that launch and records `failed`. While the seed file is there, every
  Play reads it again, for Steam installs and imported games alike, so fixing the file is enough to retry. Logs include the failing line or value index and the Windows
  error, never registry value contents.
- An imported game whose page chose Microsoft's Visual C++ gets an OrbisDesk section at the end of its seed, between
  `; OrbisDesk: Microsoft's Visual C++ runtime…` and `; OrbisDesk: end…` lines: the
  `VC\Runtimes\x64` (and `x86`) values of the Microsoft `msvcp140.dll` in the prefix. OrbisDesk rewrites only that
  section, and drops it while the prefix has Wine's runtime. An OrbisDesk update puts Wine's own value (14.42.34433)
  back in the registry, so the seed is armed again on any Play where the prefix's registry says less than the section.
  Re-arming applies the whole seed, the user's lines included.
- Uninstall removes the seed and its state with the game's folder. A later clean install can seed again.

## Seeds written after an install

A program installed on OrbisDesk itself (Control Panel → Add/Remove Programs → **Install...**, or Big Picture's
**Install a program or disc image**) gets its `registry.seed` written for it:

1. Before the installer starts, `C:\orbis\registry-seed.exe /snapshot` notes the registry in
   `Z:\orbisdesk\registry\install-snapshot.txt`. An unused snapshot younger than a week is kept, so two installs in a
   row are both covered.
2. When Big Picture adds the installed games to the library (after a Big Picture install, or the next time the client
   opens after a desktop install), `registry-seed.exe /capture` compares the registry with the snapshot and writes the
   values that were added or changed to `registry.seed` in each new game's folder (the folder of its executable). The
   snapshot is then used up.

What is compared: `HKCU\Software`, `HKLM\Software` and HKLM's 32-bit view (written as `HKLM32`), without
`Software\Classes`, `Software\Wine`, `Wow6432Node` and `Policies`, and without `Software\Microsoft` except its
`CurrentVersion\Uninstall` and `App Paths` entries. Each new game's seed gets the values that name its folder and the other values of the same vendor's keys (for example everything under `Software\Crystal Dynamics` when one of its values is the game's folder, and its `Uninstall` entry). The install's other values go in too only when that game is the only one added and one of its values names its folder: when old shortcuts join the library along with it, they get nothing that is not theirs. Only what a seed can hold is kept: string values
(`REG_SZ`, and `REG_EXPAND_SZ` as a string) and DWORDs, named or a key's default value (written `@=`), within the
limits above. When there are more than 64 values,
values that name the game's folder come first, then the other values of the same vendor's keys, then the rest, and
Uninstall / App Paths last.

An existing `registry.seed` keeps every line: only values it does not set yet are appended, under a
`; Added by OrbisDesk after an install on <date> ...` comment. Edit or delete the file as you would a hand-written
seed. As with any seed, it may hold a CD key: `Z:\orbisdesk\registry\registry-seed.txt` and the log lines
`PWREGSEED` give counts and key names, never values.

This is per-title install bookkeeping, not registry isolation. The titles still share one prefix, so a seed can affect
another title if both use the same registry key. Treat seeds as private input: they may contain CD keys or other
account-specific data. Do not commit real values, include them in screenshots, or send them in diagnostic reports.

For Half-Life GOTY, use the exact registry entry from a known-good Windows installation or prefix; do not guess the
key name or value. Validate with a clean install and seed, then relaunch the game and update it once. The CD-key prompt
should remain gone, and the update must not restore an older value over a user's later registry edit.
