#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""SHARE SETTINGS on the host: the QR encoder (native/hw_qr.h) read back by an independent reader, the snippet and
form URL (native/hw_share.h) checked by tools/compat_report.py and the issue form's field ids, and the real overlay's
flow (native/hw_overlay.c): the registry request, its answer or timeout, the text file and the screen.
Never a console acceptance claim. --preview-dir writes the screen as PPM images."""
import argparse
import re
import subprocess
import sys
import tempfile
import urllib.parse
from pathlib import Path

r = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(r / 'tools'))
sys.path.insert(0, str(r / 'tests'))
import compat_report as cr  # noqa: E402
import qr_reader  # noqa: E402

parser = argparse.ArgumentParser()
parser.add_argument('--preview-dir', type=Path)
args = parser.parse_args()
CC = ['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Werror', '-Wno-format-truncation', '-fsanitize=address,undefined',
      '-no-pie']


def build(d, name, code, extra=()):
    (d / (name + '.c')).write_text(code)
    subprocess.run(CC + ['-I' + str(r / 'native'), '-I' + str(r / 'platform/ps4'), *extra, str(d / (name + '.c')),
                         '-lpthread', '-o', str(d / name)], check=True)
    return d / name


def matrix(text):
    lines = text.strip().split('\n')
    return [[int(c) for c in row] for row in lines]


QR_DRIVER = r'''
#include <stdio.h>
#include "hw_qr.h"
static struct hw_qr qr;
int main(int argc,char **argv){
  static char buf[4096];size_t n=fread(buf,1,sizeof(buf),stdin);int max=argc>1?atoi(argv[1]):0;
  if(!hw_qr_encode((const unsigned char*)buf,n,max,&qr)){puts("NONE");return 0;}
  printf("%d %d %d\n",qr.version,qr.ecc,qr.mask);
  for(int y=0;y<qr.size;y++){for(int x=0;x<qr.size;x++)putchar('0'+qr.dark[y*qr.size+x]);putchar('\n');}
}
'''


def test_qr(d):
    exe = build(d, 'qr', QR_DRIVER)
    capacity = {lvl: {v: cr_capacity(v, lvl) for v in range(1, 21)} for lvl in 'LM'}
    lengths = [0, 1, 2, 7, 13, 14, 26, 42, 62, 84, 106, 122, 152, 180, 213, 251, 287, 331, 362, 412, 450, 504, 560,
               624, 666, 700, 790, 858]
    for n in lengths:
        payload = bytes((i * 37 + n) % 256 for i in range(n))
        out = subprocess.run([exe], input=payload, capture_output=True, check=True).stdout.decode()
        head, _, body = out.partition('\n')
        version, ecc, mask = map(int, head.split())
        got, rv, level, rmask = qr_reader.read(matrix(body))
        assert got == payload and rv == version and rmask == mask and level == 'LM'[ecc], (n, version, level)
        # the smallest version at M, or at L only when no version up to 20 holds it at M
        fits_m = [v for v in range(1, 21) if capacity['M'][v] >= n]
        expected = (fits_m[0], 'M') if fits_m else (min(v for v in range(1, 21) if capacity['L'][v] >= n), 'L')
        assert (version, level) == expected, (n, version, level, expected)
    out = subprocess.run([exe], input=b'x' * 859, capture_output=True, check=True).stdout.decode()
    assert out.strip() == 'NONE'
    out = subprocess.run([exe, '5'], input=b'x' * 200, capture_output=True, check=True).stdout.decode()
    assert out.strip() == 'NONE'


def cr_capacity(version, level):
    """Byte-mode capacity from the reader's own tables (independent of the encoder's arithmetic)."""
    raw = {1: 26, 2: 44, 3: 70, 4: 100, 5: 134, 6: 172, 7: 196, 8: 242, 9: 292, 10: 346, 11: 404, 12: 466, 13: 532,
           14: 581, 15: 655, 16: 733, 17: 815, 18: 901, 19: 991, 20: 1085}[version]  # ISO/IEC 18004 table 1
    data = raw - qr_reader.ECC_PER_BLOCK[level][version] * qr_reader.BLOCKS[level][version]
    return (data * 8 - 4 - (8 if version < 10 else 16)) // 8


SHARE_DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include "hw_share.h"
int main(int argc,char **argv){
  struct pw_share s={0};char snippet[2048],url[2048],short_url[2048],text[4096];
  snprintf(s.exe,sizeof(s.exe),"%s",argv[1]);s.bits=atoi(argv[2]);snprintf(s.mode,sizeof(s.mode),"%s",argv[3]);
  s.dlls_read=argv[4][0]!='?';if(s.dlls_read) pw_share_dlls(argv[4],s.dlls,sizeof(s.dlls));
  s.render=argv[5][0]=='?'?NULL:argv[5];s.fps=argv[6];s.fg=atoi(argv[7]);s.stretch=atoi(argv[8]);s.pad=argv[9];
  s.cursor=argv[10];s.swapsticks=atoi(argv[11]);s.swapbuttons=atoi(argv[12]);s.rsmouse=atoi(argv[13]);s.keys=argv[14];
  snprintf(s.version,sizeof(s.version),"%s",argv[15]);snprintf(s.release,sizeof(s.release),"%s",argv[16]);
  if(argc>18){s.steam_app=strtoul(argv[17],NULL,10);snprintf(s.steam_mode,sizeof(s.steam_mode),"%s",argv[18]);}
  /* the console's own: game name, source, status index, model, firmware (BCD hex), launch image, layout app */
  if(argc>25){pw_share_line(argv[19],s.game,sizeof(s.game));s.source=argv[20][0]=='?'?pw_share_source(argv[24]):argv[20];
    s.status=pw_share_status_word(atoi(argv[21]));s.model=argv[22][0]?argv[22]:NULL;
    pw_share_firmware((unsigned)strtoul(argv[23],NULL,16),s.firmware,sizeof(s.firmware));
    pw_share_launch_exe(argv[24],s.launch_exe,sizeof(s.launch_exe));s.layout_app=(unsigned)strtoul(argv[25],NULL,10);}
  if(!pw_share_snippet(&s,snippet,sizeof(snippet))) return 2;
  size_t u=pw_share_url(&s,1,url,sizeof(url));
  pw_share_url(&s,0,short_url,sizeof(short_url));
  if(!pw_share_text(&s,snippet,u?url:"",text,sizeof(text))) return 3;
  printf("%s\n%s\n%s\n%s",snippet,url,short_url,text);
}
'''


def issue_body(snippet, **over):
    fields = {'Game': 'Some game', 'Executable': 'game.exe', 'Where the game comes from': 'Other', 'Status': 'Works',
              'OrbisDesk version': '05.73', 'Console model': 'PS4 Pro', 'Console firmware': '12.50',
              'Architecture': '32-bit', 'Execution mode': 'auto (Automatic, recommended)',
              'Steam launch mode': 'Not a Steam game', 'OrbisDesk settings snippet': '```text\n%s\n```' % snippet,
              'Privacy': '- [X] none'}
    fields.update(over)
    return '\n\n'.join('### %s\n\n%s' % item for item in fields.items())


CONSOLE_FORM = r / '.github/ISSUE_TEMPLATE/compat-report-console.yml'


def console_labels():
    """The console form's field ids and their labels, as GitHub writes them in the issue."""
    form = CONSOLE_FORM.read_text()
    return dict(re.findall(r'^\s+id: (\w+)\n\s+attributes:\n\s+label: (.+)$', form, re.MULTILINE))


