# The L3+R3 overlay menu (04.31)

[English](OVERLAY_MENU.md) | [Español](OVERLAY_MENU-es.md)

Pressing L3 and R3 together opens OrbisDesk's menu over the running program. The program keeps running, and the pad drives only the menu until it closes. From 04.31 the menu is laid out as a quick access menu: a rail of section icons on the left and the selected section's settings on the right, changed in place.

The code is `native/hw_overlay.c` (`draw_panel`, `panel_input`), with the profile selector in `native/hw_overlay_profiles.inc.c`. Existing setting keys remain compatible.

## Executable profiles (04.57)

Every section has a selectable EXE header. Move up from the first item, or up from PERFORMANCE on the rail, and press X on the name. A scrollable native list shows recent launches, including closed/crashed programs, plus saved overlay profiles. File Manager (`wfm.exe`), Explorer and internal service/host executables are excluded; names are deduplicated without case sensitivity. There is no file browser.

**Add EXE** opens a local on-screen name field: enter a basename such as `hl2.exe`, not a path, and press OPTIONS or Enter. This keyboard sends no keys to the running application. Circle returns to the list; L1/R1 move the caret, Square deletes, L2 toggles Shift and R2 changes symbols.

The editor initially selects the current runtime program, or the latest eligible name when the desktop is in front. Its target stays fixed until another profile is chosen or the menu is reopened, even if a program starts or exits. RUNNING reflects launch/exit tracking, not independent foreground-window detection. Wine's background service and device hosts (`services.exe`, `winedevice.exe`, `plugplay.exe`, `rpcss.exe`, `svchost.exe`, `wineboot.exe`, `winemenubuilder.exe`, `conhost.exe`) are not tracked: a change of CONTROLLER restarts the pad device and starts `services.exe`, which must not take over the game's live settings (ALPHA-4 04.44, GTA III). History retains 128 names and their known architecture as `profile.<exe>=0|32|64` in `overlay.ini`, separately from 64 preference slots; saved preferences also appear after history eviction. Pre-feature launches need an existing saved overlay preference or manual name entry. Registry-only AppDefaults are not enumerated.

FPS, frame generation, stretch, cursor, controller type and key mapping edit the selected EXE. Saves apply immediately only when it owns the runtime's current settings; another profile applies on its next start without changing live settings or input. The footer labels this scope. Renderer always applies on next start, through the existing desktop Wine AppDefaults bridge; a known 64-bit EXE retains the 32-bit-only restriction after restart. An in-flight renderer request prevents switching profiles until completion/timeout and survives the program closing. Failed preference saves retain previous values in memory and on disk. Key mappings are saved atomically.

Statistics, session mouse emulation, the ordinary keyboard and Close Program still act on the current session/window, independently of the selected profile; language remains global. To compare Portal renderers, select/add `hl2.exe`, save GRAPHICS → RENDERER → WINED3D + OPENGL, then relaunch the game. This does not establish the crash's cause.

Validation: host tests exercise the actual overlay's isolation, persistence, failed saves, offline renderer replies during guest exit, internal filtering, architecture retention, navigation, local name keyboard and inactive key mapping. Previews in every overlay language use the real native drawing functions, and PS4 compilation passes. Physical interaction and Portal compatibility remain pending console testing.

### Renderer startup and recovery (04.58)

The 04.57 hardware run exposed a startup dependency: the registry consumer started only with the first guest attempt, leaving a desktop-only GET on READING indefinitely. Explorer now starts an independent registry worker during desktop initialization. It uses the existing native request protocol and Wine AppDefaults read/write rules; the native taken gate permits only one consumer, including when the older game closer is running too. No game must be launched to initialize it.

All GET and SET requests now have a three-second deadline, including a GET no worker took. A failed read shows **NO RESPONSE; X: RETRY** instead of a default renderer value; X retries the read. Readback errors are visible and a successful retry restores editing. A failed SET keeps the existing save-error message; it does not claim success. Host tests cover untaken/taken timeouts, retry, error replies, one-consumer routing and the worker parser. The Explorer PE and native overlay compile; physical validation of this fix is pending.

### Controller swaps

CONTROLS adds two independent toggles, off by default and saved per selected EXE: **SWAP STICKS** (`swapsticks.<exe>=on`) exchanges both axes of the left/right sticks and L3/R3; **SWAP A/B AND X/Y** (`swapbuttons.<exe>=on`) exchanges Cross/Circle and Square/Triangle. Swapping sticks moves an existing left-stick mouse function to the physical right stick and vice versa, without rewriting the key profile.

**RIGHT STICK MOUSE** (05.22) replaces the session-wide MOUSE toggle. It is off by default and saved per EXE as `rstickmouse.<exe>=on`. When on, the right stick moves the mouse, as relative motion, also in game mode, which overrides the game's use of that stick: XInput, DirectInput and the DualSense report see it centred, while R3 stays a button. Without it, a game that reads XInput (game mode, for example GTA III) gets no stick pointer, and only the touchpad moves the mouse. The touchpad stays a mouse either way. With SWAP STICKS also on, the swap is applied first, so each stick keeps the role it was given: the physical left stick is the mouse and the physical right stick is the game's left stick.

