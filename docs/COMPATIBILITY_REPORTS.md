# Compatibility reports and site

[English](COMPATIBILITY_REPORTS.md) | [Español](COMPATIBILITY_REPORTS-es.md)

**Status, 2026-12-05: deployed.** The site is at <https://jl-casella.github.io/OrbisDesk/>, published by GitHub
Pages from GitHub Actions. There are no accepted reports yet. The tests below pass on the host.

Players report which Windows games work on OrbisDesk and with which settings. Reports arrive as GitHub issues, a
maintainer accepts them, and a static page on GitHub Pages lists them with the version each one was tested on.
Submitting needs a GitHub account but no git.

## Submitting a report

Open a new issue with the **Compatibility report** form (`.github/ISSUE_TEMPLATE/compat-report.yml`), or use **Report a
game** on the site. OrbisDesk's [SHARE SETTINGS](#exporting-settings-share-settings) QR code opens a second form,
**Compatibility report (from the console)** (`compat-report-console.yml`), with everything filled in. It has the same
labels, but its fields are text, because GitHub fills no dropdown from a link. Both are read alike, so keep the two
forms' labels identical. The form asks for:

- The game: name, executable file name (no folder), Steam app id for Steam games, and where it comes from (`steam`,
  `gog`, `epic`, `retail-disc`, `other`).
- The result: `works`, `playable-issues`, `menus-only` or `does-not-start`.
- OrbisDesk's version (shown on the loading screen, `NN.NN`) and release label, the console model (`ps4`, `ps4-slim`,
  `ps4-pro`) and firmware.
- The settings used, with the words OrbisDesk stores:

| Setting | Where it is set | Values |
| --- | --- | --- |
| Architecture | the program | `32`, `64`, `dos`, `unknown` |
| Execution mode | winecfg → Applications → Execution mode; L3+R3 → SYSTEM → EXECUTION MODE ([pw_execution_mode.h](../platform/ps4/pw_execution_mode.h)) | `auto`, `guest`, `separate`, `exclusive`, `translator` |
| Steam launch mode | Big Picture → Triangle → Launch mode ([STEAM_BIG_PICTURE.md](STEAM_BIG_PICTURE.md)) | `direct`, `api`, `coldclient`, `compat`, `online` |
| Steam launch executable | Big Picture → EXECUTABLE | a path inside the game folder |
| DLL overrides | winecfg → Libraries (program at the left, preset and overrides at the right); L3+R3 → SYSTEM → DLL OVERRIDES (`AppDefaults\<exe>\DllOverrides`) | `dll=order`, order `native`, `builtin`, `native,builtin`, `builtin,native`, `disabled` |
| Renderer | L3+R3 → GRAPHICS → RENDERER ([OVERLAY_MENU.md](OVERLAY_MENU.md)) | `default`, `dxvk-vulkan`, `dxvk-gl`, `wined3d-vulkan`, `wined3d-gl` |
| FPS limit | L3+R3 → PERFORMANCE | `30` (default), `off`, `60`, `auto` |
| Frame generation, stretch, swap sticks, swap A/B and X/Y, right stick mouse | L3+R3 | on or off |
| Controller | L3+R3 → CONTROLS | `generic`, `x360`, `xone`, `dualsense` |
| Controller layout Steam app id | L3+R3 → CONTROLS → KEY MAPPING → STEAM APP | a number; empty for none |
| Cursor | L3+R3 → CONTROLS | `game`, `always`, `hidden` |
| Key mapping | L3+R3 → CONTROLS → KEY MAPPING | `none`, `default`, `custom` |
| Registry seed entries | `registry.seed` in the game folder | section and value name only |

- An optional comment, plain text, at most 500 characters.
- An optional gameplay video: a YouTube link (`youtube.com/watch`, `youtu.be`, `/shorts/` or `/live/`). Only the video
  id is kept, stored as `https://www.youtube.com/watch?v=<id>`; the site links to it and embeds nothing.

A registry seed entry records **where** a value goes, never the value. Some values are CD keys (Half-Life's
`HKCU\Software\Valve\Half-Life\Settings "Key"`); a line with a value is rejected.

In the console form the choices are typed: the dropdowns' words or the stored ones, in any case (`GOG`, `retail-disc`,
`Playable with issues`), and the toggles as a list of the ones that are on (`frame_gen, stretch`) or `none`.

