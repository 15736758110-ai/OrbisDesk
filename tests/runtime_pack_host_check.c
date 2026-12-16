/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Runtime pack host check: native/hw_install.h's installer against a simulated package (HW_INSTALL_ROOT) whose
 * runtime is one runtime.pack with L lines, as tools/build-wine-hardware.py writes it, and a console
 * (HW_INSTALL_DATA), both temporary folders given by tests/test_runtime_pack_host.py. Starts:
 *   1. a fresh console: every file comes out of the pack by its range, two names of one content from one copy
 *      in the pack, and a file without an L line from its own path in the package, as before the pack;
 *   2. the same build again: nothing is copied;
 *   3. a file the user damaged: copied again from the pack;
 *   4. a pack that ends early: refused (PACKAGE FILE DAMAGED), nothing half-written left, no install record;
 *   5. a pack with wrong bytes at a file's range: refused by its SHA-256 the same way.
 * Host model only: no PS4 file system, no Wine. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HW_BUILD "PACKCHECK"
static void note(const char *format,...) __attribute__((format(printf,1,2)));
static void note(const char *format,...){va_list a;va_start(a,format);vfprintf(stderr,format,a);va_end(a);}
static int pw_trace_on(void){return 1;}
static char *read_whole(const char *path,size_t *size)
{
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    size_t cap=1<<16,got=0;char *data=malloc(cap+1);
    for(size_t n;data&&(n=fread(data+got,1,cap-got,f))>0;){
        got+=n;
        if(got==cap){char *g=realloc(data,cap*2+1);if(!g){free(data);data=NULL;}else{data=g;cap*=2;}}
    }
    fclose(f);if(!data)return NULL;
    data[got]=0;*size=got;return data;
}
static pthread_mutex_t screen_lock=PTHREAD_MUTEX_INITIALIZER;
static void draw_screen(int percent,const char *state,const char *detail){(void)percent;(void)state;(void)detail;}
static int pw_wine_stat(const char *path,struct stat *st){return stat(path,st);}
static int sceKernelRename(const char *from,const char *to){return rename(from,to);}
static uint64_t sceKernelGetProcessTime(void){return 0;}
#include "hw_install.h"

static int failures;
#define CHECK(c,...) do{if(!(c)){failures++;fprintf(stderr,"FAIL %s:%d: ",__FILE__,__LINE__);fprintf(stderr,__VA_ARGS__);fputc('\n',stderr);}}while(0)

static void put(const char *root,const char *path,const char *data,size_t size)
{
    char full[PATH_MAX];snprintf(full,sizeof(full),"%s/%s",root,path);
    char *slash=strrchr(full,'/');*slash=0;hw_install_mkdirs(full,0777);*slash='/';
    FILE *f=fopen(full,"wb");if(!f||fwrite(data,1,size,f)!=size){perror(full);exit(2);}
    fclose(f);
}
static int same(const char *root,const char *path,const char *data,size_t size)
{
    char full[PATH_MAX];size_t got=0;snprintf(full,sizeof(full),"%s/%s",root,path);
    char *text=read_whole(full,&got);
    int r=text&&got==size&&!memcmp(text,data,size);free(text);return r;
}
static int exists(const char *root,const char *path)
{char full[PATH_MAX];struct stat st;snprintf(full,sizeof(full),"%s/%s",root,path);return !stat(full,&st);}
static void sha_of(const char *data,size_t size,char out[65]){hw_sha256 s;hw_sha_init(&s);hw_sha_update(&s,data,size);hw_sha_hex(&s,out);}

