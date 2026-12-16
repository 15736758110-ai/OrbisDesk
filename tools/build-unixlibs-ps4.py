#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""W093: the Unix side of ws2_32 (dlls/ws2_32/unixlib.c) for Orbis, unpatched, each with its recipe from the OrbisDesk Makefile, as
build-winevulkan-ps4.py does for winevulkan. Each library's object becomes one whose hidden
symbols stay local, with its call tables renamed pw_<lib>_unix_call_funcs and
pw_<lib>_unix_call_wow64_funcs for platform/ps4/pw_wine_unixlibs.c.

W092 on hardware: ws2_32.dll's initialisation failed ("failed to load .../ws2_32.so: Dynamic
loading not supported"), so every module importing it failed to load with
ERROR_DLL_INIT_FAILED: iphlpapi, and through it MangoHud's layer."""
import hashlib,json,pathlib,shlex,subprocess
import shutil
ROOT=pathlib.Path(__file__).resolve().parents[1]
# Keep the checkout and $HOME out of __FILE__ strings and debug info.
PREFIX_MAP='-ffile-prefix-map=%s=. -ffile-prefix-map=%s=vk-h0'%(ROOT,pathlib.Path.home()/'vk-h0')
SOURCE=ROOT/'.deps/wine/source';UNIX=ROOT/'.deps/wine/ps4-unix';work=ROOT/'build/unixlibs-ps4'
# A unit is a Wine source compiled with its own recipe, or (recipe, platform source): a file of
# platform/ps4 compiled with that Wine recipe's flags and include paths.
LIBS={# Phase 8: ws2_32 with getaddrinfo and the other resolver calls answered by
      # platform/ps4/pw_ws2_32_libc.c (the console's resolver) instead of musl's, which has no
      # name server here; configure had found no getaddrinfo, so every lookup failed.
      'ws2_32':['dlls/ws2_32/unixlib',('dlls/ws2_32/unixlib','platform/ps4/pw_ws2_32_libc.c')],
      # W121: opengl32's Unix side (its WoW64 thunks to win32u's WGL); without it the 32-bit
      # opengl32.dll failed to initialise, and with it ddraw/wined3d (W120, SuperMarioKart.exe).
      'opengl32':['dlls/opengl32/unix_thunks','dlls/opengl32/unix_wgl'],
      # Phase 8: dnsapi has no Unix side without libresolv (all of libresolv.c is under
      # HAVE_RESOLV). platform/ps4/pw_wine_netctl.c is one from libSceNetCtl and UDP (dnsapi.so),
      # with the settings call of the hardware nsi.dll (nsi.so); its tables are named
      # pw_dnsapi_* and pw_nsi_* in the source.
      'netctl':[('dlls/dnsapi/libresolv','platform/ps4/pw_wine_netctl.c')],
      # W180 (phase 9): crypt32's Unix side, without GnuTLS (PFX and key-store calls answer
      # STATUS_DLL_NOT_FOUND) and without a CA bundle on the console. W179: crypt32.dll could not
      # initialise, so neither Wine Gecko's nor Pale Moon's xul.dll loaded (both import it through
      # wintrust). platform/ps4/pw_crypt32_unix.c holds the tables, with PWCRYPT traces.
      'crypt32':['dlls/crypt32/unixlib',('dlls/crypt32/unixlib','platform/ps4/pw_crypt32_unix.c')],
      # DMC HD Collection (05.41/05.45): Wine's ASF source reader delegates ASF/WMV demuxing
      # through winedmo. Build that Unix side into the Orbis ELF with the pinned FFmpeg demuxer.
      'winedmo':['dlls/winedmo/unixlib','dlls/winedmo/unix_demuxer','dlls/winedmo/unix_media_type'],
      # MangoJuice (docs/MANGOJUICE.md): dwrite's Unix side, its FreeType calls answered by the
      # FreeType win32u links into the boot ELF (platform/ps4/pw_dwrite_unix.c). MSYS2's harfbuzz
      # imports DWrite.dll; without it GTK could not load (run-0060).
      'dwrite':['dlls/dwrite/freetype',('dlls/dwrite/freetype','platform/ps4/pw_dwrite_unix.c')],
      # 04.89 (Alice through steam-open, run-0227/0228/0230): winspool's Unix side, unpatched; the
      # ps4-unix configure found no CUPS, so every call answers STATUS_NOT_SUPPORTED (no printers),
      # as Wine on a Linux without CUPS. Without it winspool.drv's DllMain called enum_printers with
      # unixlib handle 0 and the title died at a NULL+8 read in __wine_unix_call_dispatcher.
      'winspool':['dlls/winspool.drv/cups']}