The **OrbisDesk settings snippet** field takes a line such as
`odc1;exe=mdk.exe;bits=32;mode=translator;dll=dxgi:native,builtin;fps=30;fg=0` and overrides the matching fields. The
site's **Copy settings** button and OrbisDesk's [SHARE SETTINGS](#exporting-settings-share-settings) produce it.

## What is checked

[compat_report.py](../tools/compat_report.py) parses the issue and runs the same checks in every step:

- every choice must be one of the values above; versions `NN.NN`, firmware like `12.50`, executable names without a
  folder, DLL names and orders, at most 16 DLL overrides and 16 seed entries;
- the privacy box must be ticked;
- free text must not contain an email address, IP or MAC address, a Steam account id, a user folder path (`\Users\`,
  `/home/`), something shaped like a product key or a long token, or words such as PSN, console id or account id. The
  answer names the field, never the matched text;
- the comment must be plain text, without HTML.

The stored report keeps the issue number, not the submitter's name. The issue itself stays on GitHub as the public
trace.

## Review flow

1. **Compatibility report check** ([compat-validate.yml](../.github/workflows/compat-validate.yml)) runs when a report
   issue is opened, edited or reopened. It labels it `compat:valid` or `compat:needs-fix` and keeps one comment with the
   problems. Editing the issue checks it again.
2. A maintainer reads it and adds `compat:accepted`.
3. **Compatibility report ingest** ([compat-ingest.yml](../.github/workflows/compat-ingest.yml)) checks that the person
   who added the label has write access, validates the report again, writes
   `compat/reports/<slug>/<issue>.json` (`<slug>` is `steam-<app id>` or the executable's name), commits it to the
   `compat-data` branch, starts the site build and closes the issue. The first accepted report creates the branch.
4. **Compatibility site** ([compat-pages.yml](../.github/workflows/compat-pages.yml)) takes the page and its tools
   from `dev` and the reports from `compat-data`, tests, builds and deploys.

### Where the data lives

Accepted reports live only on `compat-data`, a branch that shares no history with the code. Nothing is committed to
`dev` and no pull request is opened, so the PR checks and the platform matrix never run for a report, and builds that
track `dev` keep their source revision. A push to `compat-data` starts no workflow at all.

To correct or remove a report, commit the change to its file on `compat-data`, then run **Compatibility site** by
hand (Actions → Compatibility site → Run workflow). The build validates every file again and fails on an invalid one,
leaving the previous page online.

The issue text never reaches a shell command: the workflows hand the event file to the Python tool.

### The compatibility board

Reports are tracked on their own public board, [OrbisDesk compatibility](https://github.com/users/jl-casella/projects/2),
apart from the development board. The board is for triage (new, checked, accepted); the site still reads the accepted
reports from `compat-data`.

- The form's `projects: ["jl-casella/2"]` adds a new report to the board only when the reporter has write access to
  it: GitHub's rule is "The person opening the issue must have write permissions for the specified projects".
- Everyone else's reports reach the board through the board's **Auto-add** workflow, filtered on
  `is:issue label:compatibility` in `jl-casella/OrbisDesk`. GitHub Free allows one auto-add workflow per project, it
  needs no token, and it does not add issues that existed before it was turned on (add those by hand). It is set in
  the board's settings, not through the API.
- Reading the board instead of `compat-data` would need a fine-grained personal access token with Projects read
  access, stored as a repository secret, and a GraphQL query in the site build. The board would then hold unvalidated
  issue text; `compat-data` keeps only reports that passed the checks. Not done.

## The site

[site/](../site/) is plain HTML, CSS and JavaScript with no external libraries.
[build-compat-site.py](../tools/build-compat-site.py) copies it, draws the app's PKG icon with [make-app-icon.py](../tools/make-app-icon.py) as `icon.png` (so no image is committed) and writes `compat.json`. The page has English and
Spanish text, search, and filters by status and source. Report text is inserted as text, never as HTML. Each game opens
its settings, taken from the newest report that works (so a regression report doesn't hide the setup that worked), and
its history by version with links to the issues.

### Covers

Each game shows a cover at its left, resolved when the site is built (`--covers steam`,
[compat_covers.py](../tools/compat_covers.py)), in this order:

1. the Steam app id a report gives (the form's **Steam app id**, or `app=` in the settings snippet);
2. else the game's name searched on Steam's store the way Big Picture searches a non-Steam game
   ([steam_nonsteam.cpp](../native/steam/steam_nonsteam.cpp)): edition words and bracketed parts dropped, only a full
   game whose store name is the same game (sequel numbers must match). When no store name is the same game, the site
   (not Big Picture) also takes a numbered title sold under a subtitle: "Max Payne 2" finds "Max Payne 2: The Fall of
   Max Payne". The name must end with its sequel number and the store name before `:` or ` - ` must be exactly that
   name, so "Half-Life" never takes "Half-Life: Blue Shift", and an exact store name always wins;
3. else the name's initials.

The page links to Steam's art (`shared.akamai.steamstatic.com`, portrait capsule then header) with no referrer, and
copies no image into the repository or the site; the footer says the art belongs to its publishers and creators. Big Picture's
Wikipedia covers are not used: those images are mostly non-free. A visitor's browser loads the art from Steam.

A game's slug is `steam-<app id>` when a report gives an app id, else its exe name (`speed2`). Two different games with
the same exe and no app id are listed apart, each with slug `<exe>-<game name>`: Need for Speed Most Wanted and
Underground 2 both run `speed2.exe` and become `speed2-need-for-speed-most-wanted` and
`speed2-need-for-speed-underground-2`. The game name decides, letters and digits only and case aside, so two reports
of one game must name it the same way. The report files keep their path (`compat/reports/speed2/`).

A name can match a remake with the same name: Need for Speed Most Wanted (2005, `speed2.exe`) finds the 2012 game.
`compat/covers.json` on `compat-data` corrects a game by its slug, one entry per game; a game split from another with
the same exe answers to its own slug only:

```json
{
  "speed2-need-for-speed-most-wanted": "https://cdn2.steamgriddb.com/grid/<file>.png",
  "mdk": 38450,
  "somegame": "none"
}
```

- an image URL, for a game Steam does not sell: `https://` only, on `cdn2.steamgriddb.com` (SteamGridDB) or one of
  Steam's art hosts (`shared.akamai.steamstatic.com`, `cdn.akamai.steamstatic.com`, `cdn.cloudflare.steamstatic.com`,
  `steamcdn-a.akamaihd.net`), a path of letters, digits and `/_.-` ending in `.jpg`, `.jpeg`, `.png` or `.webp`, no
  port, user or `..`, and no query other than Steam's `?t=<digits>`. It is linked like Steam's art, never copied, and
  needs no Steam lookup;
- a Steam app id: that app's art;
- `"none"`: the initials.

Anything else fails the build with the slug and the allowed forms, leaving the previous page online. The page checks
an image URL against the same pattern before loading it.

### Your version

Every report records the version it was tested on. The visitor chooses **Your version** (by default the latest public
release; the page remembers the choice in the browser), and each game shows a verdict:

| Reports, ordered by version | Verdict |
| --- | --- |
| Newest report is on your version and works | Tested on your version |
| Newest report is older than your version and works | Works since the first version of its working run |
| Works on your version, and on every newer one reported | Works on your version |
| Works only on versions newer than yours | Update to the first public release that works, or later |
| Works only on a newer development build | Works on development build X; not in a release yet |
| Works on your version, fails on a newer one | Don't update: regression in X |
| Works on a newer public release, fails on a later one | Update to X; regression in Y |
| Newest report at or below your version fails, an older one worked | Regression in X; worked on Y |
| No report works | No working version reported |
| Nothing reported at or below your version, nothing newer works | No report for your version |

"Works" counts `works` and `playable-issues`. When a game's newest report is older than the latest public release, the
row also says it was not retested on that release.

**Public releases and development builds.** The site build reads the public versions from the
`orbisdesk-NN.NN-<sha>` release tags (on 2026-12-05: 04.30, 04.37, 04.42). Local and hardware test builds use their own
numbering (for example 05.73), so the page never asks a visitor to update to a version that is not a public release,
and marks such versions as development builds in the selector. Versions are still compared as numbers, so a report on
a development build counts as newer than every lower public release.

## Exporting settings: SHARE SETTINGS

**Status, 2026-12-05: implemented, tested on the host only; not built into a package and not tried on a console.
2026-12-17: the whole report (the console form), also host-tested only.**

L3+R3 → SYSTEM → **SHARE SETTINGS** shows the selected EXE profile's settings as a QR code of the console form, and
writes the same text to `C:\orbis\compat\<exe>.txt`. The player chooses the result on the screen (left and right),
then scans the code with a phone: the form opens with every field the console knows filled in. Only the privacy box
is left to tick, plus the game's name when OrbisDesk does not know it. See [the overlay menu](OVERLAY_MENU.md#share-settings)
for the screen.

- **What it contains:** the result chosen on the screen. The game's name and source when Big Picture started it, and
  otherwise the source from the folder the program started from: Steam's library is `Steam`,
  `/data/orbisdesk/gog-games` is `GOG`, `/data/orbisdesk/epic-games` (or `Epic Games` on a USB drive) is `Epic`, anything else `Other`; Big Picture names an Epic game itself. A Steam game's app id and launch
  mode, and the executable inside its folder when the user chose one. The console model (`PS4 Pro` on a Pro, else
  `PS4`; a Slim is not told apart) and firmware. The EXE name (left out when the form would refuse it), the
  architecture the overlay knows, the execution mode, the DLL overrides, the renderer (32-bit programs), FPS limit,
  frame generation, stretch, controller, the controller layout's Steam app id, cursor, the stick and button swaps,
  right stick mouse, whether a key mapping file exists (`custom` or `none`), and the version and release. The snippet
  field holds only `odc1`, which marks the report as exported.
- **Where the registry values come from:** Explorer's registry worker, the one RENDERER uses, reads the execution mode
  as winecfg does (a per-path profile under `HKCU\Software\OrbisDesk\Execution` whose path ends in the EXE name, then
  `AppDefaults\<exe>\OrbisExecutionMode`, then `OrbisRunsAlone`) and the values of `AppDefaults\<exe>\DllOverrides`.
  Per-program `d3d8` and `d3d9` overrides are included alongside the separate RENDERER choice. Two paths with the same
  EXE name and different modes give no mode. With no answer within three seconds, the screen and file say the mode
  and DLL overrides were not read.
- **What it never contains:** paths, registry seed values, account names, tokens, IP addresses or console ids.
- **The QR code:** OrbisDesk's own encoder ([hw_qr.h](../native/hw_qr.h)), byte mode, level M (L when M does not
  fit), up to version 20 (858 bytes at level L). A full report is about 350 to 600 bytes. A link that does not fit
  leaves out the DLL overrides (`TOO LONG FOR A QR CODE: USE THE FILE`), then falls back to a QR code of the snippet
  alone; the file always has the whole link and the snippet.
