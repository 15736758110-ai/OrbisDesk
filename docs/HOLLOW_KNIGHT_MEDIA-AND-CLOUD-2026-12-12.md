# Hollow Knight media and Cloud saves — 2026-12-12

[English](HOLLOW_KNIGHT_MEDIA-AND-CLOUD-2026-12-12.md) | [Español](HOLLOW_KNIGHT_MEDIA-AND-CLOUD-2026-12-12-es.md)

## Video diagnosis

The W303 logs and Unity player logs are from OrbisDesk. Unity reports
`MF_E_UNEXPECTED` while opening `sharedassets5.resource` and
`sharedassets8.resource` through `CreateObjectFromByteStream`, then skips the
video sequence. The corresponding Unity asset metadata identifies H.264/AAC
MP4 clips, including `Intro.mp4`, `Prologue.mp4`, and `StagTunnelRun.mp4`.

OrbisDesk's Wine `mfmp4srcsnk` handler delegates MP4 demuxing to `winedmo`, but
the PS4 FFmpeg build enabled only the ASF demuxer and WMV/VC-1 decoders. The
MP4 handler therefore rejects the byte stream and would fall back to Wine's
GStreamer handler, whose Unix backend is unavailable in this runtime. This
explains the missing clips without relying on the unrelated GPU or scene-load
paths.

The fix on `codex/hollow-knight-mp4-h264-20261212`:

- Enables FFmpeg's MOV/MP4 demuxer, H.264 decoder, and MP4-to-Annex-B bitstream
  filter in `tools/build-winedmo-ps4.py`.
- Extends the PS4 `winedmo` path to decode H.264 into I420 frames, alongside
  WMV/VC-1, using one combined patch against the pinned Wine source.
- Keeps the change in the PS4 static Unix library overlay, so host Wine and the
  prebuilt Wine block remain unchanged.
- Retains the `DisableGstByteStreamHandler` prefix setting that routes MP4 to
  `winedmo`.

The H.264 patch applies cleanly to a fresh copy of the pinned Wine source.
The first 06.49 full build stopped at the Unix-library step because the earlier
two-patch sequence failed to apply in the build workspace. After consolidating
the patch, the second full 06.49 build completed from commit `22d0d23a` with
both graphics and Wine dependency snapshots reused. The `winedmo` build report
lists `mov`, H.264, and `h264_mp4toannexb`; the compiled Unix object contains
the MP4/H.264 decoder path. The package reports 3,844 runtime files.

Test artifact: `/mnt/obd-scratch/packages/OrbisDesk-06.49-HK-MP4.pkg`
(package filename `OrbisDesk.pkg`, content ID
`IV0000-ORBW00002_00-ORBISWINW0010000`), 1,830,354,944 bytes, SHA-256
`3d9f137eef998cd30a6d458efb673e4f97e05c5b28c0e10debd6f1dcee929612`.
`PkgTool.Core.dll pkg_validate` passed all checks. The build wrapper log did
not receive its usual `BUILD-EXIT=0` line, but the product report says
`status=built`, the package and web-closure phases passed, and the package was
independently validated after the build.

## Cloud save observation

Run 0363 ends with a Wine `0xc0000005` process abort. Before the next game
launch, run 0364's CloudSync check found two local uploads and automatically
uploaded both before starting Hollow Knight. Unity later reports that slot 1
is truncated and clears it. The logs do not identify those two uploaded paths
or prove when the local file became truncated, so the upload is a plausible
propagation point, not a proven corruption source. Runs 0366 and 0368 attempted
Cloud sync but failed during the backup/download phase before uploading or
changing any files. The UI reports a damaged download; the caller currently
drops `CloudOutcome.detail`, so the logs cannot identify which file or whether
the rejection was due to decompression or a size/SHA-1 mismatch. This change
logs that existing detail without weakening the integrity checks.

The code also had a separate safety bug: choosing “PLAY WITHOUT SYNC” let the
game start without the pre-play sync, but `AfterPlay` still synchronized
unconditionally when the game ended. The change carries the player's pre-play
choice through the session and skips post-play sync when they chose to play
offline. This could have uploaded changed local saves despite the explicit
choice; it is a plausible save-corruption path, though the logs do not prove it
caused the earlier truncated slot or identify the files uploaded in run 0364.