# FreeType headers for dwrite, as tools/build-win32u-ps4.py compiles win32u's freetype.c
FREETYPE_INCLUDE=['-I'+str(ROOT/'build/freetype-ps4/include'),'-I'+str(ROOT/'.deps/shadPS4-fork/externals/freetype/include')]
DEFINES={'ws2_32':['-DHAVE_GETADDRINFO=1','-Dgetaddrinfo=pw_ws2_getaddrinfo','-Dfreeaddrinfo=pw_ws2_freeaddrinfo',
                   '-Dgetnameinfo=pw_ws2_getnameinfo','-Dgethostbyname=pw_ws2_gethostbyname',
                   '-Dgethostbyaddr=pw_ws2_gethostbyaddr','-Dgethostname=pw_ws2_gethostname',
                   '-D__h_errno_location=pw_ws2_h_errno_location'],
         # Wine's tables keep a name of their own; pw_crypt32_unix.c defines the registered ones
         'crypt32':['-D__wine_unix_call_funcs=pw_crypt32_wine_unix_call_funcs',
                    '-D__wine_unix_call_wow64_funcs=pw_crypt32_wine_unix_call_wow64_funcs'],
         # the ps4-unix configure found no FreeType; Wine's dlopen path, unchanged, reaches the static one
         'dwrite':['-DHAVE_FT2BUILD_H=1','-DSONAME_LIBFREETYPE="static-orbis-freetype"','-Ddlopen=pw_dwrite_dlopen',
                   '-Ddlsym=pw_dwrite_dlsym','-Ddlclose=pw_dwrite_dlclose',*FREETYPE_INCLUDE]}
DEFINES['winedmo']=['-DHAVE_FFMPEG=1','-DHAVE_LIBAVCODEC_BSF_H=1',
                    '-I'+str(ROOT/'build/winedmo-ps4/build'),
                    '-I'+str(ROOT/'build/winedmo-ps4/src/ffmpeg-9.1')]
work.mkdir(parents=True,exist_ok=True)
# 05.58: crypt32's root certificates. Wine reads CA bundles at fixed Unix paths (CRYPT_knownLocations), none of
# which exists on the console, so its root store kept only the Microsoft roots built into rootstore.c. The Valve
# Steam client checks its TLS servers through crypt32: with no trusted root for api.steampowered.com it finished
# each handshake, dropped the connection and tried again (05.57 run-0183: 135 connects, no CM list, sign-in timed
# out). The CA bundle OrbisDesk already installs for its own Steam client (tools/build-steam-hosted.py,
# C:\orbis\steam\cacert.pem) comes first; Wine's own paths follow unchanged.
_crypt32_source=SOURCE/'dlls/crypt32/unixlib.c'
_crypt32_text=_crypt32_source.read_text()
_crypt32_list='static const char * const CRYPT_knownLocations[] = {\n'
if _crypt32_text.count(_crypt32_list)!=1:raise SystemExit('crypt32: CRYPT_knownLocations not found once')
_crypt32_selected=work/'crypt32_unixlib.c'
_crypt32_selected.write_text(_crypt32_text.replace(_crypt32_list,_crypt32_list+
    ' "/data/wine-prefix/drive_c/orbis/steam/cacert.pem",  /* OrbisDesk 05.58: the bundle build-steam-hosted.py installs */\n'))
LIBS['crypt32'][0]=('dlls/crypt32/unixlib',str(_crypt32_selected.relative_to(ROOT)))
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
commit=subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()
if commit!=json.loads((ROOT/'sources.lock.json').read_text())['sources']['wine']['commit']:
    raise SystemExit('Wine source is not the pinned revision')
