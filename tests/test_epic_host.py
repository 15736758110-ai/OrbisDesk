#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the Epic account worker (native/epic) against a fake Epic, with Playden's Epic protocol code
(native/epic/playden) on the pinned Playden copy the builders compile. Needs clang++ and the host's mbedtls
(libmbedtls-dev)."""
import pathlib, shutil, subprocess, tempfile
r=pathlib.Path(__file__).resolve().parents[1]
def patched_playden(work):
    # the Playden copy the builders compile: upstream plus native/steam/patches, in order, plus native/epic/playden.
    # ClientTransport (http.cpp) needs the real HttpClient: --gc-sections drops it, the test passes a fake
    shutil.copytree(r/'upstream/playden-ps5/src',work/'playden/src')
    for patch in sorted((r/'native/steam/patches').glob('*.patch')):
        subprocess.run(['patch','--fuzz=0','-s','-p1','-i',str(patch)],cwd=work/'playden',check=True)
    shutil.copytree(r/'native/epic/playden/epic',work/'playden/src/epic')
    shutil.copyfile(r/'native/epic/playden/platform/secret.h',work/'playden/src/platform/secret.h')
    return work/'playden/src'
with tempfile.TemporaryDirectory(prefix='orbisdesk-epic-') as temp:
    work=pathlib.Path(temp)
    playden=patched_playden(work)
    sources=['tests/epic_account_host.cpp','native/epic/epic_account.cpp','native/epic/epic_library.cpp',
             'native/epic/epic_session.cpp','native/steam/steam_session.cpp',
             *[str(p) for p in sorted((playden/'epic').glob('*.cpp'))],
             str(playden/'steam/backend/json.cpp')]
    miniz=r/'upstream/playden-ps4/third_party/miniz'
    if not (miniz/'miniz.h').is_file():raise SystemExit('upstream/playden-ps4 (third_party/miniz) is missing: tools/restore-dependencies.py')
    sanitize=['-g','-O1','-fsanitize=address,undefined','-fno-sanitize=vptr','-fno-omit-frame-pointer']
    subprocess.run(['clang',*sanitize,'-w','-c',str(miniz/'miniz.c'),'-o',str(work/'miniz.o')],check=True)
    subprocess.run(['clang++','-std=c++17','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-DSTEAM_HOST',*sanitize,
        '-pthread','-I'+str(r/'native/epic'),'-I'+str(r/'native/steam'),'-I'+str(playden),'-I'+str(miniz),
        *[s if s.startswith('/') else str(r/s) for s in sources],str(work/'miniz.o'),
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-lmbedcrypto','-o',str(work/'test')],check=True)
    subprocess.run([str(work/'test'),str(work)],check=True,timeout=120)
