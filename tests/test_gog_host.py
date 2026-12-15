#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the GOG account worker and installer glue (native/gog) against a fake GOG (tests/gog: Playden's stub
transport and CDN, synthetic data only), with Playden's GOG code (native/gog/playden) on the pinned Playden copy the
builders compile. Needs clang++ and the host's mbedtls (libmbedtls-dev)."""
import pathlib, re, shutil, subprocess, sys, tempfile
r=pathlib.Path(__file__).resolve().parents[1]
def patched_playden(work):
    # the Playden copy the builders compile: upstream plus native/steam/patches, in order, plus native/gog/playden
    shutil.copytree(r/'upstream/playden-ps5/src',work/'playden/src')
    for patch in sorted((r/'native/steam/patches').glob('*.patch')):
        subprocess.run(['patch','--fuzz=0','-s','-p1','-i',str(patch)],cwd=work/'playden',check=True)
    src=work/'playden/src'
    shutil.rmtree(src/'gog',ignore_errors=True)
    shutil.copytree(r/'native/gog/playden/gog',src/'gog')
    shutil.copyfile(r/'native/epic/playden/platform/secret.h',src/'platform/secret.h')
    # the stand-ins for the Playden headers this copy lacks (native/gog/shim)
    shutil.copyfile(r/'native/gog/shim/gog/session.h',src/'gog/session.h')
    (src/'stores').mkdir(exist_ok=True)
    shutil.copyfile(r/'native/gog/shim/stores/game_details.h',src/'stores/game_details.h')
    # an update put in place: Playden's stores/gog_update with OrbisDesk's record (native/gog/playden/stores)
    for name in ('gog_update.h','gog_update.cpp'):shutil.copyfile(r/'native/gog/playden/stores'/name,src/'stores'/name)
    return src
with tempfile.TemporaryDirectory(prefix='orbisdesk-gog-',dir=sys.argv[1] if len(sys.argv)>1 else None) as temp:
    work=pathlib.Path(temp)
    playden=patched_playden(work)
    script=(r/'tools/build-steam-hosted.py').read_text()
    protocol=re.findall(r"'(\w+)'",script[script.index('GOG_PROTOCOL=['):script.index(']',script.index('GOG_PROTOCOL=['))])
    sources=['tests/gog_host.cpp','native/gog/gog_account.cpp','native/gog/gog_library.cpp','native/gog/gog_session.cpp',
             'native/gog/gog_install.cpp','native/gog/gog_redist.cpp','native/gog/gog_details.cpp','native/steam/steam_session.cpp',
             'native/steam/steam_nonsteam.cpp','native/steam/steam_nonsteam_redist.cpp',
             *[str(playden/'gog'/(n+'.cpp')) for n in protocol],
             str(playden/'installs/install_record.cpp'),str(playden/'stores/gog_update.cpp'),
             str(playden/'steam/backend/json.cpp'),str(playden/'steam/backend/http_client.cpp')]
    miniz=r/'upstream/playden-ps4/third_party/miniz'
    if not (miniz/'miniz.h').is_file():raise SystemExit('upstream/playden-ps4 (third_party/miniz) is missing: tools/restore-dependencies.py')
    sanitize=['-g','-O1','-fsanitize=address,undefined','-fno-sanitize=vptr','-fno-omit-frame-pointer']
    subprocess.run(['clang',*sanitize,'-w','-c',str(miniz/'miniz.c'),'-o',str(work/'miniz.o')],check=True)
    vendored=[s for s in sources if s.startswith('/')]
    objects=[]
    for n,source in enumerate(vendored):
        objects.append(str(work/('playden%d.o'%n)))
        subprocess.run(['clang++','-std=c++17','-w','-DSTEAM_HOST',*sanitize,'-I'+str(playden),'-I'+str(miniz),
            '-ffunction-sections','-fdata-sections','-c',source,'-o',objects[-1]],check=True)
    subprocess.run(['clang++','-std=c++17','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-unused-function','-Wno-missing-field-initializers','-DSTEAM_HOST',*sanitize,
        '-pthread','-I'+str(r/'native/gog'),'-I'+str(r/'native/steam'),'-I'+str(r/'tests'),'-I'+str(playden),'-I'+str(miniz),
        *[str(r/s) for s in sources if not s.startswith('/')],*objects,str(work/'miniz.o'),
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-lmbedcrypto','-o',str(work/'test')],check=True)
    (work/'scratch').mkdir()
    subprocess.run([str(work/'test'),str(r/'tests/gog/fixtures'),str(work/'scratch')],check=True,timeout=300)