Both use the same live-versus-next-start scope as the other profile settings. Input is remapped once, after the native overlay and Steam menus read the physical pad and before publishing gamepad state or generating mouse/key events. XInput, the HID/DualSense paths and key/mouse profiles therefore share the same logical layout. The overlay's confirmation/back buttons and its navigation remain unchanged; USB keyboard/mouse are unaffected. No polling-time configuration file reads are added. Host tests cover all face/click combinations, axis directions, both toggles together, persistence, rollback and inactive-profile isolation; console behavior remains to be tested.

## Layout

- **Rail.** One icon per section: PERFORMANCE (lightning bolt), GRAPHICS (monitor), CONTROLS (gamepad), SYSTEM (gear). EXIT is the power icon at the rail's foot, in red. The selected section has an accent bar on its left.
- **Section.**
  - The section's title, and `ORBISDESK L3+R3` on the right.
  - Every section shows the selectable `EXE PROFILE` header described above, with the editing target and a RUNNING/CLOSED badge.
  - Then the items, each in one of three forms:
    - a toggle: on or off, the knob right and the track in the accent colour when on;
    - a slider of steps for a choice. The step in effect is named in the accent colour, and the knob sits on the pending step. The pending value's full name is at the right of the item's name, in the accent colour while it differs from the value in effect;
    - an action, with `>` at the right.
- **Band at the bottom**, as on the native Steam client's pages (`native/steam/steam_ui.c`):
  - an accent rule;
  - the selected item's help (on the rail, the section's first item's);
  - the buttons on the last line, in the Steam client's form (`X: SAVE     O: BACK`).

The colours are the Steam client's: page `#1b2838`, band `#171a21`, highlight `#2a475e`, accent `#66c0f4`. The panel is 540 of the output's 1280 pixels.

## Sections and items

| Section | Item | Form | Saved |
| --- | --- | --- | --- |
| PERFORMANCE | FPS LIMIT: off, 30, 60, auto | slider | per program, `fpslimit.<exe>=` |
| | FRAME GEN | toggle | per program, `framegen.<exe>=on` |
| | STATISTICS: the own readout, or MangoHud's key | toggle, or `MANGOHUD` | not saved |
| GRAPHICS | STRETCH | toggle | per program, `stretch.<exe>=on` |
| | RENDERER: DXVK or wined3d, Vulkan or OpenGL | slider | per 32-bit program, Wine's registry (from its next start) |
| | RESOLUTION: 960x540, the desktop's (default), 1920x1080, the display mode the game starts at ([scaling](SCALING.md#resolution)) | slider | per program, `resolution.<exe>=`, next start |
| | SCALING: sharp (nearest, as before), smooth (bilinear), FSR, FSR+ ([scaling](SCALING.md)) | slider | per program, `scaler.<exe>=` |
| | DXVK VERSION: 2.7.1 (default), 3.1.1 (experimental), 2.7.1 ASYNC or 3.1.1 ASYNC | dropdown | per program, `dxvk.<exe>=`, next start |
| CONTROLS | CONTROLLER: generic, Xbox 360, Xbox One, DualSense | slider | per program, `pad.<exe>=` |
| | SWAP STICKS | toggle | per program, `swapsticks.<exe>=on` |
| | SWAP A/B AND X/Y | toggle | per program, `swapbuttons.<exe>=on` |
| | RIGHT STICK MOUSE (05.22) | toggle, off by default | per program, `rstickmouse.<exe>=on` |
| | CURSOR: game, always, hidden | slider | per program, `cursor.<exe>=` |
| | KEY MAPPING (04.36) | action: a screen of the pad's buttons and their keys | per program, `C:\orbis\padmaps\<exe>.ini` |
| | KEYBOARD | action: the on-screen keyboard | no |
| SYSTEM | EXECUTION MODE: automatic, inside the desktop, separate processes, exclusive, exclusive x86 | slider | per program, Wine's registry, as winecfg (from its next start) |
| | DLL OVERRIDES: a preset and each DLL as Wine or native | action: a screen of the program's DLLs | per program, `AppDefaults\<exe>\DllOverrides`, as winecfg (from its next start) |
| | SNAP TO DIALOG BUTTON: when a message box or dialog opens, the cursor jumps to its default button (OK, Yes; else the first button) and a modal one puts it back when it closes, if it is still over the dialog. On by default, for all programs, over a program's own SPI_SETSNAPTODEFBUTTON; read when each dialog opens (#215) | toggle | `snaptobutton=off` (on writes no line) |
| | PS4 PRO MODE: on a PS4 Pro, games and programs use the full Pro GPU (4 shader engines, 36 CUs); off, 2 engines as on a base PS4, while the console stays in Neo mode. On by default on a Pro; greyed out and off on a base PS4. Read when each program's Vulkan device is created ([PS4 Pro mode](PS4_PRO_NEO.md)) (#354) | toggle | `ps4pro=off` (on writes no line) |
| | SHARE SETTINGS | action: a QR code of the selected profile's settings for a compatibility report | `C:\orbis\compat\<exe>.txt` (read only) |
| | LANGUAGE: Spanish, English, Portuguese, French, German, Italian, Turkish, at the foot of the section | slider | `lang=` |
| STEAM (05.83) | LAUNCH MODE: direct, Steam API emulator, full emulation, ColdClient + SteamStub, Valve Steam (Online) | slider | per Steam game, its folder's `.orbisdesk-launch-mode.txt`, written by the Steam client when the game closes |
| | STEAM BIG PICTURE (05.86: only here) | action | no |
| EXIT | CLOSE THE PROGRAM (BACK TO THE DESKTOP for a program that runs alone) | action | no |

