# WMA decoding: wmadmod.dll with FFmpeg

[English](WMA_DECODER.md) | [Español](WMA_DECODER-es.md)

Issue #226. Games that play WMA, xWMA or XMA2 audio got silence: Skyrim Special Edition's music and voices, for example (05.38 run-0097: `Failed to load module L"wmadmod.dll"; status=c0000135`, 177 times).

## Why it was silent

- XAudio2 is Wine's FAudio. For an xWMA or XMA2 voice, FAudio loads `wmadmod.dll`, calls its `DllGetClassObject` and decodes through the `IMFTransform` it gets (`libs/faudio/src/FAudio_platform_win32_wmadec.c`). WMA in DirectShow uses the same object as a DMO, and Media Foundation uses it as an MFT.
- Wine's `wmadmod.dll` only forwards to `winegstreamer`. The PS4 runtime has no GStreamer, so `wmadmod.dll` is left out of the runtime (`tools/stage-wine-i386.py`, W225). Without it, the voice has no decoder and plays nothing.

## What OrbisDesk ships

`tools/build-wmadmod-hw.py` builds `wmadmod.dll` for i386 and x86_64:

- **FFmpeg 9.1** (`tools/ffmpeg.lock.json`, checked by SHA-256; `--fetch` downloads it). FFmpeg is configured LGPL-only with just the `wmav1`, `wmav2`, `wmapro`, `wmalossless` and `xma2` decoders, no assembly and no external libraries. It is built as `avcodec-pw-63.dll` and `avutil-pw-61.dll`. The `-pw` suffix means a game's own FFmpeg DLLs are never loaded in their place, and these never replace a game's.
- **`native/wmadmod/pw_wma_ffmpeg.c`**: the decoding core, built with FFmpeg's headers only. It splits input into packets, decodes them and converts the output to interleaved float or 16-bit samples. At the end of the stream, it drains the decoder's last frame.
- **`native/wmadmod/wma_decoder.c`**: Wine's `dlls/winegstreamer/wma_decoder.c` with the `wg_transform` calls replaced by the core. The interfaces (`IMFTransform`, `IMediaObject`, `IPropertyBag`), the media types and the stream sizes are Wine's. It also accepts XMA2 (`MFAudioFormat_XMAudio2`), which FAudio sends to this decoder too. Its log messages start with `PWWMA`.
- **Wine's `dlls/wmadmod/wmadmod.c`**: the class factory and registration, with one change: the factory creates the decoder above. The source is pinned by SHA-256.

`tools/build-wine-hardware.py` installs `wmadmod.dll` in `system32`/`syswow64` and Wine's builtin folders, and the two FFmpeg DLLs in `system32`/`syswow64`.

## Checked

- **Host Wine, x86_64:** a WMA 2 stream (65 packets of 743 bytes, stereo, 44.1 kHz) was decoded through the `IMFTransform` the way FAudio drives it. All 131,072 samples match FFmpeg's own decode within float rounding (6e-8), and the sample times are correct.
- **Host Wine, DMO path:** the same stream decoded through `IMediaObject` to 16-bit PCM is within 1 step of the reference.
- **Host Wine, i386:** the same output as x86_64, within 2.4e-7.
- **Imports:** every import of the six new DLLs resolves in the 05.38 runtime (`tools/check-web-closure.py` with the output folders as extra programs).
- **Console, 05.40 run-0103:** Skyrim Special Edition's voices play, with no `wmadmod.dll` load failures and no `PWWMA` errors in the run log. That run had `wmadmod.dll` copied into `system32`/`syswow64` by hand. 05.40 itself had only the builtin folder's copy, because the W303 left-out cleanup in `tools/build-wine-hardware.py` removed the prefix copies. Like `dwrite.dll` (run-0061), a copy only in the builtin folder does not load: run-0100 logged `c0000135` 56 times and stayed silent. `wmadmod.dll` is now on that cleanup's keep-list.

## Licences

FFmpeg's libavcodec and libavutil are LGPL-2.1-or-later. They ship unmodified as separate DLLs, and their source tarball is listed in `third-party-sources.lock.json` for each release. See [Third party](../THIRD_PARTY.md) and [release licenses](RELEASE_LICENSES.md).