The user deleted the affected save and does not need recovery. No save or Cloud
data was changed during runs 0366, 0368, or 0369; run 0364 did upload two local
files. In 0369 the Cloud API still lists three files on each side, but the
remote `user1_1.5.12620.dat` is 90,694 bytes with `sha1_match=0`; the client
refused to apply it. The user chose PLAY WITHOUT SYNC, and the game later
crashed before its normal post-play handler, so this run did not validate the
post-play skip log. Do not restore or overwrite the Cloud save during tests.

## 06.51 test build

The 06.49 test package reached the opening sequence, but Unity skipped the
clip. Its player log identified the unsupported audio track as AAC (`%10%16`)
and reported `0xc00d5212`, “Codec was not found”; the video stream was already
decoded to I420. The PS4 FFmpeg build lacked an AAC decoder, and the Wine
GStreamer AAC fallback is unavailable. The current patch adds FFmpeg AAC
decode and PCM S16 output in `winedmo`, and logs CloudSync's existing safe
failure detail in the W303 log.

The follow-up 06.51 full build completed from commit `c8c43c8` on
`codex/hollow-knight-mp4-h264-20261212`, with graphics and Wine dependency
snapshots reused. Its `winedmo-ps4/manifest.json` enables MOV demuxing and the
H.264/AAC decoders. The staged runtime contains 3,844 files; every file matched
the product manifest hash, including both 32-bit and 64-bit `winedmo.dll`.
The package metadata reports app version 06.51, title ID `ORBW00002`, and
1,574,926,362 embedded runtime bytes. `PkgTool.Core.dll pkg_validate` passed
all checks.

Test artifact:
`/mnt/obd-scratch/packages/OrbisDesk-06.51-HK-AAC-cloud-safety.pkg`, package
filename `IV0000-ORBW00002_00-ORBISWINW0010000.pkg`, 1,831,469,056 bytes,
SHA-256 `3380d32726aeb36c22aed648083ffba8c8ff310b0b0149389c36650883a522f0`.
It was uploaded and installed on the PS4. Run 0369 reached the title screen;
starting a new game then exhausted RADV direct memory and crashed in D3D11
before any Stag ride could be tested. W303 reported repeated
`VK_KHR_EXTERNAL_MEMORY_WIN32 not supported`, failed RADV direct allocations
from 32 MiB down to 8 MiB, then a DXVK memory allocation failure and a D3D11
read fault at `d3d11.dll+0x84e3b`. This is a separate graphics/memory blocker;
it does not show that the media decoder caused the crash.

The current Unity `Player.log` for 06.51 shows the media modules loaded and the
AAC track now exposed as PCM (`%01`), but repeats `0xc00d36c8` on
`sharedassets5.resource`: `IMFSample::GetSampleTime` reports that the sample
timestamp is not set. The earlier captured Stag ride log identifies
`Cinematic_Stag_travel` and then fails opening `sharedassets8.resource` with
`MF_E_UNEXPECTED`. The new 06.51 package therefore did not fix playback: the
FFmpeg decoded samples can still reach Media Foundation without timestamps.

The follow-up patch now falls back from `AVFrame.pts` to FFmpeg's
`best_effort_timestamp` and packet DTS. If all timestamps are absent, it
synthesizes a per-stream 100 ns timeline from the previous sample duration,
with audio duration derived from sample count/rate and video duration from the
stream frame rate. Seeking resets that fallback timeline to the requested
Media Foundation time. This is the current code change to build and validate.

## Next validation

After the timestamp fix is built and installed, launch Hollow Knight with
PLAY WITHOUT SYNC and verify the Player.log no longer reports
`0xc00d36c8`/missing sample time and that the intro/Stag clips play with audio.
Then test a Stag ride only if the game remains stable. Avoid the corrupted Cloud
file; the selected no-sync run did not modify local or remote saves. Confirm
`PWSTEAM cloud post-play skipped` only after a run exits normally; run 0369
crashed before that code path.

## 06.52 retest and next media handoff