def console_issue(url, **over):
    """The issue GitHub makes from the console form opened at `url`, submitted as it came: each prefilled field under
    its label, the others empty, the privacy box ticked; then what tools/compat_report.py makes of it."""
    parts = urllib.parse.urlsplit(url)
    assert (parts.scheme, parts.netloc, parts.path) == ('https', 'github.com', '/jl-casella/OrbisDesk/issues/new')
    query = urllib.parse.parse_qs(parts.query, strict_parsing=True)
    assert query.pop('template') == ['compat-report-console.yml'], url
    labels = console_labels()
    assert set(query) <= set(labels), set(query) - set(labels)
    fields = {label: '_No response_' for key, label in labels.items() if key != 'privacy'}
    for key, (value,) in query.items():
        fields[labels[key]] = '```text\n%s\n```' % value if key in ('dll', 'snip') else value
    fields['Privacy'] = '- [X] none'
    fields.update(over)
    body = '\n\n'.join('### %s\n\n%s' % item for item in fields.items())
    return query, cr.build_report(cr.parse_issue_body(body), 12, '2026-12-17T00:00:00Z')


def test_share(d):
    exe = build(d, 'share', SHARE_DRIVER)
    dll_raw = 'DXGI.dll:Native, Builtin|d3d9:builtin|bad name:native|xinput1_3:|foo:sometimes|D3D11:builtin,native'
    run = lambda *a: subprocess.run([exe, *a], capture_output=True, check=True).stdout.decode()
    out = run('MDK.exe', '32', 'translator', dll_raw, 'default', '30', '1', '0', 'x360', 'always', '0', '1', '1',
              'custom', '05.73', 'ALPHA-2')
    snippet, url, short_url, text = out.split('\n', 3)
    assert snippet == ('odc1;exe=mdk.exe;bits=32;mode=translator;dll=dxgi:native,builtin|d3d9:builtin|xinput1_3:disabled|'
                       'd3d11:builtin,native;render=default;fps=30;fg=1;stretch=0;pad=x360;cursor=always;swapsticks=0;'
                       'swapbuttons=1;rsmouse=1;keys=custom;ver=05.73;rel=ALPHA-2'), snippet
    report = cr.build_report(cr.parse_issue_body(issue_body(snippet)), 9, '2026-12-05T00:00:00Z')
    assert report['exe'] == 'mdk.exe' and report['execution_mode'] == 'translator' and report['exported']
    assert report['dll_overrides'] == {'dxgi': 'native,builtin', 'd3d9': 'builtin', 'xinput1_3': 'disabled', 'd3d11': 'builtin,native'}
    assert report['overlay'] == {'fps_limit': '30', 'renderer': 'default', 'controller': 'x360', 'cursor': 'always',
                                 'key_mapping': 'custom', 'frame_gen': True, 'stretch': False, 'swap_sticks': False,
                                 'swap_buttons': True, 'right_stick_mouse': True}
    assert report['orbisdesk'] == {'version': '05.73', 'release': 'ALPHA-2'} and report['bits'] == '32'
    # the console form, filled in: the game's name, the result, the console and the source typed on the phone
    query, report = console_issue(url, Game='MDK', Status='Works', **{'Console model': 'PS4', 'Console firmware': '9.00',
                                                                       'Where the game comes from': 'Other'})
    assert query['x'] == ['MDK.exe'] and query['v'] == ['05.73'] and query['snip'] == ['odc1'] and 'g' not in query
    assert report['exe'] == 'mdk.exe' and report['execution_mode'] == 'translator' and report['exported']
    assert report['dll_overrides'] == {'dxgi': 'native,builtin', 'd3d9': 'builtin', 'xinput1_3': 'disabled', 'd3d11': 'builtin,native'}
    assert report['overlay'] == {'fps_limit': '30', 'renderer': 'default', 'controller': 'x360', 'cursor': 'always',
                                 'key_mapping': 'custom', 'frame_gen': True, 'stretch': False, 'swap_sticks': False,
                                 'swap_buttons': True, 'right_stick_mouse': True}
    assert report['orbisdesk'] == {'version': '05.73', 'release': 'ALPHA-2'} and report['bits'] == '32'
    assert 'Execution mode: translator\r\n' in text and 'DLL overrides: dxgi=native,builtin d3d9=builtin xinput1_3=disabled' in text
    assert snippet + '\r\n' in text and url + '\r\n' in text and 'Renderer: default\r\n' in text
    assert 'Result: not chosen\r\n' in text and 'Game: unknown\r\n' in text
    assert len(url) < 700, len(url)
    # everything the console knows: a Steam game Big Picture started from its chosen executable, a Pro on 11.00, a
    # long name and the longest DLL list; the whole report fits a version 20 QR code (858 bytes at level L)
    long_name = 'The Elder Scrolls V: Skyrim Special Edition – Anniversary Edition (2021) Remaster Collection'
    dlls = 'd3d9:native,builtin|d3d11:native,builtin|dxgi:native,builtin|d3dcompiler_47:native|xaudio2_7:native,builtin|' \
           'xinput1_3:builtin|dinput8:native,builtin|winmm:builtin,native'
    out = run('QueensDomain-Win64-Shipping.exe', '64', 'exclusive', dlls, '?', 'auto', '1', '1', 'dualsense', 'hidden',
              '1', '1', '1', 'custom', '06.97', 'BETA-2', '1234567', 'coldclient', long_name, 'Steam', '1', 'PS4 Pro',
              '11000001', 'D:\\SteamLibrary\\steamapps\\common\\Queens Domain\\Binaries\\Win64\\QueensDomain-Win64-Shipping.exe',
              '489830')
    snippet, url, short_url, text = out.split('\n', 3)
    assert len(url.encode()) <= 858, len(url.encode())
    query, report = console_issue(url)
    assert report['game'] == query['g'][0] and len(query['g'][0].encode()) <= 80 and query['g'][0].startswith('The Elder')
    assert report['source'] == 'steam' and report['status'] == 'playable-issues' and report['steam_app_id'] == 1234567
    assert report['console'] == {'model': 'ps4-pro', 'firmware': '11.00'} and report['bits'] == '64'
    assert report['steam'] == {'launch_mode': 'coldclient', 'launch_exe': 'Binaries\\Win64\\QueensDomain-Win64-Shipping.exe'}
    assert report['overlay']['steam_layout_app'] == 489830 and report['overlay']['cursor'] == 'hidden'
    assert all(report['overlay'][name] for name in cr.TOGGLES) and report['execution_mode'] == 'exclusive'
    assert len(report['dll_overrides']) == len(query['dll'][0].split('\n')) and report['exported']
    assert ';lapp=489830' in snippet and 'Controller layout Steam app id: 489830\r\n' in text
    assert 'Console: PS4 Pro, firmware 11.00\r\n' in text and 'Result: Playable with issues\r\n' in text
    cr.validate_report(report)
    # 16 DLL overrides, the most kept, do not fit with the rest: the overlay's second link leaves them out
    many = '|'.join('very_long_dll_name_for_a_test%03d:native,builtin' % i for i in range(16))  # 32-character names
    out = run('Game.exe', '64', 'auto', many, '?', 'auto', '0', '0', 'generic', 'game', '0', '0', '0', 'none', '06.97',
              'BETA-2', '0', '', 'Game', '?', '0', 'PS4', '11000001', 'D:\\Games\\Game.exe', '0')
    snippet, url, short_url, text = out.split('\n', 3)
    assert len(url.encode()) > 858 and len(short_url.encode()) <= 858 and 'dll=' not in short_url, (len(url), len(short_url))
    assert snippet.count(':native,builtin') == 16 and text.count('=native,builtin') == 16
    query, report = console_issue(short_url)
    assert 'dll_overrides' not in report and report['exe'] == 'game.exe'
    # a GOG or Epic game, told by its folder; any other folder is Other
    for folder, source in (('Z:\\orbisdesk\\gog-games\\Diablo\\Diablo.exe', 'gog'),
                           ('Z:\\orbisdesk\\Epic-Games\\Hades\\x64\\Hades.exe', 'epic'), ('D:\\Games\\MDK\\MDK.exe', 'other')):
        out = run('MDK.exe', '32', 'auto', '', 'default', '30', '0', '0', 'generic', 'game', '0', '0', '0', 'none', '06.97',
                  'BETA-2', '0', '', 'Game', '?', '0', 'PS4', '9000001', folder, '0')
        query, report = console_issue(out.split('\n', 3)[1])
        assert report['source'] == source and report['status'] == 'works' and 'sx' not in query, (folder, query)
        assert report['console'] == {'model': 'ps4', 'firmware': '9.00'} and 'steam_layout_app' not in report['overlay']
    # a 64-bit program without a registry answer: no renderer, no mode, no DLLs; an exe the form refuses is left out
    out = run('Game;64.exe', '64', '', '?', '?', 'auto', '0', '1', 'generic', 'game', '1', '0', '0', 'none', '', '')
    snippet, url, short_url, text = out.split('\n', 3)
    assert snippet == ('odc1;bits=64;fps=auto;fg=0;stretch=1;pad=generic;cursor=game;swapsticks=1;swapbuttons=0;'
                       'rsmouse=0;keys=none'), snippet
    assert 'exe=' not in url and 'Execution mode: not read' in text and 'DLL overrides: not read' in text
    assert 'Renderer: not applicable (64-bit)' in text and 'OrbisDesk version: unknown' in text
    report = cr.build_report(cr.parse_issue_body(issue_body(snippet, Executable='game64.exe')), 10, '2026-12-05')
    assert report['bits'] == '64' and report['overlay']['fps_limit'] == 'auto' and 'dll_overrides' not in report
    for private in ('\\Users\\', '/home/', '@', 'steamid'):
        assert private not in text.replace('https://github.com/', '')
    # a Steam game Big Picture started: its app id and launch mode stand in for the form's empty Steam fields (#173)
    out = run('AssassinsCreedIIGame.exe', '32', 'auto', '', 'default', '30', '1', '0', 'generic', 'game', '0', '0', '0',
              'none', '04.51', 'BETA-1', '33230', 'compat')
    steam_snippet = out.split('\n', 1)[0]
    assert ';mode=auto;app=33230;steam=compat;' in steam_snippet, steam_snippet
    report = cr.build_report(cr.parse_issue_body(issue_body(
        steam_snippet, Executable='AssassinsCreedIIGame.exe', **{'Where the game comes from': 'Steam',
                                                                 'Steam launch mode': '_No response_'})), 11, '2026-12-06')
    assert report['steam_app_id'] == 33230 and report['steam'] == {'launch_mode': 'compat'}, report
    # app 0 (a non-Steam game, or none running) adds neither
    out = run('MDK.exe', '32', 'auto', '', 'default', '30', '1', '0', 'generic', 'game', '0', '0', '0', 'none', '', '',
              '0', 'online')
    assert 'app=' not in out.split('\n', 1)[0] and 'steam=' not in out.split('\n', 1)[0]
    return url


