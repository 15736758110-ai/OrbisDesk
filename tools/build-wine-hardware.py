#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""W303 (W001 kept in reports/wine-hardware-w001/release-w001): real Wine boot objects, automatic PE32 launch, file logs and packaged host UI."""
import argparse,hashlib,json,os,pathlib,shutil,struct,subprocess,sys,tarfile
from wine_prefix import validate_package
from wine_fonts import stage_fonts,stage_liberation_serif
from orbis_package import package_app,SFO_ATTRIBUTE_NEO
from orbis_self import set_exec_type
from project_brand import normalize_marker
# W217: the eboot is linked here and made ET_SCE_EXEC, which the kernel loads at its link
# address (B006 stage b, B007), so 0x400000 stays free for fixed-base PE32 images such as
# gta-vc.exe (docs/investigacion-gta-vc-base-0x400000.md).
EBOOT_BASE=0x1100000000
ROOT=pathlib.Path(__file__).resolve().parents[1];sdk=ROOT/'.deps/sdk/OpenOrbis/PS4Toolchain'
parser=argparse.ArgumentParser()
# #354: the param.sfo Neo bit is on by default: a PS4 Pro runs the title in Neo mode and the overlay's PS4 PRO MODE
# picks 4 or 2 shader engines; a base PS4 has no Neo mode (docs/PS4_PRO_NEO.md). --no-neo builds without the bit.
parser.add_argument('--no-neo',dest='neo',action='store_false',
                    help='leave the param.sfo PS4 Pro (Neo) bit off: a Pro runs the title in base mode')
parser.add_argument('--app-version',default='04.02',help='SFO and boot-selector version (NN.NN)')
parser.add_argument('--runtime-outside-package',action='store_true',
                    help='development builds only: a package without the runtime (upload it with upload-hardware.py)')
parser.add_argument('--reuse-built-host-tree',action='store_true',
                    help='read-only worktree builds: require host targets already up to date instead of rebuilding them')
parser.add_argument('--performance-diagnostics',action='store_true',
                    help='enable bounded native performance summaries even when trace.txt is off')
parser.add_argument('--image-view-fd-release',action=argparse.BooleanOptionalAction,default=True,
                    help='release completed image backing descriptors in the server (#65, GTA IV EMFILE; on by default since 05.19, /data/orbisdesk/image-view-fd-release.off turns it off on the console)')
parser.add_argument('--allow-build-paths',action='store_true',
                    help='development builds only: ship even if binaries still hold the build PC\'s paths (recorded in the manifest)')
parser.add_argument('--mangohud',choices=('enabled','disabled'),default='enabled',
                    help='load the MangoHud layer (default enabled; disabled is a diagnostic control)')
parser.add_argument('--home-forwarder',choices=('existing','build'),default='existing',
                    help='PS4 Home tiles: existing bundles out/home-forwarder when it is there; build makes it from this '
                         "build's wine.elf (tools/build-home-forwarder.py) and requires it (product builds)")
args=parser.parse_args()
for output in ('build/wine-hardware-w303','out/wine-hardware-w303','build/wine-optrace','build/pop-wine-child'):
    if (ROOT/output).is_symlink():parser.error('Writable output must be private, not a symlink: '+output)

def require_host_targets(targets):
    command=['make','-q' if args.reuse_built_host_tree else '-j8',*targets]
    result=subprocess.run(command,cwd=ROOT/'.deps/wine/runtime/build',capture_output=True,text=True)
    if result.returncode:
        raise SystemExit('Host targets are not ready for read-only reuse; rebuild them in an independent tree\n'+
                         result.stdout+result.stderr if args.reuse_built_host_tree else result.stdout+result.stderr)
if not __import__('re').fullmatch(r'[0-9]{2}\.[0-9]{2}',args.app_version):
    parser.error('app-version must be NN.NN')
mangohud_enabled=args.mangohud=='enabled'
work=ROOT/'build/wine-hardware-w303';app=work/'app';out=ROOT/'out/wine-hardware-w303'
HW_BUILD_ID=work.name.rsplit('-',1)[1].upper()  # W303: the build this script makes (its work folder's name)
app.mkdir(parents=True,exist_ok=True);out.mkdir(parents=True,exist_ok=True)
base=json.loads((ROOT/'build/wine-boot/link-report.json').read_text())
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
for name,digest in base['object_hashes'].items():
    if sha(ROOT/name)!=digest:raise SystemExit('Wine object differs from proven link: '+name)
flags=base['helper_compile_flags']
flags=[*flags,'-DPW_IMAGE_VIEW_FD_RELEASE='+str(int(args.image_view_fd_release))]
present_pixels=json.loads((ROOT/'build/win32u-ps4/report.json').read_text())['pixel_sources']
for name,digest in present_pixels.items():
    if sha(ROOT/name)!=digest:raise SystemExit('Packed pixel presentation input differs from build: '+name)
if 'win32u_refresh' in base:
    refresh=base['win32u_refresh']
    if refresh['builder_sha256']!=sha(ROOT/'tools/relink-win32u-boot.py'):
        raise SystemExit('win32u boot consumer differs from its relink producer')
    if refresh['producer_report_sha256']!=sha(ROOT/'build/win32u-ps4/report.json'):
        raise SystemExit('win32u objects changed after boot relink')
def run(command):
    with (work/'build.log').open('a') as log:
        subprocess.run(list(map(str,command)),cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,check=True)
renamed=work/'wine_boot_entry.o'
run([*flags,'-Dmain=pw_wine_boot_main','-c',ROOT/'native/wine_boot.c','-o',renamed])
wrapper=work/'wine_hardware.o';run([*flags,'-DPW_MANGOHUD_LAYER_ENABLED='+str(int(mangohud_enabled)),
    '-DPW_PERF_DIAGNOSTICS='+str(int(args.performance_diagnostics)),
    '-DHW_VERSION="'+args.app_version+'"',
    '-I'+str(ROOT/'native'),'-c',ROOT/'native/wine_hardware.c','-o',wrapper])
heap=work/'native_heap.o';run([*flags,'-c',ROOT/'native/native_heap.c','-o',heap])
telemetry=work/'telemetry.o';run([*flags,'-I'+str(ROOT/'platform/ps4'),'-c',ROOT/'native/telemetry.c','-o',telemetry])
# W135: the 32-bit compatibility-mode probe (phase 5)
compat32=work/'compat32_probe.o';run([*flags,'-c',ROOT/'native/compat32_probe.c','-o',compat32])
dos_audio=work/'dos_audio.o';run([*flags,'-I'+str(ROOT/'platform/ps4'),'-c',ROOT/'native/dos_audio.c','-o',dos_audio])
fs_override=work/'pw_wine_fs.o'
run([*flags,'-c',ROOT/'platform/ps4/pw_wine_fs.c','-o',fs_override])
# W136: the signal adapter with the raw entry native 32-bit code needs (phase 5A)
signals_override=work/'pw_wine_signals.o'
run([*flags,'-c',ROOT/'platform/ps4/pw_wine_signals.c','-o',signals_override])
delete_server=json.loads((ROOT/'build/delete-server-ps4/report.json').read_text())
if sha(ROOT/delete_server['object'])!=delete_server['object_sha256']:
    raise SystemExit('Delete-server audit object differs from its build report')
directory_build=json.loads((ROOT/'build/directory-ps4/report.json').read_text())
if sha(ROOT/directory_build['object'])!=directory_build['object_sha256']:
    raise SystemExit('Directory file object differs from its build report')
telemetry_build=json.loads((ROOT/'build/telemetry-ps4/report.json').read_text())
if sha(ROOT/telemetry_build['object'])!=telemetry_build['object_sha256']:
    raise SystemExit('Telemetry system object differs from its build report')
for key in ('gpu_source','gpu_library'):
    if sha(pathlib.Path(telemetry_build[key]))!=telemetry_build[key+'_sha256']:
        raise SystemExit('Telemetry GPU input changed: '+key)
sink=work/'sink.c';sink.write_text((ROOT/'platform/ps4/pw_wine_sink_ps4.c').read_text().replace('"/data/frames','"/data/orbisdesk/w303/frames'))
# W027: at most 8 BMP dumps (explorer builds its desktop over several frames); process time in the frame markers.
sink_obj=work/'sink.o';run([*flags,'-I'+str(ROOT/'native'),'-DPW_SINK_MAX_DUMPS=8','-DPW_SINK_TIMING=1','-DPW_SINK_EXTERNAL_INPUT','-DPW_SINK_ASYNC','-DPW_SINK_GPU','-c',sink,'-o',sink_obj])
# W028: controller input and the pointer position the sink draws.
pad=work/'hw_pad.o';run([*flags,'-c',ROOT/'native/hw_pad.c','-o',pad])
# W236: the control overlay (L3+R3), driven by the pad thread and drawn by the sink
overlay_obj=work/'hw_overlay.o';run([*flags,'-I'+str(ROOT/'native'),'-c',ROOT/'native/hw_overlay.c','-o',overlay_obj])
# Per-EXE CPUID identity: HDE32 decodes loaded PE32 code before marking exact CPUID sites as same-size UD2 traps.
hde32_obj=work/'hde32.o';run([*flags,'-I'+str(ROOT/'third_party/hde32'),'-c',ROOT/'third_party/hde32/hde32.c','-o',hde32_obj])
cpu_profile_obj=work/'pw_cpu_profile_runtime.o';run([*flags,'-I'+str(ROOT/'platform/ps4'),'-I'+str(ROOT/'third_party/hde32'),
    '-c',ROOT/'platform/ps4/pw_cpu_profile_runtime.c','-o',cpu_profile_obj])
# PS4 Home-screen tiles (docs/HOME_TILES.md): the manager Big Picture calls to install and remove a game's tile,
# and the generator of the tile's package, with the game's name and picture (native/home_link_pkg.c,
# LGPL-3.0-or-later, from LibOrbisPkg), and the tile's picture for the start screen (native/home_link_cover.c, the
# SDK's stb_image v2.25, PNG only). One object whose only globals are the pw_home_link_* calls.
HOME_LINK_STB={'stb_image.h':'281c4f378083e1f195cd06fb98f1ec7eb9749353eb19c915f17c2af46abbafee'}
for header,expected in HOME_LINK_STB.items():
    if sha(sdk/'include/stb'/header)!=expected:raise SystemExit('Unexpected SDK header: include/stb/'+header)
home_link_parts=[]
for name,source,extra in (('home_link_manager',ROOT/'native/home_link_manager.c',[]),
                          ('home_link_pkg',ROOT/'native/home_link_pkg.c',[]),
                          ('home_link_cover',ROOT/'native/home_link_cover.c',['-w'])):
    obj=work/(name+'.o');home_link_parts.append(obj)
    run([*flags,*extra,'-I'+str(ROOT/'native'),'-c',source,'-o',obj])
HOME_LINK_CALLS=['pw_home_link_available','pw_home_link_lookup','pw_home_link_create','pw_home_link_create_icon',
                 'pw_home_link_remove','pw_home_link_cover']
home_link_joined=work/'home_link_joined.o';run(['ld.lld','-r','-o',home_link_joined,*home_link_parts])
home_link_obj=work/'home_link.o'
run(['objcopy',*('--keep-global-symbol='+name for name in HOME_LINK_CALLS),home_link_joined,home_link_obj])
# W070 (H1): Mesa's RADV on GNM in Wine's ELF (tools/vk-h0, VARIANT=wine build in ~/vk-h0) and
# the G001 Vulkan probe in its in-Wine form (native/vk_probe/main.c, PW_VK_IN_WINE), which the
# launcher runs before Wine starts. libc++/libc++abi call pw_vk_pthread_once like Mesa does.
vk=pathlib.Path.home()/'vk-h0';mesa=vk/'build/mesa-wine'
vk_flags=['clang-19','--target=x86_64-pc-freebsd12-elf','-D__ORBIS__','-D__PS4__','-fPIC','-O2','-march=btver2',
          '-isysroot',str(sdk),'-isystem',str(sdk/'include'),'-I'+str(vk/'src/mesa/include')]
vk_probe=work/'vk_probe.o';run([*vk_flags,'-DPW_VK_IN_WINE','-Wno-format','-c',ROOT/'native/vk_probe/main.c','-o',vk_probe])
vk_runtime=work/'wine_vk_runtime.o';run([*flags,'-c',ROOT/'native/wine_vk_runtime.c','-o',vk_runtime])
# W158: dlopen/dlsym/dlerror/dlclose without musl's per-thread error state (platform/ps4/pw_wine_dl.c)
dl_override=work/'pw_wine_dl.o';run([*flags,'-c',ROOT/'platform/ps4/pw_wine_dl.c','-o',dl_override])
# W142 (phase 6): the sink's output through RADV (native/hw_sink_gpu); its SPIR-V comes from the
# GLSL next to it, compiled here by the glslang of ~/vk-h0/host-tools.
sink_gpu_dir=ROOT/'native/hw_sink_gpu';shader_dir=work/'sink-gpu-shaders';shader_dir.mkdir(exist_ok=True)
for stage in ('vert','frag'):
    run([vk/'host-tools/bin/glslang','-V','--target-env','vulkan1.1','--vn','screen_'+stage,
         '-o',shader_dir/('screen_'+stage+'.h'),sink_gpu_dir/('screen.'+stage)])
# W153: and the fragment shader without image layers, used when the compiled one would read them
# with FLAT instructions (hw_sink_gpu.c pipeline_init)
run([vk/'host-tools/bin/glslang','-V','--target-env','vulkan1.1','-DPOOL_ONLY','--vn','screen_frag_pool',
     '-o',shader_dir/'screen_frag_pool.h',sink_gpu_dir/'screen.frag'])
# ESCALADO: and with the overlay's filters for image layers (bilinear, FSR1 EASU, EASU with RCAS), a pipeline of its own
# that hw_sink_gpu.c checks for FLAT apart, so nearest keeps the shader above
run([vk/'host-tools/bin/glslang','-V','--target-env','vulkan1.1','-DFILTERS','--vn','screen_frag_filter',
     '-o',shader_dir/'screen_frag_filter.h',sink_gpu_dir/'screen.frag'])
# Frame generation (docs/FRAME_GENERATION.md): its compute passes, precompiled like the sink's shaders (no GLSL
# compiler at run time); hw_sink_gpu.c includes framegen.inc.c, which includes these headers
for fg_pass in ('capture','coarse','fine','blend'):
    run([vk/'host-tools/bin/glslang','-V','--target-env','vulkan1.1','--vn','fg_'+fg_pass+'_comp',
         '-o',shader_dir/('fg_'+fg_pass+'_comp.h'),sink_gpu_dir/('fg_'+fg_pass+'.comp')])
sink_gpu=work/'hw_sink_gpu.o';run([*vk_flags,'-I'+str(shader_dir),'-c',sink_gpu_dir/'hw_sink_gpu.c','-o',sink_gpu])
cxx_libs=[]
for name in ('libc++.a','libc++abi.a'):
    renamed_lib=work/name.replace('.a','-vk.a')
    run(['objcopy','--redefine-sym','pthread_once=pw_vk_pthread_once',vk/'sysroot/lib'/name,renamed_lib]);cxx_libs.append(renamed_lib)
mesa_libs=[mesa/p for p in ('src/amd/vulkan/libvulkan_radeon.a','src/amd/common/libamd_common.a','src/amd/compiler/libaco.a',
    'src/amd/addrlib/libaddrlib.a','src/vulkan/util/libvulkan_util.a','src/compiler/spirv/libvtn.a','src/compiler/nir/libnir.a',
    'src/compiler/libcompiler.a','src/util/libxmlconfig.a','src/util/libmesa_util.a','src/util/libmesa_util_simd.a',
    'src/util/libmesa_util_clflush.a','src/util/libmesa_util_clflushopt.a','src/util/libparson.a','src/util/blake3/libblake3.a',
    'src/c11/impl/libmesa_util_c11.a')]
# Mesa is built with -fdata-sections and libc++ has prioritized constructors: the SDK link
# script leaves .data.* and .init_array.* as orphans (zero on the console, constructors not
# run; DolphinPS4 toolchain/ps4-love-style.cmake), so the link uses a copy that collects them.
link_script=work/'link.x';text=(sdk/'link.x').read_text()
for old,new in (('*(.init_array);','KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*))); KEEP(*(.init_array));'),
                ('*(.data)','*(.data .data.*)'),('*(.tdata)','*(.tdata .tdata.*)'),('*(.tbss)','*(.tbss .tbss.*)')):
    if old not in text:raise SystemExit('unexpected SDK link.x: no '+old)
    text=text.replace(old,new)
# W217: the image starts at EBOOT_BASE. lld puts __dso_handle at the ELF header, which is not
# loaded and stays at 0 once the image moves, out of R_X86_64_PC32 range of Mesa's C++
# objects; it only has to be an address of this image (__cxa_atexit).
if not text.startswith('SECTIONS\n{'):raise SystemExit('unexpected SDK link.x start')
text='SECTIONS\n{\n\t. = 0x%x;\n\tHIDDEN(__dso_handle = .);\n'%EBOOT_BASE+text[len('SECTIONS\n{'):]
link_script.write_text(text)
command=base['bootstrap_command'].copy();command[command.index('-o')+1]=str(work/'wine.elf')
# The CPU-profile runtime and its HDE32 decoder are linked into the proven boot
# probe, but the hardware image builds its own copies with the final hardware
# flags below. Older cached link reports can also retain copies from the boot
# work directory, so remove every inherited copy before adding the hardware
# objects. Otherwise a reused build workspace links the same global symbols
# twice (or mixes objects built with different flags).
command=[arg for arg in command if not (
    pathlib.PurePosixPath(arg).name in ('pw_cpu_profile_runtime.o','hde32.o')
    and '/build/' in arg
)]
system_original=str(ROOT/'build/wine-boot/system.o')
if command.count(system_original)!=1:raise SystemExit('Expected one proven Wine system object in link')
command=[str(ROOT/telemetry_build['object']) if arg==system_original else arg for arg in command]
command[1:1]=[str(telemetry),str(dos_audio),str(compat32)]
# W120: ntdll's virtual.c that loads the audio driver by name from the static table
# (tools/build-audio-ps4.py); the driver object itself comes through link-wine-boot.py.
audio_build=json.loads((ROOT/'build/audio-ps4/report.json').read_text())
if audio_build['builder_sha256']!=sha(ROOT/'tools/build-audio-ps4.py'):raise SystemExit('audio objects differ from their builder')
for part in ('virtual','driver'):
    if sha(ROOT/audio_build['objects'][part]['object'])!=audio_build['objects'][part]['sha256']:
        raise SystemExit('audio object changed after its build: '+part)
# W130: ntdll's env.c whose initial directory takes PW_PROGRAM_DIR (tools/build-env-ps4.py)
env_build=json.loads((ROOT/'build/env-ps4/report.json').read_text())
if env_build['builder_sha256']!=sha(ROOT/'tools/build-env-ps4.py') or sha(ROOT/env_build['object'])!=env_build['object_sha256']:
    raise SystemExit('env object differs from its build')
# alpha-4 (05.04: an env.c change from tools/prepare-wine-boot.py built into build/wine-boot/env.o never reached the
# title, because this link takes build/env-ps4/env.o): that object must come from the current overlay's env.c
if env_build['original_source_sha256']!=sha(ROOT/'.deps/wine/ps4-overlay/dlls/ntdll/unix/env.c'):
    raise SystemExit('env-ps4 object is older than the ps4-overlay env.c: run tools/build-env-ps4.py')
env_original=str(ROOT/'build/wine-boot/env.o')
if command.count(env_original)!=1:raise SystemExit('Expected one proven Wine env object in link')
command=[str(ROOT/env_build['object']) if arg==env_original else arg for arg in command]
# W136: ntdll's signal_x86_64.c with the host FS slot and raw registration (tools/build-signal-ps4.py)
signal_build=json.loads((ROOT/'build/signal-ps4/report.json').read_text())
if signal_build['builder_sha256']!=sha(ROOT/'tools/build-signal-ps4.py') or sha(ROOT/signal_build['object'])!=signal_build['object_sha256']:
    raise SystemExit('signal object differs from its build')
signal_original=str(ROOT/'build/wine-boot/signal_x86_64.o')
if command.count(signal_original)!=1:raise SystemExit('Expected one proven Wine signal object in link')
command=[str(ROOT/signal_build['object']) if arg==signal_original else arg for arg in command]
signals_original=str(ROOT/'build/wine-boot/pw_wine_signals.o')
if command.count(signals_original)!=1:raise SystemExit('Expected one signal adapter in link')
command=[str(signals_override) if arg==signals_original else arg for arg in command]
virtual_original=str(ROOT/'build/wine-boot/virtual.o')
if command.count(virtual_original)!=1:raise SystemExit('Expected one proven Wine virtual object in link')
command=[str(ROOT/audio_build['objects']['virtual']['object']) if arg==virtual_original else arg for arg in command]
# Alice 04.91 (run-0243): musl's own mmap/munmap too (native/native_heap.c), so the native heap takes direct memory
# when the flexible pool refuses a map (EINVAL); only malloc.lo, expand_heap.lo and libc's file maps reference them
heap_entries=('malloc','calloc','realloc','free','memalign','__memalign','aligned_alloc','posix_memalign','__mmap','__munmap')
command[1:1]=[str(heap),*('--wrap='+name for name in heap_entries)]
# W188: socket options through platform/ps4/pw_wine_sockopt.c (this link only), which turns the SDK's Linux numbers
# for the TCP, IP and IPv6 levels into the kernel's FreeBSD ones (TCP_KEEPIDLE was TCP_NOPUSH).
sockopt=work/'pw_wine_sockopt.o';run([*flags,'-c',ROOT/'platform/ps4/pw_wine_sockopt.c','-o',sockopt])
command[1:1]=['--wrap=setsockopt','--wrap=getsockopt',str(sockopt)]
# W195: the server's SIGUSR1 reaches one thread (platform/ps4/pw_wine_threads.c: kernel id to pthread_t,
# filled from pthread_create, this link only; tools/build-wine-delete-server.py revises server/ptrace.c).
threads=work/'pw_wine_threads.o';run([*flags,'-c',ROOT/'platform/ps4/pw_wine_threads.c','-o',threads])
command[1:1]=['--wrap=pthread_create',str(threads)]
# 05.51 (05.50 run-0150, Cyberpunk 2077): a direct map at NULL that fails (the kernel's default range is full) is
# asked again from Crema's GPU window hint, 256 GiB (platform/ps4/pw_map_hint.c, this link only)
map_hint=work/'pw_map_hint.o';run([*flags,'-c',ROOT/'platform/ps4/pw_map_hint.c','-o',map_hint])
command[1:1]=['--wrap=sceKernelMapDirectMemory',str(map_hint)]
# 05.17: the stall sampler (platform/ps4/pw_stall_sample.c): SIGPROF to running Wine threads, only with
# /data/orbisdesk/stallsample.on (native/wine_hardware.c sets PW_STALLSAMPLE)
stall_sample=work/'pw_stall_sample.o';run([*flags,'-c',ROOT/'platform/ps4/pw_stall_sample.c','-o',stall_sample])
command[1:1]=[str(stall_sample),str(cpu_profile_obj),str(hde32_obj)]
command[command.index('--script')+1]=str(link_script)
first_lib=next(i for i,arg in enumerate(command) if arg.startswith('-L'))
command[first_lib:first_lib]=[str(dl_override),str(vk_probe),str(vk_runtime),str(sink_gpu),'--whole-archive',*map(str,mesa_libs),'--no-whole-archive',
                              str(vk/'sysroot/lib/libz.a'),*map(str,cxx_libs)]
if command.count(str(ROOT/'build/wine-boot/pw_wine_fs.o'))!=1:
    raise SystemExit('Expected exactly one filesystem adapter in the saved link')
command=[str(fs_override) if arg==str(ROOT/'build/wine-boot/pw_wine_fs.o') else arg for arg in command]
if command.count(str(ROOT/'build/wine-server/inprocess.o'))!=1:
    raise SystemExit('Expected exactly one combined server object in the saved link')
command=[str(ROOT/delete_server['object']) if arg==str(ROOT/'build/wine-server/inprocess.o') else arg for arg in command]
if command.count(str(ROOT/'build/wine-boot/file.o'))!=1:
    raise SystemExit('Expected exactly one Wine file object in the saved link')
command=[str(ROOT/directory_build['object']) if arg==str(ROOT/'build/wine-boot/file.o') else arg for arg in command]
command=[str(renamed) if arg==str(ROOT/'build/wine-boot/wine_boot.o') else
         str(sink_obj) if arg==str(ROOT/'build/wine-boot/pw_wine_sink_ps4.o') else arg for arg in command]
