# Scaling (experimental)

[English](SCALING.md) | [Español](SCALING-es.md)

OrbisDesk always shows a 1280x720 picture: VideoOut's two buffers are that size ([pw_wine_sink_ps4.c](../platform/ps4/pw_wine_sink_ps4.c)), and the console scales it to the TV. Until now the compositor took every desktop pixel from the nearest source pixel ([screen.frag](../native/hw_sink_gpu/screen.frag)). A game at 1024x768 or 1366x768 was shrunk to 720p by dropping rows and columns, and a game at 960x540 was enlarged in blocks. The overlay's **SCALING** entry (`ESCALADO` in Spanish, GRAPHICS section, after STRETCH) chooses, per program, how a Vulkan program's picture is scaled instead.

| Value | Word in `overlay.ini` | What it does |
| --- | --- | --- |
| SHARP (`NITIDO`) | none (no line) | Nearest pixel, as before. The default |
| SMOOTH (`SUAVE`) | `bilinear` | Bilinear: 4 source pixels per output pixel |
| FSR | `fsr` | AMD FSR 1's EASU: 12 source pixels, a Lanczos-like kernel stretched along edges, clamped to the 4 nearest pixels so it does not ring |
| FSR+ | `fsrsharp` | EASU over source pixels first sharpened by FSR 1's RCAS (0.5 of full strength) |

The choice is saved as `scaler.<exe>=<word>` in `C:\orbis\overlay.ini` and applies at once to the program in front, like STRETCH (`PWOVERLAY scaler=<word> program=<exe> why=<why>`).

## Where it applies

## RESOLUTION

GRAPHICS > RESOLUTION, per program, picks the display mode the game starts at: 960X540, the desktop's in the middle (shown with its size, as `1280X720`; no line, the mode is left as it is; the default) or 1920X1080. It is saved as `resolution.<exe>=960x540|1920x1080` in `C:\orbis\overlay.ini` and read by kernelbase when the program next starts as a guest (`ps4_guest_set_resolution`, tools/build-guest-hw.py): after W248 notes the desktop's mode, it sets the chosen one (`PWSINK mode resolution guest=<exe> 1280x720 -> <w>x<h> result=<r>`), and W248 sets the desktop's back when the guest ends. The full-screen window at that mode is shown over the whole output (W248, W265), so 960X540 is enlarged and 1920X1080 reduced, with SCALING's filter.

- A game that sets a mode of its own afterwards (its own resolution option) still does: the game's choice wins.
- Only guests (the desktop, Big Picture and tile launches in the shared worlds, 32 and 64 bit). Separate and exclusive processes are not covered yet.
- win32u (tools/build-win32u-ps4.py) accepts 960x540 as the 1280x720 mode at that size without offering it: the mode list stays W265's. Offered (06.40), it moved every larger mode one place in the sorted list, and GTA IV, which keeps its mode by place, started at 1152x864 instead of 1280x720 (06.42 run-0054). A game cannot choose 960x540 in its own options.
- FSR is designed for enlarging, so 960X540 with FSR or FSR+ is the combination meant for more FPS.


- **Only to image layers:** a Vulkan program's presented image, read where Mesa's headless WSI left it. DXVK, vkd3d and Vulkan games are image layers, as are wined3d's Vulkan and Zink paths. GDI windows, the desktop, the pointer, the title overlay and the Steam page keep the nearest pixel.
- **All scales.** On a pixel centre (a picture shown 1:1) FSR returns the pixel itself and FSR+ only sharpens. FSR is designed for enlarging; for a small reduction (1366x768 to 1280x720) it acts like a smoothing filter.
- **Frame generation:** the generated frame is a stack with the game's image replaced, so it is scaled the same way.
- **MangoHud** draws inside the game's image, so its text is scaled with it.

## How it is built

- `screen.frag` is compiled a third time with `-DFILTERS` ([build-wine-hardware.py](../tools/build-wine-hardware.py), `screen_frag_filter.h`).
- The build without FILTERS is unchanged: its SPIR-V is byte for byte the one of origin/dev before this change, for both the image build and the `POOL_ONLY` build. SHARP uses it, so SHARP costs nothing new.
- [hw_sink_gpu.c](../native/hw_sink_gpu/hw_sink_gpu.c) makes the filtered pipeline after the image pipeline passes its FLAT check (W153), and checks the filtered one for FLAT on its own. If it fails or uses FLAT, only the filters are turned off and every value draws as SHARP. Expected lines:

```text
PWSINK gpu_images shader=address flat=0
PWSINK gpu_filters on flat=0                 (or: gpu_filters off: the compiled shader uses FLAT | could not be checked | no pipeline)
PWSINK filter=<0..3> available=<0|1>         (when the program in front's choice changes)
```

- The filter is a tenth push constant. The branch that reads it depends only on that constant and on the layer's flags, so it is uniform across a wave (W149). Each tap is read at a clamped position as the uniform base plus a 32-bit offset, the form that compiles to MUBUF on GFX7 (W153).
- The sink sets the program in front's choice before each GPU draw (`pw_sink_gpu_set_filter`).

## Host check

```sh
python3 tests/test_scaler_host.py
```

It draws [screen.frag](../native/hw_sink_gpu/screen.frag) in both builds on Mesa's lavapipe, with one image layer read by its buffer address as the sink sets it up ([scaler_host_check.c](../tests/scaler_host_check.c)). Result on 2026-12-14 (llvmpipe, LLVM 15.0.7):

| Check | Result |
| --- | --- |
| SHARP with the FILTERS build equals the plain build, BGRA and RGBA words | identical |
| 1:1, SMOOTH and FSR | the source exactly (worst 0) |
| A ramp enlarged 4x, SMOOTH and FSR | within 1 level of the true ramp |
| A hard edge enlarged 4x | FSR stays within the edge's colours (40..200); 2 intermediate pixels against bilinear's 4. FSR+ 36..204 |
| Texture enlarged 4x | standard deviation FSR 31.4, FSR+ 36.9 |
| A layer over part of the desktop | black outside, its colour inside, every value |

This is host reference behaviour of the shader only. It says nothing about the PS4's GPU: FLAT, cost or how it looks on a TV.

## Not known yet (needs the console)

- Whether ACO compiles the FILTERS build without FLAT on the PS4 (`PWSINK gpu_filters` line).
- The cost per frame. The filter runs once per output pixel of the game's rectangle: at most 1280x720 pixels, 12 reads each for FSR. The compositor's draw time is in the sink's timing lines.
- How it looks. The suggestion to test: a game at 960x540 or 1280x720 with each value, and one at 1024x768.

## Next steps

1. Console run: `PWSINK gpu_filters on`, each value on a DXVK game at 960x540 and at 1366x768, a 32-bit wined3d game, FRAME GEN on with FSR, and the desktop, a GDI window and the pointer unchanged.
2. If FSR+ is too strong or too weak, the strength is one constant (`sharpness` in `filtered`), and could become a choice.
3. A preset that sets the game's own resolution (960x540 or 1280x720) is a separate change. It belongs to the game or to Wine's virtual desktop, not to the compositor.