#define MONO "wine-prefix/drive_c/windows/mono/"
int main(void)
{
    /* three contents: a large one (past the copy buffer, so a range spans reads), a small one under two names,
     * an empty one; and one file shipped by its own path */
    static char big[(1<<20)+12345],small[777],own[300];
    for(size_t i=0;i<sizeof(big);i++)big[i]=(char)(i*7+3);
    memset(small,'s',sizeof(small));memset(own,'o',sizeof(own));
    const struct {const char *path;const char *data;size_t size;int packed;} files[]={
        {MONO "4.5/System.dll",small,sizeof(small),1},{"wine-prefix/drive_c/windows/system32/big.dll",big,sizeof(big),1},
        {MONO "gac/System/System.dll",small,sizeof(small),1},{"wine-prefix/drive_c/empty.txt","",0,1},
        {"wine-prefix/drive_c/own.txt",own,sizeof(own),0}};
    enum {N=sizeof(files)/sizeof(files[0])};
    /* the pack: each content once, in list order */
    static char pack[sizeof(big)+sizeof(small)+16];size_t pack_size=0;
    char list[8192];int used=snprintf(list,sizeof(list),"ORBISDESK-INSTALL 1\nB PACKCHECK\nH builder\nT 0\nW wine-prefix\n");
    used+=snprintf(list+used,sizeof(list)-used,"D wine-prefix\nD wine-prefix/drive_c\n");
    char shas[N][65];
    for(int i=0;i<N;i++){
        sha_of(files[i].data,files[i].size,shas[i]);
        used+=snprintf(list+used,sizeof(list)-used,"F %s %zu %s\n",shas[i],files[i].size,files[i].path);
    }
    for(int i=0;i<N;i++){
        if(!files[i].packed){put(HW_INSTALL_ROOT,files[i].path,files[i].data,files[i].size);continue;}
        int seen=0;for(int j=0;j<i;j++)seen|=files[j].packed&&!strcmp(shas[j],shas[i]);
        if(seen)continue;
        used+=snprintf(list+used,sizeof(list)-used,"L %s %zu\n",shas[i],pack_size);
        memcpy(pack+pack_size,files[i].data,files[i].size);pack_size+=files[i].size;
    }
    put(HW_INSTALL_ROOT,"install.txt",list,(size_t)used);
    put(HW_INSTALL_ROOT,"runtime.pack",pack,pack_size);
    CHECK(pack_size==sizeof(big)+sizeof(small),"the pack holds each content once (%zu)",pack_size);
    char detail[128]="";
    hw_install_mkdirs(HW_INSTALL_DATA "/orbisdesk",0777);   /* the launcher made it before the installer runs */

    fprintf(stderr,"-- start 1: a fresh console\n");
    CHECK(!hw_install_runtime(detail,sizeof(detail)),"install: %s",detail);
    for(int i=0;i<N;i++)CHECK(same(HW_INSTALL_DATA,files[i].path,files[i].data,files[i].size),"%s installed",files[i].path);
    CHECK(exists(HW_INSTALL_DATA,"orbisdesk/runtime-installed.txt"),"install record written");

    fprintf(stderr,"-- start 2: the same build\n");
    CHECK(!hw_install_runtime(detail,sizeof(detail)),"up to date: %s",detail);

    fprintf(stderr,"-- start 3: a damaged file\n");
    {char bad[sizeof(small)];memcpy(bad,small,sizeof(bad));bad[5]='X';put(HW_INSTALL_DATA,files[2].path,bad,sizeof(bad));}
    CHECK(!unlink(HW_INSTALL_DATA "/orbisdesk/runtime-installed.txt"),"the record goes (a new build)");
    CHECK(!hw_install_runtime(detail,sizeof(detail)),"repair: %s",detail);
    CHECK(same(HW_INSTALL_DATA,files[2].path,small,sizeof(small)),"damaged file copied again from the pack");

    fprintf(stderr,"-- start 4: a pack that ends early\n");
    CHECK(!unlink(HW_INSTALL_DATA "/orbisdesk/runtime-installed.txt"),"record removed");
    CHECK(!unlink(HW_INSTALL_DATA "/wine-prefix/drive_c/windows/system32/big.dll"),"big.dll removed");
    put(HW_INSTALL_ROOT,"runtime.pack",pack,sizeof(small)+1000);
    detail[0]=0;
    CHECK(hw_install_runtime(detail,sizeof(detail))==-1,"short pack refused");
    CHECK(!strcmp(detail,"PACKAGE FILE DAMAGED - REINSTALL"),"detail: %s",detail);
    CHECK(!exists(HW_INSTALL_DATA,"wine-prefix/drive_c/windows/system32/big.dll")&&
          !exists(HW_INSTALL_DATA,"wine-prefix/drive_c/windows/system32/big.dll.pwinstall"),"nothing half-written");
    CHECK(!exists(HW_INSTALL_DATA,"orbisdesk/runtime-installed.txt"),"no install record");

    fprintf(stderr,"-- start 5: wrong bytes in the pack\n");
    pack[sizeof(small)+10]^=1;put(HW_INSTALL_ROOT,"runtime.pack",pack,pack_size);
    detail[0]=0;
    CHECK(hw_install_runtime(detail,sizeof(detail))==-1,"damaged pack refused");
    CHECK(!strcmp(detail,"PACKAGE FILE DAMAGED - REINSTALL"),"detail: %s",detail);
    CHECK(!exists(HW_INSTALL_DATA,"wine-prefix/drive_c/windows/system32/big.dll.pwinstall"),"nothing half-written");
    pack[sizeof(small)+10]^=1;put(HW_INSTALL_ROOT,"runtime.pack",pack,pack_size);
    CHECK(!hw_install_runtime(detail,sizeof(detail)),"good pack again: %s",detail);
    CHECK(same(HW_INSTALL_DATA,files[1].path,big,sizeof(big)),"big.dll installed");

    if(failures){fprintf(stderr,"runtime pack host check: %d failures\n",failures);return 1;}
    fprintf(stderr,"runtime pack host check: ok\n");
    return 0;
}