The 06.52 build includes the FFmpeg timestamp fallback patch and was tested in
run 0370. CloudSync offered the explicit no-sync path; the user selected it.
The log records `downloaded=0 uploaded=0 removed_local=0 removed_remote=0`, so
this test made no Cloud changes. The game still failed before reaching a Stag
ride: Unity's `Player.log` contains 2,831 instances of
`0xc00d36c8` / `IMFSample::GetSampleTime` / “Timestamp is not set for the
sample” on `sharedassets5.resource`. The clips are therefore still failing at
the opening sequence; this run does not test `Cinematic_Stag_travel`.

After about 8.38 minutes on a black screen, the process separately failed a
RADV allocation (8,294,400 bytes), followed by a DXVK allocation failure and a
read fault in `d3d11.dll+0x84e3b`. That is the existing graphics-memory crash
pattern, independent from the media timestamp error.

Source review confirms `unix_demuxer.c` now gives decoded frames PTS/DTS and a
synthetic timeline when FFmpeg reports none. The Wine wrapper calls
`IMFSample_SetSampleTime`, but ignores its result, and the source-reader return
path does not verify that Unity's sample has a timestamp. The new uncommitted
patch `patches/wine/0007-mfsrcsnk-preserve-demuxer-sample-time.patch` reapplies
the DMO output timestamp directly to the actual sample queued by `mfsrcsnk`
and emits at most eight errors if the returned sample still has no time. The
patch applies cleanly to the pinned Wine source. It has not been built or
tested; a Wine source patch requires a full OrbisDesk build, not a quick build.

The current Cloud observation remains separate: the API lists three files on
each side, while remote `user1_1.5.12620.dat` is 90,694 bytes and fails the
reported SHA-1 check. OrbisDesk refused to apply it. No Cloud data was changed
in run 0370. Do not restore or overwrite that file during media testing.

Artifacts for run 0370 are under
`/mnt/obd-scratch/logs/hollow-knight-20261212/`: `run-0370-after-opening.log`,
`remote-Player.log`, and the captured MCP screenshots. The newest package is
`/mnt/obd-scratch/packages/OrbisDesk-06.52-hk-timestamps.pkg` (SHA-256
`9e4e268cbf7c3e4c0f63ba322f3f3c8fc7cded8227cc293e13355cb07ea2ca2d`).

## 06.53 retest and reader-side timestamp loss

Runs 0371–0373 used the 06.53 package. Cloud sync again rejected the remote
`user1_1.5.12620.dat` because its SHA-1 did not match. The selected **PLAY
WITHOUT SYNC** path made no cloud changes (`downloaded=0 uploaded=0
removed_local=0 removed_remote=0`). The damaged remote save was not restored or
overwritten; the user deleted their local save and accepted losing it.

The new `0007-mfsrcsnk-preserve-demuxer-sample-time.patch` was present, and its
bounded `winedmo stream ... returned sample without time` diagnostic did not
fire. However, the 06.53 Wine log records 2,832
`source_reader_queue_sample Sample time wasn't set` warnings, matching 2,831
Unity `0xc00d36c8` errors on `sharedassets5.resource`. This moves the failure
boundary downstream of the MP4/FFmpeg source: a sample reaches the Media
Foundation source reader without a timestamp. The opening sequence remains
black/no video. The separate RADV/DXVK allocation failure and D3D11 read fault
seen in run 0371 remain a distinct graphics-memory issue.

The source-reader warning previously hid the stream type and duration. New
Wine patch `0008-mfreadwrite-synthesize-missing-video-sample-time.patch`
preserves valid timestamps and, only for video samples missing one, synthesizes
a timeline from the prior sample using the sample duration or negotiated frame
rate (30 fps only if both are absent). It also synthesizes duration when
missing, resets its timeline on seek/selection changes, and leaves audio and
valid video timestamps alone. This is a defensive fallback at the point where
the trace proves the timestamp is lost; it does not modify game files or save
data. The patch applies cleanly to the pinned Wine source and is registered as
a Wine recipe input, so the next validation requires a full OrbisDesk build.

Run artifacts from 0371–0373 are under
`/mnt/obd-scratch/logs/hollow-knight-20261212/`; the focused patch workspace is
under `/mnt/obd-scratch/logs/hollow-knight-20261213/patch-work/`.

## 06.54 test: the missing timestamps are on PCM audio

