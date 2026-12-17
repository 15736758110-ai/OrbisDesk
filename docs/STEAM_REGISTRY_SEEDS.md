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

A GOG install writes its seed itself ([GOG](STEAM_GOG.md)): GOG Galaxy's key for the game,
`HKLM\Software\GOG.com\Games\<product id>` (`path`, `gameID`, `productID`, `gameName`, `buildId`, `langCode` and the
play task's `exe`, `exeFile`, `workingDir`, `launchCommand`, `launchParam`), then built-in defaults for a title that
needs them (The Witcher: Enhanced Edition), then the `setRegistry` values of the game's install scripts, whose root
may be spelled `HKEY_LOCAL_MACHINE`/`HKLM` or `HKEY_CURRENT_USER`/`HKCU`. Machine values go to both `HKLM32` and
`HKLM`, user values to `HKCU`; only `string` and `dword` values are written. The seed is armed after the install and
after each update. When it is written again, it is generated anew and keeps only values OrbisDesk does not generate
(those under its "Kept from the previous seed" note, or a whole seed written by hand), and Play rebuilds it for a game
an older OrbisDesk installed.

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
```

The Half-Life section and value name above match the existing Wine prefix. The value shown is only a placeholder; do
not commit or share a real key.

Supported sections are `HKCU`, `HKLM`, `HKCU32`, and `HKLM32`. The unsuffixed hives use the 64-bit registry view;
the `32` suffix selects the 32-bit view (the view shown as `WOW6432Node` by 64-bit Windows registry editors). String
values are quoted; `\\`, `\"`, `\n`, `\r`, and `\t` are the supported
escapes. DWORD values are decimal or hexadecimal (`dword:0x2a`). The whole file is parsed before any value is written;
unsupported syntax and malformed files are rejected with a line number. The importer only creates keys and sets
values; it does not delete registry data or execute commands.

## When it runs

- A new install starts in `pending` only when the seed file exists at the install folder. An install without a seed is
  recorded as `none`.
- An update preserves the existing seed state. It never re-applies a seed that was already applied.
- An install record that predates this feature is treated as `legacy` and is not modified automatically.
- On the first launch of an armed title, `steam-open.exe` applies the entries through Wine's Win32 registry API, flushes
  the affected hives, and records `applied <id>`. Later launches still pass the applied seed to `steam-open.exe`,
  which writes back only the values the registry no longer has (`PWSTEAM registry_seed restored values=…`) and leaves
  values that are still there as the game changed them.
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
- Uninstall removes the seed and its state with the game's folder. A later clean install can seed again.

This is per-title install bookkeeping, not registry isolation. The titles still share one prefix, so a seed can affect
another title if both use the same registry key. Treat seeds as private input: they may contain CD keys or other
account-specific data. Do not commit real values, include them in screenshots, or send them in diagnostic reports.

For Half-Life GOTY, use the exact registry entry from a known-good Windows installation or prefix; do not guess the
key name or value. Validate with a clean install and seed, then relaunch the game and update it once. The CD-key prompt
should remain gone, and the update must not restore an older value over a user's later registry edit.