The alternate DXVK builds are selected before the root Wine process loads its graphics DLLs, so they apply only to a
game that runs alone (**Exclusive**); the shared desktop keeps 2.7.1. Choosing an alternate saves the game's execution
mode and switches it to Exclusive; choosing 2.7.1 again restores the saved mode (`dxvkmode.<exe>=` in `overlay.ini`).
Moving from one alternate to another leaves the mode as it is. The ASYNC choices are dxvk-gplasync, started with
`DXVK_ASYNC=1`: a pipeline that is not compiled yet is skipped for that draw instead of stalling the frame. The loader
records `PWDXVK selected=<version>`.

A program that a game running alone starts, and that is set to run in a separate process (for example
`gta4Browser.exe`), starts as its own process instead of replacing the game (`PWSEP alone_started`).

On a PS4 Pro (12.50), GTA IV started with each choice and frame generation produced frames with all four. 2.7.1 kept
the steadiest frame times; 3.1.1 and both ASYNC builds were not faster. With 06.37 the alternates load MangoHud's layer
so its FPS row reads FG; that build has not been tested on the console yet.

`overlay.ini`, `padtype.txt` and the registry values are written exactly as before. Existing files need no change.

GRAPHICS's item is now called RENDERER, so that it does not repeat the section's name; its messages say RENDERER as well. CONFIG is now SYSTEM → LANGUAGE. From 05.81 LANGUAGE sits at the foot of SYSTEM, after an empty gap, and STEAM BIG PICTURE moved from SYSTEM to EXIT, under CLOSE THE PROGRAM. From 05.86 STEAM BIG PICTURE is only in
STEAM, under LAUNCH MODE, and no longer in EXIT. In 05.84 and 05.85 it was in neither section.

RENDERER only applies to 32-bit programs, so it is greyed out for a 64-bit one:

- It shows `32-BIT ONLY`, with no slider. The buttons line is `O: BACK`, and X only shows the toast `RENDERER: 32-BIT PROGRAMS ONLY`.
- How the menu knows a program's world: kernelbase's guest launch reports each program through xinput's Unix library. A 64-bit guest calls through its 64-bit table and a 32-bit guest through the WoW64 one (`tools/build-xinput-hw.py`). The overlay keeps the answer for the last 16 programs and logs `PWOVERLAY program <exe> bits=64|32`.
- A program whose world is not known keeps RENDERER enabled, as before.

## Languages

SYSTEM → LANGUAGE offers Spanish (`lang=es`), English (`en`), Portuguese (`pt`, Brazilian wording), French (`fr`),
German (`de`), Italian (`it`) and Turkish (`tr`). It applies at once and is saved in `C:\orbis\overlay.ini`; without a `lang=` line
the menu is in English. The item's value shows the full name of the pending language (`ESPAÑOL`, `PORTUGUÊS`,
`FRANÇAIS`...), and the slider under it shows one short code per position: `ES EN PT FR DE IT TR`.

OrbisDesk's own desktop dialogs, the ones that ask before it restarts to run a program alone or say a program is
already open (`tools/build-guest-hw.py`), follow the same setting in all seven languages; with no `lang=` line
they are in English. They read `overlay.ini` each time one opens.

Every text of the menu, the button names of KEY MAPPING and the statistics' `OUTPUT` label come from one table per
language. The 5×7 font draws the accented letters these languages need as a base letter plus a mark: acute, grave,
circumflex, tilde and diaeresis above the letter, and the cedilla (`Ç`, `ç`) below the baseline. German `ß` has its
own glyph; capitals write it `SS`. Turkish adds `Ğ ğ` (breve), `İ` (dot), `Ş ş` (cedilla) and the dotless `ı`. Each translation keeps every string within the longer of its Spanish and English
versions, and each toast within its 47-byte buffer, so the existing layouts fit.

## Navigation