# B1 (pe32-en-explorer-plan.md P1): ntdll's Unix units with WoW64 per thread and the late 32-bit world
# (tools/build-wow64-world-ps4.py) in place of the objects above. Its inputs are the sources those were
# built from: a changed input means that builder has to run again.
world_build=json.loads((ROOT/'build/wow64-world-ps4/report.json').read_text())
if world_build['builder_sha256']!=sha(ROOT/'tools/build-wow64-world-ps4.py'):raise SystemExit('wow64 world objects differ from their builder')
for source,digest in world_build['inputs'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('wow64 world input changed; run tools/build-wow64-world-ps4.py: '+source)
for source,digest in world_build['quiescence_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('native quiescence input differs from build: '+source)
for source,digest in world_build['fd_pressure_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('descriptor pressure policy differs from build: '+source)
for replaced,entry in world_build['replaces'].items():
    if sha(ROOT/entry['object'])!=entry['sha256']:raise SystemExit('wow64 world object changed after its build: '+entry['object'])
    if command.count(str(ROOT/replaced))!=1:raise SystemExit('Expected one '+replaced+' in the link')
    command=[str(ROOT/entry['object']) if arg==str(ROOT/replaced) else arg for arg in command]
# Operation instrumentation uses the exact Unix ABI and leaves Nt* return values
# and side effects intact. The sync replacement only drops unused rusage queries
# from a nonzero NtDelayExecution; zero-yield status keeps the original path.
subprocess.run([sys.executable,str(ROOT/'tools/build-wine-optrace.py')],cwd=ROOT,check=True)
optrace=json.loads((ROOT/'build/wine-optrace/report.json').read_text())
for name,digest in (optrace['inputs']|optrace['source_hashes']).items():
    if sha(ROOT/name)!=digest:raise SystemExit('operation trace input changed: '+name)
if sha(ROOT/optrace['replaces'])!=optrace['original_sync_object_sha256']:raise SystemExit('operation trace base sync object changed')
for entry in optrace['objects'].values():
    if sha(ROOT/entry['path'])!=entry['sha256']:raise SystemExit('operation trace object changed')
original_sync=str(ROOT/optrace['replaces'])
if command.count(original_sync)!=1:raise SystemExit('Expected one original sync object')
command=[str(ROOT/optrace['objects']['sync']['path']) if x==original_sync else x for x in command]
original_file=str(ROOT/optrace['replaces_file'])
if sha(ROOT/optrace['replaces_file'])!=optrace['original_file_object_sha256']:raise SystemExit('operation trace base file object changed')
if command.count(original_file)!=1:raise SystemExit('Expected one world file object')
command=[str(ROOT/optrace['objects']['file']['path']) if x==original_file else x for x in command]
command[1:1]=[str(ROOT/optrace['objects']['optrace']['path']),*('--wrap='+name for name in optrace['wraps'])]
# Wine's client server.c uses writev for requests with data. Redirect just that object
# so every Wine client uses bounded writes, including the title's HID thread (run-0147).
request_client=ROOT/'build/wow64-world-ps4/server.o'
request_client_chunked=work/'server-request-chunks.o'
request_writer_source=ROOT/'platform/ps4/pw_wine_request_write.c'
request_writer=work/'pw_wine_request_write.o'
if command.count(str(request_client))!=1:
    raise SystemExit('Expected exactly one Wine client request object in the link')
def undefined_symbols(obj):
    listing=subprocess.check_output(['llvm-nm-19','--undefined-only',str(obj)],text=True)
    return {line.split()[-1] for line in listing.splitlines() if line.strip()}
original_imports=undefined_symbols(request_client)
if 'writev' not in original_imports:
    raise SystemExit('Wine client object no longer calls writev')
run(['llvm-objcopy-19','--redefine-sym=writev=pw_wine_request_writev',request_client,request_client_chunked])
if undefined_symbols(request_client_chunked)!=(original_imports-{'writev'})|{'pw_wine_request_writev'}:
    raise SystemExit('Unexpected Wine client imports after request writer substitution')
run([*flags,'-c',request_writer_source,'-o',request_writer])
command[command.index(str(request_client))]=str(request_client_chunked)
command[1:1]=[str(request_writer)]
# Keep the proven library search order: build/wine-boot/lib/libc.a must win over the SDK
# libc.a, whose readlink/lstat are raw FreeBSD syscalls (ENOSYS for W001 on hardware).
# The Steam client inside the title (tools/build-steam-hosted.py): one object whose only globals are
# pw_hw_steam_open/draw/pad/active (native/hw_pad.c, the sink), and its files for C:\orbis (below)
steam_build=json.loads((ROOT/'build/steam-hosted/manifest.json').read_text())
steam_object=ROOT/steam_build['object']
if sha(steam_object)!=steam_build['object_sha256']:raise SystemExit('Steam object differs from its build')
for source,digest in steam_build['sources_sha256'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('Steam source differs from its producer: '+source)
command[1:1]=[str(steam_object)]
command[1:1]=['--wrap=exit','--wrap=_exit','--wrap=sceKernelDebugOutText','--wrap=write','--wrap=vfprintf','--wrap=fprintf','--wrap=fputs','--wrap=fwrite',str(wrapper),str(pad),str(overlay_obj),str(home_link_obj)];command+=['-lSceSysmodule','-lSceSystemService','-lScePad','-lSceUserService','-lSceRtc','-lSceAudioOut','-lSceNet']
run(command)
def symbols(elf,flag):
    listing=subprocess.run(['llvm-nm-14',flag,str(elf)],capture_output=True,text=True,check=True).stdout
    return {line.split()[-1] for line in listing.splitlines() if line.strip()}
captured=sorted(symbols(ROOT/'build/wine-boot/bootstrap.elf','--undefined-only')&symbols(work/'wine.elf','--defined-only'))
if captured:raise SystemExit('kernel imports of the proven ELF became static definitions: '+', '.join(captured))
# PS4 Home tiles: the forwarder may import only what a running eboot imports, and this build's wine.elf is that eboot.
# A clean workspace (the CI product build) has no earlier wine.elf, so the forwarder is made here, after the link.
if args.home_forwarder=='build':
    run([sys.executable,str(ROOT/'tools/build-home-forwarder.py'),'--proven-from',str(work/'wine.elf'),
         '--proven-imports',str(ROOT/'tools/home-forwarder-proven-imports.txt')])
env=dict(os.environ,OO_PS4_TOOLCHAIN=str(sdk))
# W303: relative paths from the work folder: create-fself records its -in path in the SELF
with (work/'build.log').open('a') as log:subprocess.run([str(sdk/'bin/linux/create-fself'),'-in=wine.elf',
    '-out=wine.oelf','--eboot',str(app.relative_to(work)/'eboot.bin'),'--paid','0x3800000000000011'],
    cwd=work,env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
(work/'wine.exec.oelf').write_bytes(set_exec_type(work/'wine.oelf',app/'eboot.bin'))
# Phase B / P014 (separate-process research): the slim Wine child, bundled at /app0/pop-wine-join.elf. Built
# with the PS4 payload SDK (like elfldr's own samples) so the GoldHEN resident loader's ELF path runs it;
# the eboot's PWSEP watcher (native/pop_loader_spawn.h) sends it to the loader and it joins THIS title's
# in-process wineserver by path (native/process_p014_child.c). Loader-dependent substrate, not shippable.
PAYLOAD_SDK=ROOT/'.deps/process-loader/sdk/ps4-payload-sdk'
sep_child_elf=app/'pop-wine-join.elf'
subprocess.run([str(PAYLOAD_SDK/'bin/orbis-clang'),'-Wall','-O2','-ffile-prefix-map=%s=.'%ROOT,
                '-I',str(ROOT/'native'),'-o',str(sep_child_elf),str(ROOT/'native/process_p014_child.c')],
               cwd=ROOT,env=dict(os.environ,PS4_PAYLOAD_SDK=str(PAYLOAD_SDK)),check=True)
# PoP D.7 (hardware 2026-11-13: after a console reboot separate programs failed until the loader was sent from a PC):
# the resident loader the title sends to GoldHEN BinLoader (127.0.0.1:9090) when it does not answer
# (native/pop_loader_spawn.h). The same verified build tools/start-process-loader.py sends (tools/build-process-loader.py,
# pinned by tools/process-loader.lock.json), with its GPL-3.0-or-later corresponding source next to it.
loader_dir=ROOT/'out/process-loader'
loader_manifest=json.loads((loader_dir/'manifest.json').read_text())
loader_raw=(loader_dir/'elfldr.elf').read_bytes()
if hashlib.sha256(loader_raw).hexdigest()!=loader_manifest['artifacts']['elfldr.elf']['sha256']:
    raise SystemExit('out/process-loader/elfldr.elf differs from its manifest')
(app/'elfldr.elf').write_bytes(loader_raw)
shutil.copyfile(loader_dir/'upstream-source.tar.gz',app/'elfldr-source.tar.gz')
# Stage the same sealed prefix without DOS links: PS4 applications cannot use symbolic
# links, so pw_wine_fs serves c: and z: from a fixed mount table.
data=work/'runtime';data.mkdir(exist_ok=True)
# PoP (2026-11-20): Wine for separate processes, the PRX native/process_p014_child.c loads from
# /data/orbisdesk/pop-wine-child.prx. It used to go up only with tools/upload-pop-separate.py, so no package carried
# it: after a clean install the child found none and showed its P015 test window instead of the program. It is
# built here from this link command (tools/build-pop-wine-child.py) and installed with the runtime.
import importlib.util
pop_spec=importlib.util.spec_from_file_location('pop_wine_child_builder',ROOT/'tools/build-pop-wine-child.py')
pop_builder=importlib.util.module_from_spec(pop_spec);pop_spec.loader.exec_module(pop_builder)
pop_builder.build_wine_prx(command,{'client_object':str(request_client_chunked.relative_to(ROOT)),
    'client_object_sha256':sha(request_client_chunked),'writer_object':str(request_writer.relative_to(ROOT)),
    'writer_object_sha256':sha(request_writer)},performance_diagnostics=args.performance_diagnostics)
(data/'orbisdesk').mkdir(exist_ok=True)
shutil.copyfile(pop_builder.WORK/'pop-wine-child.prx',data/'orbisdesk/pop-wine-child.prx')
prefix=data/'wine-prefix';prefix.mkdir(exist_ok=True)
package=ROOT/'reports/increment15/prefix-package'
wine_commit=json.loads((ROOT/'build/wine-boot/report.json').read_text())['wine_commit']
verified=validate_package(package,wine_commit)
with tarfile.open(package/'prefix.tar.gz') as archive:
    for member in archive:
        relative=pathlib.PurePosixPath(member.name).relative_to('prefix')
        dest=prefix.joinpath(*relative.parts)
        if member.isdir():dest.mkdir(parents=True,exist_ok=True)
        elif member.isfile():
            dest.parent.mkdir(parents=True,exist_ok=True)
            with archive.extractfile(member) as src,dest.open('wb') as target:shutil.copyfileobj(src,target)
        elif not member.issym():raise SystemExit('Unexpected prefix entry')
for folder in ('wine-home','wine/lib/wine/i386-windows','wine/lib/wine/x86_64-windows','wine/lib/wine/x86_64-unix','wine/share/wine/nls'):
    (data/folder).mkdir(parents=True,exist_ok=True)
# alpha-1: the prefix was made on the build PC as its user (W048); Wine runs as "orbis" (native/wine_boot.c).
# The registry's profile paths are rewritten to C:\users\orbis below (system.reg, user.reg, userdef.reg)
# and the host profile's folder is not shipped (W048's mirror makes the same tree for orbis).
host_profiles=[p for p in (prefix/'drive_c/users').iterdir() if p.is_dir() and p.name not in ('Public','orbis')]
if len(host_profiles)!=1:raise SystemExit('prefix: expected one host user profile, found '+str([p.name for p in host_profiles]))
HOST_PROFILE_REG='C:\\\\users\\\\'+host_profiles[0].name   # as written in a .reg file (C:\\users\\<name>)
def rename_host(text,name,values):
    """alpha-1: the name of the machine that made the prefix (this PC, or a CI runner) out of the shipped registry.
    values: {registry value: replacement}; each value must be there, and afterwards no old name may remain."""
    old=set()
    for value,new in values.items():
        key='"'+value+'"="';parts=text.split(key)
        if len(parts)<2:raise SystemExit(name+': expected a "'+value+'" value')
        for i in range(1,len(parts)):
            data,rest=parts[i].split('"',1)
            host=data.lstrip('\\')   # LOGONSERVER is \\NAME (written \\\\NAME in a .reg file)
            if not host:raise SystemExit(name+': empty "'+value+'"')
            old.add(host)
            parts[i]=data[:len(data)-len(host)]+new+'"'+rest
        text=key.join(parts)
    for host in old-{'ORBISDESK','orbisdesk'}:
        if host.lower() in text.lower():raise SystemExit(name+': the build machine name '+host+' is still there')
    return text
def orbis_profile(text,name,required=True):
    """The host profile's registry paths as C:\\users\\orbis; where required the name must be there (a prefix change shows)."""
    if required and HOST_PROFILE_REG not in text:raise SystemExit(name+': expected '+HOST_PROFILE_REG)
    text=text.replace(HOST_PROFILE_REG+'\\\\','C:\\\\users\\\\orbis\\\\').replace(HOST_PROFILE_REG+'"','C:\\\\users\\\\orbis"')
    if HOST_PROFILE_REG.lower() in text.lower():raise SystemExit(name+': host profile path left after rewrite')
    return text
# (a prefix made from the closure alone has no profile paths in userdef.reg; W303)
userdef_reg=prefix/'userdef.reg';userdef_reg.write_text(orbis_profile(userdef_reg.read_text(),'userdef.reg',required=False))
shutil.copyfile(ROOT/'out/console32-bare.exe',data/'console32.exe')
runtime=json.loads((ROOT/'out/wine/wine-runtime-manifest.json').read_text())
def copy_verified(source,target,digest):
    if sha(source)!=digest:raise SystemExit('Runtime input hash mismatch: '+str(source))
    shutil.copyfile(source,target)
for e in runtime['modules']:copy_verified(ROOT/'out/wine'/e['path'],data/'wine/lib/wine/i386-windows'/e['name'],e['sha256'])
for e in runtime['data']:
    source=ROOT/'out/wine'/e['path'];copy_verified(source,data/'wine/share/wine/nls'/source.name,e['sha256'])
pe64=json.loads((ROOT/'out/wine-pe64/manifest.json').read_text())
for e in pe64['modules'].values():
    source=ROOT/'out/wine-pe64'/e['path'];copy_verified(source,data/'wine/lib/wine/x86_64-windows'/source.name,e['sha256'])
cpu=json.loads((ROOT/'out/wowprospero-ps4/manifest.json').read_text())
for e in cpu['modules'].values():
    source=ROOT/'out/wowprospero-ps4'/e['path'];copy_verified(source,data/'wine/lib/wine/x86_64-windows'/source.name,e['sha256'])
shutil.copyfile(ROOT/'out/wowprospero-ps4/x86_64-windows/wowprospero.dll',prefix/'drive_c/windows/system32/wowprospero.dll')
# W137: wow64native.dll (32-bit code in compatibility mode) and the wow64.dll that chooses it, with
# wowprospero.dll as fallback (tools/build-wow64native-ps4.py); this wow64.dll replaces the one above.
native_cpu=json.loads((ROOT/'out/wow64native-ps4/manifest.json').read_text())
if native_cpu['builder_sha256']!=sha(ROOT/'tools/build-wow64native-ps4.py'):raise SystemExit('wow64native differs from its builder')
if native_cpu['qpc_source_sha256']!=sha(ROOT/'platform/ps4/pw_wow64_qpc.inc.c'):
    raise SystemExit('WoW64 fast crossings source changed after staging the CPU provider')
for e in native_cpu['modules'].values():
    source=ROOT/'out/wow64native-ps4'/e['path'];copy_verified(source,data/'wine/lib/wine/x86_64-windows'/source.name,e['sha256'])
shutil.copyfile(ROOT/'out/wow64native-ps4/x86_64-windows/wow64native.dll',prefix/'drive_c/windows/system32/wow64native.dll')
# W119: i386 DLLs for 32-bit games (tools/stage-wine-i386.py: DirectDraw/D3D, DirectInput,
# DirectPlay, DirectSound, Winsock 1, Vulkan), in syswow64 and the i386 builtin folder.
wow32=json.loads((ROOT/'out/wine-i386/manifest.json').read_text())
if wow32['builder_sha256']!=sha(ROOT/'tools/stage-wine-i386.py'):raise SystemExit('i386 DLLs differ from their stager')
for name,e in wow32['modules'].items():
    source=ROOT/'out/wine-i386'/e['path']
    for target in (data/'wine/lib/wine/i386-windows'/name,prefix/'drive_c/windows/syswow64'/name):
        copy_verified(source,target,e['sha256'])
# W138: DirectMusic's software synthesizer for 32-bit programs (tools/build-dmsynth-i386.py);
# W139: also its dmband.dll with GUID_Download, and W140 its dmime.dll with General MIDI drums;
# both replace the ones staged above.
dmsynth=json.loads((ROOT/'out/dmsynth-i386/manifest.json').read_text())
if dmsynth['builder_sha256']!=sha(ROOT/'tools/build-dmsynth-i386.py'):raise SystemExit('dmsynth differs from its builder')
for name,e in dmsynth['modules'].items():
    for target in (data/'wine/lib/wine/i386-windows'/name,prefix/'drive_c/windows/syswow64'/name):
        copy_verified(ROOT/'out/dmsynth-i386'/e['path'],target,e['sha256'])
# W124: DXVK (tools/stage-dxvk.py) as the native d3d8/d3d9/d3d10core/d3d11 of both views,
# chosen by user.reg DllOverrides below. Its 64-bit dxgi.dll is not staged: Wine's builtin dxgi
# stays the one the Khronos loader and MangoHud use (W087), and 64-bit programs share that
# process as guests (W052).
# W172 (phase 7): its 32-bit dxgi.dll goes to syswow64. A 32-bit program runs in its own process
# (W116) with Wine's builtin vulkan-1 and no Khronos loader, and DXVK's d3d10core/d3d11 need
# DXVK's dxgi. With "dxgi"="native,builtin" a 32-bit program finds DXVK's file there; in 64 bits
# system32\dxgi.dll is Wine's, which carries the builtin signature and so still loads as builtin.
# W190: DXVK's 64-bit dxgi.dll goes to system32 too. In W189 a 64-bit D3D11 program got past
# DXVK's device and memory, then Wine's dxgi refused DXVK's device for the swap chain ("This is
# not the device we're looking for"). Wine's builtin dxgi stays in lib/wine/x86_64-windows, and
# explorer.exe (every 64-bit guest shares its process and its AppDefaults) loads it by
# DllOverrides "dxgi"="builtin" (user.reg below). A 64-bit title that runs alone gets DXVK's.
dxvk=json.loads((ROOT/'out/dxvk/manifest.json').read_text())
if dxvk['builder_sha256']!=sha(ROOT/'tools/stage-dxvk.py'):raise SystemExit('DXVK differs from its stager')
for key,e in dxvk['files'].items():
    arch,name=key.split('/')
    folder=prefix/'drive_c/windows'/('system32' if arch=='x64' else 'syswow64')
    copy_verified(ROOT/'out/dxvk'/e['path'],folder/name,e['sha256'])
    # W192: and as dxvk_dxgi.dll, which Wine's dxgi (tools/build-dxgi-hw.py) loads beside itself
    # to create swap chains for DXVK devices in explorer's process; 05.90: x32 too, for the 32-bit
    # guests of explorer's 32-bit world (Far Cry 3 DX11), whose builtin i386 dxgi is the hardware one
    if key in ('x64/dxgi.dll','x32/dxgi.dll'):copy_verified(ROOT/'out/dxvk'/e['path'],folder/'dxvk_dxgi.dll',e['sha256'])
dxvk_alternate_root=ROOT/'out/dxvk-alternate'
dxvk_alternate=json.loads((dxvk_alternate_root/'manifest.json').read_text())
dxvk_alternate_pin=json.loads((ROOT/'product-assets.lock.json').read_text())['downloads']['dxvk-alternate']
if (dxvk_alternate['builder_sha256']!=sha(ROOT/'tools/stage-dxvk-alternate.py') or
        dxvk_alternate['version']!='3.1.1' or dxvk_alternate['archive_sha256']!=dxvk_alternate_pin['sha256'] or
        {k.replace('dxvk_dxgi.dll','dxgi.dll') for k in dxvk_alternate['files']}!=set(dxvk['files'])):  # its dxgi is dxvk_dxgi.dll
    raise SystemExit('Alternate DXVK manifest differs from its pinned recipe')
for key,entry in dxvk_alternate['files'].items():
    arch,name=key.split('/')
    folder=prefix/'drive_c/windows'/('system32' if arch=='x64' else 'syswow64')/'orbis-dxvk-3.1.1'
    folder.mkdir(parents=True,exist_ok=True)
    copy_verified(dxvk_alternate_root/key,folder/name,entry['sha256'])
# W303 06.36: dxvk-gplasync 2.7.1-1 and 3.1.1-1 (tools/stage-dxvk-async.py), per-game choices beside 3.1.1
dxvk_async=json.loads((ROOT/'out/dxvk-async/manifest.json').read_text())
dxvk_async_pins=json.loads((ROOT/'product-assets.lock.json').read_text())['downloads']
if (dxvk_async['builder_sha256']!=sha(ROOT/'tools/stage-dxvk-async.py') or
        {v:b['archive_sha256'] for v,b in dxvk_async['versions'].items()}!=
        {v+'-async':dxvk_async_pins['dxvk-async-'+v]['sha256'] for v in ('2.7.1','3.1.1')}):
    raise SystemExit('dxvk-async differs from its stager or its pins')
for version,block in dxvk_async['versions'].items():
    for key,entry in block['files'].items():
        arch,name=key.split('/')
        folder=prefix/'drive_c/windows'/('system32' if arch=='x64' else 'syswow64')/('orbis-dxvk-'+version)
        folder.mkdir(parents=True,exist_ok=True)
        copy_verified(ROOT/'out/dxvk-async'/version/key,folder/name,entry['sha256'])
# alpha-4: vkd3d-proton (tools/stage-vkd3d-proton.py) as the native d3d12/d3d12core of 64-bit programs, chosen by
# user.reg DllOverrides below: Direct3D 12 for every program, not only those that carry their own copy (VF3 recomp).
# Its swap chains go through DXVK's dxgi (tools/build-dxgi-hw.py); x86 is not staged (the stager says why).
vkd3d=json.loads((ROOT/'out/vkd3d-proton/manifest.json').read_text())
if vkd3d['builder_sha256']!=sha(ROOT/'tools/stage-vkd3d-proton.py'):raise SystemExit('vkd3d-proton differs from its stager')
for key,e in vkd3d['files'].items():
    arch,name=key.split('/')
    if arch!='x64':raise SystemExit('vkd3d-proton: only x64 is staged, not '+key)
    copy_verified(ROOT/'out/vkd3d-proton'/e['path'],prefix/'drive_c/windows/system32'/name,e['sha256'])
# W128: the hardware 32-bit ddraw (tools/build-ddraw-hw.py): with wined3d's Vulkan renderer a
# windowed primary is presented through the back buffer (the Vulkan front buffer has no drawable).
ddraw_hw=json.loads((ROOT/'out/ddraw-hw/manifest.json').read_text())
if ddraw_hw['builder_sha256']!=sha(ROOT/'tools/build-ddraw-hw.py'):raise SystemExit('ddraw differs from its builder')
for target in (data/'wine/lib/wine/i386-windows/ddraw.dll',prefix/'drive_c/windows/syswow64/ddraw.dll'):
    copy_verified(ROOT/'out/ddraw-hw'/ddraw_hw['ddraw']['path'],target,ddraw_hw['ddraw']['sha256'])
# W166: the 32-bit winevulkan.dll with prospero-win's Vulkan call batching (tools/build-winevulkan-batch.py),
# over the staged one; its Unix side is in the ELF from the same tree (tools/build-winevulkan-ps4.py).
vk_batch=json.loads((ROOT/'out/winevulkan-batch/manifest.json').read_text())
if vk_batch['builder_sha256']!=sha(ROOT/'tools/build-winevulkan-batch.py'):raise SystemExit('winevulkan batch differs from its builder')
if vk_batch.get('hotpath_patch_sha256')!=sha(ROOT/'tools/wine_vk_batch_hotpath.py'):raise SystemExit('winevulkan hotpath patch differs from its build')
for name in ('tools/wine_vk_descriptor_cache.py','platform/ps4/pw_vk_descriptor_cache.h','platform/ps4/pw_vk_descriptor_cache_pe.inc.c'):
    if vk_batch.get('descriptor_sources',{}).get(name)!=sha(ROOT/name):raise SystemExit('winevulkan descriptor cache differs from its build: '+name)
for target in (data/'wine/lib/wine/i386-windows/winevulkan.dll',prefix/'drive_c/windows/syswow64/winevulkan.dll'):
    copy_verified(ROOT/'out/winevulkan-batch'/vk_batch['winevulkan']['path'],target,vk_batch['winevulkan']['sha256'])
# W160: the 32-bit wined3d with command stream timing (tools/build-wined3d-hw.py), over the staged one.
wined3d_hw=json.loads((ROOT/'out/wined3d-hw/manifest.json').read_text())
if wined3d_hw['builder_sha256']!=sha(ROOT/'tools/build-wined3d-hw.py'):raise SystemExit('wined3d differs from its builder')
for target in (data/'wine/lib/wine/i386-windows/wined3d.dll',prefix/'drive_c/windows/syswow64/wined3d.dll'):
    copy_verified(ROOT/'out/wined3d-hw'/wined3d_hw['wined3d']['path'],target,wined3d_hw['wined3d']['sha256'])
# W287 (the overlay's GRAFICOS): Wine's own i386 d3d8 and d3d9 (on wined3d) in syswow64\pw-wined3d, which the guests'
# ntdll loads for a 32-bit guest whose AppDefaults\<exe>\DllOverrides asks for builtin (tools/build-guest-hw.py);
# syswow64's d3d8 and d3d9 stay DXVK's.
(prefix/'drive_c/windows/syswow64/pw-wined3d').mkdir(exist_ok=True)
for name in ('d3d8.dll','d3d9.dll'):
    e=wow32['modules'][name]
    copy_verified(ROOT/'out/wine-i386'/e['path'],prefix/'drive_c/windows/syswow64/pw-wined3d'/name,e['sha256'])
# W120: the 64-bit Windows audio DLLs (mmdevapi, dsound, msacm32) from the same stager.
for name,e in wow32['modules_x64'].items():
    source=ROOT/'out/wine-i386'/e['path']
    for target in (data/'wine/lib/wine/x86_64-windows'/name,prefix/'drive_c/windows/system32'/name):
        copy_verified(source,target,e['sha256'])
# W261 (W259/W260: games found Wine DLLs missing one at a time): the rest of the tree's modules a program could import,
# in syswow64 (i386) or system32 (x86_64) only: none has a Unix side, and Wine loads a builtin found there (as the
# sealed prefix's own modules); their registration is appended to system.reg below.
vkd3d_system32={key.split('/')[1] for key in vkd3d['files']}
for arch,windows in (('i386-windows','syswow64'),('x86_64-windows','system32')):
    for name,e in wow32['w261'][arch].items():
        # alpha-4 (05.13 shipped Wine's d3d12/d3d12core over vkd3d-proton's): system32 keeps the vkd3d-proton copies
        if windows=='system32' and name in vkd3d_system32:continue
        copy_verified(ROOT/'out/wine-i386'/e['path'],prefix/'drive_c/windows'/windows/name,e['sha256'])
# 05.97 (Far Cry 3): XAudio2 with FAudio's decode taking its destination after OnBufferStart (tools/build-faudio-hw.py);
# they replace the W261 copies above in both views.
faudio_hw=json.loads((ROOT/'out/faudio-hw/manifest.json').read_text())
if faudio_hw['builder_sha256']!=sha(ROOT/'tools/build-faudio-hw.py'):raise SystemExit('XAudio2 differs from its builder')
for arch,windows in (('i386-windows','syswow64'),('x86_64-windows','system32')):
    for name,e in faudio_hw['modules'][arch].items():
        if name not in wow32['w261'][arch]:raise SystemExit(f'{name} ({arch}) is not one of the W261 modules it replaces')
        copy_verified(ROOT/'out/faudio-hw'/e['path'],prefix/'drive_c/windows'/windows/name,e['sha256'])
# ICU's data for Wine's icu.dll (time zones, locales). Wine sets WINEDATADIR in every process, and then ICU reads only
# <WINEDATADIR>\nls\icudtl.dat (libs/icucommon/putil.cpp), which is /data/wine/share/wine/nls here (WINE_PS4_DATA_DIR).
# Without it, MSVC's std::chrono time-zone database (msvcp140_atomic_wait.dll's __std_tzdb_get_time_zones) failed and
# F-ZERO GLINUX's moderngekko-run.exe ended with abort() ("Internal error loading IANA database information"; 05.41
# run-0112, exit status 3). A copy in C:\windows\globalization\icu is not read (run-0113, 0114). That folder is in
# the read-only package, so the file cannot be added on the console.
ICU_DATA_SHA256='9546414797ef032962d166fa2863b3e6e1053461cc19c7815a7d6d8672cb830d'
copy_verified(ROOT/'.deps/wine/source/nls/icudtl.dat',data/'wine/share/wine/nls/icudtl.dat',ICU_DATA_SHA256)
# W280 (W278: GTA San Andreas ends on wmvcore's delay-load of winegstreamer.dll, absent here): wmvcore.dll whose
# readers fail with ERR "PWWMV" and HRESULT_FROM_WIN32 when winegstreamer.dll does not load (tools/build-wmvcore-hw.py);
# it replaces the W261 copies above and goes to the builtin folders too.
wmvcore_hw=json.loads((ROOT/'out/wmvcore-hw/manifest.json').read_text())
if wmvcore_hw['builder_sha256']!=sha(ROOT/'tools/build-wmvcore-hw.py'):raise SystemExit('wmvcore differs from its builder')
for arch,windows in (('i386-windows','syswow64'),('x86_64-windows','system32')):
    e=wmvcore_hw['modules'][arch]
    for target in (data/'wine/lib/wine'/arch/'wmvcore.dll',prefix/'drive_c/windows'/windows/'wmvcore.dll'):
        copy_verified(ROOT/'out/wmvcore-hw'/e['path'],target,e['sha256'])
# Issue #226 (05.38 run-0097: Skyrim Special Edition's music and voices silent, wmadmod.dll not found 177 times):
# wmadmod.dll decoding WMA, xWMA and XMA2 with FFmpeg's libavcodec (tools/build-wmadmod-hw.py). Wine's own
# wmadmod.dll stays left out (it only forwards to winegstreamer). wmadmod.dll goes where wmvcore.dll goes; its
# FFmpeg DLLs (avcodec-pw-63.dll, avutil-pw-61.dll, named apart from any game's own) to system32/syswow64.
wmadmod_hw=json.loads((ROOT/'out/wmadmod-hw/manifest.json').read_text())
if wmadmod_hw['builder_sha256']!=sha(ROOT/'tools/build-wmadmod-hw.py'):raise SystemExit('wmadmod differs from its builder')
for arch,windows in (('i386-windows','syswow64'),('x86_64-windows','system32')):
    for name,e in wmadmod_hw['modules'][arch].items():
        targets=[prefix/'drive_c/windows'/windows/name]
        if name=='wmadmod.dll':targets.append(data/'wine/lib/wine'/arch/name)
        for target in targets:copy_verified(ROOT/'out/wmadmod-hw'/e['path'],target,e['sha256'])
# W015: the PE64 GUI closure, fixtures and fonts, staged as run-linux-wine.py --wine-gui does.
gui=json.loads((ROOT/'out/wine-gui/manifest.json').read_text())
for e in gui['modules'].values():
    source=ROOT/'out/wine-gui'/e['path'];copy_verified(source,data/'wine/lib/wine/x86_64-windows'/source.name,e['sha256'])
for name in ('gui-window64.exe','gui-text64.exe'):
    copy_verified(ROOT/gui['targets'][name]['path'],prefix/'drive_c/orbis'/name,gui['targets'][name]['sha256'])
stage_fonts(ROOT,ROOT/'out/wine-gui',gui['fonts'],prefix)
# 2026-12-14: Times New Roman's metric twin, Liberation Serif 2.1.5 (tools/wine_fonts.py stage_liberation_serif;
# GOG Diablo's menus). Pinned in product-assets.lock.json; SIL OFL 1.1, its LICENSE to Fonts\licenses.
liberation_spec=json.loads((ROOT/'product-assets.lock.json').read_text())['downloads']['liberation-fonts']
liberation_fonts=stage_liberation_serif(ROOT/liberation_spec['path'],liberation_spec['sha256'],prefix)
# W116: the same window fixture as a PE32 (i386), the first 32-bit GUI program under WoW64
# (wowprospero) on hardware; opened from the desktop it relaunches the title (kernelbase).
gui32=work/'gui-window32.exe'
subprocess.run(['i686-w64-mingw32-gcc','-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/gui_window.c'),
                '-o',str(gui32)],check=True)
shutil.copyfile(gui32,prefix/'drive_c/orbis/gui-window32.exe')
# Disc images (docs/DISC_IMAGES.md): C:\orbis\disc-image.exe mounts an image (.iso, .img, .cue/.bin) as drive M:
# (its files read in place from the image, platform/ps4/pw_wine_fs.c) and ejects it; images open with it (below).
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-Wall','-Wextra','-Werror','-mwindows','-Wl,--no-insert-timestamp',
                '-ffile-prefix-map='+str(ROOT)+'=.','-I'+str(ROOT/'native/disc_image'),
                str(ROOT/'native/disc_image/orbis_disc_image.c'),str(ROOT/'native/disc_image/disc_image.c'),
                '-o',str(work/'disc-image.exe'),'-lcomctl32','-lcomdlg32','-lshell32'],check=True)
shutil.copyfile(work/'disc-image.exe',prefix/'drive_c/orbis/disc-image.exe')
# Registry seeds written after an install (docs/STEAM_REGISTRY_SEEDS.md): C:\orbis\registry-seed.exe /snapshot notes the
# registry before an installer starts; /capture <folder>... adds the values the install wrote to registry.seed beside it.
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-Wall','-Wextra','-Werror','-mwindows','-Wl,--no-insert-timestamp',
                '-ffile-prefix-map='+str(ROOT)+'=.',str(ROOT/'native/registry_seed/orbis_registry_seed.c'),
                '-o',str(work/'registry-seed.exe'),'-lshell32'],check=True)
