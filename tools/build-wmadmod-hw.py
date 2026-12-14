#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Issue #226: wmadmod.dll (i386 and x86_64) that decodes WMA with FFmpeg's libavcodec instead of winegstreamer.

Wine's wmadmod.dll only forwards to winegstreamer, and the PS4 runtime has no GStreamer, so it is not staged
(stage-wine-i386.py, W225). XAudio2's xWMA voices go through it (FAudio's WMADEC path: LoadLibrary
"wmadmod.dll", DllGetClassObject, IMFTransform) and played silence: Skyrim Special Edition's music and voices
(05.38 run-0097: "Failed to load module wmadmod.dll" 177 times). WMA in DirectShow (the DMO) and Media
Foundation (the MFT) goes through it too.

  python3 tools/build-wmadmod-hw.py [--fetch]

Inputs:
  - FFmpeg 9.1 (tools/ffmpeg.lock.json, checked by sha256; --fetch downloads it to .deps/downloads/ffmpeg-9.1),
    configured LGPL-only with the wmav1, wmav2, wmapro, wmalossless, xma2, wmv1, wmv2, wmv3 and vc1 decoders, no assembly and no
    external libraries, built as DLLs with the "-pw" build suffix (avcodec-pw-63.dll, avutil-pw-61.dll) so that a
    game's own FFmpeg DLLs are never taken for these, or these for them.
  - native/wmadmod/pw_wma_ffmpeg.c and native/wmadmod/wma_decoder.c for WMA DMOs/MFTs; native/wmadmod/pw_wmv_ffmpeg.c
    and native/wmadmod/wmv_decoder.c for the WMV Media Foundation transform, using FFmpeg and Wine headers.
  - Wine's dlls/wmadmod/wmadmod.c from the pinned source (checked by sha256) with its class factory calling
    pw_create_wma_decoder; wmadmod_r.res and the import libraries come from the host tree, linked with the
    recipe of its Makefile (make -n dlls/wmadmod/all) less winegstreamer and plus avcodec/avutil.
