# Titan Quest DX11 launch investigation

[English](TITAN_QUEST_DX11.md) | [Español](TITAN_QUEST_DX11-es.md)

## Earlier finding

In console run 0227, OrbisDesk selected `TQ.exe` with `/dx11` and the `OrbisRunsAlone` registry setting. The log showed Wine loading `C:\windows\system32\dxgi.dll` as `builtin`. DXVK reported `Adapter is not a DXVK adapter`, followed by a failed D3D11 swap-chain creation. This was a DXGI implementation mismatch; the launch option did request DX11.

The desktop launch environment applies `WINEDLLOVERRIDES=opengl32=n,b;dxgi=b` so applications using Mesa OpenGL do not accidentally load DXVK's DXGI into Zink. Running a title alone does not remove that inherited override.

## DX11 candidate test

Run 0259 on 05.12 Alpha-4 was a fresh launch after reboot with `Videos` renamed to `Videos_old`. It selected `TQ.exe` with `/dx11`, used `WINEDLLOVERRIDES=opengl32=n,b;dxgi=n`, loaded native `dxgi.dll` and `d3d11.dll`, and reported DXVK 2.7.1. It stayed black. That ruled out the intro-video files as the fix.

The initial DXVK logs pointed to TQ's fullscreen descriptor. Upstream DXVK commit `67dba691` handles the invalid scanline-order/scaling values TQ supplies by falling back to a windowed swapchain. The current branch rebuilds only 32-bit `dxgi.dll` from pinned DXVK source `c3dd74be6baec53786d4e064a572185b70347a17` with that change. The 64-bit DXVK set and other 32-bit DLLs are unchanged.

OrbisDesk 05.17 (`OrbisDesk-05.17-tq-dxvk-info.pkg`, SHA-256 `9861eb532de11606e7e8ca3bf97d3b57d7972e794c799485adcebb28c631800b`) was installed and run as `run-0019`. The staged `wine-prefix/drive_c/windows/syswow64/dxgi.dll` has the patch's three identifying strings and SHA-256 `85c9c9dde36f2349a0543e15f3f9b57dc62f3a0c80d1ecaeeaea393d24bd7c88`.

Run 0019 still shows a black screen. It loads DXVK 2.7.1 and the native x86 DXGI/D3D11 DLLs, but the log contains no D3D11 device/swapchain creation and no `67dba691` fallback message. The `PWSINK` window probe timed out with `hwnd=0`; meanwhile the game continued reading assets and GOG/THQ threads waited in the Galaxy/network code. This run therefore does **not** show that the DXGI fallback failed after activation; it shows that the execution did not reach a logged swapchain attempt.

The full log narrows that boundary: DXVK initializes Vulkan, loads `vulkan-1.dll`, and RADV reports `device initialized`, but there are no `D3D11InternalCreateDevice` feature-level messages, `D3D11CreateDevice` errors, or DXGI swapchain messages. The 05.17 info logging is active, so the next diagnostic should add explicit entry/return records to DXVK's x86 D3D11 device exports and DXGI swapchain creation. That will distinguish an engine stall before D3D11 from a call that enters DXVK and stalls or fails before creating the swapchain.

For run 0019, `options.txt` had `showIntro=false` and `windowmode=1`. Afterward it was restored to the baseline `showIntro=true`, `windowmode=2` (borderless), but no fresh game run has read that restored file yet. Run 0019's captured log is `/mnt/obd-scratch/logs/tq-run-0019-fresh.log`; the remote log later grew to `/mnt/obd-scratch/logs/tq-run-0019-current.log`.

### Validation plan recorded before run 0024

1. Once the PS4 is responsive again, verify `options.txt` still has `showIntro=true` and `windowmode=2`, then start a fresh `/dx11` run on 05.17.
2. Capture the full run log and confirm whether DXVK reaches D3D11 device/swapchain creation. If it does, check for `DXGI: EnterFullscreenMode: Invalid scanline order`, `Invalid scaling`, or `Creating a windowed swapchain instead`.
3. If those lines remain absent, instrument the x86 DXVK D3D11 device exports and DXGI factory/swapchain entry path before changing more TQ settings. The current evidence points to an earlier engine-startup stall, not a demonstrated failure in the fallback branch.

During the attempted close of run 0019, the PS4 stayed on the system's “Closing the following application…” screen. Chiaki's frame became stale while the client repeatedly retransmitted packets and consumed a CPU core. Restarting Chiaki returned it to the host screen, but the PS4 did not reappear; neighbor resolution failed, ping had no reply, and FTP at `10.168.2.52:2121` timed out. No PS4 power-cycle was issued. That blocked the next test at the time; run 0024 later superseded this status.

## 05.22 console result

The later OrbisDesk 05.22 test supersedes the pending validation above. In failing run 0023, Wine loaded the 32-bit `libMangoHud.dll`, warned that `vkNegotiateLoaderLayerInterfaceVersion` was missing, and logged MangoHud's `PWHUD i386 vkCreateInstance` entry. DXVK entered Vulkan instance initialization but never logged completion.

Build 05.22 added `DISABLE_MANGOHUD=1` only for `TQ.exe`, leaving the global MangoHud setting enabled for other programs. In run 0024, MangoHud's hook no longer appeared; DXVK completed Vulkan instance initialization and enumerated one adapter. Titan Quest reached the Immortal Throne main menu and then ran for about 15 minutes, producing roughly 25,900 frames at about 30 FPS. The user confirmed that the game works.

This localizes the startup stall to the 32-bit MangoHud Vulkan layer's interaction with DXVK during TQ's DX11 startup. The exact defect inside MangoHud is still unknown. The TQ-only disable is the tested workaround. The DXVK fullscreen fallback (`67dba691`) stays in the rebuilt 32-bit `dxgi.dll`. The call-boundary traces, the `dxvk-info.txt` marker and the `dxginative.txt` marker were diagnostics for these runs and are not part of the merged change. The temporary `/data/orbisdesk/launch.txt` used to start TQ automatically for this test was removed from the console afterward.

## Running Titan Quest in DX11

Titan Quest needs DXVK's `dxgi.dll`, while a program run alone otherwise gets Wine's builtin one (`dxgi=b`). The prefix comes with the settings winecfg would write for `TQ.exe`: execution mode **Exclusive** and a `dxgi` Libraries override of native, then builtin, the same approach as MDK (PR 147). A user can change them in winecfg. An existing installation keeps its own `TQ.exe` settings if it already has them. MangoHud is never shown for `TQ.exe`: it is on the same list as SeaMonkey and MDK, which matches the name without regard to case, for a guest and for a program run alone.