shutil.copyfile(work/'registry-seed.exe',prefix/'drive_c/orbis/registry-seed.exe')
# W120: a two-second tone through winmm, 64-bit (a guest) and 32-bit (relaunch), for phase 3.
for compiler,name in (('x86_64-w64-mingw32-gcc','sound64.exe'),('i686-w64-mingw32-gcc','sound32.exe')):
    subprocess.run([compiler,'-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/sound_test.c'),
                    '-o',str(work/name),'-lwinmm'],check=True)
    shutil.copyfile(work/name,prefix/'drive_c/orbis'/name)
# W127: DirectDraw 7 / Direct3D 7 as Blitz3D uses them (fixtures/win32/ddraw7test.c), 32-bit,
# through ddraw and wined3d's Vulkan renderer (the launcher sets renderer=vulkan for PE32 runs).
subprocess.run(['i686-w64-mingw32-gcc','-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/ddraw7test.c'),
                '-o',str(work/'ddraw7test32.exe'),'-lddraw','-ldxguid'],check=True)
shutil.copyfile(work/'ddraw7test32.exe',prefix/'drive_c/orbis/ddraw7test32.exe')
# W133: how a 32-bit program reads a data file (fixtures/win32/fileio_test.c): SuperMarioKart.exe
# opened its first PNG twice without one read (W132).
subprocess.run(['i686-w64-mingw32-gcc','-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/fileio_test.c'),
                '-o',str(work/'fileio32.exe')],check=True)
shutil.copyfile(work/'fileio32.exe',prefix/'drive_c/orbis/fileio32.exe')
# B0 of the plan for 32-bit guests of explorer (pe32-en-explorer-plan.md): fixtures/win32/wow64probe.c,
# a 64-bit guest that writes C:\orbis\wow64probe-result.txt (low address space, raw signals,
# wow64native initialized in explorer); explorer gets the raw signals while C:\orbis\wow64probe.txt
# exists (native/wine_hardware.c).
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/wow64probe.c'),
                '-o',str(work/'wow64probe64.exe')],check=True)
shutil.copyfile(work/'wow64probe64.exe',prefix/'drive_c/orbis/wow64probe64.exe')
# SeaMonkey flexible memory: SeaMonkey's allocations without the browser (fixtures/win32/jitmem.c): mozjemalloc's chunks
# decommitted and committed again, small views and SpiderMonkey's executable memory, results in
# C:\orbis\jitmem-result.txt (docs/SEAMONKEY_FLEXIBLE_MEMORY.md).
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-Wall','-mwindows','-Wl,--no-insert-timestamp',
                str(ROOT/'fixtures/win32/jitmem.c'),'-o',str(work/'jitmem64.exe')],check=True)
shutil.copyfile(work/'jitmem64.exe',prefix/'drive_c/orbis/jitmem64.exe')
# B1 (pe32-en-explorer-plan.md P5): C:\windows\syswow64\orbis32host.exe, the image of the 32-bit
# world's PEB (fixtures/win32/orbis32host.c: ps4_guest32_start runs a 32-bit program on a WoW64 thread
# of explorer), and C:\orbis\wow64world64.exe, the 64-bit guest that creates the world and runs
# C:\orbis\console32.exe in it twice (fixtures/win32/wow64world.c, C:\orbis\wow64world-result.txt).
subprocess.run(['i686-w64-mingw32-gcc','-O2','-Wall','-ffreestanding','-fno-stack-protector','-fno-asynchronous-unwind-tables',
                '-nostdlib','-Wl,--entry,_host_entry,--image-base,0x30000000,--kill-at,--no-insert-timestamp',
                str(ROOT/'fixtures/win32/orbis32host.c'),'-lkernel32','-o',str(work/'orbis32host.exe')],check=True)
shutil.copyfile(work/'orbis32host.exe',prefix/'drive_c/windows/syswow64/orbis32host.exe')
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-Wall','-mwindows','-Wl,--no-insert-timestamp',
                str(ROOT/'fixtures/win32/wow64world.c'),'-o',str(work/'wow64world64.exe')],check=True)
shutil.copyfile(work/'wow64world64.exe',prefix/'drive_c/orbis/wow64world64.exe')
# W124: the first Direct3D 9 program (fixtures/win32/d3d9test.c), 64-bit (guest) and 32-bit.
for compiler,name in (('x86_64-w64-mingw32-gcc','d3d9test64.exe'),('i686-w64-mingw32-gcc','d3d9test32.exe')):
    subprocess.run([compiler,'-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/d3d9test.c'),
                    '-o',str(work/name),'-ld3d9'],check=True)
    shutil.copyfile(work/name,prefix/'drive_c/orbis'/name)
# W172 (phase 7): the first Direct3D 11 program (fixtures/win32/d3d11test.c). The 32-bit one is the
# test (DXVK's dxgi); the 64-bit one runs as a guest with Wine's dxgi and is expected to fail there.
for compiler,name in (('x86_64-w64-mingw32-gcc','d3d11test64.exe'),('i686-w64-mingw32-gcc','d3d11test32.exe')):
    subprocess.run([compiler,'-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/d3d11test.c'),
                    '-o',str(work/name),'-ld3d11','-ldxgi','-luuid'],check=True)
    shutil.copyfile(work/name,prefix/'drive_c/orbis'/name)
# Phase B / P014: a desktop EXE seeded to the "separate" execution mode (user.reg above). Launching it from
# the desktop routes through kernelbase's PW_EXEC_SEPARATE path (tools/build-guest-hw.py), which spawns the
# separate-process child that joins this wineserver and logs the PWSEP shared-object confirmation.
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-mwindows','-Wl,--no-insert-timestamp',
                str(ROOT/'fixtures/win32/separate_probe.c'),'-o',str(work/'separate_probe64.exe')],check=True)
shutil.copyfile(work/'separate_probe64.exe',prefix/'drive_c/orbis/separate_probe64.exe')
# W181: pad key profiles for keyboard-only games (native/hw_pad.c reads C:\orbis\padmaps\<exe>.ini when
# the launcher runs that program); SuperMarioKart.exe's maps the pad to its arrows, space and Enter.
# 04.36: the overlay's KEY MAPPING edits these on the console (tools/console_state.py keeps the user's copy across
# updates); C:\orbis\padmaps-default holds the shipped ones, which its DEFAULT action restores (native/hw_overlay.c).
(prefix/'drive_c/orbis/padmaps').mkdir(exist_ok=True)
(prefix/'drive_c/orbis/padmaps-default').mkdir(exist_ok=True)
shutil.copyfile(ROOT/'fixtures/cpu-profiles.txt',prefix/'drive_c/orbis/cpu-profiles.txt')
for profile in sorted((ROOT/'fixtures/padmaps').glob('*.ini')):
    shutil.copyfile(profile,prefix/'drive_c/orbis/padmaps'/profile.name)
    shutil.copyfile(profile,prefix/'drive_c/orbis/padmaps-default'/profile.name)
# W174 (phase 8): networking as a Windows program sees it (fixtures/win32/nettest.c), 64-bit (guest)
# and 32-bit; each run appends its steps to C:\orbis\net-result.txt.
for compiler,name in (('x86_64-w64-mingw32-gcc','nettest64.exe'),('i686-w64-mingw32-gcc','nettest32.exe')):
    subprocess.run([compiler,'-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/nettest.c'),
                    '-o',str(work/name),'-lws2_32','-liphlpapi'],check=True)
    shutil.copyfile(work/name,prefix/'drive_c/orbis'/name)
# W177 (phase 9): the IE control embedded in a program (fixtures/win32/webview.c), 64-bit (guest)
# and 32-bit; each run appends its steps to C:\orbis\webview-result.txt. Local page: C:\orbis\webtest.
for compiler,name in (('x86_64-w64-mingw32-gcc','webview64.exe'),('i686-w64-mingw32-gcc','webview32.exe')):
    subprocess.run([compiler,'-O2','-mwindows','-Wl,--no-insert-timestamp',str(ROOT/'fixtures/win32/webview.c'),
                    '-o',str(work/name),'-lole32','-loleaut32','-luuid'],check=True)
    shutil.copyfile(work/name,prefix/'drive_c/orbis'/name)
(prefix/'drive_c/orbis/webtest').mkdir(parents=True,exist_ok=True)
shutil.copyfile(ROOT/'fixtures/web/index.html',prefix/'drive_c/orbis/webtest/index.html')
# W179: "Wine Configuration" in the Start menu's Control Panel, which lists the Control Panel
# applets in system32: a 64-bit applet (fixtures/win32/winecfgcpl.c) with winecfg's icon that
# starts winecfg.exe.
subprocess.run(['x86_64-w64-mingw32-windres','-I',str(ROOT/'.deps/wine/source/programs/winecfg'),str(ROOT/'fixtures/win32/winecfgcpl.rc'),
                '-O','coff','-o',str(work/'winecfgcpl-res.o')],check=True)
subprocess.run(['x86_64-w64-mingw32-gcc','-O2','-shared','-municode','-Wl,--no-insert-timestamp','-Wl,--kill-at',
                str(ROOT/'fixtures/win32/winecfgcpl.c'),str(work/'winecfgcpl-res.o'),'-o',str(work/'winecfg.cpl')],check=True)
shutil.copyfile(work/'winecfg.cpl',prefix/'drive_c/windows/system32/winecfg.cpl')
# W043: Wine's own programs (tools/stage-wine-programs.py), also in system32, where Run
# and the Start menu find them by name.
# W173: their import closure too. winecfg (W172) brought uxtheme.dll and msimg32.dll, which the
# sealed prefix does not have in system32; only in the builtin folder, the loader did not find
# them ("Library uxtheme.dll (which is needed by winecfg.exe) not found", c0000135).
programs=json.loads((ROOT/'out/wine-programs/manifest.json').read_text())
for name,e in programs['modules'].items():
    source=ROOT/'out/wine-programs'/e['path'];copy_verified(source,data/'wine/lib/wine/x86_64-windows'/source.name,e['sha256'])
    copy_verified(source,prefix/'drive_c/windows/system32'/name,e['sha256'])
# W229: joy.cpl without the Windows.Gaming.Input page (tools/build-joycpl-hw.py) replaces the pinned one
# that the block above copied, in the builtin folder and system32.
joycpl=json.loads((ROOT/'out/joycpl-hw/manifest.json').read_text())
if joycpl['builder_sha256']!=sha(ROOT/'tools/build-joycpl-hw.py'):raise SystemExit('joy.cpl differs from its builder')
for target in (data/'wine/lib/wine/x86_64-windows/joy.cpl',prefix/'drive_c/windows/system32/joy.cpl'):
    copy_verified(ROOT/'out/joycpl-hw'/joycpl['joy.cpl']['path'],target,joycpl['joy.cpl']['sha256'])
# W178 (phase 7): xinput with the console's pad as controller 0 (tools/build-xinput-hw.py) for both
# views, in the builtin folders and system32/syswow64, with the 64-bit hid.dll it imports. Its Unix
# side is in the boot ELF (tools/link-wine-boot.py); the pad is native/hw_pad.c's.
xinput=json.loads((ROOT/'out/xinput-hw/manifest.json').read_text())
if xinput['builder_sha256']!=sha(ROOT/'tools/build-xinput-hw.py'):raise SystemExit('xinput differs from its builder')
for key,e in xinput['modules'].items():
    arch,name=key.split('/')
    for target in (data/'wine/lib/wine'/(arch+'-windows')/name,prefix/'drive_c/windows'/('system32' if arch=='x86_64' else 'syswow64')/name):
        copy_verified(ROOT/'out/xinput-hw'/e['path'],target,e['sha256'])
# W179 (phase 7): dinput/dinput8 with the console's pad as a DirectInput gamepad (tools/build-dinput-hw.py:
# joystick_pad.c over XInput controller 0), for both views, in the builtin folders and system32/syswow64.
dinput=json.loads((ROOT/'out/dinput-hw/manifest.json').read_text())
if dinput['builder_sha256']!=sha(ROOT/'tools/build-dinput-hw.py'):raise SystemExit('dinput differs from its builder')
for key,e in dinput['modules'].items():
    arch,name=key.split('/')
    for target in (data/'wine/lib/wine'/(arch+'-windows')/name,prefix/'drive_c/windows'/('system32' if arch=='x86_64' else 'syswow64')/name):
        copy_verified(ROOT/'out/dinput-hw'/e['path'],target,e['sha256'])
# HID stack (tools/build-hidstack-hw.py): ntoskrnl.exe (overlay) and the HID drivers in the builtin
# folder and the prefix (drivers in system32\drivers, as their service keys name them), and
# pwhidhost.dll, which explorer loads to run them. winebus's Unix side is in the boot ELF.
hidstack=json.loads((ROOT/'out/hidstack-hw/manifest.json').read_text())
if hidstack['builder_sha256']!=sha(ROOT/'tools/build-hidstack-hw.py'):raise SystemExit('HID stack differs from its builder')
if hidstack['bus_source_sha256']!=sha(ROOT/'native/winebus_orbis.c') or hidstack['host']['source_sha256']!=sha(ROOT/'native/pwhidhost.c'):
    raise SystemExit('HID stack differs from its sources')
for name,e in hidstack['modules'].items():
    folder='system32/drivers' if e['driver'] else 'system32'
    for target in (data/'wine/lib/wine/x86_64-windows'/name,prefix/'drive_c/windows'/folder/name):
        copy_verified(ROOT/'out/hidstack-hw'/e['path'],target,e['sha256'])
