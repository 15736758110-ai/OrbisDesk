# PS4 Pro (Neo) mode

[English](PS4_PRO_NEO.md) | [Español](PS4_PRO_NEO-es.md)

Status: **the package sets the Neo bit; on the test Pro, Neo mode runs Vulkan guests on all 4 shader engines** ([#354](https://github.com/jl-casella/OrbisDesk/issues/354)). The overlay's PS4 PRO MODE (on by default on a Pro) picks 4 or 2 engines; see "The PS4 PRO MODE setting". A base PS4 has no Neo mode and should ignore the bit; that was not run on a base PS4. No performance claim is made: the FPS comparison was not run.

Results are from one console: PS4 Pro (Baikal), firmware 12.50, GoldHEN, test builds 06.52–06.76 (local, based on `dev`).

## What changed

- `tools/orbis_package.py` takes an `attribute` argument for the `param.sfo` `ATTRIBUTE` field and defines `SFO_ATTRIBUTE_NEO = 0x00800000` (bit 23). The default stays `0`.
- `tools/build-wine-hardware.py` sets that bit unless `--no-neo` is given. The manifest records `sfo_neo`.
- `native/wine_hardware.c` writes one `PWNEO` line per start to the run log, after the Vulkan probe:

```text
W303 PWNEO model=pro authentic_neo=1 has_neo=1 neo_mode=1 soc=0x740f10 cpu_hz=2100000000 gpu_hz=911000000 dmem=5368709120 cu=unread radv_cu=36 radv_se=4
```

| Field | Source | Meaning |
| --- | --- | --- |
| `model` / `authentic_neo` | `sceKernelIsAuthenticNeo()` | `pro` (1) on PS4 Pro hardware, `base` (0) on a base PS4 |
| `has_neo` | `sceKernelHasNeoMode()` | Raw value; recorded, not interpreted |
| `neo_mode` | `sceKernelIsNeoMode()` | 1 when this process runs in Neo mode |
| `soc` | `sceKernelGetMainSocId()` | Raw SoC id |
| `cpu_hz` | `sceKernelGetCpuFrequency()` | Reported CPU frequency |
| `gpu_hz` | `sceGnmGetGpuCoreClockFrequency()`, looked up in the GNM module RADV loaded | GPU clock; `-1` if the module or symbol was not found |
| `dmem` | `sceKernelGetDirectMemorySize()` | Direct memory the title gets |
| `cu` | — | The active CU count cannot be read from an application, so it is `unread` |
| `radv_cu`, `radv_se` | `neo_mode` | What RADV is told: 36 and 4 in Neo mode, 18 and 2 otherwise (see below) |

- `tools/vk-h0/patch-crema-neo.py`, run by `tools/vk-h0/build-mesa.sh`: in Neo mode only, RADV applies the 4-engine draw fixes and, with PS4 PRO MODE on, describes the Pro GPU (see "The GPU hang", "Pixels on four engines" and "The PS4 PRO MODE setting").
- `native/hw_overlay.c`: SYSTEM > PS4 PRO MODE.
- `native/hw_sink_gpu/hw_sink_gpu.c` and `platform/ps4/pw_wine_sink_ps4.c`: in Neo mode only, the desktop is still composed at 1280x720, and the GPU scales each finished frame into a VideoOut buffer of the output's size before the flip (see "Display").

## Measured on the Pro

| Build | Neo bit | PWNEO | Result |
| --- | --- | --- | --- |
| 06.52 | yes | `model=pro neo_mode=1 gpu_hz=911000000 dmem=5368709120` | Black screen: every flip failed |
| 06.55 | yes | same | Desktop, Steam and overlay OK; **NFS Most Wanted from Big Picture hung the GPU** |
| 06.56 | no | `model=pro neo_mode=0 gpu_hz=800000000 dmem=4831838208` | The same NFS Most Wanted start from Big Picture worked |
| 06.61 | yes | `model=pro neo_mode=1` | Desktop, WFM, a DOS game, Minesweeper and SeaMonkey playing a YouTube video OK; **vkcube hung the GPU** |
| 06.64 | yes | same | The IA fix below: vkcube and NFS Most Wanted run; vertical black stripes and missing tiles |
| 06.67 | yes | same | RADV kept on the base 2-engine description, plus the IA fix: NFS Most Wanted correct |
| 06.73 | yes | same | 4 engines, 36 CUs, raster configuration `0x16000012`/`0x2a`: NFS Most Wanted correct, pixels on both engine pairs |

The bit alone puts a Pro in Neo mode: GPU clock 911 MHz instead of 800 MHz, and 512 MiB more direct memory.

### Display

In Neo mode the output was 1920x1080, and `sceVideoOutSubmitFlip` of a 1280x720 buffer failed with `0x8029001C` in every pixel format tried (`A8R8G8B8_SRGB`, `A8B8G8R8_SRGB`, `A2R10G10B10`). The same formats at 1920x1080 flipped. In base mode the console scales a 720p buffer itself; in Neo mode it does not. So in Neo mode the sink registers two 1920x1080 linear buffers and blits (`vkCmdBlitImage`, linear filter) the finished 720p frame, cursor and overlay included, into the one it flips.

RADV builds its blit shaders on the first blit. Built on the sink's presenting thread, its compiler overflowed that thread's small stack (SIGSEGV in `nir_opt_varyings`, 06.54), so one blit is done when the buffers are created, on the thread that builds the sink's other pipelines (`PWSINK neo scanout_warm rc=0`).

Known limit: if the GPU path fails (`PWSINK gpu_draw_failed: CPU copy from now on`), the CPU copy draws only into the 720p buffers, so in Neo mode the screen freezes on its last frame. That happened after the hang below.

### The GPU hang (fixed)

With the Neo bit, NFS Most Wanted (32-bit, DXVK) started from Big Picture hung the GPU on its first draws (`radv/ps4: GPU hang? waiting for 4, completed 3, submitted 5`), and vkcube hung the same way, while the desktop kept working. Builds 06.58–06.63 ruled out `RADV_DEBUG=nohiz`, `nofastclears`, the shader-engine, CU and render-backend counts, the raster configuration and color tiling (06.60 also showed that an application cannot read `GB_TILE_MODE`/`GB_ADDR_CONFIG` with `COPY_DATA`: the console closed it).

The cause is the one PS4 Multiboot found for Linux on the Pro ([blue0x1/PS4-Multiboot](https://github.com/blue0x1/PS4-Multiboot), `patches/mesa/0004-gladius-4se-ia-multi-vgt-param.patch`): with all four engines on, every draw with a pixel shader hangs when `IA_MULTI_VGT_PARAM` is written only to its context register (`0x28AA8`). Sony's Neo-mode init writes the uconfig copy (`SET_UCONFIG_REG 0x40000258`, register `0x30960`; shadPS4 `gnmdriver_init.h`, `InitSequence350Neo`). RADV now writes both copies in Neo mode, plus Hawaii's 4-engine workarounds (`WD_SWITCH_ON_EOP` for instanced and indirect draws, partial VS waves, the VGT flush on `SWITCH_ON_EOI`, streamout sync). The 06.64 hang report shows the uconfig write; no hang since.

### Pixels on four engines

After the hang fix, describing the Pro to RADV as ps4-linux does for `CHIP_GLADIUS` (raster configuration `0x2a00161a`/`0x2e`, Hawaii's) drew every other 64-pixel column black, with missing tiles (06.64). Tests on 06.67–06.73, each from NFS Most Wanted in Big Picture with a screenshot or the user's report:

| Raster configuration (`PA_SC_RASTER_CONFIG`/`_1`) | Result |
| --- | --- |
| `0x16000012`/`0x0` (pixels on engines 0–1) | Correct |
| `0x16000012`/`0x3` (pixels on engines 2–3 only) | Correct |
| `0x2a00161a`/`0x0` (engines 0–1, both packers) | Correct |
| `0x2a00161a`/`0x2e` (both engine pairs) | Stripes; also with `nohiz,nofastclears`, 1D tiling, `syncshaders`, Sony's `0xEB`/`0xEC` context registers, Sony's `IA_MULTI_VGT_PARAM` value `0x6d007f`, and the configuration written into each engine through `GRBM_GFX_INDEX` |
| `0x16000012`/`0x2e` (both pairs, `SE_PAIR_XSEL` 3) | Missing 64-pixel tiles |
| `0x16000012`/`0x2a` (both pairs, `SE_PAIR_XSEL` 2) | **Correct**, also without the per-engine writes and the `0xEB`/`0xEC` registers |

`0x16000012`/`0x2a` is AMD's value for four engines of two render backends each (Tonga, Polaris10 in `ac_gpu_info.c`); the ps4-linux kernel also gives Gladius two render backends per engine (`max_backends_per_se = 2`). Its raster configuration, Hawaii's, assumes four. So `patch-crema-neo.py` reports, in Neo mode only, 4 engines of 9 CUs (36) and that raster configuration. It keeps 16 render backends for occlusion queries (shadPS4 gives Neo mode 16 depth-counter pairs); occlusion queries were not tested.
### Base mode cannot be asked for

`sceKernelSwitchToBaseMode` (exported by the SDK's `libkernel` stub, undocumented) returned `0x80020001` (EPERM) at start, and the process stayed in Neo mode. So base mode cannot be asked for from inside a running title.

### The PS4 PRO MODE setting

The console's mode cannot change while the title runs: `sceKernelSwitchToBaseMode` returns EPERM, and the console checks its copy of the title's `param.sfo` (`/system_data/priv/appmeta/<title id>/`). Test builds 06.75–06.76 cleared the Neo bit in that copy for the next start; the console then refused to start OrbisDesk, saying the application was damaged, until the package was installed again. So nothing writes that copy.

Instead the package carries the Neo bit, and on a Pro the setting chooses what RADV uses. SYSTEM > PS4 PRO MODE, below SNAP TO DIALOG BUTTON:

- **On** (the default on a Pro): RADV is told 4 shader engines, 36 CUs and 16 render backends, with the raster configuration above.
- **Off** (`ps4pro=off` in `overlay.ini`): RADV keeps the base PS4's 2 engines, 18 CUs and 8 render backends. The console stays in Neo mode, with its 911 MHz clock, 5 GiB of direct memory and 1080p output, and the draw fixes stay, because the hardware still runs 4 engines. On 06.67 this combination drew NFS Most Wanted correctly.
- RADV reads the setting when each Vulkan device is created, so it applies to the games and programs started after the change; the desktop keeps the device it started with.
- On a base PS4, or a package built with `--no-neo`, the entry is greyed out and off.

## Sources

- The bit position comes from shadPS4's `PSFAttributes` (`src/common/elf_info.h`: `BitField<23, 1, u32> support_neo_mode`). Its `sceKernelIsNeoMode` returns true only when the console is a Pro **and** this bit is set (`src/core/libraries/kernel/process.cpp`). The hardware run above confirms it.
- The OpenOrbis SDK (v0.5.4) declares `sceKernelIsNeoMode`, `sceKernelHasNeoMode` and `sceKernelIsAuthenticNeo` in `include/orbis/libkernel.h`, and its `libkernel` stub exports them together with `sceKernelGetMainSocId`, `sceKernelGetCpuFrequency` and `sceKernelSwitchToBaseMode`.
- Unconfirmed: the psdevwiki `param.sfo` and PS4 Pro pages refused automated access (HTTP 403), so the bit's official description and any related `ATTRIBUTE2` bit were not checked there.

## Graphics path: what RADV is told

RADV runs on the console GPU through the PS4 winsys (`src/amd/common/ac_ps4_drm.c`, Crema's copy, built by `tools/vk-h0/build-mesa.sh`). Its answers to the amdgpu queries are constants for the base GPU: `CHIP_BONAIRE` (GFX7), 2 shader engines, 9 CUs per engine (18 in total), 8 render backends, 800 MHz, and fixed `GB_TILE_MODE`/`GB_ADDR_CONFIG` tables. In Neo mode `patch-crema-neo.py` changes the engine, CU and render-backend counts and the raster configuration (above).

- **Tiling**: Neo mode adds an alternative tiling layout that applies only to resources whose descriptor sets the `alt_tile_mode` bit (shadPS4 `image_info.cpp`). RADV never sets it.
- **Not changed**: the tiling tables and the 800 MHz clock RADV is told; the `PWNEO` line logs the real 911 MHz.

## Console test

1. Start OrbisDesk. The run log's `PWNEO` line on a Pro: `model=pro neo_mode=1`; `PWSINK neo output rc=0 1920x1080 scanout=1920x1080` and `PWSINK neo scanout_warm rc=0`. On a base PS4, `model=base neo_mode=0` and no `PWSINK neo` lines.
2. Desktop: Start menu, Explorer, WFM, close and reopen. Watch for `radv/ps4: GPU hang?`, `VK_ERROR_DEVICE_LOST` and wrong or missing tiles.
3. NFS Most Wanted from Big Picture (the former hang and stripes), then the same game from the desktop and its home tile. The run log has `radv/ps4: neo mode: 4 shader engines, 36 CUs, 16 render backends, raster config 0x16000012/0x2a`.
4. Games, each from the desktop, Big Picture and its tile: a 64-bit DXVK game, a 32-bit DXVK game, a 32-bit wined3d game, a 64-bit wined3d game if one is installed, and a game with two pads if possible.
5. Graphics teardown, twice: vkcube, glxgears and vkspin, closing vkcube first.
6. FPS comparison: the same scene in the same game, same settings, MangoHud on, one minute each, with and without `--neo`. Record average FPS, 1% low, GPU busy and CPU load. Use one GPU-bound and one CPU-bound game.

7. PS4 PRO MODE off, then a game: the log has `radv/ps4: neo mode, PS4 PRO MODE off: 2 shader engines, 18 CUs, 8 render backends` for that game's device, and the image is correct; on again, then a game: the 4-engine line. On a base PS4 the entry is greyed out.

With `--no-neo` the package is the one before this change, plus the `PWNEO` line; the sink and RADV code above runs only in Neo mode.
