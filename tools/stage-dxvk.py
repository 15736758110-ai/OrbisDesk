#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""W124, phase 4 of the PE32 plan: DXVK (Direct3D 8/9/10/11 on Vulkan) for the console.

The upstream mingw release (https://github.com/doitsujin/dxvk, zlib licence), pinned by
SHA-256: x64 DLLs for 64-bit programs (system32) and x32 for 32-bit ones (syswow64).
W197: in the x64 DLLs that load Vulkan, DXVK's first loader name "winevulkan.dll" becomes
"vulkan-1.dll" (LOADER below), so 64-bit Direct3D goes through the Khronos loader and MangoHud's
layer like other Vulkan programs. W247: the x32 ones try "vulkan-1.dll" first and "winevulkan.dll" second
(LOADER32), for the i386 loader and MangoHud layer of W245, with winevulkan as fallback. 2.7.1 is the last release with the 2.x shader compiler; 3.x compiles more on
the CPU (its release notes), which the console's Jaguar cores can least afford.
Output: out/dxvk/{x64,x32}/*.dll and manifest.json.
"""
import hashlib,json,pathlib,shutil,struct,subprocess,tarfile
ROOT=pathlib.Path(__file__).resolve().parents[1]
VERSION='2.7.1'
ARCHIVE=ROOT/'.deps/downloads/dxvk-2.7.1/dxvk-2.7.1.tar.gz'
SHA256='d85ce7c79f57ecd765aaa1b9e7007cb875e6fde9f6d331df799bce73d513ce87'
SOURCE=ROOT/'.deps/dxvk/source'
SOURCE_COMMIT='c3dd74be6baec53786d4e064a572185b70347a17'
TQ_PATCH=ROOT/'patches/dxvk/67dba69-tq-fullscreen.patch'
VIDEO_PATCH=ROOT/'patches/dxvk/d3d11-video-device-without-sharing.patch'
VIDEO_MARKER=b'D3D11InternalCreateDevice: D3D11_CREATE_DEVICE_VIDEO_SUPPORT refused: no shared resources'
DLLS=('d3d8.dll','d3d9.dll','d3d10core.dll','d3d11.dll','dxgi.dll')
# W197 (W195: no MangoHud on DXVK): DXVK 2.7.1 takes vkGetInstanceProcAddr from the first of
# "winevulkan.dll" and "vulkan-1.dll" that loads (src/vulkan/vulkan_loader.cpp, a fixed list), so
# it used winevulkan directly and skipped the Khronos loader (system32 vulkan-1.dll, W086) that
# loads MangoHud's implicit layer. Both entries name vulkan-1.dll; same length, NUL padded.
LOADER=(b'winevulkan.dll\x00vulkan-1.dll\x00',b'vulkan-1.dll\x00\x00\x00vulkan-1.dll\x00')
LOADER_DLLS=('x64/d3d9.dll','x64/d3d11.dll','x64/dxgi.dll')
# W247 (W245: d3d9test32 found vkGetInstanceProcAddr in winevulkan.dll and never loaded syswow64's Khronos
# loader, so no MangoHud i386): in the x32 DLLs the two names swap places, "vulkan-1.dll" first and
# "winevulkan.dll" second, so DXVK still falls back to winevulkan if the i386 loader does not load. DXVK's
# array of the two string pointers follows them 4-aligned: ptr0 = the strings, ptr1 = 15 bytes on; the new
# second string uses the 2 NUL bytes of padding before that array, and no pointer moves.
LOADER32=(b'winevulkan.dll\x00vulkan-1.dll\x00\x00\x00',b'vulkan-1.dll\x00\x00\x00winevulkan.dll\x00')
LOADER32_DLLS=('x32/d3d9.dll','x32/d3d11.dll','x32/dxgi.dll')
out=ROOT/'out/dxvk'
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
def patch_rebuilt_x32_loader(data):
    """Reorder rebuilt DXGI loader names while preserving its pointer table."""
    original=b'winevulkan.dll\x00vulkan-1.dll\x00\x00'
    replacement=b'vulkan-1.dll\x00\x00winevulkan.dll\x00'
    if len(original)!=len(replacement) or data.count(original)!=1:
        raise SystemExit('Rebuilt DXVK x86 dxgi.dll loader-name layout is unexpected')
    offset=data.index(original);table=offset+len(original)
    if table+8>len(data):raise SystemExit('Rebuilt DXVK x86 dxgi.dll loader table is truncated')
    first,second=struct.unpack_from('<II',data,table)
    if second!=first+15:
        raise SystemExit('Rebuilt DXVK x86 dxgi.dll loader pointers do not match its string layout')
    patched=bytearray(data)
    patched[offset:offset+len(original)]=replacement
    # The shorter first name moves the second literal back one byte; update its pointer.
    struct.pack_into('<I',patched,table+4,first+14)
    return bytes(patched)
def build_tq_dxgi():
    """Build x86 DXGI with upstream 67dba69, the fullscreen fallback Titan Quest needs."""
    if subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()!=SOURCE_COMMIT:
        raise SystemExit('DXVK source is not the pinned 2.7.1 revision')
    submodules=subprocess.check_output(['git','-C',str(SOURCE),'submodule','status','--recursive'],text=True)
    if any(line[:1] in ('-','+','U') for line in submodules.splitlines()):
        raise SystemExit('DXVK source submodules are not at their pinned gitlinks')
    meson=pathlib.Path.home()/'vk-h0/mesa-venv/bin/meson'
    glslang=pathlib.Path.home()/'vk-h0/host-tools/bin/glslangValidator'
    if not meson.is_file() or not glslang.is_file():
        raise SystemExit('DXVK build tools are missing from the restored graphics block')
    work=ROOT/'build/dxvk-tq';source=work/'source';build=work/'build.w32';prefix=work/'install'
    if work.exists():shutil.rmtree(work)
    source.mkdir(parents=True)
    shutil.copytree(SOURCE,source,dirs_exist_ok=True,ignore=shutil.ignore_patterns('.git'))
    # `git apply` resolves patch paths from the repository root even when cwd is
    # inside this generated source tree. Prefix the target path explicitly; without
    # it, git reports success while leaving this untracked copy untouched.
    patch_dir=source.relative_to(ROOT).as_posix()
    subprocess.run(['git','apply','--check','--directory',patch_dir,str(TQ_PATCH)],cwd=ROOT,check=True)
    subprocess.run(['git','apply','--directory',patch_dir,str(TQ_PATCH)],cwd=ROOT,check=True)
    patched_source=(source/'src/dxgi/dxgi_swapchain.cpp').read_bytes()
    for marker in (b'Creating a windowed swapchain instead',b'Invalid scanline order',b'Invalid scaling'):
        if marker not in patched_source:raise SystemExit('TQ DXGI patch was not applied: '+marker.decode())
    if b'Failed to set initial fullscreen state' in patched_source:
        raise SystemExit('TQ DXGI patch was not applied: original fullscreen failure remains')
    # DXVK's Win32 synchronization wrappers use native SRW locks/condition variables,
    # but expose std::cv_status in their API. GCC's MinGW win32-thread model omits that
    # standard-library type; use the posix-thread-model C++ frontend for this build. The
    # resulting DXGI DLL uses the Win32 wrappers and must not acquire a winpthread import.
    cross_file=source/'build-win32-tq.txt'
    cross_text=(source/'build-win32.txt').read_text()
    win32_cpp="cpp = 'i686-w64-mingw32-g++'"
    if cross_text.count(win32_cpp)!=1:
        raise SystemExit('DXVK win32 cross file does not contain the expected C++ compiler')
    cross_file.write_text(cross_text.replace(win32_cpp,"cpp = 'i686-w64-mingw32-g++-posix'"))
    env=dict(__import__('os').environ)
    env['PATH']=str(glslang.parent)+':'+env.get('PATH','')
    # The x86 MinGW sysroot lacks d3d11on12.h, while Wine's pinned WIDL headers
    # provide the matching DirectX headers used by the rest of this source tree.
    # DXVK's D3D11-on-12 interfaces include these by their public header names.
    native_directx=source/'include/native/directx'
    env['CXXFLAGS']=(env.get('CXXFLAGS','')+' -I'+str(native_directx)).strip()
    subprocess.run([str(meson),'setup',str(build),str(source),'--cross-file',str(cross_file),
                    '--buildtype=release','--prefix',str(prefix),'--wrap-mode=nodownload',
                    '-Denable_dxgi=true','-Denable_d3d8=false','-Denable_d3d9=false',
                    '-Denable_d3d10=false','-Denable_d3d11=false'],check=True,env=env)
    subprocess.run([str(meson),'compile','-C',str(build)],check=True,env=env)
    subprocess.run([str(meson),'install','-C',str(build)],check=True,env=env)
    dll=prefix/'bin/dxgi.dll'
    if not dll.is_file():raise SystemExit('DXVK did not install its x86 dxgi.dll')
    rebuilt=dll.read_bytes()
    for marker in (b'Creating a windowed swapchain instead',b'Invalid scanline order',b'Invalid scaling'):
        if marker not in rebuilt:raise SystemExit('Rebuilt DXVK x86 dxgi.dll lacks TQ patch marker: '+marker.decode())
    if b'Failed to set initial fullscreen state' in rebuilt:
        raise SystemExit('Rebuilt DXVK x86 dxgi.dll retains the original fullscreen failure')
    imports=subprocess.check_output(['i686-w64-mingw32-objdump','-p',str(dll)],text=True)
    if 'winpthread' in imports.lower():
        raise SystemExit('Rebuilt DXVK x86 dxgi.dll unexpectedly imports winpthread')
    return dll
def build_video_d3d11():
    """Build x64 D3D11 with VIDEO_PATCH: no video-decoding device without shared resources.

    Hollow Knight's videos were black (W303 run-0375): Unity's video player creates a second device with
    D3D11_CREATE_DEVICE_VIDEO_SUPPORT and opens its frames on the first through IDXGIResource::GetSharedHandle,
    which the console's RADV cannot back (no VK_KHR_external_memory_win32): 906 null handles, one per frame.
    Refused that device, Unity decodes on the CPU and uploads the frames itself."""
    if subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()!=SOURCE_COMMIT:
        raise SystemExit('DXVK source is not the pinned 2.7.1 revision')
    meson=pathlib.Path.home()/'vk-h0/mesa-venv/bin/meson'
    glslang=pathlib.Path.home()/'vk-h0/host-tools/bin/glslangValidator'
    if not meson.is_file() or not glslang.is_file():
        raise SystemExit('DXVK build tools are missing from the restored graphics block')
    work=ROOT/'build/dxvk-video';source=work/'source';build=work/'build.w64';prefix=work/'install'
    if work.exists():shutil.rmtree(work)
    source.mkdir(parents=True)
    shutil.copytree(SOURCE,source,dirs_exist_ok=True,ignore=shutil.ignore_patterns('.git'))
    patch_dir=source.relative_to(ROOT).as_posix()  # see build_tq_dxgi
    subprocess.run(['git','apply','--check','--directory',patch_dir,str(VIDEO_PATCH)],cwd=ROOT,check=True)
    subprocess.run(['git','apply','--directory',patch_dir,str(VIDEO_PATCH)],cwd=ROOT,check=True)
    if VIDEO_MARKER not in (source/'src/d3d11/d3d11_main.cpp').read_bytes():
        raise SystemExit('D3D11 video device patch was not applied')
    # the posix-thread-model C++ frontend, as for the x86 DXGI (std::cv_status)
    cross_file=source/'build-win64-video.txt'
    cross_text=(source/'build-win64.txt').read_text()
    win64_cpp="cpp = 'x86_64-w64-mingw32-g++'"
    if cross_text.count(win64_cpp)!=1:
        raise SystemExit('DXVK win64 cross file does not contain the expected C++ compiler')
    cross_file.write_text(cross_text.replace(win64_cpp,"cpp = 'x86_64-w64-mingw32-g++-posix'"))
    env=dict(__import__('os').environ)
    env['PATH']=str(glslang.parent)+':'+env.get('PATH','')
    env['CXXFLAGS']=(env.get('CXXFLAGS','')+' -I'+str(source/'include/native/directx')).strip()
    # D3D11 needs the DXGI module to build; only d3d11.dll is taken, beside the release's dxgi.dll
    subprocess.run([str(meson),'setup',str(build),str(source),'--cross-file',str(cross_file),
                    '--buildtype=release','--prefix',str(prefix),'--wrap-mode=nodownload',
                    '-Denable_dxgi=true','-Denable_d3d11=true','-Denable_d3d8=false','-Denable_d3d9=false',
                    '-Denable_d3d10=false'],check=True,env=env)
    subprocess.run([str(meson),'compile','-C',str(build)],check=True,env=env)
    subprocess.run([str(meson),'install','-C',str(build)],check=True,env=env)
    dll=prefix/'bin/d3d11.dll'
    if not dll.is_file():raise SystemExit('DXVK did not install its x64 d3d11.dll')
    # GCC builds this message from 8-byte immediates in the code, not one string: look for those, in order
    data=dll.read_bytes();pieces=[VIDEO_MARKER[i:i+8] for i in range(0,len(VIDEO_MARKER)-7,8)]
    if VIDEO_MARKER not in data and not all(piece in data for piece in pieces):
        raise SystemExit('Rebuilt DXVK x64 d3d11.dll lacks the video device patch')
    imports=subprocess.check_output(['x86_64-w64-mingw32-objdump','-p',str(dll)],text=True)
    if 'winpthread' in imports.lower():
        raise SystemExit('Rebuilt DXVK x64 d3d11.dll unexpectedly imports winpthread')
    return dll
if sha(ARCHIVE)!=SHA256:raise SystemExit('DXVK archive differs from the pinned release')
files={}
with tarfile.open(ARCHIVE) as archive:
    for arch in ('x64','x32'):
        (out/arch).mkdir(parents=True,exist_ok=True)
        for name in DLLS:
            member=archive.getmember('dxvk-%s/%s/%s'%(VERSION,arch,name))
            if not member.isfile():raise SystemExit('Unexpected archive entry: '+member.name)
            target=out/arch/name
            with archive.extractfile(member) as source:data=source.read()
            entry={'path':arch+'/'+name,'release_sha256':hashlib.sha256(data).hexdigest()}
            if arch+'/'+name in LOADER_DLLS:
                if data.count(LOADER[0])!=1 or data.count(b'winevulkan.dll')!=1:
                    raise SystemExit('DXVK loader names not found once in '+arch+'/'+name)
                data=data.replace(*LOADER);entry['patched']='Vulkan loader: vulkan-1.dll first (W197)'
            if arch+'/'+name in LOADER32_DLLS:
                # the pointer layout was checked in this release (the archive's SHA-256 is pinned above)
                if data.count(LOADER32[0])!=1 or data.count(b'winevulkan.dll')!=1:
                    raise SystemExit('DXVK loader names not found once in '+arch+'/'+name)
                data=data.replace(*LOADER32);entry['patched']='Vulkan loader: vulkan-1.dll, then winevulkan.dll (W247)'
            target.write_bytes(data)
            files[arch+'/'+name]=dict(entry,sha256=sha(target))
    # Titan Quest is a 32-bit D3D11 title: its x86 DXGI is rebuilt with upstream 67dba69 (after 2.7.1), which
    # creates a windowed swapchain when the fullscreen scanline order or scaling is invalid. The other DLLs are
    # the release's.
    target=out/'x32/dxgi.dll';target.write_bytes(patch_rebuilt_x32_loader(build_tq_dxgi().read_bytes()))
    files['x32/dxgi.dll'].update({'sha256':sha(target),'rebuilt_source_commit':SOURCE_COMMIT,
                                  'patched':'Vulkan loader: vulkan-1.dll, then winevulkan.dll (W247)',
                                  'source_patch':'DXVK 67dba691: windowed swapchain for an invalid fullscreen mode'})
    # 64-bit D3D11 rebuilt with VIDEO_PATCH (build_video_d3d11), with the same loader names as the release's
    data=build_video_d3d11().read_bytes()
    if data.count(LOADER[0])!=1 or data.count(b'winevulkan.dll')!=1:
        raise SystemExit('DXVK loader names not found once in the rebuilt x64/d3d11.dll')
    target=out/'x64/d3d11.dll';target.write_bytes(data.replace(*LOADER))
    files['x64/d3d11.dll'].update({'sha256':sha(target),'rebuilt_source_commit':SOURCE_COMMIT,
                                   'source_patch':'no D3D11_CREATE_DEVICE_VIDEO_SUPPORT device without shared resources'})
manifest={'schema_version':1,'version':VERSION,'source':'https://github.com/doitsujin/dxvk/releases/tag/v'+VERSION,
          'archive_sha256':SHA256,'license':'zlib','files':files,'builder_sha256':sha(pathlib.Path(__file__))}
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'version':VERSION,'files':len(files)}))
