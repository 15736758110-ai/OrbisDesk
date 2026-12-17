#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the production pad-profile loader without the PS4 SDK."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "native/hw_pad.c").read_text()


def declaration(prefix):
    start = source.index(prefix)
    return source[start:source.index("};", start) + 2]


def function(name):
    match = re.search(r"^(?:static )?(?:void |uint32_t |int |FILE \*)" + name + r"\([^;]*?\)\n\{", source, re.M)
    assert match, name
    start = match.start()
    at = source.index("{", start)
    depth = 1
    at += 1
    while depth:
        depth += (source[at] == "{") - (source[at] == "}")
        at += 1
    return source[start:at]


with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    c_directory = str(directory).replace("\\", "\\\\").replace('"', '\\"')
    pad_buttons = sorted(set(re.findall(r"ORBIS_PAD_BUTTON_\w+", source)))
    code = r'''#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "'''+str(root / 'native/hw_winpath.h')+'''"
#include "'''+str(root / 'native/hw_install_key.h')+'''"
enum {VK_BACK=0x08,VK_TAB=0x09,VK_RETURN=0x0d,VK_SHIFT=0x10,VK_CONTROL=0x11,VK_MENU=0x12,
      VK_ESCAPE=0x1b,VK_SPACE=0x20,VK_LEFT=0x25,VK_UP=0x26,VK_RIGHT=0x27,VK_DOWN=0x28};
enum {STICK_UP=1,STICK_DOWN=2,STICK_LEFT=4,STICK_RIGHT=8,RSTICK_UP=16,RSTICK_DOWN=32,RSTICK_LEFT=64,RSTICK_RIGHT=128,
      STICK_THRESHOLD=64,PROFILE_KEYS=32};
enum {PROFILE_MOUSE_LEFT=0x100,PROFILE_MOUSE_RIGHT,PROFILE_MOUSE_MIDDLE,PROFILE_WHEEL_UP,PROFILE_WHEEL_DOWN,PROFILE_TARGETS};
struct {uint32_t button,stick,vk;} profile_keys[PROFILE_KEYS];
unsigned profile_count;
uint32_t profile_buttons,profile_sticks,profile_sticks_named;
int profile_active,profile_stick_mouse,profile_touchpad,rstick_mouse,rstick_speed=900,rstick_deadzone=24;
char profile_name[96];
char title_program[64];
'''+''.join(f"#define {name} (1u<<{i})\n" for i,name in enumerate(pad_buttons))+declaration('static const struct {const char *name;uint32_t button,stick;} profile_sources[]=')+r'''
'''+function('profile_vk')+function('padmap_from_folder').replace('"/data/wine-prefix/drive_c/orbis/padmaps"',f'"{c_directory}"')+function('xinput_game_mark').replace('XINPUT_GAME_DIR',f'"{c_directory}/layouts"')+function('padmap_open').replace('"/data/wine-prefix/drive_c/orbis/padmaps/%s.ini"',f'"{c_directory}/%s.ini"')+function('pw_hw_pad_profile')+r'''
static void reset_profile(void) {
 memset(profile_keys,0,sizeof(profile_keys));profile_count=0;profile_active=0;profile_stick_mouse=0;
 profile_touchpad=0;rstick_mouse=0;rstick_speed=900;rstick_deadzone=24;profile_name[0]=0;
}
static void write_profile(const char *contents) {
 FILE *f=fopen("PROFILE_PATH","w");assert(f);fputs(contents,f);fclose(f);
}
static void write_named(const char *name,const char *contents) {
 char path[512];snprintf(path,sizeof(path),"PROFILE_DIR/%s.ini",name);
 FILE *f=fopen(path,"w");assert(f);fputs(contents,f);fclose(f);
}
int main(void) {
 write_profile("cross = space\n");
 pw_hw_pad_profile("Z:\\Games\\sample.exe");
 assert(profile_count==5 && profile_keys[0].vk==VK_SPACE);
 const uint32_t directions[]={STICK_UP,STICK_DOWN,STICK_LEFT,STICK_RIGHT};
 const uint32_t wasd[]={'W','S','A','D'};
 for(unsigned i=0;i<4;i++) assert(profile_keys[i+1].stick==directions[i] && profile_keys[i+1].vk==wasd[i]);
 assert(profile_active && !profile_stick_mouse && !strcmp(profile_name,"sample.exe"));
 /* the program the launcher runs, for the XInput game mark; a reload by name leaves it */
 assert(!strcmp(title_program,"sample.exe"));
 /* 06.21: the WASD defaults are not named directions, which game mode (XInput) leaves to the game */
 assert(profile_sticks==(STICK_UP|STICK_DOWN|STICK_LEFT|STICK_RIGHT) && !profile_sticks_named);

 reset_profile();write_profile("cross = space\nstick_up = up\nstick_left = q\n");
 pw_hw_pad_profile("sample.exe");
 assert(profile_count==5 && profile_keys[1].stick==STICK_UP && profile_keys[1].vk==VK_UP);
 assert(profile_keys[2].stick==STICK_LEFT && profile_keys[2].vk=='Q');
 assert(profile_keys[3].stick==STICK_DOWN && profile_keys[3].vk=='S');
 assert(profile_keys[4].stick==STICK_RIGHT && profile_keys[4].vk=='D');
 assert(profile_sticks_named==(STICK_UP|STICK_LEFT));

 reset_profile();write_profile("cross = space\nstick = mouse\n");
 pw_hw_pad_profile("sample.exe");
 assert(profile_count==1 && profile_stick_mouse && profile_active);
 assert(profile_buttons==ORBIS_PAD_BUTTON_CROSS);

 /* 05.23: the mapped buttons (GTA III's OPTIONS = escape), which games then read released; stick defaults add none */
 reset_profile();write_profile("options = escape\nl2 = e\nstick_up = up\n");
 pw_hw_pad_profile("sample.exe");
 assert(profile_buttons==(ORBIS_PAD_BUTTON_OPTIONS|ORBIS_PAD_BUTTON_L2) && profile_keys[0].vk==VK_ESCAPE);
 reset_profile();write_profile("rstick = mouse\n");
 pw_hw_pad_profile("sample.exe");
 assert(!profile_buttons && !profile_active && rstick_mouse);
 assert(!strcmp(title_program,"sample.exe"));
 /* punctuation keys by name and by their character, US layout codes as the USB keyboard's (Duke Nukem 3D's ,.[]) */
 const char *names[]={"grave","minus","equals","bracket_left","bracket_right","backslash","semicolon","quote","comma","period","slash"};
 const char *chars[]={"`","-","=","[","]","\\",";","'",",",".","/"};
 const uint32_t codes[]={0xc0,0xbd,0xbb,0xdb,0xdd,0xdc,0xba,0xde,0xbc,0xbe,0xbf};
 for(unsigned i=0;i<11;i++) assert(profile_vk(names[i])==codes[i] && profile_vk(chars[i])==codes[i]);
 assert(profile_vk("lctrl")==0xa2 && profile_vk("rctrl")==0xa3 && profile_vk("ralt")==0xa5 && profile_vk("ctrl")==VK_CONTROL);
 assert(profile_vk("capslock")==0x14 && profile_vk("SEMICOLON")==0xba && !profile_vk("~") && !profile_vk("dash"));
 reset_profile();write_profile("l1 = bracket_left\nr1 = ]\nstick_left = comma\n");
 pw_hw_pad_profile("sample.exe");
 assert(profile_count==6 && profile_keys[0].vk==0xdb && profile_keys[1].vk==0xdd && profile_keys[2].vk==0xbc);
 /* issue 386: an install of a shared launcher reads the launcher's map until it has its own */
 reset_profile();write_named("DOSBox.exe","options = escape\n");
 pw_hw_pad_profile("DOSBox.exe@gog-1207658730");
 assert(profile_active && profile_keys[0].vk==VK_ESCAPE && !strcmp(profile_name,"DOSBox.exe@gog-1207658730"));
 reset_profile();write_named("DOSBox.exe@gog-1207658730","options = space\n");
 pw_hw_pad_profile("DOSBox.exe@gog-1207658730");
 assert(profile_keys[0].vk==VK_SPACE);
 reset_profile();pw_hw_pad_profile("DOSBox.exe@gog-1207658901");
 assert(profile_keys[0].vk==VK_ESCAPE);
 /* an install's map with no keys is its own: the launcher's does not apply */
 reset_profile();write_named("DOSBox.exe@gog-1207658730","; no keys\n");
 pw_hw_pad_profile("DOSBox.exe@gog-1207658730");
 assert(!profile_active && !profile_count);

 /* Steam layouts skip XInput games: <exe, lower case>.xinput, written once, the folder made when missing */
 struct stat st;
 assert(xinput_game_mark("TQ.exe")==1 && !stat("LAYOUT_DIR/tq.exe.xinput",&st));
 FILE *mark=fopen("LAYOUT_DIR/tq.exe.xinput","r");char text[32]={0};
 assert(mark && fgets(text,sizeof(text),mark) && !strcmp(text,"odxinput 1\n"));fclose(mark);
 assert(xinput_game_mark("tq.EXE")==0);
 assert(xinput_game_mark("")==-1 && xinput_game_mark(NULL)==-1 && xinput_game_mark("a/b.exe")==-1);
 puts("PASS: production profile loader assigns WASD defaults, honors explicit directions, preserves stick=mouse and lists mapped buttons and named stick directions; punctuation keys; marks XInput games for the Steam layouts");
 return 0;
}
'''.replace('PROFILE_PATH',str(directory / 'sample.exe.ini')).replace('LAYOUT_DIR',str(directory / 'layouts')).replace('PROFILE_DIR',str(directory))
    c_file = directory / "check.c"
    c_file.write_text(code)
    binary = directory / "check"
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", str(c_file), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=10)