- **Steam titles:** the app id and launch mode are known while a game Big Picture started runs; a game started
  otherwise leaves them to the form.

## Enabling it (maintainer, once)

- Settings → Pages → Source: **GitHub Actions**.
- The ingest workflow pushes to `compat-data` with the workflow token. If that branch is ever protected, allow
  GitHub Actions to push to it.
- The labels `compatibility`, `compat:valid`, `compat:needs-fix` and `compat:accepted` must exist: GitHub only applies
  a template's labels that already exist, and the check runs only on issues labelled `compatibility` (created
  2026-12-05).
- On the [compatibility board](https://github.com/users/jl-casella/projects/2): Workflows → **Auto-add to project** →
  repository `jl-casella/OrbisDesk`, filter `is:issue label:compatibility`, then turn it on.

## Tests

```sh
python3 tests/test_compat_report.py
python3 tests/test_compat_covers.py
python3 -m unittest tools/ci/test_pr_scope.py
```

They cover form parsing (including GitHub's code-block rendering of text areas), the snippet, every rejection, the
privacy patterns, and the site build with releases and an invalid file. The verdict logic in `site/app.js` was checked
in a browser with sample data that was not committed. The ingest workflow's branch step was run against a local bare
repository: the first report creates `compat-data`, the next one adds to it, and accepting the same report again
commits nothing. A pull request that only changes the site's own files on `dev` skips the platform matrix
([pr_scope.py](../tools/ci/pr_scope.py)).
