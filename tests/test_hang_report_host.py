#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Issue 284: the freeze report's reading of kernel thread records (native/hw_hang.h) on records made here, laid out
as the PS4's 1096-byte kinfo_proc is assumed to be (FreeBSD 9's, 8 bytes longer before the thread name)."""
from pathlib import Path
import os,subprocess
r=Path(__file__).resolve().parents[1]
work=Path(os.environ.get('TMPDIR') or r/'build')/'test-hang-report';work.mkdir(parents=True,exist_ok=True)
code=f'#include "{r/"native/hw_hang.h"}"\n'+r'''
#include <assert.h>
#include <stdlib.h>
enum {SIZE=1096,PID=72,NAME=402,TID=608};
static void put(unsigned char *rec,int pid,int tid,const char *name,int stat,const char *wmesg,uint64_t runtime_us,int flag,const char *lock)
{
    memset(rec,0,SIZE);int32_t v=SIZE;memcpy(rec,&v,4);v=pid;memcpy(rec+PID,&v,4);v=tid;memcpy(rec+TID,&v,4);
    strcpy((char *)rec+NAME,name);rec[NAME-6]=(unsigned char)stat;strcpy((char *)rec+NAME+17,wmesg);
    memcpy(rec+NAME-66,&runtime_us,8);v=flag;memcpy(rec+NAME-18,&v,4);strcpy((char *)rec+NAME+44,lock);
}
int main(void)
{
    unsigned char *before=calloc(5,SIZE),*now=calloc(5,SIZE);
    put(before+0*SIZE,1,100,"init",3,"wait",5000000,0,"");
    put(before+1*SIZE,77,501,"pwhang",2,"",1000,0,"");
    put(before+2*SIZE,77,502,"present",3,"umtxn",2000000,0,"");
    put(before+3*SIZE,77,503,"worker",7,"",3000000,HANG_KI_LOCKBLOCK,"vm map");
    put(now+0*SIZE,1,100,"init",3,"wait",5000000,0,"");
    put(now+1*SIZE,77,501,"pwhang",2,"",2000,0,"");
    put(now+2*SIZE,77,502,"present",3,"umtxn",2000000,0,"");
    put(now+3*SIZE,77,503,"worker",7,"",3900000,HANG_KI_LOCKBLOCK,"vm map");
    put(now+4*SIZE,77,504,"",2,"",10,0,"");
    struct hang_layout l;
    assert(hang_record_size(now,5*SIZE)==SIZE);
    assert(!hang_calibrate(&l,now,5*SIZE,77,999,"pwhang"));          /* not its tid */
    assert(hang_calibrate(&l,now,5*SIZE,77,501,"pwhang"));
    assert(l.size==SIZE && l.pid==PID && l.tid==TID && l.tdname==NAME && l.ok);
    char text[4096];
    struct hang_role roles[]={{502,"screen"},{501,"report"}};
    int n=hang_threads(text,sizeof(text),&l,now,5*SIZE,before,4*SIZE,77,roles,2);
    fputs(text,stdout);
    assert(n==4);
    assert(strstr(text,"tid=502 name=present state=sleep wait=umtxn cpu_ms=0 total_s=2 <- screen\n"));
    assert(strstr(text,"tid=503 name=worker state=lock wait=- lock=vm map cpu_ms=900 total_s=3\n"));
    assert(strstr(text,"tid=504 name=- state=run wait=- cpu_ms=- total_s=0\n"));  /* new since: no cpu */
    assert(!strstr(text,"init"));
    /* a buffer too small: cut, terminated */
    char small[40];hang_threads(small,sizeof(small),&l,now,5*SIZE,NULL,0,77,roles,2);assert(strlen(small)<sizeof(small));
    /* the own record not running: unchecked */
    now[SIZE+NAME-6]=3;assert(hang_calibrate(&l,now,5*SIZE,77,501,"pwhang") && !l.ok);
    /* not a kinfo_proc */
    int32_t bad=12;memcpy(now,&bad,4);assert(!hang_record_size(now,5*SIZE));
    puts("ok");return 0;
}
'''
(work/'t.c').write_text(code)
subprocess.run(['cc','-Wall','-Wextra','-Werror','-o',str(work/'t'),str(work/'t.c')],check=True)
out=subprocess.run([str(work/'t')],check=True,capture_output=True,text=True).stdout
print(out,end='');assert out.endswith('ok\n')
