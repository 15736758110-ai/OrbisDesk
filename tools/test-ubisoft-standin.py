#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host check of OrbisDesk's offline Ubisoft stand-ins (native/ubisoft, docs/UBISOFT_STANDIN.md).
Builds ubiorbitapi_r2.dll and uplay_r1.dll as tools/build-steam-hosted.py does (i686-w64-mingw32-gcc), checks that
their export names are the launcher DLLs' (the lists below), builds tests/ubisoft_orbit_test.c and
tests/ubisoft_uplay_test.c, tests/ubisoft_osi_test.c and the computer-name registry test
(32/64 bits), and runs them under the host Wine
(.deps/wine/runtime/build/wine, or --wine) in a private
prefix under the work folder. Each test prints OK. Never touches the console or a shared build folder.
Run in WSL: python3 tools/test-ubisoft-standin.py"""
import argparse,os,pathlib,shutil,subprocess,sys,tempfile
ROOT=pathlib.Path(__file__).resolve().parents[1]
CC='i686-w64-mingw32-gcc'
CC64='x86_64-w64-mingw32-gcc'
FLAGS=['-O2','-Wall','-Wextra','-Werror']

def def_exports(path):
    names=[]
    for line in path.read_text().splitlines()[2:]:
        line=line.strip()
        if not line:continue
        names.append(line.split('=')[0].strip('"'))
    return names

def dll_exports(path):
    out=subprocess.run(['i686-w64-mingw32-objdump','-p',str(path)],capture_output=True,text=True,check=True).stdout
    names=[];inside=False
    for line in out.splitlines():
        if line.startswith('[Ordinal/Name Pointer] Table'):inside=True;continue
        if inside:
            if not line.strip():break
            names.append(line.split(']',1)[1].strip())
    return names

def main():
    parser=argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--wine',default=str(ROOT/'.deps/wine/runtime/build/wine'))
    args=parser.parse_args()
    if not shutil.which(CC):sys.exit(CC+' is missing')
    if not shutil.which(CC64):sys.exit(CC64+' is missing')
    if not os.access(args.wine,os.X_OK):sys.exit('no host Wine at '+args.wine)
    work=pathlib.Path(tempfile.mkdtemp(prefix='ubisoft-standin-'))
    try:
        src=ROOT/'native/ubisoft'
        for dll,stem in (('ubiorbitapi_r2.dll','orbit_r2'),('uplay_r1.dll','uplay_r1')):
            subprocess.run([CC,*FLAGS,'-shared','-static-libgcc',str(src/(stem+'.c')),str(src/'ubi_common.c'),
                            str(src/(stem+'.def')),'-o',str(work/dll)],check=True)
            want=sorted(def_exports(src/(stem+'.def')));have=sorted(dll_exports(work/dll))
            if want!=have:sys.exit('%s exports differ from %s.def: %s'%(dll,stem,sorted(set(want)^set(have))))
            print('%s: %d exports'%(dll,len(have)))
        env=dict(os.environ,WINEPREFIX=str(work/'prefix'),WINEDEBUG='-all')
        failed=0
        for test,dll,bits in (('ubisoft_orbit_test','ubiorbitapi_r2.dll',32),('ubisoft_uplay_test','uplay_r1.dll',32),
                              ('ubisoft_osi_test','ubiorbitapi_r2.dll',32),('ubisoft_osi_mission_test',None,32),('ubisoft_osi_resolve_test',None,32),('steam_computer_name',None,32),
                              ('steam_computer_name',None,64)):
            label=test+('64' if bits==64 else '')
            subprocess.run([CC64 if bits==64 else CC,*FLAGS,'-Wno-cast-function-type','-Wno-missing-field-initializers',
                            '-I'+str(src),'-I'+str(ROOT/'native/steam'),str(ROOT/'tests'/(test+'.c')),'-o',str(work/(label+'.exe')),'-ladvapi32'],check=True)
            result=subprocess.run([args.wine,label+'.exe']+([dll] if dll else []),cwd=work,env=env,capture_output=True,text=True,timeout=600)
            lines=[l for l in result.stdout.splitlines() if l.strip()]
            ok=result.returncode==0 and lines and lines[-1]=='OK'
            print('%s: %s'%(label,'OK' if ok else 'FAILED'))
            if not ok:
                failed+=1
                print(result.stdout[-4000:]);print(result.stderr[-2000:])
        sys.exit(1 if failed else 0)
    finally:
        shutil.rmtree(work,ignore_errors=True)

if __name__=='__main__':main()