| Where | Up / down | Right | Left | X | O |
| --- | --- | --- | --- | --- | --- |
| Rail | the section (EXIT included, wrapping) | enter the section | — | enter the section | close the menu |
| Section, a choice | the item (wrapping) | the next value (stops at the last) | the previous value (stops at the first) | save the pending value | back to the rail |
| Section, a toggle or an action | the item | — | back to the rail | turn it, or do it | back to the rail |

- A choice is only saved with X, as before.
- Leaving its item, the section or the menu puts the pending value back to the value in effect.
- The menu opens on the rail, at PERFORMANCE. From 04.36 it always does: 04.31 reopened it at the section used last, which after closing a game was nearly always EXIT.
- L3+R3 closes it from anywhere.
- The keyboard and its buttons are unchanged. O on the keyboard still closes the whole menu.

EXIT takes two presses: X on the rail enters the section, then X on CLOSE THE PROGRAM closes it. The help explains that the program is not asked and unsaved work is lost.

## EXECUTION MODE and DLL OVERRIDES

SYSTEM → EXECUTION MODE and SYSTEM → DLL OVERRIDES change, for the selected EXE profile, the same settings as winecfg:
Applications → Execution mode, and Libraries. They take effect at the program's next start, so the band says
`SELECTED PROFILE: NEXT START`. Explorer's registry worker, the one RENDERER and SHARE SETTINGS use, reads and writes
them; while it answers the items say `READING...`, and when it does not answer in 3 seconds, `NO RESPONSE; X: RETRY`.
From 05.84 a program that runs alone (a PS4 Home tile, a 32-bit program relaunched alone) answers too: it has no
Explorer, so ntdll loads `pwregworker.dll` at its start, the same worker built for both architectures
(`native/pwregworker.c`, `tools/build-pwregworker.py`, `platform/ps4/pw_regworker_start.inc.c`). In 05.83 Titan
Quest alone (32-bit) showed `NO RESPONSE`.

- **The program's path.** When the program started in this session, the menu passes its full path, and the worker
  keeps it under `HKCU\Software\OrbisDesk\Programs\<exe>`. Otherwise the worker uses the kept path, or the one
  execution profile whose path ends in that name. Without a path only the name is used: the mode goes to
  `AppDefaults\<exe>`, and DLL OVERRIDES lists only the program's existing overrides.
- **EXECUTION MODE** writes `OrbisExecutionMode` under `AppDefaults\<exe>`, the `Mode` of every execution profile
  whose path ends in that name, and the profile of the program's path. Automatic and inside the desktop are refused
  (`MODE: ITS DLLS NEED SEPARATE PROCESSES`) while the program has DLL overrides that the shared desktop cannot honor,
  as in winecfg.
- **DLL OVERRIDES** is an action. Its value is the preset the overrides match (`HARDWARE DIRECTDRAW`), or `CUSTOM`
  followed by the native DLLs when they fit (`CUSTOM: DDRAW DINPUT`). X opens a screen over the whole output, in the
  style of SHARE SETTINGS, that reads the program again:
  - a **PRESET** row: left and right step through the presets the program can use and fill the whole list at once;
    a list that matches none shows `CUSTOM`. An arrow shows only toward a preset there is; a program that uses no DLL
    with a preset only has `WINE DEFAULTS`, with no arrows and `O: BACK` alone (05.82). The presets are Wine's defaults and those whose API the program (its EXE
    or a DLL beside it) imports and whose replacement DLLs are installed: DXVK D3D11, VKD3D-Proton D3D12, hardware
    DirectDraw, OrbisDesk DirectInput, the native OpenGL provider and the game's own DInput8 first
    ([the list winecfg uses](../platform/ps4/pw_dll_presets.h));
  - **known games** (05.88, issue 216): presets for games whose working settings are known, each with its EXE name,
    its DLLs and its execution mode ([the table](../platform/ps4/pw_dll_preset_table.h)): Titan Quest (`TQ.exe`,
    `dxgi` native, Exclusive) and MDK (`MDKD3D.EXE`, `dxgi` native, Exclusive x86). The program's own known game comes
    right after `WINE DEFAULTS`, named `TITAN QUEST (KNOWN)`, with a line under PRESET that says which mode it picks;
    the other known games come last, for an EXE with another name. Picking one also picks its mode: the execution mode
    line shows it, and X saves the list and the mode together (the registry worker writes the mode first). TQ's and
    MDK's presets have the same DLLs; the one picked on the screen is the one shown, else the program's own. These are
    the same values a new install seeds into `user.reg` (`tools/build-wine-hardware.py` checks them against the table);
  - X on the PRESET row, with nothing changed, opens the **preset list**: the known games first (the program's own
    marked `(RECOMMENDED)`), then `WINE DEFAULTS` and the presets its imports allow, then `CUSTOM` (the current list).
    X applies one, O goes back; nothing is saved until X on the DLL screen;
  - one row per DLL of those presets, then the program's other overrides (at most 12), each `WINE` (no override) or
    `NATIVE` (`native,builtin`, or the native-first order already saved). An order winecfg left that is neither,
    such as `builtin`, is kept as a third choice. A `*` marks a DLL that differs from what is saved;
  - **+ ADD DLL** (05.83), while the list has room: X opens a list of the DLLs the EXE imports and those beside it of
    its architecture that are not rows yet, then `TYPE A NAME...`, which opens the on-screen keyboard (OPTIONS adds;
    `.dll` is optional). The new row enters as `NATIVE` and the list's X saves it, as with winecfg's
    "New override for library". D3D8 and D3D9 are refused there: they belong to RENDERER. From 05.84
    `TYPE A NAME...` comes first, and after the EXE's own suggestions the list offers, dimmed, what winecfg's combo
    offers (the DLLs in Wine's builtin folder, `wine/lib/wine/<arch>-windows`) and the prefix's system DLLs of the
    program's architecture (`system32`, `syswow64`), filtered as winecfg filters them (no `wine*`, no 16-bit ones, none
    of its builtin-only list); left and right turn a page. On the keyboard the line under the name lists the matches,
    and R1 at the end of the name completes it to the first one. In 05.83 Titan Quest got no suggestion at all while
    winecfg listed 17;
  - the execution mode, and whether it honors the chosen overrides.

  D3D8 and D3D9 stay with RENDERER: they are not listed, and saving keeps their overrides. X saves the whole list
  (only when something changed) and goes back to SYSTEM; O discards it. Up and down move between the rows.