# W200: pwhidhost.dll staged again. W198's freeze (faults at C023E040/C0221B30) was ntoskrnl relocating
# already-relocated guest executables a second time, and winebus's 0xc0000001 a bogus service-manager
# handle; build-hidstack-hw.py's overlay now relocates drivers only and loads them from their service key.
copy_verified(ROOT/'out/hidstack-hw'/hidstack['host']['path'],prefix/'drive_c/windows/system32/pwhidhost.dll',hidstack['host']['sha256'])
# 05.84: pwregworker.dll (tools/build-pwregworker.py), the control overlay's registry worker for a program that runs
# alone: ntdll loads it from system32 (64-bit) or syswow64 (a 32-bit process) when the program is not explorer.exe
regworker=json.loads((ROOT/'out/pwregworker/manifest.json').read_text())
if regworker['builder_sha256']!=sha(ROOT/'tools/build-pwregworker.py'):raise SystemExit('pwregworker.dll differs from its builder')
for source,digest in regworker['input_sha256'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('pwregworker.dll input differs from build: '+source)
for arch,e in regworker['modules'].items():
    copy_verified(ROOT/'out/pwregworker'/e['path'],prefix/'drive_c/windows'/('system32' if arch=='x86_64' else 'syswow64')/'pwregworker.dll',e['sha256'])
# W174 (phase 7): common controls v6 and audio codecs (tools/stage-wine-extras.py) for both views:
# each in its builtin folder and, except comctl32_v6 (loaded by that name only from the builtin
# folder), in system32/syswow64; and the common-controls 6.0 assembly in winsxs, as Wine's
# setupapi installs it. winecfg's About page needs SysLink (v6 only), its test sound IMA ADPCM.
extras=json.loads((ROOT/'out/wine-extras/manifest.json').read_text())
if extras['builder_sha256']!=sha(ROOT/'tools/stage-wine-extras.py'):raise SystemExit('Wine extras differ from their stager')
for key,e in extras['modules'].items():
    arch,name=key.split('/')
    targets=[data/'wine/lib/wine'/(arch+'-windows')/name]
    if name!='comctl32_v6.dll':targets.append(prefix/'drive_c/windows'/('system32' if arch=='x86_64' else 'syswow64')/name)
    for target in targets:copy_verified(ROOT/'out/wine-extras'/e['path'],target,e['sha256'])
for assembly in extras['winsxs'].values():
    for e in (assembly['dll'],assembly['manifest']):
        target=prefix/'drive_c/windows'/e['path'];target.parent.mkdir(parents=True,exist_ok=True)
        copy_verified(ROOT/'out/wine-extras'/e['path'],target,e['sha256'])
# W175: Aero, Wine's only visual style, where wine.inf puts it; winecfg lists the visual styles of
# resources\themes. Not applied: ThemeManager in user.reg stays as it is until the user picks it.
for name,e in extras['themes'].items():
    target=prefix/'drive_c/windows/resources/themes'/name;target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/wine-extras'/e['path'],target,e['sha256'])
# W177: Luna (Windows XP look) and Noir (Royale Noir look), visual styles built from Wine's aero
# (tools/build-msstyles-hw.py), each in its own folder of resources\themes, where winecfg lists them.
msstyles=json.loads((ROOT/'out/msstyles-hw/manifest.json').read_text())
if msstyles['builder_sha256']!=sha(ROOT/'tools/build-msstyles-hw.py'):raise SystemExit('visual styles differ from their builder')
for key,e in msstyles['styles'].items():
    target=prefix/'drive_c/windows/resources/themes'/e['path'];target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/msstyles-hw'/e['path'],target,e['sha256'])
# W177 (phase 9): MSHTML, its import closure and the DLLs Pale Moon and Wine Gecko import
# (tools/stage-mshtml-hw.py): 64-bit in system32, 32-bit in syswow64, each also in its builtin
# folder; iexplore.exe also where wineboot would put it.
mshtml=json.loads((ROOT/'out/mshtml-hw/manifest.json').read_text())
if mshtml['builder_sha256']!=sha(ROOT/'tools/stage-mshtml-hw.py'):raise SystemExit('MSHTML differs from its stager')
for arch,windows,program_files in (('x86_64-windows','system32','Program Files'),('i386-windows','syswow64','Program Files (x86)')):
    for name,e in mshtml['modules'][arch].items():
        source=ROOT/'out/mshtml-hw'/e['path']
        for target in (data/'wine/lib/wine'/arch/name,prefix/'drive_c/windows'/windows/name):
            copy_verified(source,target,e['sha256'])
        if name=='iexplore.exe':
            target=prefix/'drive_c'/program_files/'Internet Explorer/iexplore.exe';target.parent.mkdir(parents=True,exist_ok=True)
            copy_verified(source,target,e['sha256'])
# W225: DirectShow for 32-bit programs and its MPEG-1 filter (tools/stage-dshow-i386.py): the Wine
# modules in syswow64 and their builtin folder, pwmpeg1.ax (native) in syswow64 only; the registration
# is appended to system.reg below. GTA Vice City's intro videos (MPEG-1) found no FilterGraph (W221).
dshow=json.loads((ROOT/'out/dshow-i386/manifest.json').read_text())
if dshow['builder_sha256']!=sha(ROOT/'tools/stage-dshow-i386.py'):raise SystemExit('DirectShow differs from its stager')
for name,e in dshow['modules'].items():
    source=ROOT/'out/dshow-i386'/e['path']
    targets=[prefix/'drive_c/windows/syswow64'/name]+([data/'wine/lib/wine/i386-windows'/name] if e['builtin'] else [])
    for target in targets:copy_verified(source,target,e['sha256'])
# W177 (phase 9): Wine Gecko 2.47.4 (tools/stage-wine-gecko.py) where its .msi would put it; GeckoPath
# below. About 108 MB (x86_64) and 109 MB (x86).
gecko=json.loads((ROOT/'out/wine-gecko/manifest.json').read_text())
if gecko['builder_sha256']!=sha(ROOT/'tools/stage-wine-gecko.py'):raise SystemExit('Wine Gecko differs from its stager')
for arch,windows in (('x86_64','system32'),('x86','syswow64')):
    for relative,digest in gecko['trees'][arch]['files'].items():
        target=prefix/'drive_c/windows'/windows/'gecko'/gecko['version']/relative;target.parent.mkdir(parents=True,exist_ok=True)
        copy_verified(ROOT/'out/wine-gecko'/arch/relative,target,digest)
# Wine Mono 11.3.0 (tools/stage-wine-mono.py) in C:\windows\mono\mono-2.0, the first place mscoree looks
# (dlls/mscoree/metahost.c get_mono_path_local), with its licences next to it. About 277 MB.
mono=json.loads((ROOT/'out/wine-mono/manifest.json').read_text())
if mono['builder_sha256']!=sha(ROOT/'tools/stage-wine-mono.py'):raise SystemExit('Wine Mono differs from its stager')
for relative,digest in mono['files'].items():
    target=prefix/'drive_c/windows/mono/mono-2.0'/relative;target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/wine-mono/mono-2.0'/relative,target,digest)
for relative,digest in mono['licenses'].items():
    target=prefix/'drive_c/windows/mono/licenses'/relative;target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/wine-mono/licenses'/relative,target,digest)
# DVD (dvd-plan.md): VLC 3.0.24 x64 (tools/stage-vlc.py) in C:\Program Files\VLC, about 56 MiB (W243); its
# shortcuts are make-start-menu.py's Programs/Multimedia. Not stripped (the loop below does not
# look in Program Files). plugins.dat is made on the console ("VLC plugin cache") and survives uploads.
vlc=json.loads((ROOT/'out/vlc/manifest.json').read_text())
if vlc['builder_sha256']!=sha(ROOT/'tools/stage-vlc.py'):raise SystemExit('VLC differs from its stager')
for relative,digest in vlc['files'].items():
    target=prefix/'drive_c/Program Files/VLC'/relative;target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/vlc/VLC'/relative,target,digest)
# W112: the hardware taskmgr (tools/build-taskmgr-hw.py: dead rows removed after End task,
# traced query failures) replaces the pinned one in both places.
taskmgr=json.loads((ROOT/'out/taskmgr-hw/manifest.json').read_text())
if taskmgr['builder_sha256']!=sha(ROOT/'tools/build-taskmgr-hw.py'):raise SystemExit('taskmgr differs from its builder')
for target in (data/'wine/lib/wine/x86_64-windows/taskmgr.exe',prefix/'drive_c/windows/system32/taskmgr.exe'):
    copy_verified(ROOT/'out/taskmgr-hw'/taskmgr['taskmgr']['path'],target,taskmgr['taskmgr']['sha256'])
# W182 (diagnosis): winecfg with timing markers on Apply (tools/build-winecfg-hw.py) replaces the
# pinned one in both places; W180's winecfg froze applying a theme.
winecfg=json.loads((ROOT/'out/winecfg-hw/manifest.json').read_text())
if winecfg['builder_sha256']!=sha(ROOT/'tools/build-winecfg-hw.py'):raise SystemExit('winecfg differs from its builder')
for source,digest in winecfg.get('input_sha256',{}).items():
    if sha(ROOT/source)!=digest:raise SystemExit('winecfg input changed: '+source)
for target in (data/'wine/lib/wine/x86_64-windows/winecfg.exe',prefix/'drive_c/windows/system32/winecfg.exe'):
    copy_verified(ROOT/'out/winecfg-hw'/winecfg['winecfg']['path'],target,winecfg['winecfg']['sha256'])
# W174 (phase 8): the hardware nsi.dll (tools/build-nsi-hw.py): the network tables from libSceNetCtl
# when nsiproxy.sys cannot be opened. After the programs, whose import closure stages the pinned one.
nsi_hw=json.loads((ROOT/'out/nsi-hw/manifest.json').read_text())
if nsi_hw['builder_sha256']!=sha(ROOT/'tools/build-nsi-hw.py'):raise SystemExit('nsi differs from its builder')
for arch,windows in (('x86_64-windows','system32'),('i386-windows','syswow64')):
    for target in (data/'wine/lib/wine'/arch/'nsi.dll',prefix/'drive_c/windows'/windows/'nsi.dll'):
        copy_verified(ROOT/'out/nsi-hw'/nsi_hw['nsi'][arch]['path'],target,nsi_hw['nsi'][arch]['sha256'])
shutil.copyfile(prefix/'drive_c/windows/Fonts/tahoma.ttf',prefix/'drive_c/orbis/tahoma.ttf')
# W044: the hardware explorer (tools/build-explorer-hw.py: Start glyph, Run/Exit glyphs,
# clock) replaces the pinned one in every place Wine may load it from.
explorer_build=json.loads((ROOT/'out/explorer-hw/manifest.json').read_text())
if explorer_build.get('registry_worker_source_sha256')!=sha(ROOT/'platform/ps4/pw_overlay_registry_guest.inc.c'):
    raise SystemExit('Explorer registry worker source differs from its compiled proof')
if explorer_build.get('registry_worker_headers_sha256')!={h:sha(ROOT/'platform/ps4'/h) for h in ('pw_execution_mode.h','pw_dll_presets.h','pw_dll_preset_table.h')}:
    raise SystemExit('Explorer registry worker headers differ from their compiled proof')
explorer=explorer_build['explorer']
protocol_sha=sha(ROOT/'platform/ps4/pw_shell_open.h')
for proof in ('out/explorer-hw/manifest.json','out/wfm/manifest.json'):
    if json.loads((ROOT/proof).read_text()).get('open_protocol_sha256')!=protocol_sha:
        raise SystemExit('WFM/Explorer open protocol differs from compiled proof: '+proof)
for target in (data/'wine/lib/wine/x86_64-windows/explorer.exe',prefix/'drive_c/windows/explorer.exe',
               prefix/'drive_c/windows/system32/explorer.exe'):
    copy_verified(ROOT/'out/explorer-hw'/explorer['path'],target,explorer['sha256'])
# Issue #289: the hardware shell32 Run dialog resolves a command line into its executable and
# arguments; the generated overlay changes only dialogs.c from the pinned Wine build.
shell32_build=json.loads((ROOT/'out/shell32-hw/manifest.json').read_text())
if shell32_build.get('builder_sha256')!=sha(ROOT/'tools/build-shell32-hw.py'):
    raise SystemExit('shell32 differs from its builder')
if shell32_build.get('wine_commit')!=wine_commit:
    raise SystemExit('shell32 was built from a different Wine revision')
shell32=shell32_build['shell32']
for target in (data/'wine/lib/wine/x86_64-windows/shell32.dll',
               prefix/'drive_c/windows/system32/shell32.dll'):
    copy_verified(ROOT/'out/shell32-hw'/shell32['path'],target,shell32['sha256'])
# W058: WFM, the Winlator File Manager (tools/build-wfm.py), in system32 (alpha-1: without libcdio.dll).
wfm_files=json.loads((ROOT/'out/wfm/manifest.json').read_text())['files']
if 'libcdio.dll' in wfm_files:raise SystemExit('out/wfm still has libcdio.dll: rerun tools/build-wfm.py (alpha-1 licences)')
for name,e in wfm_files.items():
    if name.endswith(('.exe','.dll')):copy_verified(ROOT/'out/wfm'/e['path'],prefix/'drive_c/windows/system32'/name,e['sha256'])
# W112: DOSBox Pure PE64 guest; sources/license travel with the runtime, no game included.
dos=json.loads((ROOT/'out/wine-dos/manifest.json').read_text())
if dos['host_source_sha256']!=sha(ROOT/'native/doshost_win32.c') or dos['audio_abi_sha256']!=sha(ROOT/'platform/ps4/pw_dos_audio.h'):
    raise SystemExit('DOS runtime differs from its compiled source')
if json.loads((ROOT/'out/explorer-hw/manifest.json').read_text()).get('dos_classifier_sha256')!=sha(ROOT/'tools/explorer-dos.h'):
    raise SystemExit('Explorer DOS routing not compiled')
for name,e in dos['files'].items():
    copy_verified(ROOT/'out/wine-dos'/e['path'],prefix/'drive_c/windows/system32'/name,e['sha256'])
# W114: Start menu games (tools/build-games.py), programs and license notices in system32; no game data.
games=json.loads((ROOT/'out/games/manifest.json').read_text())
if games['builder_sha256']!=sha(ROOT/'tools/build-games.py'):raise SystemExit('games differ from their builder')
for name in games['system32']+games['notices']:
    copy_verified(ROOT/'out/games'/games['files'][name]['path'],prefix/'drive_c/windows/system32'/name,games['files'][name]['sha256'])
# W052: ntdll and kernelbase that run 64-bit GUI programs as guests of this process
# (tools/build-guest-hw.py), in the library directory and wherever the prefix has a copy.
guest64=json.loads((ROOT/'out/guest-hw/manifest.json').read_text())
for source,digest in guest64['startup_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('PE64 startup input differs from build: '+source)
for source,digest in guest64['quiescence_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('guest quiescence input differs from build: '+source)
for source,digest in guest64['compiler_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('guest compiler policy input differs from build: '+source)
for source,digest in guest64['fault_context_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('guest fault context input differs from build: '+source)
for source,digest in guest64.get('input_sha256',{}).items():
    if sha(ROOT/source)!=digest:raise SystemExit('guest DLL input changed: '+source)
for name,e in guest64['modules'].items():
    for target in (data/'wine/lib/wine/x86_64-windows'/name,prefix/'drive_c/windows/system32'/name):
        if target.parent.is_dir() and (target.exists() or target.parent.name=='x86_64-windows'):
            copy_verified(ROOT/'out/guest-hw'/e['path'],target,e['sha256'])
# W235 (pe32-en-explorer-plan.md P6): the i386 ntdll, kernelbase and ucrtbase of the guests of explorer's
# 32-bit world (tools/build-guest-hw.py), in wine/lib/wine/i386-guest only: ntdll Unix looks there first
# in a 64-bit process (tools/build-wow64-world-ps4.py); a relaunched 32-bit program keeps the stock ones.
guest32=json.loads((ROOT/'out/guest-hw-i386/manifest.json').read_text())
for source,digest in guest32['startup_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('i386 startup input differs from build: '+source)
if guest32['builder_sha256']!=sha(ROOT/'tools/build-guest-hw.py'):raise SystemExit('i386 guest DLLs differ from their builder')
for source,digest in guest32['compiler_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('i386 guest compiler policy input differs from build: '+source)
# kernelbase's MangoHud exclusion list and the launcher's (native/wine_hardware.c) come from one header: both guest
# builds must have read the header this launcher includes
for kind,built in (('x64',guest64),('i386',guest32)):
    for source,digest in built.get('mangohud_exclusion_sources',{'native/hw_mangohud_exclude.h':None}).items():
        if sha(ROOT/source)!=digest:raise SystemExit(kind+' guest MangoHud exclusion list differs from build: '+source)
for source,digest in guest32['fault_context_sources'].items():
    if sha(ROOT/source)!=digest:raise SystemExit('i386 guest fault context input differs from build: '+source)
for source,digest in guest32.get('input_sha256',{}).items():
    if sha(ROOT/source)!=digest:raise SystemExit('i386 guest DLL input changed: '+source)
(data/'wine/lib/wine/i386-guest').mkdir(parents=True,exist_ok=True)
for name,e in guest32['modules'].items():
    copy_verified(ROOT/'out/guest-hw-i386'/e['path'],data/'wine/lib/wine/i386-guest'/name,e['sha256'])
# W071 (H2): Vulkan for Windows programs. winevulkan.dll and vulkan-1.dll are built unpatched
# as PE64 in the pinned host Wine tree (make dlls/<name>/x86_64-windows/<name>.dll); their
# Unix side is in the ELF (tools/build-winevulkan-ps4.py). vkprobe64.exe
# (fixtures/win32/vkprobe64.c) uses them as a Windows program does.
# W303: every unpatched module this builder takes from the host tree (here and below), made first: a cleaned
# host tree (one rebuild with -ffile-prefix-map) only has what the closure and the stagers built
HOST_TREE_MODULES=[f'dlls/{stem}/x86_64-windows/{stem}.dll' for stem in
                   ('winevulkan','vulkan-1','winhttp','jsproxy','avrt','dxgi','d3dcompiler_47','dwmapi','wined3d','shell32')]
HOST_TREE_MODULES+=[f'dlls/{stem}/i386-windows/{stem}.dll' for stem in ('d3dcompiler_47','dwmapi')]
require_host_targets(HOST_TREE_MODULES)
vulkan_files={}
# alpha-4: the 64-bit winevulkan.dll is the hardware variant (tools/build-winevulkan-hw.py): a program that loads it
# directly (vkd3d-proton) gets the Khronos loader's vkGetInstanceProcAddr, so MangoHud's layer sees its swap chain
winevulkan_hw=json.loads((ROOT/'out/winevulkan-hw/manifest.json').read_text())
if winevulkan_hw['builder_sha256']!=sha(ROOT/'tools/build-winevulkan-hw.py'):raise SystemExit('winevulkan differs from its builder')
for stem in ('winevulkan','vulkan-1'):
    source=ROOT/'.deps/wine/runtime/build/dlls'/stem/'x86_64-windows'/(stem+'.dll')
    if stem=='winevulkan':source=ROOT/'out/winevulkan-hw'/winevulkan_hw['winevulkan']['path']
    vulkan_files[source.name]=sha(source)
    for target in (data/'wine/lib/wine/x86_64-windows'/source.name,prefix/'drive_c/windows/system32'/source.name):
        copy_verified(source,target,vulkan_files[source.name])
# W193: Unity players import winhttp (The Lost Forest's UnityPlayer.dll did not load without it)
# and load avrt for their audio threads; both are built unpatched in the host Wine tree.
# W194: winhttp imports jsproxy (proxy auto-config).
for stem in ('winhttp','jsproxy','avrt'):
    source=ROOT/'.deps/wine/runtime/build/dlls'/stem/'x86_64-windows'/(stem+'.dll')
    for target in (data/'wine/lib/wine/x86_64-windows'/source.name,prefix/'drive_c/windows/system32'/source.name):
        copy_verified(source,target,sha(source))
# W072 (H3): vkspin64.exe (fixtures/win32/vkspin64.c) draws through a swapchain into its window.
for name in ('vkprobe64.exe','vkspin64.exe','vklayers64.exe'):  # W091: vklayers64.exe (fixtures/win32/vklayers64.c) reports the loader's layers
    vulkan_files[name]=sha(ROOT/'out'/name)
    copy_verified(ROOT/'out'/name,prefix/'drive_c/orbis'/name,vulkan_files[name])
# W076 (H4): OpenGL. Mesa's WGL frontend with Zink (tools/vk-h0/build-mesa-zink.sh) as the
# native opengl32.dll in system32 (the runtime has no builtin opengl32), drawing through
# vulkan-1.dll; glxgears.exe (fixtures/win32/glxgears) to try it.
zink=pathlib.Path.home()/'vk-h0/build/mesa-zink/src/gallium/targets'
for source in (zink/'libgl-gdi/opengl32.dll',zink/'wgl/libgallium_wgl.dll'):
    vulkan_files[source.name]=sha(source)
    copy_verified(source,prefix/'drive_c/windows/system32'/source.name,vulkan_files[source.name])
# W262 (W261: Call of Duty found no pixel format and tried every mode): the same Mesa WGL/Zink for 32-bit programs
# (tools/vk-h0/build-mesa-zink-i386.sh) in syswow64. Wine's builtin opengl32 (W121, for wined3d) has no OpenGL driver
# behind it here (ps5drv implements none), so wglChoosePixelFormat found nothing. "opengl32"="native,builtin" below
# makes 32-bit programs, and wined3d, load this one; the 64-bit view has no builtin opengl32. About 21 MB.
zink32=pathlib.Path.home()/'vk-h0/build/mesa-zink-i386/src/gallium/targets'
for source in (zink32/'libgl-gdi/opengl32.dll',zink32/'wgl/libgallium_wgl.dll'):
    vulkan_files['i386:'+source.name]=sha(source)
    copy_verified(source,prefix/'drive_c/windows/syswow64'/source.name,vulkan_files['i386:'+source.name])
# W084: gltest64.exe (fixtures/win32/gltest64.c) draws one ring six ways, to see which loses geometry.
for name in ('glxgears.exe','gltest64.exe'):
    vulkan_files[name]=sha(ROOT/'out'/name)
    copy_verified(ROOT/'out'/name,prefix/'drive_c/orbis'/name,vulkan_files[name])
# W086: MangoHud for Vulkan and OpenGL (Zink) programs. The Khronos loader
# (tools/vk-h0/build-vulkan-loader.sh) is the native vulkan-1.dll in system32 (user.reg
# DllOverrides below), finds winevulkan through its manifest (as Wine's DllRegisterServer
# writes it, dlls/winevulkan/winevulkan.json) and loads MangoHud-Windows
# (tools/vk-h0/build-mangohud.sh) as an implicit layer, enabled by MANGOHUD=1 (launcher).
# MangoHud imports dxgi, d3dcompiler_47 and dwmapi; with wined3d for dxgi they are built
# unpatched in the host Wine tree like winevulkan. vkcube (Vulkan-Tools, build-vkcube.sh) in C:\orbis.
vk=pathlib.Path.home()/'vk-h0'
system32=prefix/'drive_c/windows/system32'
# W192: dxgi is the hardware variant (tools/build-dxgi-hw.py: DXVK devices get their swap chain
# through dxvk_dxgi.dll)
dxgi_hw=json.loads((ROOT/'out/dxgi-hw/manifest.json').read_text())
if dxgi_hw['builder_sha256']!=sha(ROOT/'tools/build-dxgi-hw.py'):raise SystemExit('dxgi differs from its builder')
for stem in ('dxgi','d3dcompiler_47','dwmapi','wined3d'):
    source=ROOT/'.deps/wine/runtime/build/dlls'/stem/'x86_64-windows'/(stem+'.dll')
    if stem=='dxgi':source=ROOT/'out/dxgi-hw'/dxgi_hw['dxgi']['path']
    vulkan_files[source.name]=sha(source)
    for target in (data/'wine/lib/wine/x86_64-windows'/source.name,system32/source.name):
        if target==system32/'dxgi.dll':continue  # W190: system32 holds DXVK's (see the DXVK block)
        copy_verified(source,target,vulkan_files[source.name])
# 05.90: the i386 hardware dxgi replaces the builtin one staged from out/wine-i386 (W119). 32-bit guests in
# explorer's 32-bit world load it as builtin; syswow64\dxgi.dll stays DXVK's (W172) for 32-bit programs alone.
if 'dxgi_i386' not in dxgi_hw:raise SystemExit('dxgi-hw has no i386 build; run tools/build-dxgi-hw.py')
copy_verified(ROOT/'out/dxgi-hw'/dxgi_hw['dxgi_i386']['path'],data/'wine/lib/wine/i386-windows/dxgi.dll',dxgi_hw['dxgi_i386']['sha256'])
for source,target in ((vk/'build/vk-loader/loader/vulkan-1.dll',system32/'vulkan-1.dll'),
                      (vk/'build/mangohud/src/libMangoHud.dll',system32/'libMangoHud.dll'),
                      (vk/'build/vk-tools/cube/vkcube.exe',prefix/'drive_c/orbis/vkcube.exe')):
    vulkan_files[target.name]=sha(source)
    copy_verified(source,target,vulkan_files[target.name])
(system32/'winevulkan.json').write_text((ROOT/'.deps/wine/source/dlls/winevulkan/winevulkan.json').read_text())
layer=json.loads((vk/'build/mangohud/src/MangoHud.x86_64.json').read_text())
layer['layer']['library_path']='.\\libMangoHud.dll'
(system32/'MangoHud.x86_64.json').write_text(json.dumps(layer,indent=4)+'\n')
# W245: the same for 32-bit programs (explorer's WoW64 world, relaunched PE32 titles). Wine's builtin vulkan-1
# loads no layers: syswow64 gets the Khronos loader (tools/vk-h0/build-vulkan-loader-i386.sh, v1.4.335 as the
# x64 one; "vulkan-1"="native,builtin" since W124 makes 32-bit programs take it) and MangoHud's i386 layer
# (tools/vk-h0/build-mangohud-i386.sh, W086's patched tree) with its i386 imports; Wow6432Node below.
wow64_dir=prefix/'drive_c/windows/syswow64'
loader32=json.loads((vk/'build/vk-loader-i386/orbis-build.json').read_text())
hud32=json.loads((vk/'build/mangohud-i386/orbis-build.json').read_text())
for name,digest in hud32['sources'].items():
    if sha(vk/'src/mangohud-win-i386'/name)!=digest:raise SystemExit('MangoHud i386 source changed since compilation: '+name)
for source,digest in ((vk/'build/vk-loader-i386/loader/vulkan-1.dll',loader32['dll_sha256']),
                      (vk/'build/mangohud-i386/src/libMangoHud.dll',hud32['dll_sha256'])):
    vulkan_files['i386:'+source.name]=digest
    copy_verified(source,wow64_dir/source.name,digest)
for stem in ('d3dcompiler_47','dwmapi'):
    source=ROOT/'.deps/wine/runtime/build/dlls'/stem/'i386-windows'/(stem+'.dll')
    vulkan_files['i386:'+source.name]=sha(source)
    for target in (data/'wine/lib/wine/i386-windows'/source.name,wow64_dir/source.name):
        copy_verified(source,target,vulkan_files['i386:'+source.name])
(wow64_dir/'winevulkan.json').write_text((ROOT/'.deps/wine/source/dlls/winevulkan/winevulkan.json').read_text())
layer32=json.loads((vk/'build/mangohud-i386/src/MangoHud.x86.json').read_text())
layer32['layer']['library_path']='.\\libMangoHud.dll'
(wow64_dir/'MangoHud.x86.json').write_text(json.dumps(layer32,indent=4)+'\n')
# W248 (W247: Vice City's 32-bit loader never loaded libMangoHud.dll): the 32-bit loader in explorer's world reads
# the 64-bit registry view (redirection to Wow6432Node follows the process being WoW64; explorer's is 64-bit), so
# it looks for system32\MangoHud.x86_64.json, which the system32->syswow64 redirection makes this file; it took its
# ICD the same way (system32\winevulkan.json, its .\winevulkan.dll loaded from syswow64). The Wow6432Node keys stay
# for a 32-bit process (a relaunched title).
(wow64_dir/'MangoHud.x86_64.json').write_text(json.dumps(layer32,indent=4)+'\n')
system_reg=prefix/'system.reg';system_text=system_reg.read_text()
# W303: a prefix from a complete host tree has winevulkan's own Drivers key in both views (the 32-bit one naming
# system32): replaced by this build's keys below; any other Khronos key is unexpected
import re
khronos=re.compile(r'\n\[Software\\\\(?:Wow6432Node\\\\)?Khronos\\\\Vulkan\\\\Drivers\][^\n]*\n(?:(?!\[)[^\n]*\n)*')
system_text=khronos.sub('\n',system_text)
if '[Software\\\\Khronos\\\\Vulkan' in system_text or '[Software\\\\Wow6432Node\\\\Khronos\\\\Vulkan' in system_text:
    raise SystemExit('system.reg already has Khronos keys')
system_text+=('\n[Software\\\\Khronos\\\\Vulkan\\\\Drivers] 1793390636\n#time=1dd68a9cb52bf36\n'
              '"C:\\\\windows\\\\system32\\\\winevulkan.json"=dword:00000000\n'
              '\n[Software\\\\Khronos\\\\Vulkan\\\\ImplicitLayers] 1793390636\n#time=1dd68a9cb52bf36\n'
              '"C:\\\\windows\\\\system32\\\\MangoHud.x86_64.json"=dword:%08x\n' % (0 if mangohud_enabled else 1))
# W245: the i386 loader reads the 32-bit view
system_text+=('\n[Software\\\\Wow6432Node\\\\Khronos\\\\Vulkan\\\\Drivers] 1793390636\n#time=1dd68a9cb52bf36\n'
              '"C:\\\\windows\\\\syswow64\\\\winevulkan.json"=dword:00000000\n'
              '\n[Software\\\\Wow6432Node\\\\Khronos\\\\Vulkan\\\\ImplicitLayers] 1793390636\n#time=1dd68a9cb52bf36\n'
              '"C:\\\\windows\\\\syswow64\\\\MangoHud.x86.json"=dword:%08x\n' % (0 if mangohud_enabled else 1))
# 04.26: also Valve's text files (.vdf, .acf) and .nfo, which games ship (GTA IV's installscript.vdf).
# W112: the pinned Wine maps HKCR to Machine\\Software\\Classes, without
# merging the user's Classes key. ShellExecute must see these real associations.
for key,value in [('Software\\Classes\\OrbisDesk.Text\\shell\\open\\command',
                   '"C:\\windows\\system32\\notepad.exe" "%1"')]+[
        ('Software\\Classes\\'+ext,'OrbisDesk.Text')
        for ext in ('.txt','.log','.ini','.cfg','.conf','.json','.md','.csv','.xml','.vdf','.acf','.nfo')]:
    escaped=key.replace('\\','\\\\')
    if '['+escaped+']' in system_text:
        # Preserve existing Wine associations, e.g. .ini -> inifile -> Notepad.
        if key.rsplit('\\',1)[-1].startswith('.'):continue
        raise SystemExit('text association class already exists: '+key)
    system_text+='\n['+escaped+']\n@='+json.dumps(value)+'\n'
# Disc images (docs/DISC_IMAGES.md): an .iso, .img, .cue or .bin opens with C:\orbis\disc-image.exe, which mounts it
# as drive M: (File Manager, and Add/Remove Programs' Install..., which ShellExecutes the file it is given).
for key,value in (('Software\\Classes\\OrbisDesk.DiscImage','Disc Image'),
                  ('Software\\Classes\\OrbisDesk.DiscImage\\DefaultIcon','C:\\windows\\system32\\shell32.dll,-12'),
                  ('Software\\Classes\\OrbisDesk.DiscImage\\shell\\open','&Mount'),
                  ('Software\\Classes\\OrbisDesk.DiscImage\\shell\\open\\command','"C:\\orbis\\disc-image.exe" "%1"'),
                  ('Software\\Classes\\.iso','OrbisDesk.DiscImage'),('Software\\Classes\\.img','OrbisDesk.DiscImage'),
                  ('Software\\Classes\\.cue','OrbisDesk.DiscImage'),('Software\\Classes\\.bin','OrbisDesk.DiscImage')):
    escaped=key.replace('\\','\\\\')
    if '['+escaped+']' in system_text:raise SystemExit('disc image association already exists: '+key)
    system_text+='\n['+escaped+']\n@='+json.dumps(value)+'\n'
# W121: COM classes of the audio DLLs added in W120, as their DllRegisterServer would write them
# (dlls/mmdevapi/mmdevapi_classes.idl, dlls/dsound/dsound_classes.idl). The sealed prefix was
# made before those DLLs existed: winmm found no MMDeviceEnumerator ("class {bcde0395-...} not
# registered", W120: waveOutGetNumDevs 0, waveOutOpen MMSYSERR_NODRIVER). Both registry views:
# the 64-bit one and Wow6432Node for 32-bit programs (system32 is syswow64 for those).
AUDIO_CLASSES={'{BCDE0395-E52F-467C-8E3D-C4579291692E}':('mmdevapi.dll','MMDeviceEnumerator class'),
               '{47D4D946-62E8-11CF-93BC-444553540000}':('dsound.dll','DirectSound Object'),
               '{3901CC3F-84B5-4FA4-BA35-AA8172B8A09B}':('dsound.dll','DirectSound 8.0 Object'),
               '{B2F586D4-5558-49D1-A07B-3249DBBB33C2}':('dsound.dll','DirectSoundBufferConfig Object'),
               '{B0210780-89CD-11D0-AF08-00A0C925CD16}':('dsound.dll','DirectSoundCapture Object'),
               '{E4BCAC13-7F99-4908-9A8E-74E3BF24B6E1}':('dsound.dll','DirectSoundCapture 8.0 Object'),
               '{FEA4300C-7959-4147-B26A-2377B9E7A91D}':('dsound.dll','DirectSoundFullDuplex Object')}
for view in ('Software\\\\Classes\\\\CLSID','Software\\\\Classes\\\\Wow6432Node\\\\CLSID'):
    for clsid,(dll,description) in AUDIO_CLASSES.items():
        key=view+'\\\\'+clsid
        # W303: a prefix made with these DLLs built registers them itself (Wine's own registration): keep it
        if '['+key+']' in system_text:continue
        system_text+=('\n['+key+'] 1793390636\n#time=1dd68a9cb52bf36\n@='+json.dumps(description)+'\n'
                      '\n['+key+'\\\\InprocServer32] 1793390636\n#time=1dd68a9cb52bf36\n'
                      '@="C:\\\\windows\\\\system32\\\\'+dll+'"\n"ThreadingModel"="Both"\n')
# W304 (DMC2's 05.57 WMV3 intro reached the menu, then failed loading): its Source Reader asks
# MFTEnumEx for WMV3 -> IYUV. The sealed prefix has no WMV video decoder, so Wine falls through
# to a video processor and passes a compressed packet to the decoded-frame path (14 KB supplied
# for a 1280x720 IYUV frame; run-0167). tools/build-wmadmod-hw.py adds an FFmpeg-backed WMV MFT
# to the staged wmadmod.dll. Seed both MFT enumeration metadata and COM activation here because
# existing prefixes do not run the new DLL's DllRegisterServer. Binary type-info values are
# pairs of GUIDs (major type, subtype), in the native MFT_REGISTER_TYPE_INFO layout.
WMV_MFT_CLSID='{7C39CE62-12A5-4EC0-938C-B59D3A407F21}'
VIDEO_DECODER_CATEGORY='{D6C02D4B-6833-45B4-971A-05A4B04BAB91}'
# Wine's mfplat registry code uses guid_to_string(), which writes GUID subkey names without braces.
# COM's CLSID\{guid} registration still needs braces; only the Media Foundation keys use bare GUIDs.
WMV_MFT_GUID=WMV_MFT_CLSID[1:-1].lower()
VIDEO_DECODER_CATEGORY_GUID=VIDEO_DECODER_CATEGORY[1:-1].lower()
video_guid=bytes.fromhex('7669647300001000800000aa00389b71') # MFMediaType_Video
def video_subtype(fourcc):
    return struct.pack('<IHH8B',int.from_bytes(fourcc.encode('ascii'),'little'),0,0x10,
                       0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71)
def type_blob(subtypes):
    return ','.join('%02x'%byte for subtype in subtypes for byte in video_guid+video_subtype(subtype))
input_types=type_blob(('WMV1','WMV2','WMV3','WVC1'))
output_types=type_blob(('IYUV','I420'))
def add_reg_block(key,values=()):
    global system_text
    marker='['+key+']'
    if marker in system_text:
        block=system_text.split(marker,1)[1].split('\n[',1)[0]
        if any(value not in block for value in values):
            raise SystemExit('system.reg has an incomplete/conflicting WMV MFT key: '+key)
        return
    system_text+='\n'+marker+' 1793390636\n#time=1dd68a9cb52bf36\n'+'\n'.join(values)+'\n'
for view in ('Software\\\\Classes','Software\\\\Classes\\\\Wow6432Node'):
    clsid_key=view+'\\\\CLSID\\\\'+WMV_MFT_CLSID
    add_reg_block(clsid_key,('@="OrbisDesk WMV Video Decoder MFT"',))
    add_reg_block(clsid_key+'\\\\InprocServer32',('@="C:\\\\windows\\\\system32\\\\wmadmod.dll"',
                                                     '"ThreadingModel"="Both"'))
    transform_key=view+'\\\\MediaFoundation\\\\Transforms\\\\'+WMV_MFT_GUID
    add_reg_block(transform_key,('@="OrbisDesk WMV Video Decoder MFT"',
                                 '"InputTypes"=hex:'+input_types,
                                 '"OutputTypes"=hex:'+output_types,
                                 '"MFTFlags"=dword:00000001'))
    category_key=(view+'\\\\MediaFoundation\\\\Transforms\\\\Categories\\\\'+
                  VIDEO_DECODER_CATEGORY_GUID+'\\\\'+WMV_MFT_GUID)
    # The registry merge only copies sections containing values; MFTEnumEx only enumerates this key's subkeys.
    add_reg_block(category_key,('@="OrbisDesk WMV Video Decoder MFT"',))
# W138: DirectMusic's classes for 32-bit programs (the i386 DLLs staged above), taken from the
# pinned Wine source's .idl files: SuperMarioKart.exe plays its MIDI music through
# CLSID_DirectMusicPerformance, which was not registered (W137).
import re
for dll in ('dmband','dmcompos','dmime','dmloader','dmscript','dmstyle','dmsynth','dmusic','dswave'):
    if dll+'.dll' not in wow32['modules'] and dll+'.dll' not in dmsynth['modules']:raise SystemExit(dll+' is not staged for i386')
    idl=(ROOT/'.deps/wine/source/dlls'/dll/(dll+'.idl')).read_text()
    classes=re.findall(r'uuid\(([0-9a-fA-F-]{36})\)\s*\]\s*coclass\s+(\w+)',idl)
    if not classes:raise SystemExit('no coclass in '+dll+'.idl')
    for uuid,name in classes:
        key='Software\\\\Classes\\\\Wow6432Node\\\\CLSID\\\\{'+uuid.upper()+'}'
        if '['+key+']' in system_text:continue  # W303: registered by the prefix itself, as above
        system_text+=('\n['+key+'] 1793390636\n#time=1dd68a9cb52bf36\n@='+json.dumps(name)+'\n'
                      '\n['+key+'\\\\InprocServer32] 1793390636\n#time=1dd68a9cb52bf36\n'
                      '@="C:\\\\windows\\\\system32\\\\'+dll+'.dll"\n"ThreadingModel"="Both"\n')
# W138: the General MIDI bank DirectMusic's default collection loads (dmloader reads
# HKLM\Software\Microsoft\DirectMusic GMFilePath; Wine ships none). GeneralUser GS v2.0.3 by
# S. Christian Collins (its LICENSE.txt allows use and redistribution), pinned to the commit
# 684543d5e5efaef08d02be50dcda8d552478fa60 of github.com/mrbumpy409/GeneralUser-GS.
SOUNDFONT=ROOT/'.deps/downloads/generaluser-gs-2.0.3'
for name,digest in (('GeneralUser-GS.sf2','9575028c7a1f589f5770fccc8cff2734566af40cd26ed836944e9a5152688cfe'),
                    ('LICENSE.txt','7b32efefdf95ce38a043799f0659853ddc00fbaa14d8c50f0aca16b9b8b405be')):
    copy_verified(SOUNDFONT/name,prefix/'drive_c/windows'/('GeneralUser-GS.sf2' if name.endswith('.sf2') else 'GeneralUser-GS-LICENSE.txt'),digest)
# The sealed prefix names C:\windows\system32\drivers\gm.dls, which it does not have.
gm_old='"GMFilePath"="C:\\\\windows\\\\system32\\\\drivers\\\\gm.dls"'
if system_text.count(gm_old) not in (1,2):raise SystemExit('system.reg: expected GMFilePath in one or both views')
system_text=system_text.replace(gm_old,'"GMFilePath"="C:\\\\windows\\\\GeneralUser-GS.sf2"')
# W303: a prefix made from the closure alone has it in the 64-bit view only; 32-bit programs (W137's DirectMusic)
# read the Wow6432Node view
if '[Software\\\\Wow6432Node\\\\Microsoft\\\\DirectMusic]' not in system_text:
    system_text+=('\n[Software\\\\Wow6432Node\\\\Microsoft\\\\DirectMusic] 1793390636\n#time=1dd68a9cb52bf36\n'
                  '"GMFilePath"="C:\\\\windows\\\\GeneralUser-GS.sf2"\n')
elif '"GMFilePath"="C:\\\\windows\\\\GeneralUser-GS.sf2"' not in system_text.split('[Software\\\\Wow6432Node\\\\Microsoft\\\\DirectMusic]',1)[1].split('\n[',1)[0]:
    raise SystemExit('system.reg: Wow6432Node DirectMusic without GMFilePath')
# W177 (phase 9): GeckoPath for 64- and 32-bit programs (a 32-bit program sees syswow64 as system32).
# Without it mshtml starts "control.exe appwiz.cpl install_gecko" in a new process (nsembed.c).
# W262 (W261: Prince of Persia's launcher runs a DirectX version test): HKLM\Software\Microsoft\DirectX as wine.inf's
# [DirectX] section writes it (DirectX 9.0c), in both views; the sealed prefix's registry has neither.
for view in ('Software\\\\Microsoft\\\\DirectX','Software\\\\Wow6432Node\\\\Microsoft\\\\DirectX'):
    # the sealed registry already has both (W262's console check), with these values: keep them
    if '['+view+']' in system_text:continue
    system_text+=('\n['+view+'] 1793390636\n#time=1dd68a9cb52bf36\n'
                  '"InstalledVersion"=hex:00,00,00,09,00,00,00,00\n"Version"="4.09.00.0904"\n')
for view,arch in (('Software\\\\Wine\\\\MSHTML\\\\2.47.4','x86_64'),('Software\\\\Wow6432Node\\\\Wine\\\\MSHTML\\\\2.47.4','x86')):
    if '['+view+']' in system_text:
        # W303: kept only when the prefix's own value is this one
        block=system_text.split('['+view+']',1)[1].split('\n[',1)[0]
        if '"GeckoPath"="C:\\\\windows\\\\system32\\\\gecko\\\\2.47.4\\\\wine-gecko-2.47.4-'+arch+'"' not in block:
            raise SystemExit('system.reg already has '+view+' with another GeckoPath')
        continue
    system_text+=('\n['+view+'] 1793390636\n#time=1dd68a9cb52bf36\n'
                  '"GeckoPath"="C:\\\\windows\\\\system32\\\\gecko\\\\2.47.4\\\\wine-gecko-2.47.4-'+arch+'"\n')
# W261: the COM registration of the modules above and of avifil32 (W260), both views (tools/stage-wine-i386.py);
# before MSHTML's and DirectShow's, whose sections come later and so keep their values where both register a key
wow32_reg=ROOT/'out/wine-i386'/wow32['registry']['path']
if sha(wow32_reg)!=wow32['registry']['sha256']:raise SystemExit('W261 registry differs from its manifest')
system_text+=wow32_reg.read_text()
# W177 (phase 9): MSHTML's COM registration in both views (tools/stage-mshtml-hw.py, system.reg.add)
mshtml_reg=ROOT/'out/mshtml-hw'/mshtml['registry']['path']
if sha(mshtml_reg)!=mshtml['registry']['sha256']:raise SystemExit('MSHTML registry differs from its manifest')
system_text+=mshtml_reg.read_text()
# W225: DirectShow's registration for 32-bit programs (tools/stage-dshow-i386.py, system.reg.add)
dshow_reg=ROOT/'out/dshow-i386'/dshow['registry']['path']
if sha(dshow_reg)!=dshow['registry']['sha256']:raise SystemExit('DirectShow registry differs from its manifest')
system_text+=dshow_reg.read_text()
# Wine's stock winebrowser.exe calls __wine_unix_spawnvp for host programs such as xdg-open/firefox.
# OrbisDesk has no host desktop browser; its SeaMonkey is a Windows guest and is already installed on
# the console. Route HTTP(S) links to that guest through OrbisDesk's normal guest-launch path.
def set_registry_default(text,key,value):
    header='['+key+']'
    starts=[i for i,line in enumerate(text.splitlines()) if line.startswith(header+' ') or line==header]
    if len(starts)!=1:raise SystemExit('system.reg: expected one '+header+' section, found '+str(len(starts)))
    lines=text.splitlines(keepends=True)
    start=starts[0]
    end=next((i for i in range(start+1,len(lines)) if lines[i].startswith('[')),len(lines))
    defaults=[i for i in range(start+1,end) if lines[i].startswith('@=')]
    if len(defaults)!=1:raise SystemExit('system.reg: expected one default value in '+header)
    lines[defaults[0]]='@='+json.dumps(value)+'\n'
    return ''.join(lines)
for scheme in ('http','https'):
    key='Software\\\\Classes\\\\'+scheme+'\\\\shell\\\\open\\\\command'
    system_text=set_registry_default(system_text,key,r'"C:\Program Files\SeaMonkey\seamonkey.exe" -no-remote -profile "C:\users\orbis\AppData\Roaming\Mozilla\SeaMonkey\Profiles\orbis" "%1"')
# Epic games: Fallout: New Vegas (and other EOS titles) start only when the Epic Games Launcher's URL scheme is
# registered (Legendary's wiki, Fallout-New-Vegas); without it FalloutNV.exe exits at once with status 0. Only the
# key must exist: it opens nothing (no shell\open\command), so a game asking the launcher to restart it gets no
# handler. It carries values, so the console's merge adds it to a system.reg made by an earlier package
# (native/wine_hardware.c merge_system_reg skips value-less keys).
for view in ('Software\\\\Classes','Software\\\\Classes\\\\Wow6432Node'):
    key=view+'\\\\com.epicgames.launcher'
    if '['+key+']' in system_text or '['+key+' ' in system_text:raise SystemExit('Epic URL scheme key already exists: '+key)
    system_text+='\n['+key+']\n@="URL:com.epicgames.launcher Protocol"\n"URL Protocol"=""\n'
# alpha-1: the build PC's name out of the shipped registry (the prefix was made on the host)
system_text=rename_host(system_text,'system.reg',{'ComputerName':'ORBISDESK','Hostname':'orbisdesk'})
system_text=orbis_profile(system_text,'system.reg')
system_reg.write_text(system_text)
# W226: the same registry as a file Wine never rewrites; the launcher appends the keys the console's
# system.reg lacks before Wine starts (native/wine_hardware.c merge_system_reg). W225's keys were lost
# when a Wine started during the upload saved its old registry over the uploaded system.reg.
(prefix/'system.reg.build').write_text(system_text)
# W044: desktop wallpaper (tools/make-wallpaper.py), read by explorer at start from the
# registry, and full-window dragging, now that the compositor moves windows without a repaint.
# W170: a CC0 photograph instead (out/wallpaper-cc0, source and conversion in its manifest), same
# name and format, so the registry and ps5drv's WINE_PS5_WALLPAPER stay as they are.
wallpaper=json.loads((ROOT/'out/wallpaper-cc0/manifest.json').read_text())['wallpaper']
copy_verified(ROOT/'out/wallpaper-cc0'/wallpaper['path'],prefix/'drive_c/windows/orbis-hills.bmp',wallpaper['sha256'])
# W292: more wallpapers to choose from (the desktop's right-click menu > Wallpaper lists the BMPs in
# C:\windows), drawn by tools/make-wallpaper-set.py; the default stays orbis-hills.bmp.
wallpaper_set=json.loads((ROOT/'out/wallpaper-set/manifest.json').read_text())
for item in wallpaper_set['wallpapers']:
    copy_verified(ROOT/'out/wallpaper-set'/item['path'],prefix/'drive_c/windows'/item['path'],item['sha256'])
user_reg=prefix/'user.reg';text=user_reg.read_text()
for old,new in (('"Wallpaper"=""','"Wallpaper"="C:\\\\windows\\\\orbis-hills.bmp"'),('"DragFullWindows"="0"','"DragFullWindows"="1"')):
    if text.count(old)!=1:raise SystemExit('user.reg: unexpected '+old)
    text=text.replace(old,new)
# W086: the Khronos loader in system32 instead of Wine's builtin vulkan-1 (see above)
overrides=text.index('[Software\\\\Wine\\\\DllOverrides]');overrides=text.index('\n',text.index('#time=',overrides))+1
# W124: native,builtin: 32-bit programs have no native vulkan-1 (the syswow64 one is Wine's builtin,
# which "native" alone would refuse); 64-bit ones still get the Khronos loader in system32.
text=text[:overrides]+'"vulkan-1"="native,builtin"\n'+text[overrides:]
# W124: Direct3D 8-11 through DXVK (staged above), for 32- and 64-bit programs
text=text[:overrides]+''.join('"%s"="native,builtin"\n'%name for name in ('d3d10core','d3d11','d3d8','d3d9'))+text[overrides:]
# alpha-4: Direct3D 12 through vkd3d-proton (staged above) for 64-bit programs; 32-bit ones find no native file in
# syswow64 and keep Wine's builtin
text=text[:overrides]+''.join('"%s"="native,builtin"\n'%name for name in ('d3d12','d3d12core'))+text[overrides:]
# W262 set "opengl32"="native,builtin" (Mesa's opengl32 with Zink for 32-bit programs); W263 takes it out:
# every 32-bit program that loaded the i386 Mesa (wined3d imports opengl32) ended the title (CE-34878). The Mesa
# files stay in syswow64; Wine's builtin opengl32 is preferred again, as in W261.
# W172: DXVK's dxgi for 32-bit programs, and since W190 for 64-bit titles that run alone; explorer
# and its guests keep Wine's builtin (explorer.exe block below; see the DXVK block).
# A program can choose otherwise in winecfg (HKCU\Software\Wine\AppDefaults, kept by upload-hardware.py).
text=text[:overrides]+'"dxgi"="native,builtin"\n'+text[overrides:]
# W120: mmdevapi's audio driver is the console's (tools/build-audio-ps4.py, "wineps4.drv");
# its default list (pulse, alsa, oss, coreaudio) has none that exists here.
if '[Software\\\\Wine\\\\Drivers]' in text:raise SystemExit('user.reg: unexpected Drivers key')
text+='\n[Software\\\\Wine\\\\Drivers] 1793390636\n#time=1dd68a9cb52bf36\n"Audio"="ps4"\n'
# The PS4 runtime ships FFmpeg-backed winedmo readers for ASF/WMV and MP4/H.264, not Wine's
# GStreamer byte-stream handler. A fresh prefix must therefore route these formats to winedmo even
# when no per-title setting exists; otherwise MFCreateSourceReaderFromURL selects an unavailable
# GStreamer handler. Existing prefixes receive this build-owned key through upload-hardware.py's
# normal user.reg merge.
if '[Software\\\\Wine\\\\MediaFoundation]' in text:
    raise SystemExit('user.reg: unexpected MediaFoundation key')
text+='\n[Software\\\\Wine\\\\MediaFoundation] 1793390636\n#time=1dd68a9cb52bf36\n"DisableGstByteStreamHandler"=dword:00000001\n'
# W207 (phase 9): no AppDefaults\palemoon.exe. Pale Moon runs as a guest of explorer, without
# restarting the title (the user's choice, W205; W183-W204 relaunched it with OrbisRunsAlone="Y").
# A guest runs under explorer.exe's AppDefaults, so palemoon.exe's DllOverrides (W184) never applied.
# W190: explorer and every 64-bit guest in its process keep Wine's builtin dxgi (the Khronos
# loader, MangoHud, Gecko's adapter query); system32\dxgi.dll is DXVK's (see the DXVK block).
if '[Software\\\\Wine\\\\AppDefaults\\\\explorer.exe\\\\DllOverrides]' in text:raise SystemExit('user.reg: unexpected explorer.exe DllOverrides')
text+='\n[Software\\\\Wine\\\\AppDefaults\\\\explorer.exe\\\\DllOverrides] 1793390636\n#time=1dd68a9cb52bf36\n"dxgi"="builtin"\n'
# PR 147 (docs/WOW64_TRANSLATOR_MODE.md): MDK's MDKD3D.EXE runs alone with the x86 translator (wow64native faulted in its
# initialization, run-0093) and DXVK's dxgi for its DXVK Direct3D 11 device (run-0155). The same settings winecfg writes;
# a user can change them there. A prefix installed before keeps its own registry.
if '[Software\\\\Wine\\\\AppDefaults\\\\MDKD3D.EXE' in text:raise SystemExit('user.reg: unexpected MDKD3D.EXE AppDefaults')
text+=('\n[Software\\\\Wine\\\\AppDefaults\\\\MDKD3D.EXE] 1793390636\n#time=1dd68a9cb52bf36\n"OrbisExecutionMode"="translator"\n'
       '\n[Software\\\\Wine\\\\AppDefaults\\\\MDKD3D.EXE\\\\DllOverrides] 1793390636\n#time=1dd68a9cb52bf36\n"dxgi"="native,builtin"\n')
# Titan Quest (issue 210): TQ.exe runs alone with DXVK's dxgi, whose x86 build has the windowed-swapchain fallback
# for its invalid fullscreen mode (tools/stage-dxvk.py). The launcher gives a program run alone Wine's builtin dxgi
# unless its own winecfg Libraries override says otherwise (PR 147). The same settings winecfg writes; a prefix
# installed before keeps its own TQ.exe settings.
if '[Software\\\\Wine\\\\AppDefaults\\\\TQ.exe' in text:raise SystemExit('user.reg: unexpected TQ.exe AppDefaults')
text+=('\n[Software\\\\Wine\\\\AppDefaults\\\\TQ.exe] 1793390636\n#time=1dd68a9cb52bf36\n"OrbisExecutionMode"="exclusive"\n'
       '\n[Software\\\\Wine\\\\AppDefaults\\\\TQ.exe\\\\DllOverrides] 1793390636\n#time=1dd68a9cb52bf36\n"dxgi"="native,builtin"\n')
# Issue 216 (05.88): these seeds are the known games' presets that the overlay and winecfg offer
# (platform/ps4/pw_dll_preset_table.h); the two must not drift apart.
import re
known_presets={exe:(value,mode) for value,exe,mode in re.findall(r'\{"\w+","[^"]*","([^"]*)","([^"]+)","(\w+)"\}',
                                                                 (ROOT/'platform/ps4/pw_dll_preset_table.h').read_text())}
if known_presets!={'TQ.exe':('dxgi=native,builtin','exclusive'),'MDKD3D.EXE':('dxgi=native,builtin','translator')}:
    raise SystemExit('user.reg: the TQ.exe/MDKD3D.EXE seeds differ from the known-game presets: %r'%known_presets)
# d3d11test64.exe now works as a desktop guest. Do not seed an exclusive execution rule.
# Phase B / P014: seed separate_probe64.exe to the "separate" execution mode so launching it from the
# desktop exercises the PW_EXEC_SEPARATE path (tools/build-guest-hw.py), which spawns the separate-process
# child that joins this wineserver. ps4_execution_mode reads AppDefaults\<base>\OrbisExecutionMode (HKCU).
text+='\n[Software\\\\Wine\\\\AppDefaults\\\\separate_probe64.exe] 1793390636\n#time=1dd68a9cb52bf36\n"OrbisExecutionMode"="separate"\n'
# 04.66 (GTA IV, run-0045 of 20261124T190700Z): Social Club's SocialClubHelper.exe (CEF) runs in a separate
# process (04.65) and its chrome_elf.dll aborted at load: PartitionAlloc's GigaCage reserves 64 GiB of address
# space at once, which the console refuses (PWVM reserve of 0x1000000000 bytes failed, ENOMEM). Chromium of that
# era leaves GigaCage off below Windows 8.1 (IsWindows8Point1OrGreater), so the helper reports Windows 7.
if '[Software\\\\Wine\\\\AppDefaults\\\\SocialClubHelper.exe]' in text:raise SystemExit('user.reg: unexpected SocialClubHelper.exe AppDefaults')
text+='\n[Software\\\\Wine\\\\AppDefaults\\\\SocialClubHelper.exe] 1793390636\n#time=1dd68a9cb52bf36\n"Version"="win7"\n'
# alpha-4: GTA IV's execution modes as validated on the console (05.17-05.19): GTAIV.exe runs as a guest of explorer
# and its launcher gta4Browser.exe in a separate process. By name, so any install folder gets them; a choice made in
# winecfg or the overlay (the per-path OrbisDesk\Execution keys) still wins, and upload-hardware.py keeps the user's.
# Manhunt (05.60 run-0199/run-0200): manhunt.exe is not NX-compatible and runs a stub it writes on its own stack on its
# first instruction (imul/add esp/jmp ecx at esp). As a guest of explorer that stack is not executable and the game
# faults at once (PWFAULT eip=esp); run alone, Wine's "disabling no-exec" holds for the process and it plays.
for exe,mode in (('GTAIV.exe','guest'),('gta4Browser.exe','separate'),('manhunt.exe','exclusive')):
    if '[Software\\\\Wine\\\\AppDefaults\\\\%s]'%exe in text:raise SystemExit('user.reg: unexpected %s AppDefaults'%exe)
    text+='\n[Software\\\\Wine\\\\AppDefaults\\\\%s] 1793390636\n#time=1dd68a9cb52bf36\n"OrbisExecutionMode"="%s"\n'%(exe,mode)
# W045: a dark scheme through the system colours (the prefix's Colors key is empty, so Wine
# used its classic grey). Light text on every dark face: buttons and taskbar, menus,
# captions, windows, tooltips; blue selection with white text.
DARK={'ActiveBorder':'45 45 48','ActiveTitle':'0 90 158','AppWorkspace':'30 30 30','Background':'0 0 0',
      'ButtonAlternateFace':'45 45 48','ButtonDkShadow':'10 10 10','ButtonFace':'45 45 48','ButtonHilight':'90 90 95',
      'ButtonLight':'70 70 74','ButtonShadow':'25 25 28','ButtonText':'235 235 235','GradientActiveTitle':'0 120 215',
      'GradientInactiveTitle':'70 70 74','GrayText':'140 140 140','Hilight':'0 120 215','HilightText':'255 255 255',
      'HotTrackingColor':'80 160 255','InactiveBorder':'45 45 48','InactiveTitle':'60 60 64','InactiveTitleText':'190 190 190',
      'InfoText':'235 235 235','InfoWindow':'50 50 54','Menu':'38 38 40','MenuBar':'38 38 40','MenuHilight':'0 120 215',
      'MenuText':'235 235 235','Scrollbar':'55 55 58','TitleText':'255 255 255','Window':'30 30 30',
      'WindowFrame':'10 10 10','WindowText':'235 235 235'}
colours=text.index('[Control Panel\\\\Colors]');colours=text.index('\n',text.index('#time=',colours))+1
# W303: a prefix made from the closure alone already has Wine's default colours there; they are replaced
colours_end=text.index('\n[',colours-1)+1 if '\n[' in text[colours-1:] else len(text)
existing=[line for line in text[colours:colours_end].split('\n') if line.strip()]
if any(not line.startswith('"') or '"="' not in line for line in existing):raise SystemExit('user.reg: unexpected Colors key')
text=text[:colours]+''.join('"%s"="%s"\n'%item for item in sorted(DARK.items()))+'\n'+text[colours_end:]
# W175: the dark scheme above and a light one (Windows 10's default colours) as .theme files in
# resources\themes; winecfg's Desktop Integration applies one with "Install theme..."
# (programs/winecfg/theme.c, do_parse_theme reads its [Control Panel\Colors]). After the first
# install the console keeps the user's colours (upload-hardware.py); a build that must change them
# lists 'control panel\\colors' in manifest['user_reg_reset'].
LIGHT={'ActiveBorder':'180 180 180','ActiveTitle':'153 180 209','AppWorkspace':'171 171 171','Background':'0 0 0',
       'ButtonAlternateFace':'0 0 0','ButtonDkShadow':'105 105 105','ButtonFace':'240 240 240','ButtonHilight':'255 255 255',
       'ButtonLight':'227 227 227','ButtonShadow':'160 160 160','ButtonText':'0 0 0','GradientActiveTitle':'185 209 234',
       'GradientInactiveTitle':'215 228 242','GrayText':'109 109 109','Hilight':'0 120 215','HilightText':'255 255 255',
       'HotTrackingColor':'0 102 204','InactiveBorder':'244 247 252','InactiveTitle':'191 205 219','InactiveTitleText':'0 0 0',
       'InfoText':'0 0 0','InfoWindow':'255 255 225','Menu':'240 240 240','MenuBar':'240 240 240','MenuHilight':'0 120 215',
       'MenuText':'0 0 0','Scrollbar':'200 200 200','TitleText':'0 0 0','Window':'255 255 255',
       'WindowFrame':'100 100 100','WindowText':'0 0 0'}
if set(LIGHT)!=set(DARK):raise SystemExit('light and dark schemes name different colours')
themes=prefix/'drive_c/windows/resources/themes';themes.mkdir(parents=True,exist_ok=True)
for name,scheme in (('Orbis Oscuro',DARK),('Orbis Claro',LIGHT)):
    (themes/(name+'.theme')).write_bytes(('[Theme]\r\nDisplayName=%s\r\n\r\n[Control Panel\\Colors]\r\n'%name+
        ''.join('%s=%s\r\n'%item for item in sorted(scheme.items()))).encode('ascii'))
# W177: no visual style by default: Aero felt slower on the console (W175). The sealed prefix names
# Aero as active in ThemeManager, which W175's aero.msstyles made effective.
theme=text.index('[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\ThemeManager]')
end=text.index('\n\n',theme)
if text[theme:end].count('"ThemeActive"="1"')!=1:raise SystemExit('user.reg: ThemeManager is not as expected')
text=text[:theme]+text[theme:end].replace('"ThemeActive"="1"','"ThemeActive"="0"')+text[end:]
text=rename_host(text,'user.reg',{'LOGONSERVER':'ORBISDESK','USERDOMAIN':'ORBISDESK'})
text=orbis_profile(text,'user.reg')
# W303: the window metrics every build until W302 shipped (twips, no font entries; the console showed Start right
# with them). A prefix from a complete host tree writes pixel sizes and Tahoma fonts there, and Start looked cut.
# Console-owned (tools/console_state.py): a console that has them keeps its own.
metrics_key='[Control Panel\\\\Desktop\\\\WindowMetrics]'
metrics_at=text.index(metrics_key);metrics_body=text.index('\n',text.index('#time=',metrics_at))+1
metrics_end=text.index('\n[',metrics_body-1)+1
text=text[:metrics_body]+''.join('"%s"="%s"\n'%item for item in (
    ('BorderWidth','-15'),('CaptionHeight','-270'),('CaptionWidth','-270'),('IconSpacing','-1125'),('IconTitleWrap','1'),
    ('IconVerticalSpacing','-1125'),('MenuHeight','-270'),('MenuWidth','-270'),('PaddedBorderWidth','0'),('ScrollHeight','-240'),
    ('ScrollWidth','-240'),('SmCaptionHeight','-225'),('SmCaptionWidth','-225')))+'\n'+text[metrics_end:]
# W303: the HKCU part of the W261 modules' registration the sealed user.reg lacks (urlmon's Internet Settings),
# from tools/stage-wine-i386.py, as its system.reg.add above
if 'user_registry' in wow32:
    wow32_user_reg=ROOT/'out/wine-i386'/wow32['user_registry']['path']
    if sha(wow32_user_reg)!=wow32['user_registry']['sha256']:raise SystemExit('W261 user registry differs from its manifest')
    text+=wow32_user_reg.read_text()
user_reg.write_text(text)
# W048: Wine runs on hardware as user "orbis" (native/wine_boot.c), but the prefix was made
# on the host for another user, so C:\users\orbis (the user's Start menu, AppData) did
# not exist. The host profile is directories only; the same tree is made for orbis.
profiles=host_profiles
for folder in sorted(p for p in profiles[0].rglob('*') if p.is_dir()):
    (prefix/'drive_c/users/orbis'/folder.relative_to(profiles[0])).mkdir(parents=True,exist_ok=True)
# A runtime left by a build before alpha-1 can hold the MangoHud config that went there (now in orbis'
# profile, below); permit only that file; still reject other profile data.
generated_config=profiles[0]/'AppData/Roaming/MangoHud/MangoHud.conf'
if any(p.is_file() and p!=generated_config for p in profiles[0].rglob('*')):
    raise SystemExit('prefix: host profile has files; copy them too')
# alpha-1: the host profile is not shipped (the registry names C:\users\orbis, above)
shutil.rmtree(profiles[0])
# W045: Start menu folders and shortcuts (tools/make-start-menu.py) in the common Start menu.
start_menu=json.loads((ROOT/'out/start-menu/manifest.json').read_text())
for name,e in start_menu['shortcuts'].items():
    copy_target=prefix/'drive_c/ProgramData/Microsoft/Windows/Start Menu'/name;copy_target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/start-menu'/name,copy_target,e['sha256'])
# W168: the Desktop folders were empty, so explorer had no launchers to show; the user wants only
# the File Manager shortcut there. W169: in the user's own Desktop (C:\users\orbis\Desktop,
# FOLDERID_Desktop) rather than the common one: WFM's Desktop opens that folder, and what the
# user puts there shows on the desktop too (explorer reads both).
# W303: a prefix made from the closure alone has only AppData in the profile; the user's folders are made here
# (shell32 makes them at first use too, but explorer shows C:\users\orbis\Desktop from the start)
for folder in ('Desktop','Documents','Downloads','Favorites','Music','Pictures','Videos'):
    (prefix/'drive_c/users/orbis'/folder).mkdir(parents=True,exist_ok=True)
# and the common profile W302's prefix had (explorer also lists C:\users\Public\Desktop)
for folder in ('Desktop','Documents','Music','Pictures','Videos'):
    (prefix/'drive_c/users/Public'/folder).mkdir(parents=True,exist_ok=True)
for name in ('Programs/Accessories/File Manager.lnk',):
    copy_verified(ROOT/'out/start-menu'/name,prefix/'drive_c/users/orbis/Desktop'/pathlib.PurePosixPath(name).name,
                  start_menu['shortcuts'][name]['sha256'])
# The Steam client: C:\orbis\steam (CA bundle, gbe_fork's DLLs with their licence and source note),
# C:\orbis\steam-open.exe (the Start menu item's and Desktop link's request) and the Desktop link
for name,digest in steam_build['prefix_files'].items():
    steam_target=prefix/'drive_c'/name;steam_target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'build/steam-hosted/prefix'/name,steam_target,digest)
# alpha-1 (docs/RELEASE_LICENSES.md): the licence texts, the copyright notices MIT/BSD/zlib ask
# for (LICENSES/NOTICE.txt), THIRD_PARTY.md and where to get the corresponding source, in C:\orbis\licenses.
SOURCE_REPOSITORY='https://github.com/jl-casella/OrbisDesk'
licenses=prefix/'drive_c/orbis/licenses';licenses.mkdir(parents=True,exist_ok=True)
license_inputs=sorted((ROOT/'LICENSES').glob('*.txt'))+[ROOT/'THIRD_PARTY.md']
if not any(p.name=='NOTICE.txt' for p in license_inputs):raise SystemExit('LICENSES/NOTICE.txt is missing')
for source in license_inputs:shutil.copyfile(source,licenses/source.name)
head=subprocess.run(['git','-C',str(ROOT),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip()
dirty=bool(subprocess.run(['git','-C',str(ROOT),'status','--porcelain','--untracked-files=no'],
                          capture_output=True,text=True,check=True).stdout.strip())
# the tag and asset names tools/ci/release.py publishes: orbisdesk-<version>-<commit[:12]>
release_tag='orbisdesk-'+args.app_version+'-'+head[:12]
(licenses/'SOURCE.txt').write_text(
    'OrbisDesk W303 ('+args.app_version+'): corresponding source\r\n\r\n'
    'OrbisDesk is free software under the GNU GPL version 3 or later (GPL-3.0.txt).\r\n'
    'Source code: '+SOURCE_REPOSITORY+', tag '+release_tag+' (commit '+head+(' plus local changes' if dirty else '')+').\r\n'
    'Third-party sources (Wine, Mesa, VLC, Wine Gecko, SeaMonkey, DOSBox Pure, gbe_fork, curl, Mbed TLS and others)\r\n'
    'are attached to the same release as '+release_tag+'-third-party-sources.tar (split into .partNNN files\r\n'
    'when large), with the SHA-256 of every source inside it in SOURCES.txt. For three years from the release\r\n'
    'date the same sources are also available on request through the repository\'s issue tracker.\r\n')
manifest_licenses={p.name:sha(p) for p in sorted(licenses.iterdir())}
# Phase 9: the SeaMonkey profile the Start menu shortcut passes with -profile (fixtures/browser).
# SeaMonkey 2.53 is the browser (the user's choice; W177-W215 staged two Pale Moon profiles, whose
# user.js on the console are obsolete_files below). SeaMonkey itself is the user's own copy, not in
# the package. Only user.js is the build's (each upload replaces it); what SeaMonkey writes in the
# profile (prefs.js, history, bookmarks) is not in the build and survives uploads.
seamonkey_profile=prefix/'drive_c/users/orbis/AppData/Roaming/Mozilla/SeaMonkey/Profiles/orbis'
seamonkey_profile.mkdir(parents=True,exist_ok=True)
(seamonkey_profile/'user.js').write_text((ROOT/'fixtures/browser/seamonkey-user.js').read_text())
# W303 (alpha-1): SeaMonkey itself ships, so the Start menu shortcut works on a clean install: the official
# win64 en-US build pinned in product-assets.lock.json (MPL-2.0, LICENSES/MPL-2.0.txt), as the console had it.
import zipfile
seamonkey_spec=json.loads((ROOT/'product-assets.lock.json').read_text())['downloads']['seamonkey']
seamonkey_zip=ROOT/seamonkey_spec['path']
if sha(seamonkey_zip)!=seamonkey_spec['sha256']:raise SystemExit('SeaMonkey archive differs from product-assets.lock.json')
seamonkey_dir=prefix/'drive_c/Program Files/SeaMonkey'
if seamonkey_dir.exists():shutil.rmtree(seamonkey_dir)
with zipfile.ZipFile(seamonkey_zip) as archive:
    for member in archive.infolist():
        parts=pathlib.PurePosixPath(member.filename).parts
        if not parts or parts[0]!='seamonkey' or '..' in parts:raise SystemExit('unexpected SeaMonkey entry '+member.filename)
        if member.is_dir() or len(parts)==1:continue
        target=seamonkey_dir.joinpath(*parts[1:]);target.parent.mkdir(parents=True,exist_ok=True)
        with archive.open(member) as source,target.open('wb') as out_file:shutil.copyfileobj(source,out_file)
if not (seamonkey_dir/'seamonkey.exe').is_file():raise SystemExit('SeaMonkey archive has no seamonkey.exe')
# 04.19 (docs/SEAMONKEY_GPU.md): GPU compositing through OpenGL (Mesa WGL/Zink). layers.prefer-opengl is a default
# preference in SeaMonkey's own defaults/pref, not in user.js, so turning it off in about:config stays across starts
# and uploads (prefs.js is the console's); user.js keeps Direct3D 11 blocked.
(seamonkey_dir/'defaults/pref').mkdir(parents=True,exist_ok=True)
(seamonkey_dir/'defaults/pref/orbisdesk-gpu.js').write_text((ROOT/'fixtures/browser/seamonkey-gpu.js').read_text())
# 04.30: the GPU and WebGL switches are defaults in orbisdesk-gpu.js; this autoconfig file (named there) clears, once per
# profile, the values user.js saved in prefs.js up to 04.29
(seamonkey_dir/'orbisdesk.cfg').write_text((ROOT/'fixtures/browser/seamonkey-orbisdesk.cfg').read_text())
# W303: VLC opened without the Start menu's options (from WFM, a file association) asks its first-run privacy
# question on a clean install; the answer the shortcuts give (--no-qt-privacy-ask, no network metadata), as VLC
# writes it. (The DVD Player shortcut closing at once without a disc is W246's --play-and-exit, not this.)
vlc_profile=prefix/'drive_c/users/orbis/AppData/Roaming/vlc';vlc_profile.mkdir(parents=True,exist_ok=True)
(vlc_profile/'vlcrc').write_text('[qt] # Qt interface\nqt-privacy-ask=0\n\n[core] # core program\nmetadata-network-access=0\n')
# W090: the Graphics Tools shortcuts' icons (tools/make-icons.py) and the MangoHud settings that
# its "MangoHud Config" shortcut opens (%APPDATA%\MangoHud\MangoHud.conf, MangoHud's own path).
icons=json.loads((ROOT/'out/icons/manifest.json').read_text())['icons']
(prefix/'drive_c/orbis/icons').mkdir(exist_ok=True)
for name,digest in icons.items():copy_verified(ROOT/'out/icons'/name,prefix/'drive_c/orbis/icons'/name,digest)
# W092: %APPDATA% follows the registry's shell folders; since alpha-1 they name C:\users\orbis (above),
# as tools/make-start-menu.py's "MangoHud Config" shortcut does
mangohud_conf=prefix/'drive_c/users/orbis/AppData/Roaming/MangoHud/MangoHud.conf'
mangohud_conf.parent.mkdir(parents=True,exist_ok=True)
mangohud_conf.write_text('# MangoHud settings (OrbisDesk). Save and restart OrbisDesk to apply.\n'
                         '# Options: https://github.com/flightlessmango/MangoHud#hud-configuration\n'
                         'fps\nframetime\nframe_timing=1\ncpu_stats\ngpu_stats\nram\nposition=top-left\n')
# MangoJuice (docs/MANGOJUICE.md, tools/build-mangojuice-hw.py): the MangoHud settings GUI, GTK4 drawn by cairo,
# in C:\Program Files\MangoJuice (not stripped below, as VLC); the Start menu's Graphics Tools > MangoJuice opens it.
# It rewrites the file above, which is only the clean-install default: updates keep the console's copy
# (console_state.CONSOLE_OWNED_FILES).
mangojuice=json.loads((ROOT/'out/mangojuice-hw/manifest.json').read_text())
if mangojuice['builder_sha256']!=sha(ROOT/'tools/build-mangojuice-hw.py'):raise SystemExit('MangoJuice differs from its builder')
if mangojuice['lock_sha256']!=sha(ROOT/'mangojuice.lock.json'):raise SystemExit('MangoJuice differs from its lock')
for relative,e in mangojuice['files'].items():
    target=prefix/'drive_c/Program Files'/relative;target.parent.mkdir(parents=True,exist_ok=True)
    copy_verified(ROOT/'out/mangojuice-hw'/relative,target,e['sha256'])
# W284 (W281: NFS U2's second start had no music: its timer outlived the program and killed winmm's timer thread):
# winmm.dll that removes a timer whose function is gone or faults (tools/build-winmm-hw.py). After every other
# staging, so it replaces the host copies in the builtin folders and the prefix.
winmm_hw=json.loads((ROOT/'out/winmm-hw/manifest.json').read_text())
if winmm_hw['builder_sha256']!=sha(ROOT/'tools/build-winmm-hw.py'):raise SystemExit('winmm differs from its builder')
for arch,windows in (('i386-windows','syswow64'),('x86_64-windows','system32')):
    e=winmm_hw['modules'][arch]
    for target in (data/'wine/lib/wine'/arch/'winmm.dll',prefix/'drive_c/windows'/windows/'winmm.dll'):
        copy_verified(ROOT/'out/winmm-hw'/e['path'],target,e['sha256'])
# W095: debug information out of the 64-bit PE modules. The title cannot map files, so Wine
# reads every image whole into memory, its .debug_* sections included, and all programs share
# explorer's process: in W094 the title ended (no signal, the log cut short) while glxgears
# loaded Mesa's DLLs, after vkcube and vkspin64 with MangoHud. --strip-debug brings the 64-bit
# modules from about 332 MiB to 158 MiB; Wine's builtin marker stays. A module llvm-strip
# refuses (e.g. the guest ntdll and kernelbase: "unexpected associative section index") is
# kept as it is.
# W303: what earlier sealed prefixes had in syswow64 and one made from the closure alone lacks (found against W302):
# the NLS tables and winmetadata, the same data as system32's; and Wine's 32-bit programs, built in the host tree
windows=prefix/'drive_c/windows'
for item in sorted((windows/'system32').iterdir()):
    if item.suffix.lower()=='.nls' and not (windows/'syswow64'/item.name).exists():shutil.copyfile(item,windows/'syswow64'/item.name)
if (windows/'system32/winmetadata').is_dir():
    shutil.copytree(windows/'system32/winmetadata',windows/'syswow64/winmetadata',dirs_exist_ok=True)
# A real PE32 child uses stock ntdll rather than i386-guest. Its only added
# behavior is the same explicit per-EXE startup helper, with no guest model.
startup32=json.loads((ROOT/'out/steamstub-process32/manifest.json').read_text())
if startup32['builder_sha256']!=sha(ROOT/'tools/build-guest-hw.py'):
    raise SystemExit('process32 startup DLL differs from its builder')
for source,digest in {**startup32['input_sha256'],**startup32['startup_sources']}.items():
    if sha(ROOT/source)!=digest:raise SystemExit('process32 startup input differs from build: '+source)
startup_ntdll=startup32['modules']['ntdll.dll']
for target in (data/'wine/lib/wine/i386-windows/ntdll.dll',windows/'syswow64/ntdll.dll'):
    copy_verified(ROOT/'out/steamstub-process32'/startup_ntdll['path'],target,startup_ntdll['sha256'])
# W303: Control Panel applets a complete host tree adds that do not load here (CPlApplet not found: no Bluetooth or
# infrared stack); the user's choice keeps appwiz, desk and inetcpl, which open. bthprops.cpl stays: it is also the
# Bluetooth API that F-ZERO GLINUX imports (KEPT_LEFT_OUT below), and Control Panel only skips a .cpl without
# CPlApplet (shell32's Control_LoadApplet logs a WARN). 05.42 removed it here and still lacked it.
REMOVED_APPLETS=('irprops.cpl',)
for folder in ('system32','syswow64'):
    for name in REMOVED_APPLETS:(windows/folder/name).unlink(missing_ok=True)
# W303: what tools/stage-wine-i386.py's W261_LEFT_OUT leaves out on purpose, which a prefix from a complete host tree
# brings back: modules whose Unix side is not in the ELF (dwrite: SeaMonkey drew pages without text and VLC's Qt
# quit, both through DirectWrite), services that do not run, printing, WinRT, 16-bit... W302 had none of them.
# Keys starting "x86_64 only" apply to system32. Control Panel applets the user keeps (W303) stay.
from wine_product_seeds import declaration
# (and the two W302's prefix had: apisetschema.dll, which out/wine-pe64 provides and the prefix preflight requires
# in system32 (native/wine_prefix_probe.c, dll-pe64; W303's first final build stopped with rc 95 without it), and
# newdev.dll)
# dwrite.dll: its Unix side is now in the ELF (tools/build-unixlibs-ps4.py, platform/ps4/pw_dwrite_unix.c), and
# MangoJuice's harfbuzz and pangowin32 import it; a copy only in the builtin folder still failed (run-0061).
# wmadmod.dll: Wine's is left out (it forwards to winegstreamer), but tools/build-wmadmod-hw.py's, staged above,
# decodes with FFmpeg (issue #226). 05.40 removed it here and kept only the builtin folder's copy: Skyrim Special
# Edition's XAudio2 still failed to load it (run-0100, c0000135 49 times) and its voices stayed silent.
# bthprops.cpl: listed as a Control Panel applet, but it is also the Bluetooth API (BluetoothFindFirstRadio, ...).
# F-ZERO GLINUX's Dolphin-based moderngekko-run.exe imports it (Wii Remotes) and did not load without it (05.41
# run-0107, 0109, 0111: "Library bthprops.cpl ... not found"). Its import, bluetoothapis.dll, is staged.
KEPT_LEFT_OUT={'appwiz.cpl','desk.cpl','inetcpl.cpl','joy.cpl','apisetschema.dll','newdev.dll','dwrite.dll','wmadmod.dll',
              'bthprops.cpl'}
left_out_removed=[]
for reason,names in declaration(ROOT/'tools/stage-wine-i386.py','W261_LEFT_OUT').items():
    for folder in (('system32',) if reason.startswith('x86_64 only') else ('system32','syswow64')):
        for name in names:
            target=windows/folder/name
            if name.lower() in KEPT_LEFT_OUT or not target.is_file():continue
            target.unlink();left_out_removed.append(folder+'/'+name)
print(json.dumps({'left_out_removed':len(left_out_removed)}))
# MangoJuice's Windows DLLs from Wine, and theirs in turn (api-ms-win-* resolve through the apiset), after the
# removals above and in system32 only: run-0060 had DWrite.dll nowhere, and run-0061 had it only in the builtin
# folder (the loop above had removed system32's), and both times harfbuzz, cairo and GTK did not load.
def pe_imports(path):
    """Names in the import and delay-import tables of a PE32+ (Wine's own DELAYIMPORTS bind lazily, not here)."""
    blob=path.read_bytes();pe=struct.unpack_from('<I',blob,0x3c)[0]
    count=struct.unpack_from('<H',blob,pe+6)[0];optional=pe+24;size=struct.unpack_from('<H',blob,pe+20)[0]
    if struct.unpack_from('<H',blob,optional)[0]!=0x20b:return set()
    sections=[struct.unpack_from('<IIII',blob,optional+size+40*i+8) for i in range(count)]
    def at(rva):return next((raw+rva-va for vsize,va,rsize,raw in sections if va<=rva<va+max(vsize,rsize)),None)
    names=set()
    for directory,entry_size,field in ((1,20,12),(13,32,4)):
        rva=struct.unpack_from('<I',blob,optional+112+8*directory)[0];offset=at(rva) if rva else None
        while offset is not None and blob[offset:offset+entry_size]!=bytes(entry_size):
            name=at(struct.unpack_from('<I',blob,offset+field)[0])
            if name is not None:names.add(blob[name:blob.index(b'\0',name)].decode().lower())
            offset+=entry_size
    return names
system32={p.name.lower():p for p in (windows/'system32').iterdir()}
needed={dll:'mangojuice' for dll in mangojuice['system_imports']};pending=list(needed);missing=[]
while pending:
    dll=pending.pop()
    if dll.startswith(('api-ms-win-','ext-ms-win-')):continue
    if dll not in system32:missing.append('%s (needed by %s)'%(dll,needed[dll]));continue
    for name in pe_imports(system32[dll])-needed.keys():needed[name]=dll;pending.append(name)
if missing:raise SystemExit('MangoJuice imports DLLs system32 lacks: '+', '.join(sorted(missing)))
I386_PROGRAMS=('explorer','rundll32','svchost','winedevice')
require_host_targets([f'programs/{p}/i386-windows/{p}.exe' for p in I386_PROGRAMS])
for p in I386_PROGRAMS:
    target=windows/'syswow64'/(p+'.exe')
    if not target.exists():shutil.copyfile(ROOT/'.deps/wine/runtime/build/programs'/p/'i386-windows'/(p+'.exe'),target)
stripped={'modules':0,'bytes_before':0,'bytes_after':0,'kept':[]}
# W120: also the i386 modules (W119 added ~100 MiB of PE32 debug information with wined3d).
for folder in (data/'wine/lib/wine/x86_64-windows',prefix/'drive_c/windows/system32',prefix/'drive_c/orbis',
               data/'wine/lib/wine/i386-windows',prefix/'drive_c/windows/syswow64'):
    for module in sorted(folder.iterdir()):
        if module.suffix.lower() not in ('.dll','.exe','.drv','.sys') or not module.is_file():continue
        if module.read_bytes()[:2]!=b'MZ':continue
        before=module.stat().st_size;temporary=module.with_name(module.name+'.stripped')
        result=subprocess.run(['llvm-strip-19','--strip-debug','-o',str(temporary),str(module)],capture_output=True,text=True)
        if result.returncode:
            temporary.unlink(missing_ok=True);stripped['kept'].append(str(module.relative_to(data)));continue
        temporary.replace(module)
        stripped['modules']+=1;stripped['bytes_before']+=before;stripped['bytes_after']+=module.stat().st_size
print(json.dumps({'stripped_modules':stripped['modules'],'mib_before':stripped['bytes_before']>>20,
                  'mib_after':stripped['bytes_after']>>20,'kept':len(stripped['kept'])}))
# W303 (alpha-1): debug information that still names the build PC, anywhere in the runtime (subfolders such as
# drivers, winsxs and i386-guest, and the modules llvm-strip refused above): assembler units (compiler-rt,
# SymCrypt .S) keep their full source and build paths despite -ffile-prefix-map. Stripped here, with the
# architecture's MinGW strip when llvm-strip refuses; what still names the build PC fails the check below.
build_identity=sorted({str(ROOT),str(ROOT).replace('/','\\'),str(pathlib.Path.home())}-{'','/','\\'})
# Prebuilt third-party toolchains carry their own builders' GitHub Actions paths: llvm-mingw's libc++/libunwind
# (MinGW DLLs and EXEs) and the OpenOrbis SDK's libunwind (the ELF). On a GitHub runner, whose home is also
# /home/runner, those would read as this build's; they are not, so they are not counted.
FOREIGN_BUILD_PATHS=('/home/runner/work/llvm-mingw/','/home/runner/work/llvm-project/')
def names_build_pc(blob):
    for identity in build_identity:
        for encoding in ('utf-8','utf-16-le'):
            needle=identity.encode(encoding)
            count=blob.count(needle)
            if not count:continue
            foreign=sum(blob.count(f.encode(encoding)) for f in FOREIGN_BUILD_PATHS if f.startswith(identity))
            if count>foreign:return True
    return False
stripped['identity']=[]
for module in sorted(p for p in data.rglob('*') if p.is_file()):
    blob=module.read_bytes()
    if blob[:2]!=b'MZ' or not names_build_pc(blob):continue
    machine=struct.unpack_from('<H',blob,struct.unpack_from('<I',blob,0x3c)[0]+4)[0] if len(blob)>0x40 else 0
    temporary=module.with_name(module.name+'.stripped')
    for tool in ('llvm-strip-19',{0x8664:'x86_64-w64-mingw32-strip',0x14c:'i686-w64-mingw32-strip'}.get(machine)):
        if tool and not subprocess.run([tool,'--strip-debug','-o',str(temporary),str(module)],capture_output=True).returncode:
            temporary.replace(module);stripped['identity'].append(str(module.relative_to(data)));break
        temporary.unlink(missing_ok=True)
print(json.dumps({'identity_stripped':len(stripped['identity'])}))
# 2026-11-20 (the clean CI install of 04.32 measured 1651 MB in /data): each PS4 build of a Wine module goes
# to lib/wine and, the same bytes, to the prefix's system32 or syswow64 (155 modules, 93 MB twice). Wine's
# loader takes a builtin from lib/wine first and, when lib/wine has none, the prefix's copy, which carries the
# builtin marker: most modules already load that way (find_builtin_dll's "cannot find builtin library" lines).
# So the lib/wine copy of a module whose prefix copy is identical goes. ntdll stays in lib/wine: the Unix loader
# maps it from there, and native/pop_wine_child.c opens lib/wine/x86_64-windows/ntdll.dll by path. comctl32_v6
# stays too: Wine loads it by that name only from the builtin folder (see its staging above), so a prefix copy
# (a reused local runtime folder had one) must never stand in for it.
# PCSX2's Qt qwindows.dll imports SkipPointerFrameMessages, available in the patched PE64 user32. Keep that
# builtin ahead of the older prefix copy; the other entries are opened only from lib/wine.
KEEP_LIBRARY_COPY={'ntdll.dll','apisetschema.dll','comctl32_v6.dll','user32.dll'}
# A module whose Unix library is linked into the ELF stays too: platform/ps4/pw_wine_unixlibs.c finds
# it by the unix_path Wine sets only for a builtin loaded from lib/wine. 04.42 and 04.43 loaded win32u
# from system32 with no Unix side ("PWBOOT static_unixlib .../win32u.so" never logged): conhost crashed
# in gdi32 at desktop start and the start hung at WINE SERVER READY.
import re
UNIXLIB_STEMS={n.lower() for n in re.findall(r'\{"([A-Za-z0-9_]+)\.so"',(ROOT/'platform/ps4/pw_wine_unixlibs.c').read_text())}
if 'win32u' not in UNIXLIB_STEMS: raise SystemExit('pw_wine_unixlibs.c: no static Unix library table')
def keep_library_copy(name):
    name=name.lower();return name in KEEP_LIBRARY_COPY or name.rsplit('.',1)[0] in UNIXLIB_STEMS
library_copies_removed=[]
for arch,windows in (('x86_64-windows','system32'),('i386-windows','syswow64')):
    for module in sorted((data/'wine/lib/wine'/arch).iterdir()):
        twin=prefix/'drive_c/windows'/windows/module.name
        if (module.is_file() and not keep_library_copy(module.name) and twin.is_file()
                and twin.read_bytes()==module.read_bytes()):
            module.unlink();library_copies_removed.append(module.relative_to(data).as_posix())
# The sealed prefix may already contain an older user32 in lib/wine. Reapply the freshly-built PE64 after pruning
# so the package cannot silently keep that stale file when adding the Qt compatibility API.
gui_user32=gui['modules']['user32.dll']
copy_verified(ROOT/'out/wine-gui'/gui_user32['path'],
             data/'wine/lib/wine/x86_64-windows/user32.dll',gui_user32['sha256'])
qt_user32=data/'wine/lib/wine/x86_64-windows/user32.dll'
if not qt_user32.is_file() or b'SkipPointerFrameMessages' not in qt_user32.read_bytes():
    raise SystemExit('Qt compatibility: the patched x64 user32 builtin must be shipped from lib/wine')
print(json.dumps({'library_copies_removed':len(library_copies_removed),
                  'mb':round(sum((prefix/'drive_c/windows'/('system32' if p.split('/')[3]=='x86_64-windows' else 'syswow64')/p.split('/')[-1]).stat().st_size
                                 for p in library_copies_removed)/2**20,1)}))
# W170: the console keeps /data/wine-prefix between builds and the upload only adds files, so a
# file a build stops shipping stays. W168's shortcut in the common Desktop showed File Manager
# twice next to W169's one in the user's Desktop. upload-hardware.py deletes these paths.
obsolete_files=['wine-prefix/drive_c/users/Public/Desktop/File Manager.lnk',
    # MangoJuice replaces the "MangoHud Config" shortcut, which opened MangoHud.conf in Notepad (W090-W303)
    'wine-prefix/drive_c/ProgramData/Microsoft/Windows/Start Menu/Graphics Tools/MangoHud Config.lnk',
    # W179 (phase 9): iexplore cannot run in one process (it registers a local COM server, which
    # needs rpcss); W177 shipped its Start menu shortcut, which W179 no longer makes.
    'wine-prefix/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Internet/Internet Explorer.lnk',
    # W179: Wine Configuration moved from System Tools to Control Panel (winecfg.cpl)
    'wine-prefix/drive_c/ProgramData/Microsoft/Windows/Start Menu/System Tools/Wine Configuration.lnk',
    # Phase 9: Pale Moon is no longer the browser (the user's choice; SeaMonkey replaces it): its
    # shortcuts, their icon and the user.js of the two profiles the build staged (W177-W215). The
    # rest of those profiles and the program folder are the user's (Pale Moon wrote them).
    'wine-prefix/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Internet/Pale Moon.lnk',
    'wine-prefix/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Internet/Pale Moon (no JIT).lnk',
    'wine-prefix/drive_c/orbis/icons/palemoon.ico',
    'wine-prefix/drive_c/users/orbis/AppData/Roaming/Moonchild Productions/Pale Moon/Profiles/orbis/user.js',
    'wine-prefix/drive_c/users/orbis/AppData/Roaming/Moonchild Productions/Pale Moon/Profiles/orbis-nojit/user.js']
# W243: the VLC plugins stage-vlc.py leaves out. W241 shipped 290 and VLC loads whatever is in its
# plugins folder (W241 ran out of descriptors), so the console's copies go too.
obsolete_files+=['wine-prefix/drive_c/Program Files/VLC/'+name for name in vlc['left_out_plugins']]
# alpha-1 licences: libcdio.dll (GPL-3.0, prebuilt, no known source) is no longer shipped; builds since W058
# put it in system32, so the console's copy goes too.
obsolete_files.append('wine-prefix/drive_c/windows/system32/libcdio.dll')
# W303: the applets removed above, on a console a W303 package installed before
obsolete_files+=['wine-prefix/drive_c/windows/'+folder+'/'+name for folder in ('system32','syswow64') for name in REMOVED_APPLETS]
# 2026-11-20: what this build stops shipping to make the runtime smaller, on a console an earlier build installed.
# Wine Mono's development tools and reference assemblies (tools/stage-wine-mono.py dropped_paths)...
obsolete_files+=['wine-prefix/drive_c/windows/mono/mono-2.0/'+relative for relative in mono['dropped_paths']]
# ...the games' 93 MB source archive (tools/build-games.py: the release's third-party sources carry it)...
obsolete_files.append('wine-prefix/drive_c/windows/system32/games-source.tar.gz')
# ...and the lib/wine copies removed above. One left behind would win over the prefix's newer copy.
obsolete_files+=library_copies_removed
# The same holds for a lib/wine copy that an older build (alpha 1, W303 before 2026-11-20) shipped under a name
# this build never puts there: for every module of system32 and syswow64 with no lib/wine copy in this build, its
# lib/wine path is obsolete too (an absent file is fine). lib/wine holds only what the package ships.
for arch,windows in (('x86_64-windows','system32'),('i386-windows','syswow64')):
    for module in sorted((prefix/'drive_c/windows'/windows).iterdir()):
        library='wine/lib/wine/%s/%s'%(arch,module.name)
        if (module.is_file() and not keep_library_copy(module.name)
                and not (data/library).exists() and library not in obsolete_files):
            obsolete_files.append(library)
# A runtime folder kept from an earlier local build may still hold what this one no longer ships (a clean CI
# workspace never does): it goes before the inventory, so it is neither shipped nor both shipped and obsolete.
stale_removed=0
for path in obsolete_files:
    if (data/path).is_file():(data/path).unlink();stale_removed+=1
print(json.dumps({'stale_runtime_files_removed':stale_removed}))
# 04.92 (docs/VCRUNTIME_FALLBACK.md): the Visual C++ 2010-2022 runtime DLLs of system32 and syswow64, which a
# Microsoft redistributable a game installs can own on the console and delete again (its uninstall, or the rollback
# of a failed install: Wine's MSI keeps no backup of the copies it replaced). Each must be Wine's here (an
# OrbisDesk-shipped Microsoft copy would never be updated), and a second copy goes to wine/lib/wine/vcrt-fallback,
# which no installer owns and Wine never loads from (its builtin search is lib/wine/<arch>-windows/<name> and
# lib/wine/<name>). The launcher restores a missing prefix copy from there on every start, with or without
# --runtime-outside-package (native/hw_install.h hw_install_vcrt_repair, list.txt as its contract).
from console_state import is_vcrt_file,is_wine_builtin,VCRT_FALLBACK_DIR,VCRT_FALLBACK_LIST,vcrt_fallback_path
fallback_root=data/VCRT_FALLBACK_DIR
if fallback_root.exists():
    for stale in sorted(fallback_root.rglob('*'),reverse=True):
        stale.unlink() if stale.is_file() else stale.rmdir()
vcrt_files=sorted(p.relative_to(data).as_posix() for folder in ('system32','syswow64')
                  for p in (prefix/'drive_c/windows'/folder).iterdir() if p.is_file())
vcrt_files=[path for path in vcrt_files if is_vcrt_file(path)]
if not any(path.endswith('/syswow64/vcruntime140.dll') for path in vcrt_files):
    raise SystemExit('VC++ runtime fallback: syswow64/vcruntime140.dll is not in the runtime')
vcrt_list='ORBISDESK-VCRT 1\n'
for path in vcrt_files:
    body=(data/path).read_bytes()
    if not is_wine_builtin(body[:0x50]):raise SystemExit('VC++ runtime file is not a Wine builtin: '+path)
    copy=data/vcrt_fallback_path(path);copy.parent.mkdir(parents=True,exist_ok=True);copy.write_bytes(body)
    vcrt_list+='%s %d %s\n'%(hashlib.sha256(body).hexdigest(),len(body),vcrt_fallback_path(path)[len(VCRT_FALLBACK_DIR):])
(data/VCRT_FALLBACK_LIST).write_text(vcrt_list,encoding='utf-8',newline='\n')
print(json.dumps({'vcrt_fallback_files':len(vcrt_files),'vcrt_fallback_mb':round(sum((data/p).stat().st_size for p in vcrt_files)/2**20,1)}))
# The runtime's inventory (also the manifest's, below) and what the console must drop
runtime_directories=[p.relative_to(data).as_posix() for p in sorted(data.rglob('*')) if p.is_dir()]
runtime_files={p.relative_to(data).as_posix():{'sha256':sha(p),'bytes':p.stat().st_size} for p in sorted(data.rglob('*')) if p.is_file()}
OBSOLETE_ROOTS=('wine-prefix/','wine/lib/wine/')  # the same roots native/hw_install.h and upload-hardware.py accept
for path in obsolete_files:
    if not path.startswith(OBSOLETE_ROOTS) or '..' in path.split('/') or path in runtime_files:
        raise SystemExit('obsolete file must be an unshipped wine-prefix or wine/lib/wine path: '+path)
user_reg_reset=[]   # CONSOLE_OWNED keys this build takes from its own user.reg once (tools/console_state.py)
# alpha-1: the runtime travels inside OrbisDesk.pkg as /app0/runtime, and the launcher installs it into
# /data on the first start of each build (native/hw_install.c), with install.json as its contract:
# the same rules tools/upload-hardware.py applies over FTP. --runtime-outside-package keeps the old
# split (a 35 MB package and an FTP-uploaded runtime) for quick development builds.
from console_state import CONSOLE_OWNED,CONSOLE_OWNED_FILES
for path in CONSOLE_OWNED_FILES:
    if path not in runtime_files:raise SystemExit('console-owned file not in the runtime: '+path)
for path in vcrt_files:   # the VC++ runtime DLLs and their fallback copies (above) are shipped
    if path not in runtime_files or vcrt_fallback_path(path) not in runtime_files:raise SystemExit('VC++ runtime file not shipped: '+path)
install={'schema_version':1,'build':HW_BUILD_ID,'app_version':args.app_version,'state_root':'/data/orbisdesk',
    'writable':['wine-prefix','wine-home'],'directories':runtime_directories,
    'files':[[path,e['sha256'],e['bytes']] for path,e in runtime_files.items()],
    'obsolete_files':obsolete_files,'console_owned':list(CONSOLE_OWNED),'console_owned_files':list(CONSOLE_OWNED_FILES),
    'vcrt_files':vcrt_files,
    'user_reg_reset':user_reg_reset,
    'host_profile':host_profiles[0].name,'bytes':sum(e['bytes'] for e in runtime_files.values())}
install_json=work/'install.json'
install_json.write_text(json.dumps(install,indent=1,ensure_ascii=False)+'\n',encoding='utf-8')
# the same list as lines for the launcher (native/hw_install.h hw_install_parse); paths last, they hold spaces
def install_line(kind,value):
    if '\n' in value or '\r' in value:raise SystemExit('install list: line break in '+repr(value))
    return kind+' '+value+'\n'
install_text='ORBISDESK-INSTALL 1\n'+install_line('B',HW_BUILD_ID)+install_line('H',host_profiles[0].name)+install_line('T',str(install['bytes']))
install_text+=''.join(install_line('W',w) for w in install['writable'])
install_text+=''.join(install_line('K',k) for k in CONSOLE_OWNED)+''.join(install_line('R',k) for k in user_reg_reset)
install_text+=''.join(install_line('P',p) for p in CONSOLE_OWNED_FILES)
install_text+=''.join(install_line('V',v) for v in vcrt_files)
install_text+=''.join(install_line('D',d) for d in runtime_directories)
install_text+=''.join(install_line('F','%s %d %s'%(e['sha256'],e['bytes'],path)) for path,e in runtime_files.items())
# The package carries the runtime as one file, runtime.pack, holding each distinct content once (an L line: its
# SHA-256 and offset), not as 3,800 files: the package's file system rounds every file up to a 64 KB block (about
# 170 MB over the runtime's small files), and about 110 MB are the same bytes under a second name (Wine Mono's
# 4.5 and gac assemblies, the VC++ fallback copies, the .nls tables, the dxvk_ DLLs). The launcher copies each
# file out of the pack by its range and checks its SHA-256 (native/hw_install.h). The registry files stay files
# of their own: the launcher merges each one from the package in place (hw_install_user_reg, and the system.reg
# merge that keeps installed programs' keys, hw_install_system_reg), never through the copy.
PACK_IN_PLACE={'wine-prefix/user.reg','wine-prefix/system.reg'}
for path in PACK_IN_PLACE:
    if path not in runtime_files:raise SystemExit('runtime file the launcher reads in place is missing: '+path)
runtime_pack=work/'runtime.pack';packed_at={};pack_bytes=0
if not args.runtime_outside_package:
    with runtime_pack.open('wb') as pack:
        for path,e in runtime_files.items():
            if path in PACK_IN_PLACE or e['sha256'] in packed_at:continue
            body=(data/path).read_bytes()
            if hashlib.sha256(body).hexdigest()!=e['sha256']:raise SystemExit('runtime file changed while packing: '+path)
            packed_at[e['sha256']]=pack_bytes;pack.write(body);pack_bytes+=len(body)
install_text+=''.join(install_line('L','%s %d'%(digest,offset)) for digest,offset in packed_at.items())
install_text+=''.join(install_line('O',o) for o in obsolete_files)
install_txt=work/'install.txt';install_txt.write_bytes(install_text.encode('utf-8'))
embedded={} if args.runtime_outside_package else {
    'runtime/runtime.pack':runtime_pack,**{'runtime/'+path:data/path for path in sorted(PACK_IN_PLACE)},
    'runtime/install.json':install_json,'runtime/install.txt':install_txt}
print(json.dumps({'runtime_pack_mb':round(pack_bytes/2**20,1),'runtime_pack_contents':len(packed_at),
                  'runtime_files':len(runtime_files),'duplicate_mb':round((install['bytes']-pack_bytes)/2**20,1)}))
# alpha-1: nothing of the build PC in what ships. Its checkout and home paths (compilers' __FILE__ and debug
# strings: -ffile-prefix-map in the builders) and its user's profile, in the runtime and the ELF.
identity_hits=[]
for path in [app/'eboot.bin',*(p for p in data.rglob('*') if p.is_file())]:
    if names_build_pc(path.read_bytes()):identity_hits.append(str(path.relative_to(work)))
if (prefix/'drive_c/users'/host_profiles[0].name).exists():identity_hits.append('host profile folder')
if identity_hits and not args.allow_build_paths:
    raise SystemExit('build PC paths in %d shipped files (first: %s); rebuild them with -ffile-prefix-map, '
                     'or --allow-build-paths for a development build'%(len(identity_hits),', '.join(identity_hits[:5])))
content='IV0000-ORBW00002_00-ORBISWINW0010000'
# PS4 Home-screen tiles (docs/HOME_TILES.md): the forwarder's files of tools/build-home-forwarder.py, from which
# OrbisDesk makes each tile's package on the console, at /app0/home-links/forwarder/, when they were built; without
# them Big Picture offers no tile action. No ready-made tile packages are carried.
home_tiles={'forwarder':None,'generator_files':{}}
home_manifest=ROOT/'out/home-forwarder/manifest.json'
if home_manifest.is_file():
    forwarders=json.loads(home_manifest.read_text())
    if 'generator_files' not in forwarders or forwarders.get('slots'):
        raise SystemExit('out/home-forwarder is an older build with tile packages: run tools/build-home-forwarder.py')
    home_tiles['forwarder']={k:forwarders[k] for k in ('eboot_sha256','source_sha256','imports')}
    for name,entry in forwarders['generator_files'].items():
        source=ROOT/entry['path']
        if sha(source)!=entry['sha256']:raise SystemExit('forwarder file differs from its build: '+entry['path'])
        embedded['home-links/forwarder/'+name]=source
    home_tiles['generator_files']=forwarders['generator_files']
elif args.home_forwarder=='build':
    raise SystemExit('--home-forwarder build: tools/build-home-forwarder.py left no out/home-forwarder/manifest.json')
pkg=package_app(ROOT,app,out,'OrbisDesk','ORBW00002',content,version=args.app_version,filename='OrbisDesk.pkg',extra=embedded,
                attribute=SFO_ATTRIBUTE_NEO if args.neo else 0)  # #354: PS4 Pro Neo mode unless --no-neo
manifest={'build':'W303','app_version':args.app_version,'sfo_neo':args.neo,'title_id':'ORBW00002','package':str(pkg.relative_to(ROOT)),'package_sha256':sha(pkg),
    'package_bytes':pkg.stat().st_size,'eboot_sha256':sha(app/'eboot.bin'),'base_wine_elf_sha256':base['bootstrap_sha256'],
    'wine_commit':wine_commit,'prefix_package':verified,'hardware_status':'pending','Wine_booted':False,
    'runtime_root':str(data.relative_to(ROOT)),
    'directories':runtime_directories,'runtime_files':runtime_files,
    'source_hashes':{str(p.relative_to(ROOT)):sha(p) for p in (ROOT/'native/wine_hardware.c',ROOT/'native/hw_text.h',ROOT/'platform/ps4/pw_wine_fs.c',ROOT/'platform/ps4/pw_wine_platform.c',
        ROOT/'native/wine_boot.c',ROOT/'native/hw_pad.c',ROOT/'native/hw_overlay.c',ROOT/'platform/ps4/pw_wine_signals.c',ROOT/'platform/ps4/pw_cpu_profiles.h',
        ROOT/'platform/ps4/pw_cpu_profile_runtime.h',ROOT/'platform/ps4/pw_cpu_profile_runtime.c',ROOT/'fixtures/cpu-profiles.txt',ROOT/'third_party/hde32/LICENSE.txt',
        ROOT/'third_party/hde32/hde32.c',ROOT/'third_party/hde32/hde32.h',ROOT/'third_party/hde32/table32.h',
        ROOT/'platform/ps4/pw_wine_sink_ps4.c',ROOT/'tools/build-wowprospero-ps4.py',ROOT/'tools/build-wow64-world-ps4.py',ROOT/'tools/build-wine-hardware.py',
        ROOT/'tools/orbis_package.py',ROOT/'native/hw_install.h',ROOT/'tools/console_state.py')},
    'link_command':command,'eboot_base':hex(EBOOT_BASE),'drive_mounts':{'dosdevices/c:':'../drive_c','dosdevices/z:':'../..'},
    'expected_result':'reports/increment15/native-prefix-console32/result.txt'}
# Reference directory naming differs in older evidence; the canonical increment11
# fixture output is the same console32-bare contract used by the Linux runner.
manifest['expected_result']='reports/increment25-windows-reference/text-result.txt'
manifest['program']='C:\\windows\\explorer.exe /desktop=shell,1280x720'
manifest['licenses']={'folder':'wine-prefix/drive_c/orbis/licenses','files':manifest_licenses,'source_commit':head,'source_dirty':dirty}
manifest['build_identity']={'files_with_build_paths':len(identity_hits),'allowed':args.allow_build_paths,'sample':identity_hits[:20]}
manifest['runs_until_closed']=True
manifest['obsolete_files']=obsolete_files
manifest['user_reg_reset']=user_reg_reset
manifest['vcrt_fallback']={'doc':'docs/VCRUNTIME_FALLBACK.md','files':vcrt_files,'copies':VCRT_FALLBACK_DIR,
    'list':VCRT_FALLBACK_LIST,'list_sha256':runtime_files[VCRT_FALLBACK_LIST]['sha256'],
    'rule':'a prefix copy that is not a Wine builtin is kept; a missing one is restored from the copies on every start'}
manifest['runtime_embedded']={'embedded':not args.runtime_outside_package,'install_json':'runtime/install.json','install_json_sha256':sha(install_json),'files':len(runtime_files),'bytes':install['bytes'],
    'pack':{'path':'runtime/runtime.pack','bytes':pack_bytes,'contents':len(packed_at),'in_place':sorted(PACK_IN_PLACE)}}
manifest['performance_diagnostics']={'enabled':args.performance_diagnostics,
    'empty_submit':'asynchronous GFX flush CS, original CPU fallback for other queues or explicit control',
    'cpu_control_file':'/data/orbisdesk/perf-empty-submit-cpu.txt',
    'summaries':['PWPERF','PWFPS','PWFG','PWQUEUE','PWVK present','PWTHREADPERF','PW_NATIVE_PROFILE'],
    'queue_reports':'first use, 5-second timer including zeroes, program change and process exit; cumulative totals',
    'thread_profile':'WoW64 per-thread TSC buckets plus RUSAGE_THREAD CPU, block I/O and scheduling counters',
    'wow64native_builder_sha256':sha(ROOT/'tools/build-wow64native-ps4.py'),
    'mesa_async_patch_sha256':sha(ROOT/'tools/vk-h0/patch-mesa-async-empty-submit.py')}
manifest['source_hashes']['native/wine_vk_runtime.c']=sha(ROOT/'native/wine_vk_runtime.c')
for source in ('platform/ps4/pw_overlay_profiles.h','native/hw_overlay_profiles.inc.c','native/hw_overlay_profiles_draw.inc.c','native/hw_pad_remap.h'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['shell32_build']=shell32_build
manifest['source_hashes']['tools/build-shell32-hw.py']=sha(ROOT/'tools/build-shell32-hw.py')
manifest['overlay_profiles']={'selector':True,'offline_editing':True,'history_entries':128,
    'saved_preference_slots':64,'internal_executables_filtered':True,'file_browser':False,
    'renderer_application':'next executable start','runtime_settings':'apply only for current runtime owner',
    'hardware_validation':'pending'}
manifest['overlay_profiles']['input_options']={'swapsticks':'left/right axes and L3/R3',
    'swapbuttons':'A/B and X/Y; cross/circle and square/triangle',
    'default':'off; per executable','native_menu_controls':'physical, unchanged',
    'application':'once before shared gamepad state and keyboard/mouse emulation'}
manifest['overlay_profiles']['registry_worker']='Explorer startup; independent of first guest launch'
manifest['overlay_profiles']['renderer_timeout']='all GET/SET requests bounded to 3s; failed reads expose retry'
for source in ('platform/ps4/pw_overlay_registry_guest.inc.c','platform/ps4/pw_dll_presets.h','platform/ps4/pw_dll_preset_table.h',
               'tools/build-explorer-hw.py'):
    manifest['source_hashes'][source]=sha(ROOT/source)
for source in ('platform/ps4/pw_present_trace.h','platform/ps4/pw_present_trace.inc.c'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['performance_diagnostics']['presentation_stages']='per-thread outside callback, frame metadata lock/work, preparation (including FG), limiter and tail; wall time includes waits; blit is non-additive'
manifest['source_hashes']['platform/ps4/pw_trace.h']=sha(ROOT/'platform/ps4/pw_trace.h')
manifest['source_hashes']['tools/wine_vk_batch_hotpath.py']=sha(ROOT/'tools/wine_vk_batch_hotpath.py')
manifest['source_hashes']['tools/build-winevulkan-batch.py']=sha(ROOT/'tools/build-winevulkan-batch.py')
for source,digest in vk_batch['descriptor_sources'].items():manifest['source_hashes'][source]=digest
manifest['descriptor_cache']={'mode':'synchronous per-producer cache, masked writes and resource epoch invalidation',
    'native_protocol':'private negotiated dual real-driver query; standard batch v1/v2 unchanged',
    'control_file':'/data/orbisdesk/perf-descriptor-cache.off','hardware_validation':'pending',
    'audits':'first 16 hits per producer, then every 4096; any mismatch disables cache'}
manifest['guest_quiescence']={'signal':'thread-directed SIGQUIT, only after raw handler verification',
    'acknowledgement':'private tagged ThreadTimes extension; native exit boundary and generation token',
    'failure_policy':'retain guest code and resources if execution is active or unknown','hardware_validation':'pending'}
manifest['compiler_policy']={'default':'DXVK defaults; explicit user configuration preserved', 'overlay_selector':False,
    'migration':'ignore retired overlay.ini compiler.* keys; remove only marked generated DXVK_CONFIG suffix',
    'activation':'restart OrbisDesk to discard retained DXVK instances',
    'pipeline_library_override':False,'hardware_validation':'pending'}
manifest['operation_trace']={'ops':optrace['wraps'],'clock':'kernel TSC frequency; serialized TSC reads',
    'summaries':'top three per thread per five seconds','slow_events':'at most eight per operation per five seconds across the process; nonblocking budget',
    'semantics':'original status and errno; outermost traced operation only; requested read bytes, not completed bytes',
    'optimization':'nonzero timed sleeps keep sched_yield without unused rusage queries; zero yields unchanged'}
manifest['operation_trace']['read_stages']='lookup, buffer, IO, completion; per-kind independent summaries; inline bytes only, unknown delegated bytes excluded'
manifest['source_hashes'].update(optrace['source_hashes'])
manifest['source_hashes'].update(present_pixels)
manifest['source_hashes']['tools/relink-win32u-boot.py']=sha(ROOT/'tools/relink-win32u-boot.py')
manifest['pixel_presentation']={'formats':'BGRA/RGBA 32-bit; packed 4444, 565 and 5551 converted to BGRA',
    'ownership':'GPU-readable persistent window storage; released on swapchain forget and window destruction',
    'validation':'format, dimensions and source stride checked before publication; 32-bit zero-copy preserved',
    'framegen':'packed sources captured from the existing converted BGRA layer; same scheduler identity, no extra conversion',
    'diagnostics':'PWPIXELS layer / PWPIXELS rejected / PWFG normalized_source','hardware_validation':'pending physical colour/fullscreen/close/packed-framegen tests'}
manifest['source_hashes'].update(world_build['fd_pressure_sources'])
manifest['guest_compatibility']={'version':'per-EXE Wine AppDefaults and guest manifest',
    'fd_cache':'04.61: at most 64 retained regular-file/directory client copies; >=512 still uncached; no live-cache eviction',
    'fd_resource_errors':'transient descriptor/memory failures are retried instead of cached; bounded PWFS fd_lookup_failed diagnostics',
    'fd_pressure_measurement':'first EMFILE/ENFILE: adapter origins, atomic cache snapshot, read-only kernel control; original error preserved',
    'dll_search':'default application directory is the calling guest EXE directory',
    'installer':'guest WinMain arguments and real DuplicateHandle through registered guest process handles',
    'hardware_validation':'pending; Half-Life g_pFileSystem and WiX Burn end-to-end require a new console run'}
for source in ('platform/ps4/pw_compiler_policy.h','platform/ps4/pw_compiler_guest.inc.c','platform/ps4/pw_guest_fault_context.inc.c','native/pop_wine_child.c','native/hw_overlay.c'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['source_hashes']['fixtures/win32/orbis32host.c']=sha(ROOT/'fixtures/win32/orbis32host.c')
manifest['source_hashes']['tools/build-pop-wine-child.py']=sha(ROOT/'tools/build-pop-wine-child.py')
manifest['compiler_policy']['diagnostics']='DXVK INFO worker count announcements in performance builds; environment policy logs do not prove effective worker count'
for source in ('tools/wine_guest_quiesce.py','platform/ps4/pw_thread_quiesce.h','platform/ps4/pw_guest_quiesce.inc.c','tools/build-wow64-world-ps4.py','platform/ps4/pw_wine_signals.c','platform/ps4/pw_native_fault_record.h','tools/build-wine-delete-server.py','tools/wine_server_kqueue.py','tools/wine_inproc_sync.py','platform/ps4/pw_ntsync.h','platform/ps4/pw_ntsync.inc.c'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['inproc_sync']={'backend':'in-process ntsync-style device (platform/ps4/pw_ntsync.inc.c)',
    'control_file':'/data/orbisdesk/inproc-sync.txt ("0" keeps every object on the server)',
    'scope':'events, semaphores, mutexes and Wine internal syncs of clients in the title process; other processes use the server',
    'report':'PWSYNC lines','hardware_validation':'pending'}
manifest['server_loop']={'backend':'kqueue-with-poll-fallback',
    'control_file':'/data/orbisdesk/server-kqueue.txt ("0" keeps the poll loop)',
    'self_test':'pipe readable through kevent before first use',
    'report':'PWSERVER loop every 5 s with traces or performance summaries',
    'hardware_validation':'pending'}
manifest['performance_diagnostics']['batch_reports']='first present and every 300 presents; top unbatched functions, empty housekeeping skips'
manifest['performance_diagnostics']['fg_reports']='periodic shown_rate; generated flips confirmed, source-real submissions; startup preparation timing'
manifest['thread_alerts']={'backend':'kernel-event-with-per-entry-server-fallback',
    'pending_fastpath':'process-local binary bit; kernel parking only when not ready; stale wakes rechecked',
    'control_file':'/data/orbisdesk/perf-thread-alert-server.txt',
    'scope':'NtAlertThreadByThreadId and NtWaitForAlertByThreadId; process-local only',
    'hardware_validation':'pending'}
for source in ('platform/ps4/pw_wine_thread_alert.inc.c','tools/wine_thread_alert.py','tools/prepare-wine-boot.py'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['result_name']='text-result.txt'
manifest['expected_prefix']='passed=1;family_tahoma=1;'
# W112 retains W103's private system.o override and rebuilds native telemetry.
# The old CPU-telemetry preparer draft is deliberately not run.
overlay_source=vk/'src/mangohud-win/src/vulkan.cpp'
if '// OrbisDesk W096: shared-process overlay lock.' not in normalize_marker(overlay_source.read_text()):
    raise SystemExit('W303 requires the W096 shared-process MangoHud patch')
if '// OrbisDesk W099: join outside the UI lock.' not in normalize_marker(overlay_source.read_text()):
    raise SystemExit('W303 requires the W099 teardown patch')
overlay_proof=json.loads((vk/'build/mangohud/orbis-build.json').read_text())
if overlay_proof['dll_sha256']!=vulkan_files['libMangoHud.dll']:
    raise SystemExit('MangoHud DLL differs from its successful build proof')
for name,digest in overlay_proof['sources'].items():
    if sha(vk/'src/mangohud-win'/name)!=digest:
        raise SystemExit('MangoHud source changed since compilation: '+name)
for name,marker in (('src/overlay.cpp','// OrbisDesk W102: sample on the frame thread'),
                    ('src/fps_metrics.h','// OrbisDesk W102: calculate on the frame thread'),
                    ('src/notify_win32.cpp','// OrbisDesk W102: configuration reloads at instance creation')):
    if name not in overlay_proof['sources'] or marker not in normalize_marker((vk/'src/mangohud-win'/name).read_text()):
        raise SystemExit('W303 requires compiled frame-sampling source: '+name)
for name in ('src/cpu_win32.cpp','src/hud_elements.cpp','src/orbis_metrics.h','src/orbis_telemetry.h'):
    if name not in overlay_proof['sources']:raise SystemExit('W303 native metrics source missing from build proof: '+name)
if overlay_proof['sources']['src/orbis_telemetry.h']!=sha(ROOT/'platform/ps4/pw_telemetry.h'):
    raise SystemExit('MangoHud/native telemetry schemas differ')
# 04.20: both MangoHud builds show frame generation's frames on screen in their FPS row (patch-mangohud-orbis-framegen.py),
# from the version 2 telemetry this native side answers; a HUD built before it would keep showing the game's 30
for label,proof,tree in (('x64',overlay_proof,'mangohud-win'),('i386',hud32,'mangohud-win-i386')):
    for name in ('src/hud_elements.cpp','src/orbis_framegen.h','src/orbis_telemetry.h'):
        if name not in proof['sources']:raise SystemExit('MangoHud '+label+' frame generation source missing from build proof: '+name)
    if 'OrbisDesk 04.20: frame generation frames on screen' not in (vk/'src'/tree/'src/hud_elements.cpp').read_text():
        raise SystemExit('MangoHud '+label+' was built without the frame generation FPS row (build-mangohud.sh)')
    if proof['sources']['src/orbis_telemetry.h']!=sha(ROOT/'platform/ps4/pw_telemetry.h'):
        raise SystemExit('MangoHud '+label+'/native telemetry schemas differ')
    # 04.26 (run-0234): the GPU name without std::regex (patch-mangohud-gpu-name.py)
    if 'OrbisDesk 04.26: GPU name without std::regex' not in (vk/'src'/tree/'src/file_utils.cpp').read_text():
        raise SystemExit('MangoHud '+label+' was built with std::regex in the GPU name (build-mangohud.sh)')
    # 04.26 (04.25: "RAM 859.8 GiB", MiB labelled GiB): patch-mangohud-win-memory.py
    if 'OrbisDesk 04.26: RAM in GiB' not in (vk/'src'/tree/'src/memory_win32.cpp').read_text():
        raise SystemExit('MangoHud '+label+' was built with its RAM row in MiB (build-mangohud.sh)')
manifest['mangohud']={'library_sha256':vulkan_files['libMangoHud.dll'],
    'enabled':mangohud_enabled,'implicit_layer_registry_dword':0 if mangohud_enabled else 1,
    'sampling':'frame','fps_metrics':'frame','config_watcher':False,'config_apply':'restart OrbisDesk',
    'patched_vulkan_source_sha256':sha(overlay_source),
    'fix':'shared UI protected; joins and downstream teardown outside UI lock; service synchronous sent messages while joining',
    'build_proof':overlay_proof,
    'hardware_validation':'pending','cpu_gpu_telemetry_changed':True,'metric_labels':['CPU','GPU'],
    'excluded_programs':['seamonkey.exe','mdkd3d.exe','tq.exe','*.tmp'],  # 04.26; MDK's i386 MangoHud AV: run-0147; TQ: issue 210; Inno Setup's second stage: run-0251
    'show_hide':'Shift+F12 held until a Vulkan present (0.25-3 s); in front while the window in front last presented',
    'framegen_fps_row':{'telemetry_version':2,'value':'frames on screen, real plus generated','superscript':'FG',
                        'match':'swapchain size equals the followed image','frametime_graph_limiter_logs':'MangoHud own',
                        'physical_validation':'pending'}}
for source in (ROOT/'tools/vk-h0/build-mangohud.sh',ROOT/'tools/vk-h0/build-mangohud-i386.sh',ROOT/'tools/vk-h0/build-vulkan-loader-i386.sh',ROOT/'tools/vk-h0/patch-mangohud-shared-process.py',ROOT/'tools/vk-h0/patch-mangohud-teardown.py',ROOT/'tools/vk-h0/patch-mangohud-frame-sampling.py'):
    manifest['source_hashes'][str(source.relative_to(ROOT))]=sha(source)
manifest['shell_diagnostics']={'build':'W303','purpose':'locate Start failure after guest window/thread teardown',
    'observer':'independent Wine thread; GUI clock heartbeat; Start and taskbar cleanup progress',
    'guest_thread_wait_result_logged':True,'fix_validated':False}
manifest['reload_diagnostics']={'wine_debug':'warn+module,trace+seh,trace+loaddll,warn+debugstr',
    'load_unload_boundaries':True,'kernel_memory_before_load':True,
    'qpc_and_shared_tick':True,'fix_validated':False}
manifest['native_heap']={'policy':'serialize SDK allocation family using a libkernel-thread-owned recursive lock',
    'entries':list(heap_entries),'allocator_replaced':False,'physical_validation':'pending'}
manifest['source_hashes']['native/native_heap.c']=sha(ROOT/'native/native_heap.c')
manifest['experiment']={'kind':'DOSBox Pure interpreted PE64 guest with GDI and native AudioOut','baseline':'W111',
    'mangohud_enabled':mangohud_enabled,'expected_runtime_differences':['explorer.exe','doshost.exe','dosbox_pure_libretro.dll','DOS license and source archive'],
    'not_a_validated_fix':True}
for source in (ROOT/'tools/build-explorer-hw.py',ROOT/'tools/build-guest-hw.py'):
    manifest['source_hashes'][str(source.relative_to(ROOT))]=sha(source)
manifest['image_view_fd_release']={'enabled':args.image_view_fd_release,
    'disable_marker':'/data/orbisdesk/image-view-fd-release.off (read at next title start)',
    'policy':'completed unshared non-debugged image views only; live mappings and dependencies retained',
    'patch_sha256':sha(ROOT/'patches/wine/0004-ps4-image-view-fds.patch'),
    'validation':'host checks and native compile; PS4 acceptance pending'}
manifest['source_hashes']['patches/wine/0004-ps4-image-view-fds.patch']=sha(ROOT/'patches/wine/0004-ps4-image-view-fds.patch')
manifest['native_telemetry']={'abi_version':1,'framegen_abi_version':2,'query_class':'0x50573454','cpu':'getrusage SELF user + kernel / wall / initial affinity capacity',
    'gpu':'union of title GFX submission timestamps in Crema queue order','build':telemetry_build,
    'physical_validation':'pending','standard_windows_cpu_classes_modified':['SystemProcessorPerformanceInformation','SystemPerformanceInformation.IdleTime']}
manifest['task_manager']={'build':taskmgr,'runtime_differences':['taskmgr.exe','ntdll unix system.o'],
    'cpu':'title process busy/(capacity*wall), same source as the HUD; not system-wide',
    'processes':'Wine processes only; guests share the explorer process','physical_validation':'pending'}
manifest['source_hashes']['tools/build-taskmgr-hw.py']=sha(ROOT/'tools/build-taskmgr-hw.py')
for source in ('tools/build-mangojuice-hw.py','mangojuice.lock.json'):  # MangoJuice
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['source_hashes']['tools/build-winecfg-hw.py']=sha(ROOT/'tools/build-winecfg-hw.py')  # W182
manifest['source_hashes']['tools/build-dxgi-hw.py']=sha(ROOT/'tools/build-dxgi-hw.py')  # W192
manifest['source_hashes']['tools/build-winevulkan-hw.py']=sha(ROOT/'tools/build-winevulkan-hw.py')  # alpha-4
manifest['source_hashes']['tools/stage-vkd3d-proton.py']=sha(ROOT/'tools/stage-vkd3d-proton.py')  # alpha-4
manifest['vkd3d_proton']={'version':vkd3d['version'],'files':vkd3d['files'],'archive_sha256':vkd3d['archive_sha256'],
    'dll_overrides':{'d3d12':'native,builtin','d3d12core':'native,builtin'},'arch':'x64 only'}
# alpha-4 (05.13: a later block put Wine's d3d12/d3d12core over these): what the prefix ships in the end must be
# vkd3d-proton's, whatever staged after it. The W095 pass above rewrote it with llvm-strip-19 --strip-debug (05.14:
# checksum cleared, section slack filled, size rounded up), so the release file through that same pass is the
# reference; the release file itself too, for a module llvm-strip refuses (kept as it is).
for key,e in vkd3d['files'].items():
    staged=prefix/'drive_c/windows/system32'/key.split('/')[1];reference=ROOT/'build'/('vkd3d-proton-check-'+staged.name)
    subprocess.run(['llvm-strip-19','--strip-debug','-o',str(reference),str(ROOT/'out/vkd3d-proton'/e['path'])],check=True)
    accepted={e['sha256'],sha(reference)};reference.unlink()
    if sha(staged) not in accepted:
        raise SystemExit('system32 %s is not vkd3d-proton %s (something staged over it): %s'%(staged.name,vkd3d['version'],sha(staged)))
manifest['source_hashes']['platform/ps4/pw_wine_threads.c']=sha(ROOT/'platform/ps4/pw_wine_threads.c')  # W195
manifest['source_hashes']['platform/ps4/pw_stall_sample.c']=sha(ROOT/'platform/ps4/pw_stall_sample.c')  # 05.17
manifest['source_hashes']['tools/build-nsi-hw.py']=sha(ROOT/'tools/build-nsi-hw.py')  # W174 (phase 8)
manifest['source_hashes']['tools/stage-wine-mono.py']=sha(ROOT/'tools/stage-wine-mono.py')  # Wine Mono
for source in ('tools/stage-wine-gecko.py','tools/stage-mshtml-hw.py','fixtures/win32/webview.c','fixtures/web/index.html',
               'fixtures/browser/seamonkey-user.js','fixtures/browser/seamonkey-gpu.js',
               'fixtures/browser/seamonkey-orbisdesk.cfg'):  # W177 (phase 9); SeaMonkey replaced Pale Moon; 04.19 GPU
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['source_hashes']['tools/build-bcrypt-x64.py']=sha(ROOT/'tools/build-bcrypt-x64.py')  # W179 (phase 9)
for source in ('fixtures/win32/winecfgcpl.c','fixtures/win32/winecfgcpl.rc'):  # W179
    manifest['source_hashes'][source]=sha(ROOT/source)
for source in (ROOT/'native/telemetry.c',ROOT/'platform/ps4/pw_telemetry.h',ROOT/'tools/build-telemetry-ps4.py',
               ROOT/'tools/vk-h0/patch-crema-telemetry.py',ROOT/'tools/vk-h0/patch-mangohud-orbis-metrics.py',
               ROOT/'tools/vk-h0/patch-mangohud-orbis-framegen.py',ROOT/'tools/vk-h0/patch-mangohud-gpu-name.py',
               ROOT/'tools/vk-h0/patch-mangohud-win-memory.py'):
    manifest['source_hashes'][str(source.relative_to(ROOT))]=sha(source)
manifest['file_manager']={'drive_discovery':'real GetFileAttributesW roots in PS4 guest mode',
    'enumeration':'validated find handle; no archive-bit requirement; PWFM errors and counts',
    'wfm_build':json.loads((ROOT/'out/wfm/manifest.json').read_text()),
    'guest_build':json.loads((ROOT/'out/guest-hw/manifest.json').read_text()),
    'open_dispatch':'copied WM_COPYDATA request queued on Explorer desktop thread; ShellExecuteEx NOASYNC',
    'text_associations':['.txt','.log','.ini','.cfg','.conf','.json','.md','.csv','.xml','.vdf','.acf','.nfo'],
    'association_hive':'HKLM Software Classes (HKCR in pinned Wine)',
    'directory_rename':'real syscall and cached directory/cwd repair; native fs object overridden explicitly',
    'filesystem_object_sha256':sha(fs_override),
    'delete_server_audit':delete_server,
    'directory_filter':directory_build,
    'bsd_unused_dirents':'skip inode=0 and BSD whiteouts with validated record length; preserve active records and real read errors',
    'pending_delete_retry':'at most 10 x 50ms; actual RemoveDirectory only; cancellation and true failure preserved',
    'recursive_delete':'close enumeration before recursion; no reparse traversal; stop/report real errors',
    'reject_invalid_title_replacement':True,
    'explorer_build':json.loads((ROOT/'out/explorer-hw/manifest.json').read_text()),
    'physical_validation':'pending'}
for source in (ROOT/'platform/ps4/pw_dirent_record.h',ROOT/'native/wine_dirent_record_check.c',ROOT/'tools/build-wfm.py',ROOT/'tools/patch-wfm-files.py',ROOT/'tools/wfm-operations.h',ROOT/'tools/wfm-debug.h',ROOT/'tools/build-wine-delete-server.py',ROOT/'tools/build-wine-directory-ps4.py',ROOT/'tools/build-explorer-hw.py',
               ROOT/'tools/patch-explorer-open.py',ROOT/'platform/ps4/pw_shell_open.h',
               ROOT/'native/hw_sink_gpu/hw_sink_gpu.c',ROOT/'native/hw_sink_gpu/screen.vert',ROOT/'native/hw_sink_gpu/screen.frag',
               ROOT/'native/hw_sink_gpu/framegen.inc.c',ROOT/'native/hw_sink_gpu/fg_common.glsl',
               ROOT/'native/hw_sink_gpu/fg_capture.comp',ROOT/'native/hw_sink_gpu/fg_coarse.comp',
               ROOT/'native/hw_sink_gpu/fg_fine.comp',ROOT/'native/hw_sink_gpu/fg_blend.comp',
               ROOT/'platform/ps4/pw_fps_limit.h',ROOT/'platform/ps4/pw_framegen_sched.h'):
    manifest['source_hashes'][str(source.relative_to(ROOT))]=sha(source)
manifest['dos_runtime']=dos
manifest['steam_client']=steam_build
manifest['source_hashes'].update(steam_build['sources_sha256'])
for source in ('native/dos_audio.c','native/doshost_win32.c','platform/ps4/pw_dos_audio.h','tools/explorer-dos.h','tools/build-dos-runtime.py','dos.lock.json'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['product']={'name':'OrbisDesk','slug':'orbisdesk','state_root':'/data/orbisdesk',
    'upgrade_identity_preserved':True,'legacy_evidence_unchanged':True}
manifest['home_tiles']={**home_tiles,'hardware_validation':'pending'}
for source in ('native/home_link.h','native/home_link_manager.c','native/home_link_forwarder.c','native/home_link_pkg.h',
               'native/home_link_pkg.c','native/home_link_cover.c'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['home_tiles']['stb']=HOME_LINK_STB
manifest['request_writer']={
    'client_object':str(request_client_chunked.relative_to(ROOT)),
    'client_object_sha256':sha(request_client_chunked),
    'writer_object':str(request_writer.relative_to(ROOT)),
    'writer_object_sha256':sha(request_writer)}
manifest['source_hashes'][str(request_writer_source.relative_to(ROOT))]=sha(request_writer_source)
for source in ('platform/ps4/pw_brand.h','tools/project_brand.py','tools/orbis_package.py'):
    manifest['source_hashes'][source]=sha(ROOT/source)
manifest['steamstub_process32']=startup32
for source in ('platform/ps4/pw_guest_steamstub.inc.c','platform/ps4/pw_steamstub_profile.h','tools/wine_steamstub_startup.py',
               'platform/ps4/pw_regworker_start.inc.c','native/pwregworker.c'):
    manifest['source_hashes'][source]=sha(ROOT/source)
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'package':manifest['package'],'runtime_files':len(manifest['runtime_files']),
    'runtime_bytes':sum(e['bytes'] for e in manifest['runtime_files'].values()),'elf':manifest['eboot_sha256']}))
