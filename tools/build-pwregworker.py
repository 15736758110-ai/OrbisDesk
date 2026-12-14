#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Builds pwregworker.dll (05.84) for both Windows architectures.

native/pwregworker.c includes platform/ps4/pw_overlay_registry_guest.inc.c, the control overlay's registry worker that
Explorer runs on the desktop (tools/build-explorer-hw.py), so a program that runs alone answers the overlay too. ntdll
loads it at process start (platform/ps4/pw_regworker_start.inc.c, tools/build-guest-hw.py and
tools/wine_steamstub_startup.py). It is compiled with MinGW, as pwhidhost.dll is (tools/build-hidstack-hw.py), with
the static libgcc so the i386 one needs no libgcc DLL.
Output: out/pwregworker/{x86_64,i386}/pwregworker.dll and manifest.json; tools/build-wine-hardware.py stages them in
system32 and syswow64.
"""
import hashlib,json,pathlib,shutil,subprocess
ROOT=pathlib.Path(__file__).resolve().parents[1]
OUT=ROOT/'out/pwregworker'
PREFIX_MAP=['-ffile-prefix-map=%s=.'%ROOT]
SOURCE=ROOT/'native/pwregworker.c'
INPUTS=['native/pwregworker.c','platform/ps4/pw_overlay_registry_guest.inc.c','platform/ps4/pw_execution_mode.h',
        'platform/ps4/pw_dll_presets.h','platform/ps4/pw_dll_preset_table.h']
COMPILERS={'x86_64':'x86_64-w64-mingw32-gcc','i386':'i686-w64-mingw32-gcc'}
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
if OUT.exists():shutil.rmtree(OUT)
modules={}
commands=[]
for arch,compiler in COMPILERS.items():
    target=OUT/arch/'pwregworker.dll'
    target.parent.mkdir(parents=True,exist_ok=True)
    command=[compiler,'-std=c11','-O2','-Wall','-Werror','-municode','-shared','-D_WIN32_WINNT=0x0601',*PREFIX_MAP,
             str(SOURCE),'-o',str(target),'-ladvapi32','-static-libgcc','-Wl,--no-insert-timestamp','-s']
    subprocess.run(command,check=True)
    dump=subprocess.run([compiler.replace('-gcc','-objdump'),'-p',str(target)],capture_output=True,text=True,check=True).stdout
    imports=sorted({line.split(':',1)[1].strip().lower() for line in dump.splitlines() if 'DLL Name:' in line})
    unexpected=[name for name in imports if name not in ('advapi32.dll','kernel32.dll','msvcrt.dll')]
    if unexpected:raise SystemExit('%s pwregworker.dll imports %s'%(arch,unexpected))
    modules[arch]={'path':'%s/pwregworker.dll'%arch,'sha256':sha(target),'imports':imports}
    commands.append(' '.join(command).replace(str(ROOT),'.'))
manifest={'schema_version':1,'builder_sha256':sha(__file__),'input_sha256':{name:sha(ROOT/name) for name in INPUTS},
          'modules':modules,'commands':commands,'hardware_validation':'pending'}
(OUT/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({arch:e['sha256'][:16] for arch,e in modules.items()}))