The 06.54 package was built from commit `c38f3f2` and installed. The opening
sequence still did not play. Logs from run 0374 show exactly 2,832
`source_reader_queue_sample Sample time wasn't set on non-video stream 0`
warnings and 2,831 Unity `0xc00d36c8` / `Timestamp is not set for the sample`
errors. Unity identifies stream 0 as PCM audio; the video stream is I420 at
1920x1080. The prior patch only synthesized video timestamps, so it did not
touch the failing samples. The video-only hypothesis was incomplete.

The same run separately failed a RADV direct-memory allocation (32 MiB down to
8 MiB), then a DXVK allocation for an 8,294,400-byte resource and a read fault
in `d3d11.dll+0x84e3b`. The process exited with `0xc0000005` after about 8.3
minutes; the console itself stayed responsive. This is a separate graphics
memory failure, not evidence that timestamp repair caused it.

Cloud failure also predates this media test. OrbisDesk again reported remote
`user1_1.5.12620.dat` at 90,694 bytes with a SHA-1 mismatch and refused to
apply it. The user chose **PLAY WITHOUT SYNC**. This run did not change Cloud
files; do not enable sync or overwrite either copy during media validation.

The current patch is now named
`0008-mfreadwrite-synthesize-missing-sample-time.patch`. It keeps the video
fallback and adds PCM audio timestamp synthesis from the previous sample's
duration, or from sample byte length, block alignment, and negotiated sample
rate. It bounds diagnostics to eight messages. The patch and its recipe-cache
input are registered under the new name. It applies cleanly to the pinned Wine
source; because this changes Wine, validation requires a full build.

Artifacts for run 0374 are in
`/mnt/obd-scratch/logs/hollow-knight-20261213/`: `run-0374.log`,
`Player-0374.log`, and the MCP screenshots. Cloud logs and graphics failure
details are in the same run log. No Stag ride was reached, so that symptom is
not yet validated.

## Next validation

Build the current branch with the full build script as 06.55. Launch Hollow
Knight and choose **PLAY WITHOUT SYNC**. Confirm the log reports synthesized
audio timestamps and Unity stops emitting `0xc00d36c8`; then verify that the
opening cutscene plays. If it reaches Dirtmouth, test a Stag ride separately.
Keep the cloud-sync choice off. Track any RADV/DXVK allocation failure as a
separate issue; run 0374 shows that graphics memory exhaustion can still crash
the title even after the media errors are addressed.

## Result: the opening video plays (06.56, run 0377, 2026-12-13)

With the media work above, run 0375 still showed a black video: Unity's
player log had 906 `Got null handle from IDXGIResource::GetSharedHandle`
lines and DXVK reported `VK_KHR_EXTERNAL_MEMORY_WIN32 not supported`. Unity
decodes video on a second D3D11 device created with
`D3D11_CREATE_DEVICE_VIDEO_SUPPORT` and opens each frame on the main device
through a shared handle; the PS4's RADV has no `VK_KHR_external_memory_win32`,
so no handle can be given.

`patches/dxvk/d3d11-video-device-without-sharing.patch` refuses that device
when shared resources are unavailable, as Wine merge request 11398 proposes
for Wine bug 50277. Unity then decodes on the CPU. `tools/stage-dxvk.py`
rebuilds the x64 `d3d11.dll` with the patch.

Run 0377 (06.56, PLAY WITHOUT SYNC) logged the refusal once, no null handles,
no shared-resource errors and no `0xc00d36c8`; Unity opened the cinematic,
and the intro video played on the console. Unity warns that the video's colour
primaries are unknown, which can shift colours slightly. A Stag ride has
not been tested.

## Review follow-up (#316)

- `0008` stamps the first sample after a seek with the seek position, not
  zero, when that sample has no timestamp (the position given to
  `SetCurrentPosition` in 100 ns units; any other format resumes at zero as
  before). Timestamps the demuxer gives are kept as they are.
- `0008` no longer writes a sample's own zero or negative duration back over
  the computed one: the reported duration is read into its own variable.
- DXVK refuses `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` only in Unity players
  (`UnityPlayer.dll` loaded), so a program that asks for video support on the
  device it renders with keeps getting that device.
- Still to test: a nonzero seek, and WMV playback in DMC HD Collection, which
  uses the same `winedmo` decoder.
