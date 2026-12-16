#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Build the pinned FFmpeg ASF/MP4 demuxer and decoders for Wine's PS4 winedmo Unix library."""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import tarfile
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / '.deps/downloads/ffmpeg-9.1/ffmpeg-9.1.tar.xz'
WORK = ROOT / 'build/winedmo-ps4'
SRC = WORK / 'src'
BUILD = WORK / 'build'
OUT = ROOT / 'out/winedmo-ps4'
SDK = ROOT / '.deps/sdk/OpenOrbis/PS4Toolchain'
LOCK = json.loads((ROOT / 'tools/ffmpeg.lock.json').read_text())['ffmpeg']


def sha(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


if not SOURCE.exists():
    SOURCE.parent.mkdir(parents=True, exist_ok=True)
    part = SOURCE.with_suffix(SOURCE.suffix + '.part')
    for attempt in range(3):
        try:
            request = urllib.request.Request(LOCK['url'], headers={'User-Agent': 'OrbisDesk-build'})
            with urllib.request.urlopen(request, timeout=120) as response:
                part.write_bytes(response.read())
            break
        except (OSError, TimeoutError):
            if attempt == 2:
                raise
            time.sleep(2)
    if sha(part) != LOCK['sha256']:
        part.unlink()
        raise SystemExit('Pinned FFmpeg 9.1 archive has the wrong hash')
    part.replace(SOURCE)
if sha(SOURCE) != LOCK['sha256']:
    raise SystemExit('Pinned FFmpeg 9.1 archive has the wrong hash')
if WORK.exists():
    shutil.rmtree(WORK)
if OUT.exists():
    shutil.rmtree(OUT)
WORK.mkdir(parents=True)
SRC.mkdir()
with tarfile.open(SOURCE) as archive:
    for member in archive.getmembers():
        if not (member.isfile() or member.isdir()):
            raise SystemExit('Unexpected FFmpeg archive member: ' + member.name)
    archive.extractall(SRC, filter='data')
ffmpeg_source = SRC / 'ffmpeg-9.1'
BUILD.mkdir()
sdk_relative = os.path.relpath(SDK, BUILD)
sdk_flags = ('--target=x86_64-pc-freebsd12-elf -fPIC -march=btver2 '
             '-isysroot %s -isystem %s/include' % (sdk_relative, sdk_relative))
link_flags = ('--target=x86_64-pc-freebsd12-elf -fuse-ld=lld -isysroot %s '
              '-L%s/lib' % (sdk_relative, sdk_relative))
configure = [str(ffmpeg_source / 'configure'), '--target-os=freebsd', '--arch=x86_64',
             '--enable-cross-compile', '--cc=clang ' + sdk_flags, '--ld=clang ' + link_flags,
             # FFmpeg embeds its configure command in the linked object. Keep all paths in that command
             # relative to BUILD so the runtime binary does not disclose the builder's checkout location.
             '--extra-cflags=-D__ORBIS__ -fPIC -fdebug-compilation-dir=.',
             '--extra-ldflags=-nostdlib -fuse-ld=lld -Wl,--script,%s/link.x -L%s/lib' %
             (sdk_relative, sdk_relative),
             '--disable-programs', '--disable-doc', '--disable-everything', '--disable-avdevice',
             '--disable-avfilter', '--disable-swscale', '--disable-swresample', '--disable-network',
             '--disable-autodetect', '--disable-debug', '--disable-x86asm', '--disable-asm',
             '--disable-inline-asm', '--enable-avformat', '--enable-avcodec', '--enable-avutil',
             '--enable-demuxer=asf,mov', '--enable-decoder=wmv1,wmv2,wmv3,vc1,h264,aac',
             '--enable-bsf=h264_mp4toannexb', '--enable-protocol=file']
log = WORK / 'build.log'
with log.open('w') as stream:
    stream.write('$ ' + ' '.join(configure) + '\n')
    stream.flush()
    subprocess.run(configure, cwd=BUILD, check=True, stdout=stream, stderr=subprocess.STDOUT)

# FFmpeg's cross configure considers getenv unavailable on the PS4 libc and emits a macro stub.
# OpenOrbis does declare getenv, so that macro breaks the platform stdlib declaration.
config = BUILD / 'config.h'
text = config.read_text()
if text.count('#define getenv(x) NULL\n') != 1:
    raise SystemExit('Unexpected FFmpeg getenv configuration; refusing to patch generated config')
config.write_text(text.replace('#define getenv(x) NULL\n', ''))
jobs = max(2, min(8, os.cpu_count() or 2))
with log.open('a') as stream:
    stream.write('$ make -j%d\n' % jobs)
    stream.flush()
    subprocess.run(['make', '-j%d' % jobs], cwd=BUILD, check=True,
                   stdout=stream, stderr=subprocess.STDOUT)

OUT.mkdir(parents=True)
archives = {}
for name in ('libavformat', 'libavcodec', 'libavutil'):
    path = BUILD / name / (name + '.a')
    if not path.is_file():
        raise SystemExit('FFmpeg did not produce ' + str(path))
    target = OUT / path.name
    shutil.copyfile(path, target)
    archives[path.name] = {'path': target.relative_to(ROOT).as_posix(), 'sha256': sha(target)}
manifest = {'schema_version': 1, 'ffmpeg': LOCK, 'builder_sha256': sha(__file__),
            'source_sha256': sha(SOURCE), 'configure': configure,
            'demuxers': ['asf', 'mov'], 'decoders': ['wmv1', 'wmv2', 'wmv3', 'vc1', 'h264', 'aac'],
            'license': 'LGPL-2.1-or-later',
            'source': str(ffmpeg_source.relative_to(ROOT)), 'build': str(BUILD.relative_to(ROOT)),
            'archives': archives}
(OUT / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
print(json.dumps({'demuxers': manifest['demuxers'], 'archives': archives}, indent=2))