- **Separate processes.** Overrides that the shared desktop cannot honor switch an automatic or desktop program to
  separate processes when saved, as winecfg does; an exclusive one stays exclusive only when its restart honors every
  override. The screen says so before X (`EXCLUSIVE X86 DOES NOT HONOR THESE OVERRIDES: SAVING SWITCHES THE EXE TO
  SEPARATE PROCESSES.`), and the toast after it (`OVERRIDES SAVED. MODE: SEPARATE PROCESSES`).
  Since 05.83 winecfg writes that mode to the registry when its Libraries list changes, as it does the list itself;
  before, it waited for OK or Apply, and Cancel left the overrides saved with the old mode.
- **Known games in winecfg (05.88).** winecfg's Libraries → Preset lists the same known games: the program's own as
  `Titan Quest (TQ.exe), recommended` right after Wine defaults, the others last as `Known game: MDK (MDKD3D.EXE)`.
  Choosing one writes its execution mode first and then its overrides, both to the registry at once, and the note
  under the list says so (`Known preset for Titan Quest (TQ.exe). It also sets Applications > Execution mode to
  exclusive.`).

## STEAM (05.83)

A section between SYSTEM and EXIT, its icon a play sign in a ring. **LAUNCH MODE** is the mode Triangle chooses on the
game's page in Big Picture ([launch modes](STEAM_BIG_PICTURE.md#launch-modes)), for a game of the Steam library that
is running, whether Big Picture, its Desktop shortcut or its PS4 Home tile started it. Big Picture gives the overlay the game's mode, the recommended one and those it
cannot use when Play starts the game (`pw_hw_steam_modes`); left and right skip the ones it cannot use. X keeps the
choice; nothing in the game's folder changes while the game runs, since its Steam files may be in use. When the game
closes, Big Picture takes the choice (`pw_hw_steam_mode_take`) and applies it with the code Triangle uses
(`ApplyLaunchMode`: the emulator restored or installed, ColdClient's state and profile, the mode file, the launch plan
and the shortcuts), so the game's folder stays the only record of the mode. Choosing the mode in effect again drops
the kept choice. The band explains the mode under the cursor and whether it is recommended.

From 05.84 a game its tile or shortcut started counts too. The Steam client writes `<app>.modes` beside each
installed game's launch plan (`Z:\orbisdesk\steam\launch`): the game's name, its modes as Triangle offers them, and
its executables. The overlay finds the game by the program that opens (not when two games share that name). X writes
the choice to `<app>.next`; it is applied, with the same code, when that program closes (the Steam client closed:
`pw_hw_steam_apply_pending`, its screens only logged), when the game's tile is selected, or at Play in Big Picture,
whichever comes first.

From 05.86 the tab follows the program shown in EXE PROFILE, not whichever game is running. When that program is the
running Steam game, the tab works as above. When it is another program, the tab looks for an installed game of the
library whose `<app>.modes` lists that program. A program of no game (speed2.exe while Balatro ran) shows `--`. Before,
it showed the running game's modes. A game that is closed (Balatro's profile while its Big Picture page is open)
offers its modes from the same file, with any choice kept in `<app>.next`. X writes that file, and the Steam client
applies it at once when it is closed. Otherwise the game's next start applies it: Play in Big Picture or its tile.

In 05.86, with Big Picture open on the game's page, the page kept the mode in effect while the overlay showed the
choice waiting in `<app>.next`. From 05.87 the game page takes that choice within a second, while none of the game's
programs runs, and the overlay wakes it (`steam_ui_poke`). A choice made with Triangle drops an older `<app>.next`,
so the next Play does not put the overlay's choice back. Log: `PWSTEAM launch_mode overlay page app=... applied=...`.