OVERLAY_DRIVER = r'''
#include <assert.h>
#define CONFIG_FILE "overlay.ini"
#define TYPE_FILE "padtype.txt"
#define PADMAP_DIR "padmaps"
#define PADMAP_DEFAULT_DIR "padmaps-default"
#define COMPAT_DIR "compat"
#define STEAM_LAUNCH_DIR "steam-launch"
#define WINE_DLL_ROOT "wine-dlls"
#define WINE_WINDOWS_DIR "wine-windows"
#include <stdio.h>
#include "OVERLAY_SOURCE"
int pw_trace_level=0;
static uint64_t now_us=1000000;
uint64_t sceKernelGetProcessTime(void){return now_us;}
void pw_hw_pad_key(uint32_t vk,int down){}
void pw_hw_pad_set_mouse(int on){}
void pw_hw_cursor_moved(void){}
void pw_cpu_profile_set_active(const struct pw_cpu_profile *p){(void)p;}  /* issue 386: pw_hw_overlay_program */
int pw_hw_overlay_exit_title(int ask){return 0;}
unsigned int pw_wine_vk_presents(void){return 0;}
void pw_hw_pad_profile_reload(const char *exe){}
const char *pw_hw_app_version(void){return "05.73";}
const char *pw_hw_app_release(void){return "ALPHA-2";}
unsigned pw_hw_firmware(void){return 0x11000001;}
static void reply_get(void){char b[128],c[128];pw_hw_overlay_render_poll(b,sizeof(b));assert(!strncmp(b,"get ",4));snprintf(c,sizeof(c),"get 0 0 %s",b+4);pw_hw_overlay_render_result(c);}
static char *slurp(const char *name){static char b[8192];FILE *f=fopen(name,"r");if(!f)return NULL;size_t n=fread(b,1,sizeof(b)-1,f);fclose(f);b[n]=0;return b;}
static void dump_qr(const char *name){FILE *f=fopen(name,"w");assert(f);for(int y=0;y<share_qr.size;y++){for(int x=0;x<share_qr.size;x++)fputc('0'+share_qr.dark[y*share_qr.size+x],f);fputc('\n',f);}fclose(f);
 f=fopen("url.txt","w");fputs(share_url,f);fclose(f);}
static void ppm(const char *path,const struct surface *s){FILE *f=fopen(path,"wb");assert(f);fprintf(f,"P6\n%d %d\n255\n",s->width,s->height);for(int y=0;y<s->height;y++)for(int x=0;x<s->width;x++){uint32_t c=s->pixels[y*s->pitch+x];unsigned char rgb[]={c>>16,c>>8,c};fwrite(rgb,1,3,f);}fclose(f);}
int main(int argc,char **argv){
 char req[260];
 unlink(CONFIG_FILE);unlink(TYPE_FILE);
 init();view=VIEW_PANEL;profile_default_pad=TYPE_GENERIC;
 pw_profiles_note(&profile_history,"MDK.exe",32,0);
 assert(profile_select("MDK.exe"));reply_get();
 /* EXECUTION MODE and DLL OVERRIDES: the request carries the path seen at start; the answer fills the mode slider
  * and the DLL rows (an empty order: no override; "builtin", left by winecfg, is kept as a third choice) */
 pw_hw_overlay_program_path("D:\\Games\\MDK\\MDK.exe");
 pw_hw_overlay_wine_poll(req,sizeof(req));assert(!strcmp(req,"get MDK.exe\tD:\\Games\\MDK\\MDK.exe"));
 pw_hw_overlay_wine_poll(req,sizeof(req));assert(!strcmp(req,"-"));
 pw_hw_overlay_wine_result("get 0 4 custom 0 other.exe\twine\t");assert(!wine_known);  /* not the program asked for */
 pw_hw_overlay_wine_result("get 0 4 custom 0 MDK.exe\twine,ddraw\tddraw=;dinput=builtin");
 assert(wine_known && wine_mode==4 && wine_preset_count==3 && wine_preset==2 && !strcmp(wine_presets[2],"custom"));
 assert(dll_count==2 && !strcmp(dll_rows[0].name,"ddraw") && !dll_rows[0].saved[0] && !strcmp(dll_rows[1].saved,"builtin"));
 {char v[96];lang=LANG_EN;dll_summary(v,sizeof(v),400);assert(!strcmp(v,"CUSTOM"));}  /* nothing native */
 /* SYSTEM: EXECUTION MODE, DLL OVERRIDES, SNAP TO DIALOG BUTTON, PS4 PRO MODE, SHARE SETTINGS, then LANGUAGE at the foot; EXIT
  * alone. 05.86: STEAM BIG PICTURE only in STEAM */
 assert(section_items[SEC_SYSTEM][0]==IT_EXECMODE && section_items[SEC_SYSTEM][1]==IT_CPUPROFILE && section_items[SEC_SYSTEM][2]==IT_DLLPRESET);
 assert(section_items[SEC_SYSTEM][3]==IT_SNAP && section_items[SEC_SYSTEM][4]==IT_NEO && section_items[SEC_SYSTEM][5]==IT_SHARE &&
        section_items[SEC_SYSTEM][6]==IT_LANG && section_count(SEC_SYSTEM)==7);  /* #215, #354, #314 */
 /* #354: PS4 PRO MODE is locked off until the launcher reports a Pro in Neo mode: X does not change it */
 assert(pw_neo_pro==-1 && !NEO_USABLE);
 view=VIEW_PANEL;focus=FOCUS_ITEMS;section=SEC_SYSTEM;item=4;neo_off=0;
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(!neo_off);
 pw_neo_pro=1;pw_neo_active=1;panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(neo_off);  /* a Pro in Neo mode: off */
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(!neo_off);pw_neo_pro=pw_neo_active=-1;
 assert(section_items[SEC_EXIT][0]==IT_EXIT && section_items[SEC_EXIT][1]<0);
 for(int sec=0;sec<SECTIONS;sec++) for(int i=0;i<SECTION_ITEMS;i++) assert(sec==SEC_STEAM || section_items[sec][i]!=IT_STEAM);
 /* X on DLL OVERRIDES opens its screen and reads the program again */
 view=VIEW_PANEL;focus=FOCUS_ITEMS;section=SEC_SYSTEM;item=2;
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_DLLS && wine_request==WINE_GET && !wine_known);
 dlls_input(0,NAV_DOWN);assert(!dll_cursor);  /* nothing moves before the answer */
 pw_hw_overlay_wine_poll(req,sizeof(req));assert(!strcmp(req,"get MDK.exe\tD:\\Games\\MDK\\MDK.exe"));
 pw_hw_overlay_wine_result("get 0 4 custom 0 MDK.exe\twine,ddraw\tddraw=;dinput=builtin");
 assert(view==VIEW_DLLS && wine_known && dll_count==2 && !dll_dirty() && dll_preset_now()<0);
 /* the preset row: right takes the first preset (WINE: no overrides), right again DDRAW */
 dlls_input(0,NAV_RIGHT);assert(dll_preset_now()==0 && !dll_rows[0].chosen[0] && !dll_rows[1].chosen[0] && dll_dirty());
 dlls_input(0,NAV_RIGHT);assert(dll_preset_now()==1 && !strcmp(dll_rows[0].chosen,"native") && !dll_rows[1].chosen[0]);
 dlls_input(0,NAV_RIGHT);assert(dll_preset_now()==1);  /* the last preset: right stays */
 assert(dll_to_separate());  /* exclusive x86 does not honor ddraw: a save moves it to separate processes */
 /* a DLL row: WINE, NATIVE (native,builtin), then winecfg's own builtin */
 dlls_input(0,NAV_DOWN);dlls_input(0,NAV_DOWN);assert(dll_cursor==2);
 dlls_input(0,NAV_RIGHT);assert(!strcmp(dll_rows[1].chosen,"native,builtin") && dll_preset_now()<0);
 dlls_input(0,NAV_RIGHT);assert(!strcmp(dll_rows[1].chosen,"builtin"));
 dlls_input(0,NAV_RIGHT);assert(!strcmp(dll_rows[1].chosen,"builtin"));
 dlls_input(0,NAV_LEFT);assert(!strcmp(dll_rows[1].chosen,"native,builtin"));
 dlls_input(0,NAV_DOWN);assert(dll_cursor==3 && dll_cursor==dll_add_at());  /* 05.83: + ADD DLL after the rows */
 dlls_input(0,NAV_RIGHT);assert(!strcmp(dll_rows[1].chosen,"native,builtin"));  /* arrows do nothing there */
 dlls_input(0,NAV_DOWN);assert(!dll_cursor);  /* past + ADD DLL: the preset again */
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"dlls-%s.ppm",lang_words[l]);lang=l;dll_cursor=2;draw_dlls(&ps);ppm(f,&ps);}
  lang=LANG_EN;dll_cursor=0;free(px);}
 /* X saves the whole list; the answer brings SYSTEM back with the mode the worker left */
 dlls_input(ORBIS_PAD_BUTTON_CROSS,0);assert(wine_request==WINE_SAVE);
 dlls_input(0,NAV_RIGHT);assert(dll_preset_now()<0);  /* nothing moves while it saves */
 pw_hw_overlay_wine_poll(req,sizeof(req));
 assert(!strcmp(req,"save MDK.exe\tD:\\Games\\MDK\\MDK.exe\tddraw=native;dinput=native,builtin"));
 pw_hw_overlay_wine_result("save 0 2 custom 0 MDK.exe\twine,ddraw\tddraw=native;dinput=native,builtin");
 assert(view==VIEW_PANEL && wine_mode==2 && !wine_request && !dll_dirty() && toast_until_us);
 {char v[96];dll_summary(v,sizeof(v),400);assert(!strcmp(v,"CUSTOM: DDRAW DINPUT"));
  dll_summary(v,sizeof(v),100);assert(!strcmp(v,"CUSTOM"));}  /* too wide: the name alone */
 /* O on the screen drops what was not saved */
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);pw_hw_overlay_wine_poll(req,sizeof(req));
 pw_hw_overlay_wine_result("get 0 2 ddraw 0 MDK.exe\twine,ddraw\tddraw=native;dinput=");
 {char v[96];dll_summary(v,sizeof(v),400);assert(!strcmp(v,"HARDWARE DIRECTDRAW"));}
 dll_cursor=1;dlls_input(0,NAV_LEFT);assert(dll_dirty());
 dlls_input(ORBIS_PAD_BUTTON_CIRCLE,0);assert(view==VIEW_PANEL && !wine_request);
 wine_mode_choice=0;wine_choose(IT_EXECMODE);
 pw_hw_overlay_wine_poll(req,sizeof(req));assert(!strcmp(req,"mode 0 MDK.exe\tD:\\Games\\MDK\\MDK.exe"));
 pw_hw_overlay_wine_result("mode 13 2 ddraw 0 MDK.exe\twine,ddraw\tddraw=native;dinput=");
 assert(wine_mode==2 && !wine_request);  /* refused */
 /* 05.82: a program with only WINE DEFAULTS and no DLL rows has nothing to change: no arrows, O: BACK alone */
 view=VIEW_PANEL;focus=FOCUS_ITEMS;section=SEC_SYSTEM;item=2;
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);pw_hw_overlay_wine_poll(req,sizeof(req));
 pw_hw_overlay_wine_result("get 0 0 wine 0 MDK.exe\twine\t\tdinput8,xinput1_3");
 assert(view==VIEW_DLLS && !dll_count && dll_offered()==1 && dll_preset_now()==0 && dll_suggest_count==2);
 dlls_input(0,NAV_RIGHT);dlls_input(0,NAV_LEFT);assert(dll_preset_now()==0 && !dll_dirty());
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  lang=LANG_EN;draw_dlls(&ps);ppm("dlls-wine-only.ppm",&ps);free(px);}
 /* 05.83: + ADD DLL: a suggestion, then a typed name; each enters as NATIVE and X saves the list. 05.84: after the
  * program's suggestions, Wine's builtin DLLs and the system's, filtered as winecfg (no wine*, no 16-bit, none of its
  * builtin-only list, not d3d8/d3d9), once each */
 {static const char *const dirs[]={"wine-dlls","wine-dlls/x86_64-windows","wine-dlls/i386-windows","wine-windows",
                                   "wine-windows/system32","wine-windows/syswow64"};
  static const char *const files[]={"wine-dlls/x86_64-windows/xinput1_4.dll","wine-dlls/x86_64-windows/winevulkan.dll",
   "wine-dlls/x86_64-windows/ntdll.dll","wine-dlls/x86_64-windows/d3d9.dll","wine-windows/system32/d3dx9_43.dll",
   "wine-windows/system32/kernel32.dll","wine-windows/system32/mmsystem16.dll","wine-windows/system32/XInput1_3.dll",
   "wine-windows/system32/notes.txt","wine-dlls/i386-windows/xinput1_4.dll","wine-windows/syswow64/d3dx9_43.dll",
   "wine-windows/syswow64/XInput1_3.dll"};
  for(unsigned i=0;i<sizeof(dirs)/sizeof(dirs[0]);i++) mkdir(dirs[i],0777);
  for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);i++) fclose(fopen(files[i],"w"));}
 dlls_input(0,NAV_DOWN);assert(dll_cursor==1 && dll_cursor==dll_add_at());
 dlls_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_DLL_ADD && dll_add_entries(NULL)==4 && !wine_request);
 assert(dll_catalog_count==3 && !strcmp(dll_catalog[0],"d3dx9_43") && !strcmp(dll_catalog[1],"xinput1_3"));
 assert(!strcmp(dll_entries[0],"dinput8") && !strcmp(dll_entries[1],"xinput1_3") && !strcmp(dll_entries[2],"d3dx9_43") &&
        !strcmp(dll_entries[3],"xinput1_4"));
 dll_add_input(0,NAV_RIGHT);assert(dll_add_row==4);dll_add_input(0,NAV_LEFT);assert(dll_add_row==0);  /* pages */
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"dll-add-%s.ppm",lang_words[l]);lang=l;draw_dlls(&ps);draw_dll_add(&ps);ppm(f,&ps);}
  lang=LANG_EN;free(px);}
 dll_add_input(0,NAV_DOWN);dll_add_input(0,NAV_DOWN);dll_add_input(ORBIS_PAD_BUTTON_CROSS,0);
 assert(view==VIEW_DLLS && dll_count==1 && !strcmp(dll_rows[0].name,"xinput1_3") && !strcmp(dll_rows[0].chosen,"native,builtin"));
 assert(dll_dirty() && dll_cursor==1 && dll_add_at()==2);
 dlls_input(0,NAV_DOWN);dlls_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_DLL_ADD && dll_add_entries(NULL)==3);
 dll_add_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_DLL_NAME && !dll_name[0]);  /* TYPE A NAME... is first */
 dll_name_key(0,"D");dll_name_key(0,"3");dll_name_key(0,"D");dll_name_key(0,"9");dll_name_key(VK_RETURN,"");
 assert(view==VIEW_DLL_NAME && dll_count==1);  /* RENDERER's: refused, the keyboard stays */
 for(int i=0;i<4;i++) dll_name_key(VK_BACK,"");
 /* 05.84: the right arrow at the end completes to the first match (xinput1_3 is a row now) */
 dll_name_key(0,"X");dll_name_key(0,"I");dll_name_key(0,"N");
 {int m=0;assert(!strcmp(dll_name_completion(&m),"xinput1_4") && m==1);}
 dll_name_key(VK_LEFT,"");dll_name_key(VK_RIGHT,"");assert(!strcmp(dll_name,"xin"));  /* not at the end: the caret */
 dll_name_key(VK_RIGHT,"");assert(!strcmp(dll_name,"xinput1_4") && dll_name_caret==9);
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  dll_name[3]=0;dll_name_caret=3;lang=LANG_EN;draw_dlls(&ps);draw_keyboard(&ps);ppm("dll-name-complete.ppm",&ps);free(px);}
 while(dll_name[0]) {dll_name_caret=(int)strlen(dll_name);dll_name_key(VK_BACK,"");}
 {const char *k[]={"D","I","N","P","U","T",".","D","L","L"};for(int i=0;i<10;i++) dll_name_key(0,k[i]);}
 assert(!strcmp(dll_name,"dinput.dll"));
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"dll-name-%s.ppm",lang_words[l]);lang=l;draw_dlls(&ps);draw_keyboard(&ps);ppm(f,&ps);}
  lang=LANG_EN;free(px);}
 dll_name_key(VK_RETURN,"");assert(view==VIEW_DLLS && dll_count==2 && !strcmp(dll_rows[1].name,"dinput") && dll_cursor==2);
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  lang=LANG_EN;draw_dlls(&ps);ppm("dlls-added.ppm",&ps);free(px);}
 dlls_input(ORBIS_PAD_BUTTON_CROSS,0);assert(wine_request==WINE_SAVE);
 pw_hw_overlay_wine_poll(req,sizeof(req));
 assert(!strcmp(req,"save MDK.exe\tD:\\Games\\MDK\\MDK.exe\txinput1_3=native,builtin;dinput=native,builtin"));
 pw_hw_overlay_wine_result("save 0 2 custom 0 MDK.exe\twine\txinput1_3=native,builtin;dinput=native,builtin\t");
 assert(view==VIEW_PANEL && wine_mode==2);
 pw_hw_overlay_wine_result("get 0 2 ddraw 0 MDK.exe\twine,ddraw\tddraw=native;dinput=");  /* not asked for: ignored */
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);pw_hw_overlay_wine_poll(req,sizeof(req));
 pw_hw_overlay_wine_result("get 0 2 ddraw 0 MDK.exe\twine,ddraw\tddraw=native;dinput=");
 dlls_input(ORBIS_PAD_BUTTON_CIRCLE,0);assert(view==VIEW_PANEL && wine_mode==2);
 wine_mode_choice=3;wine_choose(IT_EXECMODE);pw_hw_overlay_wine_poll(req,sizeof(req));
 now_us+=RENDER_ANSWER_US;assert(wine_expire(now_us) && !wine_request && wine_known && wine_mode==2);
 /* issue 216: a known game's preset, the program's own first; picked, it brings the game's mode with the list; TQ's and
  * MDK's have the same DLLs, told apart by the one picked, else the program's own */
 {char tq[512],summary[96];
  pw_profiles_note(&profile_history,"TQ.exe",32,0);
  assert(profile_select("TQ.exe"));reply_get();
  pw_hw_overlay_program_path("D:\\Games\\TQ\\TQ.exe");
  pw_hw_overlay_wine_poll(tq,sizeof(tq));assert(!strcmp(tq,"get TQ.exe\tD:\\Games\\TQ\\TQ.exe"));
  pw_hw_overlay_wine_result("get 0 1 wine 0 TQ.exe\twine,tq,d3d11,mdk\tdxgi=;d3d11=;d3d10core=");
  dlls_open();pw_hw_overlay_wine_poll(tq,sizeof(tq));
  pw_hw_overlay_wine_result("get 0 1 wine 0 TQ.exe\twine,tq,d3d11,mdk\tdxgi=;d3d11=;d3d10core=");
  assert(view==VIEW_DLLS && wine_preset_count==4 && dll_preset_now()==0 && dll_mode_wanted()<0 && !dll_dirty());
  dlls_input(0,NAV_RIGHT);
  assert(dll_preset_now()==1 && !strcmp(dll_rows[0].chosen,"native,builtin") && !dll_rows[1].chosen[0]);
  assert(dll_mode_wanted()==3 && dll_dirty() && !dll_to_separate());  /* exclusive, which honors dxgi */
  if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
   for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"dlls-known-%s.ppm",lang_words[l]);lang=l;draw_dlls(&ps);ppm(f,&ps);}
   lang=LANG_EN;free(px);}
  dlls_input(0,NAV_RIGHT);assert(dll_preset_now()==2 && dll_mode_wanted()<0);
  dlls_input(0,NAV_RIGHT);assert(dll_preset_now()==3 && dll_mode_wanted()==4);  /* MDK's: the same DLLs, translator */
  dlls_input(0,NAV_LEFT);dlls_input(0,NAV_LEFT);dlls_input(0,NAV_LEFT);
  assert(dll_preset_now()==0 && !dll_dirty());
  /* X on PRESET with nothing changed: the list, the known games first, CUSTOM last; the cursor on the current one */
  dlls_input(ORBIS_PAD_BUTTON_CROSS,0);
  assert(view==VIEW_DLL_PRESET && dll_pick_rows()==5 && dll_pick_row==2 && dll_pick_preset(0)==1 && dll_pick_preset(1)==3);
  assert(dll_pick_preset(2)==0 && dll_pick_preset(3)==2 && dll_pick_preset(4)<0 && !wine_request);
  if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
   for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"dll-pick-%s.ppm",lang_words[l]);lang=l;draw_dlls(&ps);draw_dll_pick(&ps);ppm(f,&ps);}
   lang=LANG_EN;free(px);}
  dll_pick_input(0,NAV_DOWN);dll_pick_input(ORBIS_PAD_BUTTON_CIRCLE,0);assert(view==VIEW_DLLS && dll_preset_now()==0);
  dlls_input(ORBIS_PAD_BUTTON_CROSS,0);dll_pick_input(0,NAV_UP);dll_pick_input(0,NAV_UP);
  dll_pick_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_DLLS && dll_preset_now()==1 && dll_mode_wanted()==3);
  /* X saves the list and the mode, which the registry worker writes first */
  dlls_input(ORBIS_PAD_BUTTON_CROSS,0);assert(wine_request==WINE_SAVE);
  pw_hw_overlay_wine_poll(tq,sizeof(tq));
  assert(!strcmp(tq,"save TQ.exe\tD:\\Games\\TQ\\TQ.exe\tdxgi=native,builtin\t3"));
  pw_hw_overlay_wine_result("save 0 3 tq 0 TQ.exe\twine,tq,d3d11,mdk\tdxgi=native,builtin;d3d11=;d3d10core=");
  assert(view==VIEW_PANEL && wine_mode==3 && !strcmp(wine_presets[wine_preset],"tq"));
  dll_summary(summary,sizeof(summary),600);assert(!strcmp(summary,"TITAN QUEST (KNOWN)"));
  /* read again: the program's own known game, not MDK's with the same DLLs; nothing to save */
  assert(dll_preset_now()==1 && dll_mode_wanted()<0 && !dll_dirty());
  /* a list changed by hand is no preset: no mode sent */
  view=VIEW_DLLS;dll_cursor=2;dlls_input(0,NAV_RIGHT);assert(dll_preset_now()<0 && dll_mode_wanted()<0 && dll_dirty());
  dlls_input(ORBIS_PAD_BUTTON_CROSS,0);pw_hw_overlay_wine_poll(tq,sizeof(tq));
  assert(!strcmp(tq,"save TQ.exe\tD:\\Games\\TQ\\TQ.exe\tdxgi=native,builtin;d3d11=native,builtin"));
  pw_hw_overlay_wine_result("save 0 2 custom 0 TQ.exe\twine,tq,d3d11,mdk\tdxgi=native,builtin;d3d11=native,builtin;d3d10core=");
  dll_cursor=0;view=VIEW_PANEL;
  assert(profile_select("MDK.exe"));reply_get();  /* the rest is MDK's again */
  pw_hw_overlay_wine_poll(tq,sizeof(tq));assert(!strncmp(tq,"get MDK.exe\t",12));
  pw_hw_overlay_wine_result("get 0 2 ddraw 0 MDK.exe\twine,ddraw\tddraw=native;dinput=");}
 /* 05.84: STEAM's LAUNCH MODE: nothing without a game Big Picture started; then the modes Big Picture gave, the ones
  * the game cannot use skipped, and the choice kept for Big Picture to take once when the game closes */
 assert(section_items[SEC_STEAM][0]==IT_STEAMMODE && section_items[SEC_STEAM][1]==IT_STEAM && section_items[SEC_STEAM][2]<0);
 char kept_profile[64];snprintf(kept_profile,sizeof(kept_profile),"%s",edit_program);
 snprintf(edit_program,sizeof(edit_program),"AssassinsCreedIIGame.exe");
 view=VIEW_PANEL;focus=FOCUS_ITEMS;section=SEC_STEAM;item=0;reset_choices();
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  lang=LANG_EN;for(int i=0;i<PW*PH;i++)px[i]=0xff303640;draw_panel(&ps,0,0);ppm("panel-steam-none.ppm",&ps);free(px);}
 panel_input(0,NAV_RIGHT);assert(!steam_app && focus==FOCUS_ITEMS);  /* no choice: right does nothing */
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(pw_hw_steam_mode_take(33230)<0);
 pw_hw_steam_modes(33230,1,4,1u<<3);snprintf(steam_found_exe,sizeof(steam_found_exe),"AssassinsCreedIIGame.exe");
 reset_choices();assert(steam_app==33230 && steam_tab.live && steam_mode_choice==1);
 /* 05.86: another program in EXE PROFILE (speed2, not of the library) shows no mode of the running game */
 snprintf(edit_program,sizeof(edit_program),"speed2.exe");reset_choices();assert(!steam_tab.app && !steam_mode_choice);
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next<0);
 snprintf(edit_program,sizeof(edit_program),"AssassinsCreedIIGame.exe");reset_choices();assert(steam_tab.live);
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==2);
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==4);  /* COLDCLIENT + STEAMSTUB: not for this game, skipped */
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==4);
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"panel-steam-%s.ppm",lang_words[l]);lang=l;for(int i=0;i<PW*PH;i++)px[i]=0xff303640;draw_panel(&ps,0,0);
   ppm(f,&ps);}
  lang=LANG_EN;free(px);}
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next==4 && toast_until_us);
 assert(pw_hw_steam_mode_take(570)<0 && pw_hw_steam_mode_take(33230)==4 && pw_hw_steam_mode_take(33230)<0);
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next==4);  /* chosen again */
 panel_input(0,NAV_LEFT);panel_input(0,NAV_LEFT);assert(steam_mode_choice==1);
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next<0);  /* back to the mode in effect: nothing kept */
 pw_hw_steam_modes(0,-1,-1,0);assert(!steam_app && pw_hw_steam_mode_take(33230)<0);
 /* 05.84: a game started from its tile or shortcut is found by its program in the file Big Picture keeps beside its
  * launch plan; X's choice goes to <app>.next; Big Picture's own game wins; the program's end forgets it */
 mkdir(STEAM_LAUNCH_DIR,0777);
 {FILE *m=fopen(STEAM_LAUNCH_DIR "/220.modes","w");
  fputs("name=Half-Life 2\ncurrent=0\nrecommended=1\nunavailable=24\nexe=hl2.exe\nexe=hl2launcher.exe\n",m);fclose(m);
  m=fopen(STEAM_LAUNCH_DIR "/400.modes","w");fputs("name=Two\ncurrent=0\nrecommended=0\nunavailable=0\nexe=game.exe\n",m);fclose(m);
  m=fopen(STEAM_LAUNCH_DIR "/401.modes","w");fputs("name=Three\ncurrent=0\nrecommended=0\nunavailable=0\nexe=game.exe\n",m);fclose(m);}
 steam_program("other.exe",1);assert(!steam_app);
 steam_program("game.exe",1);assert(!steam_app);  /* two games with that name: no guess */
 steam_program("HL2.exe",1);assert(steam_app==220 && steam_found && steam_mode_now==0 && steam_mode_off==24 && steam_mode_rec==1);
 snprintf(edit_program,sizeof(edit_program),"HL2.exe");
 reset_choices();section=SEC_STEAM;item=0;focus=FOCUS_ITEMS;view=VIEW_PANEL;assert(steam_tab.live);
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==1);
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==2);
 panel_input(0,NAV_RIGHT);assert(steam_mode_choice==2);  /* compat and online: not for this game */
 panel_input(0,NAV_LEFT);panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next==1);
 {FILE *n=fopen(STEAM_LAUNCH_DIR "/220.next","r");char w[16]={0};assert(n && fgets(w,sizeof(w),n) && !strcmp(w,"api\n"));fclose(n);}
 assert(pw_hw_steam_mode_take(220)==1);  /* (Big Picture takes only its own game's; the file stays for the client) */
 pw_hw_steam_modes(33230,1,4,0);assert(steam_app==33230 && !steam_found);
 steam_program("hl2.exe",1);assert(steam_app==33230);  /* Big Picture's game wins */
 pw_hw_steam_modes(0,-1,-1,0);
 steam_program("hl2launcher.exe",1);assert(steam_app==220 && steam_mode_next==1);  /* the kept choice read back */
 snprintf(edit_program,sizeof(edit_program),"hl2launcher.exe");reset_choices();assert(steam_tab.live && steam_tab.next==1);
 panel_input(0,NAV_LEFT);panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_mode_next<0);
 {FILE *n=fopen(STEAM_LAUNCH_DIR "/220.next","r");assert(!n);}  /* back to the mode in effect: the file goes */
 steam_program("hl2.exe",0);assert(steam_app==220);  /* not the program it was found by */
 steam_program("hl2launcher.exe",0);assert(!steam_app && !steam_found);
 /* 05.86: the game closed (Balatro in Big Picture): its EXE PROFILE still offers its modes, from its file; X keeps the
  * choice in <app>.next for its next start */
 snprintf(edit_program,sizeof(edit_program),"hl2.exe");reset_choices();
 assert(steam_tab.app==220 && !steam_tab.live && steam_tab.now==0 && steam_tab.rec==1 && steam_mode_choice==0);
 if(argc>1){enum {PW=1280,PH=720};uint32_t *px=calloc(PW*PH,sizeof(*px));struct surface ps={px,PW,PW,PH};
  lang=LANG_EN;for(int i=0;i<PW*PH;i++)px[i]=0xff303640;panel_input(0,NAV_RIGHT);draw_panel(&ps,0,0);
  ppm("panel-steam-closed.ppm",&ps);panel_input(0,NAV_LEFT);free(px);}
 panel_input(0,NAV_RIGHT);panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_tab.next==1 && steam_mode_next<0 && !steam_app);
 {FILE *n=fopen(STEAM_LAUNCH_DIR "/220.next","r");char w[16]={0};assert(n && fgets(w,sizeof(w),n) && !strcmp(w,"api\n"));fclose(n);}
 reset_choices();assert(steam_tab.next==1 && steam_mode_choice==1);  /* read back */
 panel_input(0,NAV_LEFT);panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(steam_tab.next<0);
 {FILE *n=fopen(STEAM_LAUNCH_DIR "/220.next","r");assert(!n);}
 snprintf(edit_program,sizeof(edit_program),"%s",kept_profile);
 section=SEC_SYSTEM;
 reset_choices();
 fps_choice=2;fps_choose();framegen_toggle();type_choice=TYPE_X360;pad_choose();profile_store(IT_SWAPBUTTONS,1);
 mkdir(PADMAP_DIR,0777);FILE *keys=fopen(PADMAP_DIR "/MDK.exe.ini","w");fputs("cross = space\n",keys);fclose(keys);
 /* SYSTEM's sixth item opens the screen and asks the registry worker once */
 enum {W=1280,H=720};uint32_t *pixels=calloc(W*H,sizeof(*pixels));struct surface s={pixels,W,W,H};
 focus=FOCUS_ITEMS;section=SEC_SYSTEM;item=5;assert(section_items[SEC_SYSTEM][5]==IT_SHARE);
 if(argc>1)for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"panel-system-%s.ppm",lang_words[l]);lang=l;for(int i=0;i<W*H;i++)pixels[i]=0xff303640;draw_panel(&s,0,0);ppm(f,&s);}
 /* LANGUAGE at SYSTEM's foot: the slider's codes, one per language, and the pending language's full name */
 assert(section_items[SEC_SYSTEM][6]==IT_LANG);
 {const char *names[8]={0};choice_names(IT_LANG,names);
  for(int l=0;l<LANGS;l++){char code[3]={(char)(lang_words[l][0]-32),(char)(lang_words[l][1]-32),0};
   assert(!strcmp(names[l],code) && !strcmp(choice_value(IT_LANG,l),lang_names[l]));}}
 if(argc>1)for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"panel-lang-%s.ppm",lang_words[l]);lang=l;lang_choice=l;item=6;
  for(int i=0;i<W*H;i++)pixels[i]=0xff303640;draw_panel(&s,0,0);ppm(f,&s);}
 lang=lang_choice=LANG_EN;item=5;
 panel_input(ORBIS_PAD_BUTTON_CROSS,0);assert(view==VIEW_SHARE && share_state==SHARE_WAITING);
 pw_hw_overlay_share_poll(req,sizeof(req));assert(!strcmp(req,"get MDK.exe"));
 pw_hw_overlay_share_poll(req,sizeof(req));assert(!strcmp(req,"-"));
 pw_hw_overlay_share_result("0 translator 0 other.exe\tdxgi:native");assert(share_state==SHARE_WAITING);
 pw_hw_overlay_share_result("0 translator 0 MDK.exe\tdxgi:native, builtin|d3d9:builtin");
 assert(share_state==SHARE_READY && share_answered && share_saved && share_qr_ok && share_qr_of_url);
 char *text=slurp(COMPAT_DIR "/MDK.exe.txt");assert(text);
 assert(strstr(text,"Execution mode: translator\r\n") && strstr(text,"DLL overrides: dxgi=native,builtin d3d9=builtin\r\n"));
 assert(strstr(text,"FPS limit: 60\r\n") && strstr(text,"Frame generation: on\r\n") && strstr(text,"Controller: x360\r\n"));
 assert(strstr(text,"Swap A/B and X/Y: on\r\n") && strstr(text,"Key mapping: custom\r\n") && strstr(text,"Renderer: default\r\n"));
 assert(strstr(text,"OrbisDesk version: 05.73 ALPHA-2\r\n") && strstr(text,share_snippet) && strstr(text,share_url));
 dump_qr("qr-answered.txt");
 if(argc>1){for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"share-%s.ppm",lang_words[l]);lang=l;draw_share(&s);ppm(f,&s);}lang=LANG_EN;}
 /* X reads again; without an answer the screen still shows the overlay's own settings */
 /* left and right choose the result: none, then the form's four; the QR and the file follow at once */
 pw_neo_pro=0;
 share_input(0,NAV_LEFT);assert(share_status==-1);
 share_input(0,NAV_RIGHT);share_input(0,NAV_RIGHT);assert(share_status==1 && strstr(share_url,"&st=Playable%20with%20issues&"));
 text=slurp(COMPAT_DIR "/MDK.exe.txt");assert(strstr(text,"Result: Playable with issues\r\n"));
 for(int i=0;i<5;i++) share_input(0,NAV_RIGHT);
 assert(share_status==3);share_input(0,NAV_LEFT);share_input(0,NAV_LEFT);assert(share_status==1);
 assert(strstr(share_url,"&m=PS4&fw=11.00&") && strstr(share_url,"&src=Other&"));  /* pw_neo_pro 0: a PS4 */
 dump_qr("qr-answered.txt");
 if(argc>1){for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"share-status-%s.ppm",lang_words[l]);lang=l;draw_share(&s);ppm(f,&s);}lang=LANG_EN;}
 share_input(ORBIS_PAD_BUTTON_CROSS,0);assert(share_state==SHARE_WAITING && share_status==1);  /* kept while reading */
 now_us+=RENDER_ANSWER_US-1;assert(!share_expire(now_us));now_us+=1;assert(share_expire(now_us));
 assert(share_state==SHARE_READY && !share_answered && share_saved);
 text=slurp(COMPAT_DIR "/MDK.exe.txt");assert(strstr(text,"Execution mode: not read") && strstr(text,"DLL overrides: not read"));
 assert(!strstr(share_snippet,"mode=") && strstr(share_snippet,"fps=60"));
 if(argc>1){draw_share(&s);ppm("share-timeout.ppm",&s);}
 pw_hw_overlay_share_result("0 auto 0 MDK.exe\t");assert(!share_answered);  /* late: ignored */
 share_input(ORBIS_PAD_BUTTON_CIRCLE,0);assert(view==VIEW_PANEL);
 /* a game Big Picture started: its name and source for its own program only, a Steam game's chosen executable */
 pw_hw_share_game("D:\\SteamLibrary\\steamapps\\common\\MDK\\bin\\MDK.exe","MDK","Steam",1);
 share_open();pw_hw_overlay_share_poll(req,sizeof(req));pw_hw_overlay_share_result("0 auto 0 MDK.exe\t");
 assert(share_status==1 && !strcmp(share.game,"MDK") && !strcmp(share.source,"Steam") && !strcmp(share.launch_exe,"bin\\MDK.exe"));
 assert(strstr(share_url,"&g=MDK&x=MDK.exe&"));
 if(argc>1){for(int l=0;l<LANGS;l++){char f[32];snprintf(f,sizeof(f),"share-game-%s.ppm",lang_words[l]);lang=l;draw_share(&s);ppm(f,&s);}lang=LANG_EN;}
 /* an Epic game on a USB drive: by its folder, no executable of Steam's */
 pw_hw_share_game("E:\\Epic Games\\MDK\\MDK.exe","MDK",NULL,1);
 share_open();pw_hw_overlay_share_poll(req,sizeof(req));pw_hw_overlay_share_result("0 auto 0 MDK.exe\t");
 assert(!strcmp(share.source,"Epic") && !share.launch_exe[0] && strstr(share_url,"&src=Epic&"));
 pw_hw_share_game(NULL,NULL,NULL,0);view=VIEW_PANEL;
 /* a 64-bit profile, and no profile at all */
 pw_profiles_note(&profile_history,"Unity64.exe",64,0);assert(profile_select("Unity64.exe"));reply_get();
 share_open();pw_hw_overlay_share_poll(req,sizeof(req));pw_hw_overlay_share_result("0 exclusive 2 Unity64.exe\t");
 assert(share.bits==64 && !share.render && !strcmp(share.mode,"exclusive") && strstr(share_snippet,"bits=64;mode=exclusive;fps="));
 /* issue 386: an install of a shared launcher has its own overlay settings, its launcher's until it saves one; the
  * settings Wine reads by the EXE's name (DXVK here) stay the launcher's */
 {
  char kept[64];snprintf(kept,sizeof(kept),"%s",edit_program);
  assert(pw_profile_allowed("DOSBox.exe@gog-1207658730") && !pw_profile_allowed("DOSBox.exe@GOG") &&
         !pw_profile_allowed("@gog-1") && !pw_profile_allowed("explorer.exe@x") && !pw_profile_allowed("DOSBox.exe@"));
  snprintf(edit_program,sizeof(edit_program),"DOSBox.exe");
  assert(profile_store(IT_FPS,60) && profile_store(IT_STRETCH,1));
  snprintf(edit_program,sizeof(edit_program),"DOSBox.exe@gog-1207658730");
  assert(profile_value(IT_FPS)==60 && profile_value(IT_STRETCH)==1 && cursor_slot(edit_program,0)<0);
  assert(profile_store(IT_FPS,30) && profile_value(IT_FPS)==30 && profile_value(IT_STRETCH)==1);
  assert(profile_value_of("DOSBox.exe",IT_FPS)==60 && profile_value_of("DOSBox.exe@gog-1207658901",IT_FPS)==60);
  assert(profile_store(IT_DXVK,1) && profile_value_of("DOSBox.exe",IT_DXVK)==1 && profile_value(IT_DXVK)==1);
  const char *config=slurp(CONFIG_FILE);
  assert(strstr(config,"cursor.DOSBox.exe@gog-1207658730=") && strstr(config,"stretch.DOSBox.exe@gog-1207658730=on"));
  assert(strstr(config,"dxvk.DOSBox.exe=") && !strstr(config,"dxvk.DOSBox.exe@"));
  /* the program list names it by the key of the path it started from, and applies its own values */
  pw_hw_overlay_program("Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\DOSBox.exe",1);
  assert(program_count && !strcmp(programs[program_count-1],"DOSBox.exe@gog-1207658730") && fps_limit==30 && stretch_on);
  assert(!strcmp(program_path("DOSBox.exe@gog-1207658730"),"-") || strstr(program_path("DOSBox.exe@gog-1207658730"),"1207658730"));
  pw_hw_overlay_program("Z:\\orbisdesk\\gog-games\\1207658901\\DOSBOX\\DOSBox.exe",1);
  assert(!strcmp(programs[program_count-1],"DOSBox.exe@gog-1207658901") && fps_limit==60);
  pw_hw_overlay_program("Z:\\orbisdesk\\gog-games\\1207658901\\DOSBOX\\DOSBox.exe",0);
  pw_hw_overlay_program("Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\DOSBox.exe",0);
  assert(profile_select("DOSBox.exe@gog-1207658730") && !strcmp(render_program,"DOSBox.exe"));
  reply_get();
  snprintf(edit_program,sizeof(edit_program),"%s",kept);
 }
 view=VIEW_PANEL;edit_program[0]=0;share_open();assert(view==VIEW_PANEL && toast_until_us);
 for(int l=0;l<LANGS;l++)for(int i=0;i<STRINGS;i++)assert(strings[l][i]);
 free(pixels);
 puts("PASS: SHARE SETTINGS item, one registry request, answer, wrong-exe and late answers ignored, timeout, text file, QR of the form URL, 64-bit and empty profiles");
 return 0;
}
'''


