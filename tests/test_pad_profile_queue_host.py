#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The pad's guest profile requests (native/hw_pad.c) on the host: a queue applied in order. 06.99: with one slot, a
launcher's exit (GOG's steam-open.exe --play) replaced the load its game (DOSBox.exe) had just asked for (run-0584)."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "native/hw_pad.c").read_text()


def between(start, end):
    a = source.index(start)
    return source[a:source.index(end, a)]


def function(name):
    match = re.search(r"^static (?:void |FILE \*)" + name + r"\([^;]*?\)\n\{", source, re.M)
    assert match, name
    at = source.index("{", match.start()) + 1
    depth = 1
    while depth:
        depth += (source[at] == "{") - (source[at] == "}")
        at += 1
    return source[match.start():at]


with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    queue = between("static pthread_mutex_t profile_request_lock", "/* 04.36: the overlay's KEY MAPPING")
    padmaps = ('"/data/wine-prefix/drive_c/orbis/padmaps/%s.ini"', '"' + str(directory) + '/%s.ini"')
    apply_one = function("profile_apply_one").replace(*padmaps)
    # issue 386 (#388): the map's file is looked up by padmap_open, when the source has it
    if "static FILE *padmap_open(" in source:
        apply_one = '\n#include "' + str(root / "native/hw_install_key.h") + '"\n' + \
            function("padmap_open").replace(*padmaps) + apply_one
    code = r'''#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
static char profile_name[96];
static char applied[16][96];static int applied_count,resets;
static void profile_reset(uint32_t *previous){(void)previous;profile_name[0]=0;resets++;}
static void profile_restore_caps(void){}
static void pw_hw_pad_profile(const char *exe){snprintf(profile_name,sizeof(profile_name),"%s",exe);
 snprintf(applied[applied_count++],96,"%s",exe);}
''' + queue + "static void profile_apply_one(uint32_t *previous,const char *name,int kind);\n" + \
        function("profile_apply_request") + apply_one + r'''
static void request(const char *name,int kind){pthread_mutex_lock(&profile_request_lock);profile_request_add(name,kind);
 pthread_mutex_unlock(&profile_request_lock);}
int main(void){
 uint32_t previous=0;
 FILE *f=fopen("DIR/DOSBox.exe.ini","w");assert(f);fputs("options = escape\n",f);fclose(f);
 /* run-0584: the launcher's start (no map), DOSBox's start, then the launcher's exit, before the pad thread looks */
 request("steam-open.exe",1);request("DOSBox.exe",1);request("steam-open.exe",2);
 assert(profile_request_count==3);
 profile_apply_request(&previous);
 assert(!profile_request_count && applied_count==1 && !strcmp(profile_name,"DOSBox.exe"));
 /* the game's own exit clears it; another program's exit does not */
 request("other.exe",2);profile_apply_request(&previous);assert(!strcmp(profile_name,"DOSBox.exe"));
 request("DOSBox.exe",2);profile_apply_request(&previous);assert(!profile_name[0]);
 /* a full queue drops the oldest: the latest requests still apply, in order */
 for(int i=0;i<10;i++) request(i%2?"DOSBox.exe":"none.exe",1);
 assert(profile_request_count==PROFILE_REQUESTS);
 applied_count=0;profile_apply_request(&previous);
 assert(applied_count==PROFILE_REQUESTS/2 && !strcmp(profile_name,"DOSBox.exe"));
 /* KEY MAPPING's reload (kind 3) goes through the same queue */
 request("DOSBox.exe",2);request("DOSBox.exe",3);applied_count=0;profile_apply_request(&previous);
 assert(applied_count==1 && !strcmp(profile_name,"DOSBox.exe"));
 puts("PASS: pad profile requests queue in order: a launcher's exit no longer drops its game's load; a full queue keeps the latest");
 return 0;
}
'''.replace("DIR", str(directory))
    c_file = directory / "queue.c"
    c_file.write_text(code)
    binary = directory / "queue"
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", str(c_file),
                    "-lpthread", "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=10)
