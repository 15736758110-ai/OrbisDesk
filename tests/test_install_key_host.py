#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Issue 386: native/hw_install_key.h, one name per install for launchers many games share (DOSBox.exe), in C and C++."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
code = r'''#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hw_install_key.h"
static const char *key(const char *path,int per_install){
 static char out[HW_INSTALL_KEY_MAX];
 assert(hw_install_key(path,out,sizeof(out))==per_install);
 return out;
}
int main(void){
 /* GOG: the product id; Epic, internal and USB: the game's folder */
 assert(!strcmp(key("Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\DOSBox.exe",1),"DOSBox.exe@gog-1207658730"));
 assert(!strcmp(key("z:/OrbisDesk/GOG-Games/1207658901/dosbox/dosbox.exe",1),"dosbox.exe@gog-1207658901"));
 assert(!strcmp(key("Z:\\orbisdesk\\epic-games\\Godzilla Voxel Wars\\DOSBox.exe",1),"DOSBox.exe@epic-godzilla_voxel_wars"));
 assert(!strcmp(key("E:\\Epic Games\\SomeGame\\bin\\scummvm.exe",1),"scummvm.exe@epic-somegame"));
 /* anything else: a hash of the game folder, the launcher's own subfolder skipped; another folder, another key */
 char a[HW_INSTALL_KEY_MAX],b[HW_INSTALL_KEY_MAX],c[HW_INSTALL_KEY_MAX];
 assert(hw_install_key("D:\\Games\\Doom\\DOSBOX\\DOSBox.exe",a,sizeof(a)) && hw_install_key("d:\\games\\doom\\dosbox.exe",b,sizeof(b)));
 assert(!strcmp(a+strlen("DOSBox.exe@"),b+strlen("dosbox.exe@")) && strlen(a)==strlen("DOSBox.exe@")+8);
 assert(hw_install_key("D:\\Games\\Heretic\\DOSBOX\\DOSBox.exe",c,sizeof(c)) && strcmp(a,c));
 /* a GOG folder name with odd characters stays a file name */
 assert(!strcmp(key("Z:\\orbisdesk\\gog-games\\a b:c\\DOSBox.exe",1),"DOSBox.exe@gog-a_b_c"));
 /* every other program, and a bare name, keeps its EXE name */
 assert(!strcmp(key("C:\\Games\\Oblivion\\Oblivion.exe",0),"Oblivion.exe"));
 assert(!strcmp(key("DOSBox.exe",0),"DOSBox.exe"));
 assert(!strcmp(key("Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\GOGDOSConfig.exe",0),"GOGDOSConfig.exe"));
 /* too small an output: the EXE name, not a cut key */
 char small[16];
 assert(!hw_install_key("Z:\\orbisdesk\\gog-games\\1207658730\\DOSBOX\\DOSBox.exe",small,sizeof(small)) && !strcmp(small,"DOSBox.exe"));
 /* a key's launcher */
 char shared[HW_INSTALL_KEY_MAX];
 assert(hw_install_shared_of("DOSBox.exe@gog-1207658730",shared,sizeof(shared)) && !strcmp(shared,"DOSBox.exe"));
 assert(!hw_install_shared_of("Oblivion.exe",shared,sizeof(shared)) && !hw_install_shared_of("@x",shared,sizeof(shared)));
 puts("ok");
 return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    for compiler, suffix, std in (("cc", "c", "-std=gnu11"), ("c++", "cpp", "-std=c++17")):
        source = Path(tmp) / f"check.{suffix}"
        binary = Path(tmp) / f"check_{suffix}"
        source.write_text(code)
        subprocess.run([compiler, std, "-Wall", "-Wextra", "-Werror", "-O2", "-fsanitize=address,undefined",
                        f"-I{root / 'native'}", str(source), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
        assert result.returncode == 0 and result.stdout.strip() == "ok", (compiler, result)
print("PASS: install keys for GOG, Epic (internal and USB) and other folders, launcher subfolders, plain programs, in C and C++")
