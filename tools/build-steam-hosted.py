#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The Steam client inside OrbisDesk's title (ORBW00002): one relocatable object for the hardware ELF.
Same sources as the standalone title (tools/build-steam-s4.py, which stays buildable), built with
STEAM_UI_HOSTED: no VideoOut or pad of its own (native/steam/steam_ui.c draws in the sink's frame and
reads the pad thread's state), the CA bundle and gbe_fork's DLLs from C:\\orbis\\steam, and Wine's
sceNetInit accepted (patch 0003).
What differs from the standalone build, for living in Wine's ELF:
  - C++ with clang-19 against ~/vk-h0/sysroot's libc++ headers, the libc++ the hardware ELF links
    (tools/build-wine-hardware.py), not the SDK's older one;
  - curl rebuilt with STEAM_UI_HOSTED: Wine's --wrap=setsockopt turns Linux TCP option numbers itself
    (native/steam/orbis/orbis_net_fix.h);
  - clock_gettime/clock_getres renamed in the Steam objects only (objcopy --redefine-sym) to
    native/steam/orbis/orbis_clock.c's pw_steam_* (a global --wrap would also turn Wine's and Mesa's);
  - every defined symbol made local except the seven OrbisDesk calls: pw_hw_steam_open,
    pw_hw_steam_draw, pw_hw_steam_pad, pw_hw_steam_active, and pw_hw_steam_online and
    pw_hw_steam_online_end (an Online game's shortcut, tile or steam://run, native/hw_pad.c), and pw_hw_steam_apply_pending (05.84: a launch mode the overlay kept).
    Nothing else can clash with Wine's.
Then every symbol the object still needs must be defined or imported by the newest
build/wine-hardware-w*/wine.elf, or be one of S2's console-proven imports (NEW_IMPORTS).
Outputs, in build/steam-hosted/:
  steam_client_hosted.o   for the hardware ELF's link (staged patch: notes, steam-hosted-integration.md)
  prefix/orbis/steam/     cacert.pem, Playden's pinned Valve-client host, gbe-x86-steam_api.dll,
                          gbe-x64-steam_api64.dll and their licence/source notes; coldclient/:
                          gbe's experimental steamclient(64).dll, GameOverlayRenderer(64).dll and loaders
  prefix/orbis/steam-open.exe   the Desktop link's and Start menu's helper (native/steam/orbis_steam_open.c)
  prefix/orbis/ubisoft/   OrbisDesk's offline stand-ins for Ubisoft's ubiorbitapi_r2.dll and uplay_r1.dll (native/ubisoft)
  manifest.json
This builder never uploads and never touches the hardware ELF's build."""
import hashlib,json,os,pathlib,shutil,subprocess
ROOT=pathlib.Path(__file__).resolve().parents[1];SDK=ROOT/'.deps/sdk/OpenOrbis/PS4Toolchain'
# Keep the checkout and $HOME out of __FILE__ strings and debug info.
PREFIX_MAP=['-ffile-prefix-map=%s=.'%ROOT,'-ffile-prefix-map=%s=vk-h0'%(pathlib.Path.home()/'vk-h0')]
PLAYDEN=ROOT/'upstream/playden-ps5';REVISION='fb74dbfd6bb96fc19a96afc1f48a4e40a885216b'
# Playden PS4's Valve-client host and installer: the commit is dependencies.lock.json's, the one restore-dependencies.py
# checks out (one place to update it)
PLAYDEN_PS4_LOCK='playden-ps4-steam-host'
PLAYDEN_PS4_SPEC=json.loads((ROOT/'dependencies.lock.json').read_text())['repositories'][PLAYDEN_PS4_LOCK]
PLAYDEN_PS4=ROOT/PLAYDEN_PS4_SPEC['path'];PLAYDEN_PS4_REVISION=PLAYDEN_PS4_SPEC['commit']
VK=pathlib.Path.home()/'vk-h0'
STB=(ROOT/'.deps/steam/downloads/stb/stb_image.h','594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3')
# Big Picture's text (native/steam/steam_draw.c): the OpenOrbis SDK's stb_truetype, compiled static there
STBTT=(SDK/'include/stb/stb_truetype.h','97233cfddd15dc96ea28d73b10599887584c38e3166b4cd3ef62934cb79b20e6')
# a PS4 Home tile's icon0.png (native/steam/steam_covers.cpp TileIcon): the SDK's stb_image_write v1.14, static there
STBIW=(SDK/'include/stb/stb_image_write.h','f96e1bc909f52534b891c2b757374df2bbeb54f9dac9e2b3459e413d3a2ad9e3')
CACERT=(ROOT/'.deps/steam/downloads/cacert-2026-09-25.pem','a41b5d356aea97a529fe27e0f7316d2f9d946d75927476cf9cf1b90637d00505')
QRDIR=ROOT/'.deps/steam/downloads/qrcodegen-1.8.0'
QRCODEGEN={'qrcodegen.c':'300eff07ee25baaa7578f20284411638154716379437391e7e689c0e6ce81403',
           'qrcodegen.h':'e82df4bff37d18b5863b9e7486fe6bda1b6cda8c3b9ecebfec473907265cb589'}
GBEDIR=ROOT/'.deps/steam/downloads/gbe_fork-2026_09_27';GBE_TAG='release-2026_09_27'
GBE={'emu-win-release-vs22.7z':'300186c34f49a9ea75b33ce2af299267cc1dad0225cf45e81a229578d4e11c85',
     'gbe_fork-release-2026_09_27-source.tar.gz':'ce3ce7aee0439f1b7aff2404106fe68184185a8d0b7ca5ab2677a046ea464cbd'}
BUILD='SH1'
AR=shutil.which('llvm-ar-19') or shutil.which('llvm-ar-14') or shutil.which('llvm-ar') or shutil.which('ar')
if not AR:raise SystemExit('no LLVM or system archiver found')
NM=shutil.which('llvm-nm-19') or shutil.which('llvm-nm-14') or shutil.which('llvm-nm')
if not NM:raise SystemExit('no LLVM symbol inspector found')
BACKEND=['proto_wire','auth_messages','cm_messages','json','token_claims','http_client','ws_client','native_network',
         'cm_client','app_info_http','binary_kv','vdf','app_info','content_language','cdn_client','depot_manifest',
         'depot_chunk','gzip','game_path','auth_client','password_crypto','library_client','family_groups',
         # Steam Cloud is the same protocol engine Playden uses. Keep it in the hosted client bundle
         # so the native client can reconcile the installed game's saves with the signed-in account.
         'cloud_messages','cloud_mapping','cloud_sync','steam_cloud_runner']
EXPORTS=['pw_hw_steam_open','pw_hw_steam_draw','pw_hw_steam_pad','pw_hw_steam_active','pw_hw_steam_online',
         'pw_hw_steam_online_end','pw_hw_steam_apply_pending','pw_steam_layout_fetch','pw_steam_layout_app']  # 05.84: the overlay's kept launch mode; issue 278: KEY MAPPING's Steam layouts
# what the object may need that Wine's ELF doesn't have yet: the S2 imports the standalone title proved
# on the console (docs/STEAM_S2.md), and OrbisDesk's optional ROOT accessor (weak)
NEW_IMPORTS={'sceNetRecv','sceNetResolverAbort','sceNetGetDnsInfo','__pthread_cleanup_push_imp',
             '__pthread_cleanup_pop_imp','pthread_equal','pw_hw_root_mode','pw_hw_steam_exe_running',
             # Steam Big Picture and release version accessors (native/wine_hardware.c, native/hw_overlay.c), weak
             'pw_hw_bigpicture_boot','pw_hw_bigpicture_ready','pw_hw_restart_mode','pw_hw_close_title',
             'pw_hw_open_programs','pw_hw_app_version','pw_hw_share_steam','pw_hw_steam_modes','pw_hw_steam_mode_take',
             # PS4 Home-screen tiles (native/home_link_manager.c in OrbisDesk's ELF, docs/HOME_TILES.md), weak
             'pw_home_link_available','pw_home_link_lookup','pw_home_link_create','pw_home_link_remove','pw_home_link_create_icon'}
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
# an export carries REVISION; a clone from tools/restore-dependencies.py (the clean product build) its HEAD
playden_revision=((PLAYDEN/'REVISION').read_text().strip() if (PLAYDEN/'REVISION').is_file() else
                  subprocess.run(['git','-C',str(PLAYDEN),'rev-parse','HEAD'],capture_output=True,text=True).stdout.strip())
if playden_revision!=REVISION:raise SystemExit('upstream/playden-ps5 is not at '+REVISION)
playden_ps4_revision=subprocess.run(['git','-C',str(PLAYDEN_PS4),'rev-parse','HEAD'],capture_output=True,text=True).stdout.strip()
if playden_ps4_revision!=PLAYDEN_PS4_REVISION:
    raise SystemExit('%s is not at %s (found %s): run python3 tools/restore-dependencies.py --fetch --only %s'
                     %(PLAYDEN_PS4,PLAYDEN_PS4_REVISION,playden_ps4_revision or 'no checkout',PLAYDEN_PS4_LOCK))
for path,expected in (STB,STBTT,STBIW,CACERT,*((QRDIR/n,h) for n,h in QRCODEGEN.items()),*((GBEDIR/n,h) for n,h in GBE.items())):
    if not path.is_file() or sha(path)!=expected:raise SystemExit('missing or changed: %s'%path)
deps=ROOT/'build/steam-deps-ps4/prefix';curl_src=ROOT/'build/steam-deps-ps4/src/curl-8.22.0'
if not (deps/'lib/libmbedtls.a').is_file() or not curl_src.is_dir():
    raise SystemExit('run tools/build-steam-deps.py --target ps4 first')
# curl is compiled again below from this source: a tree extracted before the blocked-send patch would damage uploads
if b'send_blocked_queued' not in (curl_src/'lib/vtls/mbedtls.c').read_bytes():
    raise SystemExit('%s has no curl-mbedtls-blocked-send.patch: run tools/build-steam-deps.py --target ps4 again'%curl_src)
if not (VK/'sysroot/include/c++/v1/__config').is_file():raise SystemExit('no ~/vk-h0/sysroot libc++ headers')
work=ROOT/'build/steam-hosted';shutil.rmtree(work,ignore_errors=True);work.mkdir(parents=True)
env=dict(os.environ,OO_PS4_TOOLCHAIN=str(SDK))
DLLTOOL=shutil.which('llvm-dlltool') or shutil.which('llvm-dlltool-19')
if not DLLTOOL:raise SystemExit('llvm-dlltool (or llvm-dlltool-19) is required to build the Steam host import libraries')
def run(command,cwd=work):
    with (work/'build.log').open('a') as log:
        log.write('+ '+' '.join(map(str,command))+'\n');log.flush()
        subprocess.run(list(map(str,command)),cwd=cwd,env=env,stdout=log,stderr=subprocess.STDOUT,check=True)

src=work/'playden/src'
for part in ('steam','platform','library','installs'):shutil.copytree(PLAYDEN/'src'/part,src/part)
for patch in sorted((ROOT/'native/steam/patches').glob('*.patch')):run(['patch','--fuzz=0','-p1','-i',patch],cwd=work/'playden')
# the Epic Games Store protocol: newer Playden files kept in native/epic/playden (SOURCE.md), on this Playden copy
EPIC_PROTOCOL=['client_config','http','hash','auth','api',
               # its installer (stage 2): manifests, chunks, the install plan and journal
               'manifest','chunk','chunk_fetch','plan_file','path_rules','update_diff','language_tags','installer']
shutil.copytree(ROOT/'native/epic/playden/epic',src/'epic')
shutil.copyfile(ROOT/'native/epic/playden/platform/secret.h',src/'platform/secret.h')
# an update put in place (stage 4): Playden's stores/epic_update, with OrbisDesk's record (native/epic/playden/stores)
shutil.copytree(ROOT/'native/epic/playden/stores',src/'stores')
# stand-ins for the two Playden headers the installer needs that this Playden copy doesn't have (native/epic/shim)
shutil.copyfile(ROOT/'native/epic/shim/epic/session.h',src/'epic/session.h')
shutil.copyfile(ROOT/'native/epic/shim/platform/owned_heap.h',src/'platform/owned_heap.h')
# the GOG protocol and installer: newer Playden files kept in native/gog/playden (SOURCE.md), with OrbisDesk stand-ins
# for the two Playden headers they include that this Playden copy doesn't have (native/gog/shim)
GOG_PROTOCOL=['api','auth','chunk_fetch','content','dependencies','depot_reader','hash','http','inflate','info_file',
              'installer','install_script','languages','manifest_v1','path_rules','plan_file','update_diff','user']
shutil.copytree(ROOT/'native/gog/playden/gog',src/'gog')
shutil.copyfile(ROOT/'native/gog/shim/gog/session.h',src/'gog/session.h')
shutil.copyfile(ROOT/'native/gog/shim/stores/game_details.h',src/'stores/game_details.h')
# an update put in place: Playden's stores/gog_update, with OrbisDesk's record (native/gog/playden/stores)
for name in ('gog_update.h','gog_update.cpp'):shutil.copyfile(ROOT/'native/gog/playden/stores'/name,src/'stores'/name)
# the phone sign-in page's web server and GOG relay (native/gog/gog_signin.h), with the page as a C++ string
GOG_WEB=['http','router','server','gog_relay']
shutil.copytree(ROOT/'native/gog/playden/web',src/'web',ignore=shutil.ignore_patterns('page'))
page=(ROOT/'native/gog/playden/web/page/gog.html').read_text()
if ')ODPAGE"' in page:raise SystemExit('gog.html holds the raw string delimiter')
(src/'web/gog_page.inc').write_text('constexpr char kGogPage[] = R"ODPAGE('+page+')ODPAGE";\n')
# Rockstar and other publisher launch support: GPL publisher runtime sources from the separately pinned
# Playden revision, kept in native/steam/playden-publisher (SOURCE.md). The closed publisher pack is not
# part of the OrbisDesk source or package; runtime code accepts only the official URL and pinned hashes.
PUBLISHER=ROOT/'native/steam/playden-publisher'
(src/'runtime').mkdir(parents=True,exist_ok=True)
for name in ('publisher_account.cpp','publisher_account.h','publisher_manifest.cpp','publisher_manifest.h',
             'publisher_pack.cpp','publisher_pack.h','publisher_pack_install.cpp','publisher_pack_install.h',
             'publisher_runtime.cpp','publisher_runtime.h','publisher_stage.cpp','publisher_stage.h',
             'tzst_archive.cpp','tzst_archive.h','phone_relay.cpp','phone_relay.h'):
    shutil.copyfile(PUBLISHER/'runtime'/name,src/'runtime'/name)
LZMA=PUBLISHER/'third_party/lzma-sdk'
shutil.copytree(LZMA,work/'third_party/lzma-sdk')
shutil.copyfile(STB[0],work/'third_party/stb_image.h')
shutil.copyfile(STBTT[0],work/'third_party/stb_truetype.h')
shutil.copyfile(STBIW[0],work/'third_party/stb_image_write.h')

target=['--target=x86_64-pc-freebsd12-elf','-D__ORBIS__','-fPIC','-funwind-tables','-march=btver2','-O2','-g',
        *PREFIX_MAP,'-ffile-prefix-map=%s/='%work,'-DSTEAM_UI_HOSTED','-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"',
        '-DCURL_STATICLIB']
# the libc overlay Mesa's Wine variant is built with (tools/vk-h0/build-mesa.sh): FreeBSD's clock numbers and
# no C++ overloads in <math.h> (libc++ 21 brings its own), with the same feature macros. __PS4__ and
# __OPENORBIS__ keep the patched libc++ off its FreeBSD paths (upstream/DolphinPS4/toolchain/env.sh), as
# when the libc++ the hardware ELF links was built
include=['-D_GNU_SOURCE','-D__PS4__','-D__OPENORBIS__','-D__BSD_VISIBLE','-D_BSD_SOURCE','-isysroot',SDK,
         '-isystem',VK/'sysroot/libc-overlay-wine',
         '-isystem',SDK/'include','-I',src,'-I',PLAYDEN_PS4/'src','-I',PLAYDEN_PS4/'third_party/miniz',
         '-I',deps/'include','-I',work/'third_party','-I',work/'third_party/lzma-sdk','-I',QRDIR,
         '-I',ROOT/'native/steam','-I',ROOT/'native/epic','-I',ROOT/'native/gog']
cc=['clang',*target,*include]
cxx=['clang++-19',*target,'-nostdinc++','-isystem',VK/'sysroot/include/c++/v1',*include,'-std=c++17','-D_DEFAULT_SOURCE',
     '-DPLAYDEN_PLATFORM_PS5=1','-include',ROOT/'native/steam/orbis/orbis_net_fix.h']
objects=[]
def compile(compiler,source,name=None,strict=False,extra=()):
    obj=work/'obj'/((name or source.stem)+'.o');obj.parent.mkdir(exist_ok=True)
    run([*compiler,*extra,*(['-Wall','-Wextra','-Werror'] if strict else ['-w']),'-c',source,'-o',obj]);objects.append(obj)
for name in BACKEND:compile(cxx,src/'steam/backend'/(name+'.cpp'))
compile(cxx,src/'library/store.cpp')
# stat/fstat/lstat through the kernel's own struct stat (native/epic/shim/ps4_stat.h: the SDK's is not the kernel's)
PS4_STAT=ROOT/'native/epic/shim/ps4_stat.h'
for name in EPIC_PROTOCOL:compile(cxx,src/'epic'/(name+'.cpp'),name='epic_'+name,extra=('-include',PS4_STAT))
for name in GOG_PROTOCOL:compile(cxx,src/'gog'/(name+'.cpp'),name='gog_'+name,extra=('-include',PS4_STAT))
compile(cxx,src/'installs/install_record.cpp',name='playden_install_record',extra=('-include',PS4_STAT))
compile(cxx,src/'stores/epic_update.cpp',name='epic_update',extra=('-include',PS4_STAT))
compile(cxx,src/'stores/gog_update.cpp',name='gog_update',extra=('-include',PS4_STAT))
compile(cxx,ROOT/'native/epic/shim/ps4_stat.cpp',strict=True)
for name in ('epic_session','epic_library','epic_account','epic_install','epic_launch','epic_details'):compile(cxx,ROOT/'native/epic'/(name+'.cpp'),strict=True)
for name in GOG_WEB:compile(cxx,src/'web'/(name+'.cpp'),name='web_'+name)
for name in ('gog_session','gog_library','gog_account','gog_signin','gog_install','gog_redist','gog_details'):
    compile(cxx,ROOT/'native/gog'/(name+'.cpp'),strict=True,extra=('-include',PS4_STAT))
compile(cxx,ROOT/'native/steam/orbis/storage_none.cpp')
# OrbisDesk's own sources use the PS4 kernel's struct stat rather than the SDK's layout.
STAT_FIX=('-include',ROOT/'native/steam/orbis/orbis_stat_fix.h')
# Publisher accounts use Playden's file-backed Storage API. Compile the pinned Steam host's real
# implementation, rather than the standalone title's no-storage stub.
compile(cxx,src/'platform/storage.cpp',strict=True,extra=STAT_FIX)
compile(cxx,PLAYDEN_PS4/'src/platform/effective_uid.cpp',strict=True)
# Publisher pack verification, safe staging, Social Club's installer reader and phone relay.
for name in ('publisher_account','publisher_manifest','publisher_pack','publisher_pack_install',
             'publisher_runtime','publisher_stage','tzst_archive','phone_relay'):
    compile(cxx,src/'runtime'/(name+'.cpp'),name='publisher_'+name,
            extra=STAT_FIX if name not in ('tzst_archive','phone_relay') else ())
compile(cxx,ROOT/'native/steam/rockstar_support.cpp',name='rockstar_support',strict=True,extra=STAT_FIX)
for name in ('7zArcIn','7zBuf','7zCrc','7zCrcOpt','7zStream','Bcj2','Bra86'):
    compile(cc,LZMA/(name+'.c'),name='publisher_'+name,extra=('-I',LZMA))
compile(cc,PUBLISHER/'runtime/unsupported_7z_decode.c',name='publisher_unsupported_7z_decode',extra=('-I',LZMA))
compile(cc,QRDIR/'qrcodegen.c')
compile(cc,ROOT/'native/steam/steam_tls.c',strict=True)
compile(cc,ROOT/'native/steam/steam_ui.c',strict=True)
compile(cc,ROOT/'native/steam/steam_draw.c',strict=True)
# OrbisDesk's own sources too: the SDK's struct stat is not the kernel's, so st_size and st_mtime read other fields
# (native/steam/orbis/orbis_stat_fix.h). The file-type tests come out the same either way.
for name in ('steam_session','steam_install','steam_storage','steam_shortcut','steam_emu','steam_bp','steam_covers','steam_nonsteam','steam_client'):
    compile(cxx,ROOT/'native/steam'/(name+'.cpp'),strict=True,
            extra=STAT_FIX+(('-Wframe-larger-than=32768',) if name=='steam_storage' else ()))
for source in (PLAYDEN_PS4/'src/runtime/artifact_hash.cpp',PLAYDEN_PS4/'src/update/zip_extract.cpp',
               PLAYDEN_PS4/'src/runtime/steam_client_install.cpp'):
    # their stat, lstat and fstat read the PS4 kernel's struct stat (native/steam/orbis/orbis_stat_fix.h)
    compile(cxx,source,strict=True,extra=('-include',ROOT/'native/steam/orbis/orbis_stat_fix.h'))
ps4_source=work/'playden-ps4-source'
for relative in ('src/platform/managed_directory.cpp','src/update/file_ops.cpp'):
    staged=ps4_source/relative;staged.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(PLAYDEN_PS4/relative,staged)
for patch in sorted((ROOT/'native/steam/patches-playden-ps4-source').glob('*.patch')):
    run(['patch','--fuzz=0','-p1','-i',patch],cwd=ps4_source)
for relative in ('src/platform/managed_directory.cpp','src/update/file_ops.cpp'):
    compile(cxx,ps4_source/relative,strict=True,extra=('-include',ROOT/'native/steam/orbis/orbis_stat_fix.h'))
compile(cc,PLAYDEN_PS4/'third_party/miniz/miniz.c',strict=True)
compile(cxx,ROOT/'native/steam/steam_valve_client.cpp',strict=True,
        extra=('-include',ROOT/'native/steam/orbis/orbis_stat_fix.h'))
compile(cxx,ROOT/'native/steam/steam_valve_host.cpp',strict=True,extra=STAT_FIX)
# curl again, with STEAM_UI_HOSTED's TCP option numbers (orbis_net_fix.h, through curl_config.h)
lib=curl_src/'lib';curl_objects=[]
for source in sorted([*lib.glob('*.c'),*[s for d in ('curlx','vauth','vdns','vquic','vssh','vtls') for s in (lib/d).glob('*.c')]]):
    obj=work/'curl'/(source.parent.name+'_'+source.stem+'.o');obj.parent.mkdir(exist_ok=True)
    run([*cc,'-w','-DHAVE_CONFIG_H','-DBUILDING_LIBCURL','-I',ROOT/'native/steam/orbis','-I',curl_src/'include','-I',lib,
         '-c',source,'-o',obj]);curl_objects.append(obj)
run([AR,'rcs',work/'libcurl-hosted.a',*curl_objects])

# one object: what the client pulls from the libraries, clocks renamed, then orbis_clock's pw_steam_*
bundle=work/'bundle.o'
run(['ld.lld','-r','-o',bundle,*objects,work/'libcurl-hosted.a',deps/'lib/libmbedtls.a',deps/'lib/libzstd.a',
     deps/'lib/liblzmadec.a'])
renamed=work/'bundle-clocks.o'
run(['objcopy','--redefine-sym','clock_gettime=pw_steam_clock_gettime','--redefine-sym','clock_getres=pw_steam_clock_getres',
     bundle,renamed])
clock=work/'obj/orbis_clock.o'
run([*cc,'-Wall','-Wextra','-Werror','-c',ROOT/'native/steam/orbis/orbis_clock.c','-o',clock])
joined=work/'joined.o';run(['ld.lld','-r','-o',joined,renamed,clock])
out=work/'steam_client_hosted.o'
# Local: every strong global but the four calls. Weak ones stay weak and global: they are the COMDAT
# copies of inline and template functions (libc++'s, compiled from the same libc++ 21 headers as the
# title's libc++-vk.a). Made local they still win the COMDAT group first on the link line, the
# archive's copy is dropped, and libc++'s own objects then point into a discarded section: W289's link
# failed with "R_X86_64_PC32 out of range" for basic_string's and __hash_table's members. Global and
# weak, the link keeps one copy that every object reaches.
def strong_globals(path):
    listing=subprocess.run([NM,'--defined-only','--extern-only',str(path)],capture_output=True,text=True,check=True).stdout
    names=[]
    for line in listing.splitlines():
        parts=line.split()
        if len(parts)>=3 and parts[1] in 'TDBRCA' and parts[1] not in 'WVwvu':names.append(parts[2])
    return names
localize=work/'localize.txt'
localize.write_text(''.join(name+'\n' for name in strong_globals(joined) if name not in EXPORTS))
# without the DWARF (most of its size); build/steam-hosted/joined.o keeps it for a crash's addresses
run(['objcopy','--strip-debug','--localize-symbols='+str(localize),joined,out])

def symbols(path,undefined):
    flag=['--undefined-only'] if undefined else ['--defined-only']
    listing=subprocess.run([NM,*flag,'--extern-only',str(path)],capture_output=True,text=True,check=True).stdout
    return {line.split()[-1] for line in listing.splitlines() if line.strip()}
exported=set(strong_globals(out))
if exported!=set(EXPORTS):raise SystemExit('strong global symbols of the object: %s (want %s)'%(sorted(exported),EXPORTS))
# the weak ones may only be C++ names (inline and template members): a weak C name could meet Wine's
# (but the two every clang C++ object carries, Mesa's too: the personality's reference and the terminate helper)
COMPILER_WEAK={'DW.ref.__gxx_personality_v0','__clang_call_terminate'}
weak_c=sorted(name for name in symbols(out,False)-exported-COMPILER_WEAK if not name.startswith('_Z'))
if weak_c:raise SystemExit('weak C symbols in the object: '+', '.join(weak_c))
wine_elves=sorted(ROOT.glob('build/wine-hardware-w*/wine.elf'),key=lambda p:p.stat().st_mtime)
# A clean workspace (tools/ci/build-product.py) has no earlier hardware ELF yet: then the bootstrap ELF
# tools/link-wine-boot.py made, which the hardware ELF is relinked from (tools/build-wine-hardware.py) and
# which lacks only the hardware wrapper's own objects. Anything missing there still fails here.
if not wine_elves and (ROOT/'build/wine-boot/bootstrap.elf').is_file():wine_elves=[ROOT/'build/wine-boot/bootstrap.elf']
if not wine_elves:raise SystemExit('no build/wine-hardware-w*/wine.elf or build/wine-boot/bootstrap.elf to check against')
wine=wine_elves[-1]
# what the hardware ELF's link resolves: wine.elf's own symbols (any binding: __dso_handle comes from its
# link script, compiler-rt's helpers are hidden) and its imports, plus whatever its static libraries
# hold that wine.elf hasn't pulled yet (libc++'s regex and locale, libc's getaddrinfo), in its link order
# (tools/link-wine-boot.py, tools/build-wine-hardware.py)
def every_name(path):
    listing=subprocess.run([NM,str(path)],capture_output=True,text=True,check=True).stdout
    return {line.split()[-1] for line in listing.splitlines() if line.strip() and len(line.split())>=2}
# (and the libkernel stubs both links name, -lkernel -lkernel_sys: the hardware ELF imports pthread_cond_*
# and stat from them through its wrapper, which the bootstrap ELF does not, so they are not its imports)
link_libraries=[ROOT/'build/wine-boot/lib/libc.a',SDK/'lib/libc.a',SDK/'lib/libm.a',VK/'sysroot/lib/libc++.a',
                VK/'sysroot/lib/libc++abi.a',SDK/'lib/libclang_rt.builtins-x86_64.a',
                SDK/'lib/libkernel.so',SDK/'lib/libkernel_sys.so']
available=every_name(wine)|symbols(wine,True)
for library in link_libraries:
    if library.is_file():available|=symbols(library,False)
# Checked against the bootstrap ELF: what the hardware relink adds (tools/build-wine-hardware.py compiles the
# sink with -DPW_SINK_EXTERNAL_INPUT, which defines pw_hw_cursor_moved), as long as the source still defines it
HARDWARE_ONLY={'pw_hw_cursor_moved':('platform/ps4/pw_wine_sink_ps4.c','\nvoid pw_hw_cursor_moved(void)\n{')}
if wine.name=='bootstrap.elf':
    for name,(source,definition) in HARDWARE_ONLY.items():
        if definition not in (ROOT/source).read_text():raise SystemExit(source+' no longer defines '+name)
        available.add(name)
    # and the system libraries only the hardware link names (its -lSce... list, read from the builder so the two
    # stay the same): a clean CI workspace checks here, and Big Picture's clock needs libSceRtc's
    # sceRtcGetCurrentClockLocalTime, which the bootstrap link does not import (run 46054877311)
    import re
    hardware_libraries=re.findall(r"'-l(Sce[A-Za-z]+)'",(ROOT/'tools/build-wine-hardware.py').read_text())
    for name in hardware_libraries:
        library=SDK/'lib'/('lib'+name+'.so')
        if not library.is_file():raise SystemExit('missing SDK stub library: '+str(library))
        available|=symbols(library,False)
needed=symbols(out,True)
missing=sorted(needed-available-NEW_IMPORTS)
if missing:raise SystemExit('steam_client_hosted.o needs what %s neither defines nor imports: %s'%(wine.relative_to(ROOT),', '.join(missing)))
new=sorted((needed-available)&NEW_IMPORTS)

# the files for C:\orbis\steam in the prefix, and the helper
prefix=work/'prefix/orbis';steam=prefix/'steam';steam.mkdir(parents=True)
shutil.copyfile(CACERT[0],steam/'cacert.pem')
unpack=work/'gbe-unpack';unpack.mkdir()
# Big Picture's full emulation for SteamStub games (docs/STEAM_BIG_PICTURE.md, 2026-11-25): gbe_fork's experimental
# steamclient and its ColdClient loader, unmodified, in C:\orbis\steam\coldclient; the client writes the loader's
# ColdClientLoader.ini there for each start
COLDCLIENT=['steamclient.dll','steamclient64.dll','GameOverlayRenderer.dll','GameOverlayRenderer64.dll',
            'steamclient_loader_x86.exe','steamclient_loader_x64.exe']
run(['7z','x','-y','-o'+str(unpack),GBEDIR/'emu-win-release-vs22.7z','release/regular/x86/steam_api.dll',
     'release/regular/x64/steam_api64.dll',*('release/steamclient_experimental/'+name for name in COLDCLIENT)])
for arch,name in (('x86','steam_api.dll'),('x64','steam_api64.dll')):
    shutil.copyfile(unpack/'release/regular'/arch/name,steam/('gbe-%s-%s'%(arch,name)))
coldclient=steam/'coldclient';coldclient.mkdir()
for name in COLDCLIENT:shutil.copyfile(unpack/'release/steamclient_experimental'/name,coldclient/name)
# The compatibility addon is built from the same pinned source, with guest-thread
# guards. Never silently fall back to the unguarded prebuilt extra_dlls payload.
run(['python3',ROOT/'tools/build-steamstub-addon.py'])
addon_root=ROOT/'build/steamstub-addon'
addon_manifest=json.loads((addon_root/'manifest.json').read_text())
if addon_manifest['source_archive_sha256']!=GBE['gbe_fork-release-2026_09_27-source.tar.gz']:
    raise SystemExit('SteamStub addon source identity mismatch')
for name in ('orbisdesk_steamstub_x86.dll','orbisdesk_steamstub_x64.dll'):
    if sha(addon_root/name)!=addon_manifest['files'][name]['sha256']:
        raise SystemExit('SteamStub addon hash mismatch: '+name)
    shutil.copyfile(addon_root/name,coldclient/name)
shutil.copyfile(ROOT/'LICENSES/Detours-MIT.txt',steam/'Detours-MIT.txt')
run(['tar','-xzf',GBEDIR/'gbe_fork-release-2026_09_27-source.tar.gz','-C',unpack,'gbe_fork-release-2026_09_27/LICENSE'])
shutil.copyfile(unpack/'gbe_fork-release-2026_09_27/LICENSE',steam/'gbe-LICENSE-LGPL-3.0.txt')
(steam/'gbe-SOURCE.txt').write_text('gbe_fork '+GBE_TAG+' (LGPL-3.0)\n'
    'Binary: https://github.com/Detanup01/gbe_fork/releases/download/'+GBE_TAG+'/emu-win-release-vs22.7z\n'
    'Source: https://github.com/Detanup01/gbe_fork/archive/refs/tags/'+GBE_TAG+'.tar.gz\n'
    +''.join('sha256 %s %s\n'%(h,n) for n,h in GBE.items())+
    'Used unmodified: release/regular/x86/steam_api.dll and release/regular/x64/steam_api64.dll;\n'
    'in coldclient/: release/steamclient_experimental/'+', '.join(COLDCLIENT)+'.\n'
    'orbisdesk_steamstub_x86.dll and orbisdesk_steamstub_x64.dll are rebuilt from the same source\n'
    'with guest-context guards, checked writes and hook restoration by tools/build-steamstub-addon.py.\n'
    'Optional per executable; changes memory at startup, never the game EXE on disk.\n'
)
# Playden's Valve-client host, adapted only for OrbisDesk's private data paths. This is a headless
# Windows helper: it loads Valve's unmodified steamclient DLLs and holds the authenticated session
# beside a game. Valve's proprietary client files still arrive from Valve's CDN at runtime; only
# this GPL-licensed host executable is included in the product.
steam_host_src=PLAYDEN_PS4/'tools/steam-host'
# The OrbisDesk adaptation (handoff paths under Z:\orbisdesk\steam, the stop handshake) is
# native/steam/patches-playden-ps4, applied without fuzz like Playden PS5's patches.
host_tree=work/'playden-ps4';host_work=host_tree/'tools/steam-host'
shutil.copytree(steam_host_src,host_work)
for patch in sorted((ROOT/'native/steam/patches-playden-ps4').glob('*.patch')):run(['patch','--fuzz=0','-p1','-i',patch],cwd=host_tree)
host_text=(host_work/'win/host.c').read_text()
if 'C:\\\\playden\\\\' in host_text:
    raise SystemExit('Steam host still contains a Playden handoff path')
if host_text.count('if (StopRequested())') != 2 or host_text.count('steam-host.stopped') != 1:
    raise SystemExit('could not add the Steam host stop handshake')
host_libs=host_work/'lib';host_libs.mkdir()
run([DLLTOOL,'-m','i386:x86-64','-k','-d',host_work/'kernel32.def','-l',host_libs/'kernel32.lib'])
run([DLLTOOL,'-m','i386:x86-64','-k','-d',host_work/'advapi32.def','-l',host_libs/'advapi32.lib'])
host_objects=[]
for source in (host_work/'core/shc.c',host_work/'win/host.c'):
    obj=host_work/(source.stem+'.o')
    run(['clang-19','--target=x86_64-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector',
         '-mno-stack-arg-probe','-Wall','-Wextra','-Werror','-I',host_work/'core','-c',source,'-o',obj])
    host_objects.append(obj)
host_exe=steam/'steam-host.exe'
run(['lld-link-19','/nodefaultlib','/entry:Entry','/subsystem:windows','/brepro','/opt:ref','/debug:none',
     '/out:'+str(host_exe),*host_objects,host_libs/'kernel32.lib',host_libs/'advapi32.lib'])
(steam/'steam-host-SOURCE.txt').write_text(
    'Playden steam-host adapted for OrbisDesk, GPL-3.0-or-later.\n'
    'Source: upstream Playden tools/steam-host at '+PLAYDEN_PS4_REVISION+'; OrbisDesk handoff files are under Z:\\orbisdesk\\steam.\n'
    'This helper loads Valve client DLLs downloaded from Valve at runtime. It does not include Valve binaries.\n')
# The helper's icon. Wine's explorer (programs/explorer/desktop.c, add_launcher) leaves out a Desktop
# link whose IconLocation and target have no icon, so the helper carries one: the Start menu glyph's blue
# disc (RGB 0x66c0f4) with a white hub, drawn here at 16, 32 and 48 pixels with 4x4 supersampling.
import struct
def icon_image(size):
    rows=[];mask=[];sub=4;centre=size/2;outer=size/2-0.5;hub=size*5/32
    for y in range(size-1,-1,-1):  # DIB rows go bottom-up
        row=bytearray();bits=0
        for x in range(size):
            disc=white=0
            for sy in range(sub):
                for sx in range(sub):
                    d=((x+(sx+0.5)/sub-centre)**2+(y+(sy+0.5)/sub-centre)**2)**0.5
                    if d<=outer:disc+=1
                    if d<=hub:white+=1
            alpha=disc/(sub*sub);white=white/max(disc,1)
            r,g,b=(round(0x66+(0xff-0x66)*white),round(0xc0+(0xff-0xc0)*white),round(0xf4+(0xff-0xf4)*white))
            row+=bytes((b,g,r,round(255*alpha)))
            bits=bits<<1|(alpha==0)
        stride=(size+31)//32*4  # AND mask rows: 1 bit per pixel, left-aligned, padded to 32 bits
        rows.append(bytes(row));mask.append((bits<<(stride*8-size)).to_bytes(stride,'big'))
    header=struct.pack('<IiiHHIIiiII',40,size,size*2,1,32,0,0,0,0,0,0)
    return header+b''.join(rows)+b''.join(mask)
images=[(s,icon_image(s)) for s in (16,32,48)]
ico=struct.pack('<HHH',0,1,len(images));offset=6+16*len(images)
for s,data in images:ico+=struct.pack('<BBBBHHII',s,s,0,0,1,32,len(data),offset);offset+=len(data)
ico+=b''.join(data for _,data in images)
(work/'steam-open.ico').write_bytes(ico)
(work/'steam-open.rc').write_text('1 ICON "steam-open.ico"\n')
run(['x86_64-w64-mingw32-windres','-O','coff','steam-open.rc','-o','steam-open-res.o'])
run(['x86_64-w64-mingw32-gcc','-O2','-Wall','-Wextra','-Werror','-mwindows','-Wl,--no-insert-timestamp',*PREFIX_MAP,
     ROOT/'native/steam/orbis_steam_open.c',work/'steam-open-res.o','-o',prefix/'steam-open.exe','-lntdll'])
# Ubisoft's launcher, offline (docs/UBISOFT_STANDIN.md): OrbisDesk's own stand-ins for ubiorbitapi_r2.dll (AC2) and
# uplay_r1.dll (Far Cry 3, Blood Dragon), 32-bit, in C:\orbis\ubisoft; steam-open.exe names that folder as the launcher's
# only for those games (register_ubisoft)
UBISOFT=[('ubiorbitapi_r2.dll','orbit_r2'),('uplay_r1.dll','uplay_r1')]
ubisoft=prefix/'ubisoft';ubisoft.mkdir()
shutil.copyfile(ROOT/'LICENSES/AC2-Orbit-MIT.txt',ubisoft/'AC2-Orbit-MIT.txt')
for dll,stem in UBISOFT:
    run(['i686-w64-mingw32-gcc','-O2','-Wall','-Wextra','-Werror','-shared','-static-libgcc','-Wl,--no-insert-timestamp',
         *PREFIX_MAP,ROOT/'native/ubisoft'/(stem+'.c'),ROOT/'native/ubisoft/ubi_common.c',
         ROOT/'native/ubisoft'/(stem+'.def'),'-o',ubisoft/dll])
# the Desktop link, in tools/make-start-menu.py's .lnk format (the Start menu's item is explorer's own,
# tools/build-explorer-hw.py)
LINK_CLSID=bytes.fromhex('0114020000000000c000000000000046')
def lnk_string(text):return struct.pack('<H',len(text))+text.encode('utf-16-le')
def shortcut(target,description,directory):
    volume=struct.pack('<IIII',17,3,0,16)+b'\0';base=target.encode('ascii')+b'\0';suffix=b'\0'
    header=0x1c;base_at=header+len(volume);suffix_at=base_at+len(base)
    info=struct.pack('<IIIIIII',suffix_at+len(suffix),header,1,header,base_at,0,suffix_at)+volume+base+suffix
    flags=0x2|0x4|0x10|0x40|0x80
    head=struct.pack('<I16sII',0x4c,LINK_CLSID,flags,0x20)+bytes(24)+struct.pack('<IiIHHII',0,0,1,0,0,0,0)
    return head+info+lnk_string(description)+lnk_string(directory)+lnk_string(target)+b'\0\0\0\0'
desktop=work/'prefix/users/orbis/Desktop';desktop.mkdir(parents=True)
(desktop/'Open Steam Client.lnk').write_bytes(shortcut('C:\\orbis\\steam-open.exe','Open Steam Client','C:\\orbis'))

sources=[*sorted(str(p.relative_to(ROOT)) for p in (ROOT/'native/epic').rglob('*') if p.is_file()),
         *sorted(str(p.relative_to(ROOT)) for p in (ROOT/'native/gog').rglob('*') if p.is_file()),
         *sorted(str(p.relative_to(ROOT)) for p in (ROOT/'native/steam/playden-publisher').rglob('*') if p.is_file()),
         'tools/build-steam-hosted.py',
         'native/steam/steam_client.cpp','native/steam/steam_storage_ui.inc.cpp','native/steam/steam_bigpicture.inc.cpp','native/steam/steam_layouts.inc.cpp','native/steam/steam_input_padmap.h',
         'native/steam/rockstar_support.cpp','native/steam/rockstar_support.h',
         'native/steam/steam_bigpicture_state.inc.cpp','native/steam/steam_library_cache.inc.cpp','native/steam/steam_bp.cpp','native/steam/steam_bp.h',
         'native/steam/steam_covers.cpp','native/steam/steam_covers.h','native/steam/steam_nonsteam.cpp',
         'native/steam/steam_nonsteam.h','native/steam/steam_nonsteam_ui.inc.cpp','native/steam/steam_draw.c','native/steam/steam_draw.h',
         'native/steam/steam_ui.h','native/steam/steam_install.cpp','native/steam/steam_storage.cpp','native/steam/steam_storage.h','native/steam/steam_install.h','native/steam/steam_shortcut.h','native/steam/steam_known_games.h','native/steam/steam_shortcut.cpp',
         'native/steam/steam_emu.cpp','native/steam/steam_session.cpp','native/steam/steam_ui.c','native/steam/steam_tls.c',
         'native/steam/orbis/orbis_clock.c','native/steam/orbis/orbis_net_fix.h','native/steam/orbis/orbis_stat_fix.h','native/steam/orbis/orbis_rmdir.h','native/steam/orbis/curl_config.h',
         'native/steam/orbis_steam_open.c','platform/ps4/pw_shell_open.h','native/steam/steam_computer_name.h','native/steam/mbedtls_user_config.h',
         'native/steam/steam_valve_client.cpp','native/steam/steam_valve_client.h','native/steam/steam_valve_host.cpp','native/steam/steam_valve_host.h',
         'platform/ps4/pw_steamstub_profile.h','tools/build-steamstub-addon.py','LICENSES/Detours-MIT.txt',
         'native/ubisoft/ubi_common.h','native/ubisoft/ubi_common.c','native/ubisoft/orbit_r2.c','native/ubisoft/orbit_r2.def','native/ubisoft/orbit_osi.h','native/ubisoft/orbit_osi_frame.h',
         'native/ubisoft/orbit_osi_mission.h','native/ubisoft/orbit_osi_resolve.h','LICENSES/AC2-Orbit-MIT.txt',
         'native/ubisoft/uplay_r1.c','native/ubisoft/uplay_r1.def']
manifest={'build':BUILD,'object':str(out.relative_to(ROOT)),'object_sha256':sha(out),'exports':EXPORTS,
    'checked_against':str(wine.relative_to(ROOT)),'new_imports':new,'playden_revision':REVISION,
    'playden_publisher_revision':'d5acf7fa5f7746fcc0612892a172838c2bd65aee',
    'playden_ps4_steam_host_revision':PLAYDEN_PS4_REVISION,
    'patches':{p.name:sha(p) for p in sorted((ROOT/'native/steam/patches').glob('*.patch'))},
    'playden_ps4_patches':{p.name:sha(p) for p in sorted((ROOT/'native/steam/patches-playden-ps4').glob('*.patch'))},
    'playden_ps4_source_patches':{p.name:sha(p) for p in sorted((ROOT/'native/steam/patches-playden-ps4-source').glob('*.patch'))},
    'gbe_fork':{'tag':GBE_TAG,**GBE},'steamstub_addon':addon_manifest,
    'qrcodegen':QRCODEGEN,'stb_truetype_sha256':STBTT[1],'stb_image_write_sha256':STBIW[1],'sources_sha256':{s:sha(ROOT/s) for s in sources},
    'prefix_files':{str(p.relative_to(work/'prefix')):sha(p) for p in sorted((work/'prefix').rglob('*')) if p.is_file()},
    'link_needs':['the vk sysroot libc++/libc++abi the hardware ELF already links','-lSceNet','-lScePad (types only)']}
(work/'manifest.json').write_text(json.dumps(manifest,indent=1))
print(json.dumps(manifest,indent=1))