Output: out/wmadmod-hw/{i386-windows,x86_64-windows}/{wmadmod.dll,avcodec-pw-63.dll,avutil-pw-61.dll} and
manifest.json. tools/build-wine-hardware.py stages wmadmod.dll in system32/syswow64 and the builtin folders,
and the FFmpeg DLLs in system32/syswow64. It seeds the WMV MFT and COM registration into both prefix registry views.
"""
import argparse,hashlib,json,os,pathlib,shutil,subprocess,tarfile,time,urllib.request
ROOT=pathlib.Path(__file__).resolve().parents[1]
SOURCE=ROOT/'.deps/wine/source';BUILD=ROOT/'.deps/wine/runtime/build'
NATIVE=ROOT/'native/wmadmod'
work=ROOT/'build/wmadmod-hw';out=ROOT/'out/wmadmod-hw'
ARCHES={'i386-windows':('i686-w64-mingw32','x86'),'x86_64-windows':('x86_64-w64-mingw32','x86_64')}
# Keep the checkout and $HOME out of __FILE__ strings and debug info.
PREFIX_MAP=['-ffile-prefix-map=%s=.'%ROOT,'-ffile-prefix-map=%s=vk-h0'%(pathlib.Path.home()/'vk-h0')]
DECODERS='wmav1,wmav2,wmapro,wmalossless,xma2,wmv1,wmv2,wmv3,vc1'
PINNED={'dlls/wmadmod/wmadmod.c':'49a6bb9187959cb89575815b4cbaa233bd2786b076273a98a16e738d788af338',
        'dlls/wmadmod/wmadmod.spec':'e3ec5d7dbf43c2a0370d4a991bdd8992d2fa0e7e6832ea821022dd420cca2dca',
        # the file native/wmadmod/wma_decoder.c is derived from
        'dlls/winegstreamer/wma_decoder.c':'3e949645a01666aa1dfa0dc7fe8835a36c68b24009f3bf622b771da7a152e9ef'}
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
def run(command,cwd,log):
    with log.open('a') as stream:
        stream.write('$ '+' '.join(map(str,command))+'\n');stream.flush()
        subprocess.run(list(map(str,command)),cwd=cwd,check=True,stdout=stream,stderr=subprocess.STDOUT)

def fetch(spec,path,allowed):
    if not path.exists():
        if not allowed:raise SystemExit('Missing %s; use --fetch'%path)
        path.parent.mkdir(parents=True,exist_ok=True);part=path.with_suffix(path.suffix+'.part')
        for attempt in range(3):
            try:
                request=urllib.request.Request(spec['url'],headers={'User-Agent':'OrbisDesk-build'})
                with urllib.request.urlopen(request,timeout=120) as source:part.write_bytes(source.read())
                break
            except (OSError,TimeoutError):
                if attempt==2:raise
                time.sleep(2)
        if sha(part)!=spec['sha256']:part.unlink();raise SystemExit('FFmpeg download hash mismatch')
        part.replace(path)
    if sha(path)!=spec['sha256']:raise SystemExit('FFmpeg archive hash mismatch: %s'%path)

def extract(archive,destination):
    """The archive is checked by sha256; members are still kept inside destination, regular files and folders only."""
    if destination.exists():shutil.rmtree(destination)
    destination.mkdir(parents=True)
    with tarfile.open(archive) as source:
        for member in source.getmembers():
            if not (member.isfile() or member.isdir()):raise SystemExit('Unexpected FFmpeg archive member: '+member.name)
        source.extractall(destination,filter='data')

def main():
    parser=argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--fetch',action='store_true',help='download the pinned FFmpeg source if it is missing')
    args=parser.parse_args()
    lock=json.loads((ROOT/'tools/ffmpeg.lock.json').read_text())['ffmpeg']
    commit=subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()
    if commit!=json.loads((ROOT/'sources.lock.json').read_text())['sources']['wine']['commit']:
        raise SystemExit('wmadmod requires the pinned Wine revision')
    for name,digest in PINNED.items():
        if sha(SOURCE/name)!=digest:raise SystemExit('unexpected source: '+name)
    archive=ROOT/'.deps/downloads'/('ffmpeg-'+lock['version'])/('ffmpeg-%s.tar.xz'%lock['version'])
    fetch(lock,archive,args.fetch)
    if work.exists():shutil.rmtree(work)
    if out.exists():shutil.rmtree(out)
    work.mkdir(parents=True);log=work/'build.log';log.write_text('')
    extract(archive,work/'src')
    ffmpeg_source=work/'src'/('ffmpeg-'+lock['version'])

    # wmadmod.c: its class factories make OrbisDesk's FFmpeg-backed WMA and WMV MFTs.
    text=(SOURCE/'dlls/wmadmod/wmadmod.c').read_text()
    for old,new in (('extern HRESULT WINAPI winegstreamer_create_wma_decoder(IUnknown *outer, REFIID riid, void **out);',
                     'extern HRESULT WINAPI pw_create_wma_decoder(IUnknown *outer, REFIID riid, void **out);'),
                    ('    return winegstreamer_create_wma_decoder(outer, riid, out);',
                     '    return pw_create_wma_decoder(outer, riid, out);')):
        if text.count(old)!=1:raise SystemExit('wmadmod.c: context found %d times: %s'%(text.count(old),old[:60]))
        text=text.replace(old,new)
    anchor='#include "wmcodecdsp.h"\n'
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: WM codec include anchor changed')
    text=text.replace(anchor,anchor+'#include "pw_wmv_mft.h"\n')
    anchor='static IClassFactory wma_decoder_factory = {&wma_decoder_factory_vtbl};\n'
    factory='\n'.join([
        'extern HRESULT WINAPI pw_create_wmv_decoder(IUnknown *outer, REFIID riid, void **out);',
        '',
        'static HRESULT WINAPI wmv_decoder_factory_CreateInstance(IClassFactory *iface, IUnknown *outer,',
        '        REFIID riid, void **out)',
        '{',
        '    return pw_create_wmv_decoder(outer, riid, out);',
        '}',
        '',
        'static const IClassFactoryVtbl wmv_decoder_factory_vtbl =',
        '{',
        '    class_factory_QueryInterface,',
        '    class_factory_AddRef,',
        '    class_factory_Release,',
        '    wmv_decoder_factory_CreateInstance,',
        '    class_factory_LockServer,',
        '};',
        '',
        'static IClassFactory wmv_decoder_factory = {&wmv_decoder_factory_vtbl};',
        ''])
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: WMA factory anchor changed')
    text=text.replace(anchor,anchor+factory)
    anchor='''    if (IsEqualGUID(clsid, &CLSID_WMADecMediaObject))
        return IClassFactory_QueryInterface(&wma_decoder_factory, riid, out);
'''
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: class-object dispatch anchor changed')
    text=text.replace(anchor,anchor+'''    if (IsEqualGUID(clsid, &CLSID_PW_WMVDecoderMFT))
        return IClassFactory_QueryInterface(&wmv_decoder_factory, riid, out);
''')
    anchor='''    MFT_REGISTER_TYPE_INFO wma_decoder_mft_outputs[] =
    {
        {MFMediaType_Audio, MFAudioFormat_PCM},
        {MFMediaType_Audio, MFAudioFormat_Float},
    };
'''
    video_types='''    MFT_REGISTER_TYPE_INFO wmv_decoder_mft_inputs[] =
    {
        {MFMediaType_Video, MFVideoFormat_WMV1},
        {MFMediaType_Video, MFVideoFormat_WMV2},
        {MFMediaType_Video, MFVideoFormat_WMV3},
        {MFMediaType_Video, MFVideoFormat_WVC1},
    };
    MFT_REGISTER_TYPE_INFO wmv_decoder_mft_outputs[] =
    {
        {MFMediaType_Video, MFVideoFormat_IYUV},
        {MFMediaType_Video, MFVideoFormat_I420},
    };
'''
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: WMA type registration anchor changed')
    text=text.replace(anchor,anchor+video_types)
    anchor='''    if (FAILED(hr = MFTRegister(CLSID_WMADecMediaObject, MFT_CATEGORY_AUDIO_DECODER,
            (WCHAR *)L"WMAudio Decoder MFT", MFT_ENUM_FLAG_SYNCMFT,
            ARRAY_SIZE(wma_decoder_mft_inputs), wma_decoder_mft_inputs,
            ARRAY_SIZE(wma_decoder_mft_outputs), wma_decoder_mft_outputs, NULL)))
        return hr;
'''
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: WMA MFT registration anchor changed')
    text=text.replace(anchor,anchor+'''    if (FAILED(hr = MFTRegister(CLSID_PW_WMVDecoderMFT, MFT_CATEGORY_VIDEO_DECODER,
            (WCHAR *)L"OrbisDesk WMV Video Decoder MFT", MFT_ENUM_FLAG_SYNCMFT,
            ARRAY_SIZE(wmv_decoder_mft_inputs), wmv_decoder_mft_inputs,
            ARRAY_SIZE(wmv_decoder_mft_outputs), wmv_decoder_mft_outputs, NULL)))
        return hr;
''')
    anchor='''    if (FAILED(hr = MFTUnregister(CLSID_WMADecMediaObject)))
        return hr;
'''
    if text.count(anchor)!=1:raise SystemExit('wmadmod.c: WMA MFT unregister anchor changed')
    text=text.replace(anchor,anchor+'''    if (FAILED(hr = MFTUnregister(CLSID_PW_WMVDecoderMFT)))
        return hr;
''')
    wmadmod_c=work/'wmadmod.c';wmadmod_c.write_text(text)

    src='../../source'
    wine_flags=['-I'+str(NATIVE),'-Idlls/wmadmod','-I'+src+'/dlls/wmadmod','-Iinclude','-I'+src+'/include',
                '-I'+src+'/include/msvcrt','-D_UCRT','-D__WINESRC__','-D__WINE_PE_BUILD','-Wall','-fno-strict-aliasing',
                '-Wempty-body','-Wignored-qualifiers','-Winit-self','-Wno-packed-not-aligned','-Wshift-overflow=2',
                '-Wtype-limits','-Wunused-but-set-parameter','-Wvla','-Wwrite-strings','-Wpointer-arith','-Wlogical-op',
                '-ffunction-sections']
    arch_flags={'i386-windows':['-fno-omit-frame-pointer','-mpreferred-stack-boundary=2','-mlong-double-64','-msse2'],
                'x86_64-windows':['-Wformat-overflow','-Wnonnull','-mlong-double-64','-mcx16','-mcmodel=small']}
    tail=['-gdwarf-4','-Wdeclaration-after-statement','-Wstrict-prototypes','-Wabsolute-value','-g','-O2',*PREFIX_MAP]
    modules={}
    for arch,(triple,ffarch) in ARCHES.items():
        objdir=work/arch;objdir.mkdir()
        ffbuild=work/('ffmpeg-'+arch);ffbuild.mkdir()
        # relative paths only: FFmpeg keeps its configure line in the DLLs (avcodec_configuration)
        run([os.path.relpath(ffmpeg_source/'configure',ffbuild),'--target-os=mingw32','--arch='+ffarch,
             '--cross-prefix='+triple+'-','--build-suffix=-pw','--enable-shared','--disable-static',
             '--disable-programs','--disable-doc','--disable-everything','--disable-avdevice','--disable-avformat',
             '--disable-swscale','--disable-swresample','--disable-avfilter','--disable-network',
             '--disable-autodetect','--disable-debug','--disable-x86asm','--enable-decoder='+DECODERS,
             '--extra-cflags=-ffile-prefix-map=%s=ffmpeg-%s'%(os.path.relpath(ffmpeg_source,ffbuild),lock['version']),
             '--extra-ldflags=-static-libgcc -Wl,--no-insert-timestamp'],ffbuild,log)
        if '#define FFMPEG_LICENSE "LGPL version 2.1 or later"' not in (ffbuild/'config.h').read_text(errors='replace'):
            raise SystemExit('FFmpeg is not configured LGPL-2.1-or-later')
        run(['make','-j%d'%max(2,min(16,os.cpu_count() or 2))],ffbuild,log)
        ffdlls={'avcodec':ffbuild/'libavcodec/avcodec-pw-63.dll','avutil':ffbuild/'libavutil/avutil-pw-61.dll'}
        implibs=[ffbuild/'libavcodec/libavcodec-pw.dll.a',ffbuild/'libavutil/libavutil-pw.dll.a']
        for path in (*ffdlls.values(),*implibs):
            if not path.is_file():raise SystemExit('FFmpeg did not make '+str(path))
        glue=objdir/'pw_wma_ffmpeg.o'
        run([triple+'-gcc','-c','-o',glue,NATIVE/'pw_wma_ffmpeg.c','-I'+str(ffbuild),'-I'+str(ffmpeg_source),
             '-Wall','-Wextra','-O2','-g',*PREFIX_MAP],BUILD,log)
        video_glue=objdir/'pw_wmv_ffmpeg.o'
        run([triple+'-gcc','-c','-o',video_glue,NATIVE/'pw_wmv_ffmpeg.c','-I'+str(ffbuild),'-I'+str(ffmpeg_source),
             '-Wall','-Wextra','-O2','-g',*PREFIX_MAP],BUILD,log)
        objects=[glue,video_glue]
        for path in (NATIVE/'wma_decoder.c',NATIVE/'wmv_decoder.c',wmadmod_c):
            obj=objdir/path.name.replace('.c','.o');objects.append(obj)
            extra_includes=['-I'+str(ffbuild),'-I'+str(ffmpeg_source)] if path.name == 'wmv_decoder.c' else []
            run([triple+'-gcc','-c','-o',obj,path,*wine_flags,*extra_includes,*arch_flags[arch],*tail],BUILD,log)
        resource=BUILD/'dlls/wmadmod'/arch/'wmadmod_r.res'
        libs=[BUILD/p.format(arch) for p in ('dlls/combase/{}/libcombase.a','dlls/mfplat/{}/libmfplat.a',
              'dlls/msdmo/{}/libmsdmo.a','libs/mfuuid/{}/libmfuuid.a','libs/dmoguids/{}/libdmoguids.a',
              'libs/strmiids/{}/libstrmiids.a','libs/wmcodecdspuuid/{}/libwmcodecdspuuid.a','libs/uuid/{}/libuuid.a')]
        crt=[BUILD/p.format(arch) for p in ('libs/winecrt0/{}/libwinecrt0.a','libs/compiler-rt/{}/libcompiler-rt.a',
             'dlls/ucrtbase/{}/libucrtbase.a','dlls/kernel32/{}/libkernel32.a','dlls/ntdll/{}/libntdll.a')]
        for path in (resource,*libs,*crt):
            if not path.is_file():raise SystemExit('missing input: '+str(path))
        target=out/arch;target.mkdir(parents=True)
        dll=target/'wmadmod.dll'
        run(['tools/winegcc/winegcc','-o',dll,'--wine-objdir','.','--cc-cmd='+triple+'-gcc','-b',triple,
             '-Wl,--wine-builtin','-shared',src+'/dlls/wmadmod/wmadmod.spec',*objects,resource,*libs,*implibs,*crt,
             '-Wl,--disable-stdcall-fixup','-Wl,--build-id'],BUILD,log)
        entries={'wmadmod.dll':{'path':arch+'/wmadmod.dll','sha256':sha(dll),
                                'host_original_sha256':sha(BUILD/'dlls/wmadmod'/arch/'wmadmod.dll')}}
        for path in ffdlls.values():
            # the static libgcc pieces bring DWARF sections; FFmpeg's own code is built without -g (--disable-debug)
            run([triple+'-strip','--strip-debug','-o',target/path.name,path],ffbuild,log)
            entries[path.name]={'path':arch+'/'+path.name,'sha256':sha(target/path.name)}
        modules[arch]=entries
    manifest={'schema_version':1,'wine_commit':commit,'builder_sha256':sha(pathlib.Path(__file__)),
              'ffmpeg':{**lock,'decoders':DECODERS.split(','),'build_suffix':'-pw'},
              'sources':PINNED,'native':{p.name:sha(p) for p in sorted(NATIVE.iterdir())},
              'overlays':{'wmadmod.c':sha(wmadmod_c)},
              'source_change':'WMA and WMV1/2/3/VC-1 decoder MFTs and the WMA DMO decode with libavcodec '
                              '(native/wmadmod) instead of winegstreamer; XMA2 input is accepted too',
              'modules':modules}
    (out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n');print(json.dumps(modules,indent=2))

if __name__=='__main__':
    main()