Without a game of the Steam library (a non-Steam program in EXE PROFILE) the item shows `--` and only `O: BACK`. The log has
`PWOVERLAY steam mode app=… next=… now=… live=…`, `PWOVERLAY steam found app=…`, `PWOVERLAY steam pending app=… applied=…`,
`PWOVERLAY steam mode taken app=… mode=…`, `PWSTEAM launch_mode overlay app=… mode=… applied=…` and
`PWSTEAM launch_mode pending app=… mode=… applied=…`.

## SHARE SETTINGS

SYSTEM → SHARE SETTINGS (X) opens a screen over the whole output for the selected EXE profile, as KEY MAPPING does.
It asks Explorer's registry worker for the execution mode and DLL overrides, waits up to three seconds
(`READING THE REGISTRY...`), then shows:

- at the left, a QR code on white of the console's compatibility report form with every field filled in
  ([compatibility reports](COMPATIBILITY_REPORTS.md#exporting-settings-share-settings));
- at the right, RESULT, the one choice on the screen (`NOT CHOSEN` until left or right picks WORKS, PLAYABLE WITH
  ISSUES, MENUS ONLY or DOESN'T START; kept for the program until another is shared), then the values it holds: game,
  source, console (model and firmware), version, architecture, execution mode, renderer, FPS limit, frame generation,
  stretch, controller, Steam layout app, cursor, the swaps, right stick mouse, key mapping and the DLL overrides, then
  where the text file was saved, `C:\orbis\compat\<exe>.txt`.

While a game that Steam Big Picture started is running, Big Picture hands the overlay its program, name and source
(`pw_hw_share_game`), plus a Steam game's app id and launch mode (`pw_hw_share_steam`); it clears them when the game
ends. They go only into that program's report. Without them the source comes from the folder the program started
from. The model comes from the launcher's PS4 Pro check (`pw_neo_pro`) and the firmware from
`sceKernelGetSystemSwVersion` (`pw_hw_firmware`, native/wine_hardware.c).

Left and right change RESULT and rebuild the code and the file at once; X reads everything again and rewrites the file;
O goes back to SYSTEM. It only reads settings, so the band says
`SELECTED PROFILE: READ ONLY`. Without a registry answer the screen says so and leaves the mode and DLL overrides out.
The registry exchange is `<overlay-share-poll>` / `<overlay-share-result>` (native/hw_pad.c,
platform/ps4/pw_overlay_registry_guest.inc.c); the snippet, link and file text are built by
[hw_share.h](../native/hw_share.h). Log: `PWOVERLAY share exe=… registry=0|1 mode=… dlls=… render=… source=…
status=<-1..3> game=0|1 layout=<app> url=… qr=<version> saved=0|1`.

Validation: `tests/test_overlay_share_host.py` drives the real overlay on the host (the item, one request, its
answer, a wrong or late answer, the timeout, the file, the result picker, a game Big Picture started, a 64-bit
profile, no profile), decodes the QR code with an independent reader, and submits the link's fields as the console
form would to `tools/compat_report.py`. Not yet built into a package or tried on a
console.

## KEY MAPPING (04.36)

CONTROLS → KEY MAPPING gives each button and stick direction a keyboard key or mouse click for the selected EXE profile. It is for games that read only the keyboard and mouse. X opens a screen over the whole output, even with that program closed; first select/add an EXE when no editing target exists.

**What it edits.** The pad's key profile for that program, `C:\orbis\padmaps\<exe>.ini`, which `native/hw_pad.c` already reads at the program's start (W181, W213). The screen writes `source = key` lines and keeps every other line as it is: comments, `stick = mouse`, `rstick = mouse` and the `rstick_speed` / `rstick_deadzone` values.

- **Saving.** OPTIONS writes the file atomically. If the selected EXE owns the runtime's current input, the pad thread reloads it at its next read (`pw_hw_pad_profile_reload`); other profiles apply on their next start.
- **A file with no key line left is removed.** The pad then works as with no profile.
- **A new file** starts with a comment that names the program and this screen.

**Shared launchers (issue 386).** Many games run through one EXE: every GOG DOS game is `DOSBOX\DOSBox.exe`. For such a launcher, the map is kept per install, as `C:\orbis\padmaps\<exe>@<install>.ini`. The shared launchers are `DOSBox.exe`, `dosbox-x.exe` and `scummvm.exe` (built into `native/hw_install_key.h`), and any EXE started from a second game folder: the pad notes the first folder an EXE runs from in `C:\orbis\launchers.txt` (`<exe> <folder hash>`), and a second one adds `<exe> shared`. `C:\windows\` doesn't count. The install's name:

| The program's path | Install |
| --- | --- |
| `Z:\orbisdesk\gog-games\<product id>\…` | `gog-<product id>` |
| `Z:\orbisdesk\epic-games\<folder>\…`, `<drive>:\Epic Games\<folder>\…` | `epic-<folder>`, lower case |
| anything else | 8 hex digits of the game folder's path; a launcher's own subfolder (`DOSBOX\`) counts as its parent |

- An install without its own map uses the launcher's (`DOSBox.exe.ini`), so existing maps keep working.
- KEY MAPPING opens the install's map, or the launcher's when it has none, and OPTIONS saves the install's own. A saved install map with no key lines stays as a file, so the launcher's map doesn't apply to that install.
- The title names the install: a GOG game's own name (`goggame-<id>.info`), else the game's folder, e.g. `PROGRAM: DOSBox.exe (Duke Nukem 3D)`.
- A game's own `<stem>.padmap.ini` is copied to the install's name.
- The Steam layout files (`C:\orbis\steam-layouts\`) follow the same rule: the install's `.app` and `.vdf`, else the launcher's.
- Every other program keeps its EXE name.
- **The overlay's own settings are per install too.** FPS LIMIT, frame generation, cursor, stretch, scaler, CONTROL, the stick and button swaps and RIGHT STICK MOUSE are kept as `<setting>.<exe>@<install>` in `C:\orbis\overlay.ini`. An install without them uses the launcher's (`<setting>.<exe>`). The first one saved for an install copies the launcher's, then changes that one.
- **What Wine reads by the EXE's name stays the launcher's:** DXVK, RESOLUTION, the CPU profile, the renderer, EXECUTION MODE and DLL OVERRIDES. For an install, these rows edit the launcher's values.
- EXE PROFILE lists an install as its EXE, with the install on the line below (e.g. `DOSBox.exe`, then `RUNNING  32-bit  Duke Nukem 3D`). The panel shows it the same way.

**STEAM APP.** L1 edits the Steam app id whose layouts R1 and Play ask for. While editing, SQUARE clears the id shown, with the layout Steam gave for it: the install's own, else the launcher's. The Steam client wrote those files, so it removes them (the console's FTP server can't). Play then uses the game's own app id, or the one its name finds.

**The screen.**

- **Left:** a DualShock 4 is drawn: L1/L2/R1/R2, the d-pad, the four face buttons, SHARE, OPTIONS, the touchpad, both sticks and the PS button.
  - Each button is light grey when it has a key and dim when it has none.
  - The chosen row is lit in the accent colour.
- **Right:** every button and direction is listed, with its key at the right:
  - CROSS, CIRCLE, SQUARE, TRIANGLE;
  - D-PAD UP, DOWN, LEFT and RIGHT;
  - L1, R1, L2, R2, L3, R3;
  - LEFT STICK UP, DOWN, LEFT and RIGHT;
  - RIGHT STICK UP, DOWN, LEFT and RIGHT;
  - OPTIONS, TOUCHPAD CLICK, SHARE.
- **The line between them.** A line joins the chosen row to its place on the picture, as the controller pages of PC games' settings do.
- **The value at the right of a row** is one of:
  - its key, in the accent colour while it differs from the saved file;
  - `--`, for no key. It is in the accent colour when a saved key is being cleared;
  - `AUTO: W`, `AUTO: S`, `AUTO: A` or `AUTO: D`, dim, on an unmapped left-stick direction. Once a profile has keys, `hw_pad.c` maps the left stick to WASD; explicit `stick_up/down/left/right` lines override those defaults;
  - `POINTER`, dim, on a stick that `stick = mouse` or `rstick = mouse` keeps as the pointer or mouse look;
  - `SYSTEM`, on SHARE. The system keeps that button: the SDK's pad state has no bit for it, so it cannot be mapped. X on it only shows a toast.
- **The bottom band, as in the menu.** It holds the help and the buttons line:
  - `X: ASSIGN    SQUARE: CLEAR    TRIANGLE: DEFAULT    O: BACK`;
  - with unsaved changes, `OPTIONS: SAVE` is added and O reads `CANCEL`.

**The key picker.** X on a row opens it over the list.

- It is a keyboard of 13 columns: ESC and F1–F12; the digits and BACKSPACE; TAB, the letters and DEL; L CTRL and ENTER; L SHIFT and R SHIFT; L ALT, SPACE, R ALT and R CTRL; the punctuation keys `` ` - = [ ]  ; ' , . / `` (US layout) and CAPS; INS, HOME, END, PGUP and PGDN; and the four arrows.
  - Each modifier is on its side of the keyboard. A map's plain `ctrl`, `shift` or `alt` works with either side and is sent as the left key, so it shows as L CTRL, L SHIFT or L ALT.
  - A punctuation key can be written in the map by name (`grave`, `minus`, `equals`, `bracket_left`, `bracket_right`, `backslash`, `semicolon`, `quote`, `comma`, `period`, `slash`) or as the character itself (`r1 = ]`); both show as the same key. Caps Lock is `capslock`, and the sided modifiers are `lctrl`, `rctrl`, `lshift`, `rshift`, `lalt` and `ralt`.
  - CAPS toggles Caps Lock, as the keyboard key does. If a game's map left it on (an odd number of presses), it is turned back off when the game's profile goes, so the desktop does not type in capitals (`PWPAD profile caps lock restored`).
- Its last two rows are the mouse: MOUSE LEFT, MOUSE RIGHT, MOUSE MIDDLE, WHEEL UP and WHEEL DOWN.
  - A mouse button is held down while the pad button is held, and clicks where the pointer is. For example, TOUCHPAD CLICK = MOUSE LEFT.
  - A wheel target turns the wheel one notch per press.
- These are exactly the target names `hw_pad.c`'s `profile_vk` takes.
- It opens on the row's current key, which has an accent frame.
- The directions move over the keys. Up and down keep the column.
- X gives the row that key, SQUARE leaves it without one, and O closes the picker.

| Where | Up / down | Left / right | X | SQUARE | TRIANGLE | OPTIONS | O |
| --- | --- | --- | --- | --- | --- | --- | --- |
| List | the row (wrapping) | — | open the picker | clear the row | the default profile | save, when changed | back to CONTROLS; unsaved changes are dropped |
| Picker | the key row, same column | the key (wrapping) | that key | no key | — | — | close the picker |

L3+R3 closes everything from either place, and unsaved changes are dropped.

**DEFAULT** loads the profile OrbisDesk ships for the program, from `C:\orbis\padmaps-default\<exe>.ini`. With none it loads no keys at all. It is pending until OPTIONS.

**Updates keep the user's profiles.**

- `tools/build-wine-hardware.py` also copies `fixtures/padmaps` to `C:\orbis\padmaps-default`, which every update refreshes.
- `tools/console_state.py` lists the shipped profiles in `padmaps` as console-owned files. `upload-hardware.py` and the launcher's installer then copy them only when they are missing, so an edited shipped profile is not replaced.
- A shipped profile changed in a later build reaches a console through DEFAULT.
- The installer keeps at most 16 console-owned files (`HW_INSTALL_MAX_ROOTS`). `console_state.py` refuses more.

**hw_pad.c's side.**

- `rstick_up`, `rstick_down`, `rstick_left` and `rstick_right` are new profile sources: the right stick's directions as keys, past the same threshold as the left stick's.
- A target may also be `mouse_left`, `mouse_right`, `mouse_middle`, `wheel_up` or `wheel_down`:
  - a mouse button goes down at the pointer when its first source is pressed and up when its last is released, as keys do since W182;
  - a wheel target sends one notch on the press.
- The right stick's directions do not apply with `rstick = mouse`. The screen drops that line, and likewise `stick = mouse`, once a direction of that stick gets a key.
- The rules of W181 are unchanged:
  - once a profile has a key, buttons without one send nothing;
  - the left stick sends W/S/A/D unless named or `stick = mouse`;
  - while a program reads the pad through XInput (game mode), stick directions send no keys and the game reads the sticks.
- 05.23: a mapped button sends its key in game mode too (GTA III with OPTIONS = escape did nothing before). XInput, DirectInput and the DualSense report then see that button released, and L2/R2 also as triggers, so the game does not get the same press twice; unmapped buttons and the sticks reach the game as before.
- The screen's help says this.

Limits:

- One key per source. A file that names a source twice shows its last line, and saving keeps only that one.
- A file with more than 4 KiB of other lines is shown but not saved; the log says so.
- Key combinations (Shift+key) cannot be mapped, as in W181's profiles.

## MangoHud

Unchanged, and stated in the help:

- STATISTICS sends MangoHud's key (Shift+F12) while MangoHud draws on the program in front, so its show/hide works for 32- and 64-bit programs alike.
- MangoJuice's edits apply to every HUD: the overlay reads `MangoHud.conf` for its own readout and for frame generation's MangoHud rectangle.

## Not changed

- The toast messages and their place.
- The statistics readout and frame generation's MangoHud rectangle.
- The keyboard.
- What each setting does, and the per-program rules: the last program opened that is still open, and what X does with no program open.

## Checks

- A host harness that includes `hw_overlay.c` with stubs for the console calls renders the menu over a 1280x720 frame. It also drives `pw_hw_overlay_pad` with simulated buttons, covering every row of the navigation table above.
- 04.36: the same harness checks:
  - that the menu opens on PERFORMANCE;
  - KEY MAPPING's navigation;
  - its files, starting from copies of `fixtures/padmaps`: SuperMarioKart's profile edited with its comments kept, `stick = mouse` dropped for vlc, a new file with its header, and a file removed when cleared;
  - DEFAULT;
  - that every source and key name the screen writes is one `hw_pad.c`'s own `profile_sources` and `profile_vk` take. Those are extracted from the patched file.
- It also draws the screen's mockups.
- The console run of 04.31 (run-0263) showed the menu working. KEY MAPPING's console run is pending.