def test_overlay(d):
    source = r / 'native/hw_overlay.c'
    text = source.read_text()
    inc = d / 'include/orbis'
    inc.mkdir(parents=True, exist_ok=True)
    (inc / 'libkernel.h').write_text('#include <stdint.h>\n#include <sys/types.h>\nuint64_t sceKernelGetProcessTime(void);'
                                     'size_t sceKernelGetDirectMemorySize(void);int sceKernelAvailableDirectMemorySize(void);\n')
    buttons = sorted(set(re.findall(r'ORBIS_PAD_BUTTON_\w+', text)))
    (inc / 'Pad.h').write_text('typedef struct {unsigned buttons;int connected;struct {unsigned char x,y;} leftStick,'
                               'rightStick;struct {unsigned char l2,r2;} analogButtons;unsigned char unrelated[32];} '
                               'OrbisPadData;\n' + ''.join('#define %s (1u<<%d)\n' % (n, i) for i, n in enumerate(buttons)))
    code = OVERLAY_DRIVER.replace('OVERLAY_SOURCE', str(source))
    (d / 'overlay.c').write_text(code)
    subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-ffunction-sections', '-fdata-sections',
                    '-fsanitize=address,undefined', '-no-pie', '-Wl,--gc-sections', '-I' + str(d / 'include'),
                    '-I' + str(r / 'native'), '-I' + str(r / 'platform/ps4'), str(d / 'overlay.c'), '-lpthread',
                    '-o', str(d / 'overlay')], check=True)
    work = d / 'run'
    work.mkdir()
    out = subprocess.run([str(d / "overlay")] + (["preview"] if args.preview_dir else []), cwd=work, check=False,
                         timeout=60, capture_output=True, text=True)
    if out.returncode: raise SystemExit(out.stderr[-3000:])
    print(out.stdout.strip().split('\n')[-1])
    url = (work / 'url.txt').read_text()
    got, version, level, _ = qr_reader.read(matrix((work / 'qr-answered.txt').read_text()))
    assert got.decode() == url and level in 'LM', (version, level)
    query, report = console_issue(url, Game='MDK')
    assert report['status'] == 'playable-issues' and report['console'] == {'model': 'ps4', 'firmware': '11.00'}
    assert report['execution_mode'] == 'translator' and report['dll_overrides'] == {'dxgi': 'native,builtin', 'd3d9': 'builtin'}
    assert report['overlay']['fps_limit'] == '60' and report['overlay']['controller'] == 'x360'
    if args.preview_dir:
        args.preview_dir.mkdir(parents=True, exist_ok=True)
        for image in work.glob('*.ppm'):
            (args.preview_dir / image.name).write_bytes(image.read_bytes())
    return version


with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    test_qr(d)
    print('ok qr: versions 1-20, levels M and L, read back with the independent reader and its RS syndromes')
    url = test_share(d)
    print('ok share: snippet accepted by compat_report.py, form field ids, text file, %d-character URL' % len(url))
    version = test_overlay(d)
    print('ok overlay: the console form URL in a version %d QR, read back' % version)