# DMC HD Collection and Hollow Knight: keep these PS4-only software decoders in the Unixlib source
# override so the cached host Wine block stays valid. Apply the combined patch to a fresh pinned copy.
_winedmo_patch=ROOT/'patches/wine-ps4/0001-wmv-h264-decode-in-winedmo.patch'
_winedmo_overlay=work/'winedmo-overlay'
if _winedmo_overlay.exists():shutil.rmtree(_winedmo_overlay)
_winedmo_source=_winedmo_overlay/'dlls/winedmo/unix_demuxer.c'
_winedmo_source.parent.mkdir(parents=True)
shutil.copyfile(SOURCE/'dlls/winedmo/unix_demuxer.c',_winedmo_source)
subprocess.run(['git','apply','--check',str(_winedmo_patch)],cwd=_winedmo_overlay,check=True)
subprocess.run(['git','apply',str(_winedmo_patch)],cwd=_winedmo_overlay,check=True)
LIBS['winedmo'][1]=('dlls/winedmo/unix_demuxer',str(_winedmo_source.relative_to(ROOT)))
makefile=(UNIX/'Makefile').read_text().splitlines()
def recipe(target):
    index=next((i for i,line in enumerate(makefile) if line.startswith(target+': ') and i+1<len(makefile)
                and makefile[i+1].startswith('\t$(CC)')),None)
    if index is None:raise SystemExit('No recipe for '+target)
    parts=[];index+=1
    while True:
        line=makefile[index];parts.append(line.rstrip().removesuffix('\\'))
        if not line.rstrip().endswith('\\'):break
        index+=1
    return ' '.join(parts).replace('$(CC)',str(UNIX/'orbis-cc')).replace('$(CFLAGS)','-g -O2 '+PREFIX_MAP)
report={'schema_version':1,'wine_commit':commit,'results':[],'libraries':{}}
report['winedmo_ps4_patch_sha256']=sha(_winedmo_patch)
for lib,units in LIBS.items():
    objects=[]
    for unit in units:
        unit,platform=unit if isinstance(unit,tuple) else (unit,None)
        name=pathlib.PurePosixPath(platform).stem if platform else unit.rsplit('/',1)[1]
        output=work/(lib+'-'+name+'.o')
        command=shlex.split(recipe(unit+'.o').replace('$@',str(output)))
        if platform:
            wine_source=str(SOURCE/(unit+'.c'))
            if command.count(wine_source)!=1:raise SystemExit('Unexpected recipe for '+unit)
            command=[str(ROOT/platform) if arg==wine_source else arg for arg in command]
        command+=['-D__ORBIS__','-I'+str(ROOT/'platform/ps4'),'-ffunction-sections','-fdata-sections',
                  '-include',str(ROOT/'platform/ps4/pw_wine_posix.h'),'-idirafter',str(ROOT/'.deps/wine/runtime/build/include'),
                  *DEFINES.get(lib,[])]
        with (work/(output.stem+'.log')).open('w') as log:
            run=subprocess.run(command,cwd=UNIX,stdout=log,stderr=subprocess.STDOUT)
        report['results'].append({'unit':unit,'source':platform or unit+'.c','exit_code':run.returncode})
        if not run.returncode:objects.append(output)
    if len(objects)!=len(units):continue
    combined=work/(lib+'-combined.o');final=work/(lib+'.o')
    extra=[]
    if lib=='winedmo':
        ffmpeg_manifest=json.loads((ROOT/'out/winedmo-ps4/manifest.json').read_text())
        if ffmpeg_manifest['builder_sha256']!=sha(ROOT/'tools/build-winedmo-ps4.py'):
            raise SystemExit('winedmo FFmpeg artifacts differ from their builder')
        for entry in ffmpeg_manifest['archives'].values():
            archive=ROOT/entry['path']
            if sha(archive)!=entry['sha256']:
                raise SystemExit('winedmo FFmpeg archive changed after its build')
            extra.append(str(archive))
    subprocess.run(['ld.lld','-r','-o',str(combined),*map(str,objects),*extra],check=True)
    subprocess.run(['objcopy','--localize-hidden',
                    '--redefine-sym','__wine_unix_call_funcs=pw_%s_unix_call_funcs'%lib,
                    '--redefine-sym','__wine_unix_call_wow64_funcs=pw_%s_unix_call_wow64_funcs'%lib,
                    # the kernel's pthread_once overflows the 4-byte pthread_once_t (platform/ps4/pw_wine_once.c)
                    '--redefine-sym','pthread_once=pw_wine_pthread_once',
                    str(combined),str(final)],check=True)
    report['libraries'][lib]={'object':str(final.relative_to(ROOT)),'sha256':sha(final)}
(work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
report['builder_sha256']=sha(pathlib.Path(__file__))
failed=[r['source'] for r in report['results'] if r['exit_code']]
print(json.dumps({'libraries':sorted(report['libraries']),'failed':failed}))
if failed:raise SystemExit(1)
