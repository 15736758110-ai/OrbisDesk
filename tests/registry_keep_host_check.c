/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Registry across updates host check (docs/REGISTRY_ACROSS_UPDATES.md): native/hw_install.h's system.reg and
 * user.reg merges against a simulated package (HW_INSTALL_ROOT) and console (HW_INSTALL_DATA), temporary folders
 * given by tests/test_registry_keep_host.py.
 *   1. system.reg, no record yet: the build's keys (its values win), the console's Uninstall entry and game key
 *      kept, a key the last build shipped (its system.reg.build) and this one dropped left out; the record written;
 *   2. system.reg with the record: a key the last build shipped and this one dropped is left out, the console's
 *      keys still kept;
 *   3. user.reg: the console-owned AppDefaults stay the console's, the game's HKCU key is kept, a build key the
 *      next build drops goes once the record knows it;
 *   4. no console copy: the build's file as it is.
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

#define HW_BUILD "REGCHECK"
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

static void put(const char *root,const char *path,const char *text)
{
    char full[PATH_MAX];snprintf(full,sizeof(full),"%s/%s",root,path);
    char *slash=strrchr(full,'/');*slash=0;hw_install_mkdirs(full,0777);*slash='/';
    FILE *f=fopen(full,"wb");if(!f||fwrite(text,1,strlen(text),f)!=strlen(text)){perror(full);exit(2);}
    fclose(f);
}
static char *get(const char *root,const char *path)
{
    char full[PATH_MAX];size_t size=0;snprintf(full,sizeof(full),"%s/%s",root,path);
    char *text=read_whole(full,&size);return text?text:strdup("");
}
static unsigned occurrences(const char *text,const char *what)
{
    unsigned n=0;for(const char *p=text;(p=strstr(p,what));p++)n++;
    return n;
}
#define HEAD "WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n"
#define UNINSTALL "[Software\\\\Wow6432Node\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\Soul Reaver] 1796600000\n" \
                  "#time=1dc00000000000\n\"DisplayName\"=\"Legacy of Kain: Soul Reaver\"\n\"UninstallString\"=hex(2):43,00,\\\n  3a,00,00,00\n\n"
#define GAMEKEY "[Software\\\\Wow6432Node\\\\Crystal Dynamics\\\\Soul Reaver] 1796600000\n\"InstallPath\"=\"Z:\\\\orbisdesk\\\\import\\\\soulreaver\"\n\n"

int main(void)
{
    const char *app=HW_INSTALL_ROOT,*data=HW_INSTALL_DATA;
    /* 1: the last build shipped Software\Old and Classes\.iso; this one Classes\.iso (another value) and Software\New */
    put(data,"wine-prefix/system.reg.build",HEAD "[Software\\\\Classes\\\\.iso] 1\n@=\"old\"\n\n[Software\\\\Old] 1\n\"a\"=\"1\"\n");
    put(data,"wine-prefix/system.reg",HEAD "[Software\\\\Classes\\\\.iso] 1796600000\n@=\"console\"\n\n[Software\\\\Old] 1\n\"a\"=\"1\"\n\n" UNINSTALL GAMEKEY);
    put(app,"wine-prefix/system.reg",HEAD "[Software\\\\Classes\\\\.iso] 2\n@=\"new\"\n\n[Software\\\\New] 2\n\"b\"=\"2\"\n");
    struct hw_keyset previous={0};
    size_t old_size=0;char *old=read_whole(HW_INSTALL_DATA "/wine-prefix/system.reg.build",&old_size);
    CHECK(!hw_keyset_of_reg(&previous,old,old_size)&&previous.count==2,"previous keys from system.reg.build");
    free(old);
    put(data,"wine-prefix/system.reg.build",HEAD "[Software\\\\Classes\\\\.iso] 2\n@=\"new\"\n\n[Software\\\\New] 2\n\"b\"=\"2\"\n");  /* the copy */
    CHECK(!hw_install_system_reg(&previous,"system.reg.build"),"system.reg merge 1");
    hw_keyset_free(&previous);
    char *sys=get(data,"wine-prefix/system.reg");
    CHECK(!strncmp(sys,HEAD,strlen(HEAD)),"the build's head");
    CHECK(strstr(sys,"@=\"new\"")&&!strstr(sys,"@=\"console\"")&&!strstr(sys,"@=\"old\""),"the build's values win:\n%s",sys);
    CHECK(strstr(sys,"[Software\\\\New] 2"),"the build's new key");
    CHECK(!strstr(sys,"[Software\\\\Old]"),"a key the last build shipped and this one dropped is left out");
    CHECK(occurrences(sys,"Uninstall\\\\Soul Reaver]")==1&&strstr(sys,"  3a,00,00,00\n"),"the Uninstall entry, whole");
    CHECK(occurrences(sys,"Crystal Dynamics\\\\Soul Reaver]")==1,"the game's key");
    CHECK(strstr(sys,"\"b\"=\"2\"\n\n[Software\\\\Wow6432Node"),"a blank line before the kept keys:\n%s",sys);
    free(sys);
    char *rec=get(data,"orbisdesk/registry-shipped-system.txt");
    CHECK(!strcmp(rec,"software\\\\classes\\\\.iso\nsoftware\\\\new\n"),"system record: [%s]",rec);
    free(rec);

    /* 2: the record is used; the next build drops Software\New */
    struct hw_keyset recorded={0};
    CHECK(!hw_keyset_read(&recorded,HW_INSTALL_SHIPPED_SYSTEM)&&recorded.count==2,"record read");
    put(app,"wine-prefix/system.reg",HEAD "[Software\\\\Classes\\\\.iso] 3\n@=\"new\"\n");
    CHECK(!hw_install_system_reg(&recorded,"record"),"system.reg merge 2");
    hw_keyset_free(&recorded);
    sys=get(data,"wine-prefix/system.reg");
    CHECK(!strstr(sys,"[Software\\\\New]"),"dropped by the build, left out");
    CHECK(occurrences(sys,"Uninstall\\\\Soul Reaver]")==1&&occurrences(sys,"Crystal Dynamics\\\\Soul Reaver]")==1,"still kept:\n%s",sys);
    free(sys);

    /* 3: user.reg */
    struct hw_install_list list;memset(&list,0,sizeof(list));
    list.build="REGCHECK";list.owned[0]="software\\wine\\appdefaults";list.owneds=1;
    const char *uhead="WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n#arch=win64\n\n";
    char build[1024],live[1024];
    snprintf(build,sizeof(build),"%s[Software\\\\Foo] 1\n\"x\"=\"build\"\n\n[Software\\\\Wine\\\\AppDefaults\\\\a.exe] 1\n\"Version\"=\"win7\"\n",uhead);
    snprintf(live,sizeof(live),"%s[Software\\\\Foo] 5\n\"x\"=\"console\"\n\n[Software\\\\Wine\\\\AppDefaults\\\\a.exe] 5\n\"Version\"=\"winxp\"\n\n"
             "[Software\\\\Eidos\\\\Soul Reaver] 5\n\"Language\"=\"English\"\n",uhead);
    put(app,"wine-prefix/user.reg",build);put(data,"wine-prefix/user.reg",live);
    CHECK(!hw_install_user_reg(&list,"0123456789abcdef"),"user.reg merge 1");
    char *user=get(data,"wine-prefix/user.reg");
    CHECK(strstr(user,"\"x\"=\"build\"")&&!strstr(user,"\"x\"=\"console\""),"the build's key wins");
    CHECK(strstr(user,"\"Version\"=\"winxp\"")&&!strstr(user,"win7"),"console-owned stays the console's");
    CHECK(occurrences(user,"[Software\\\\Eidos\\\\Soul Reaver]")==1,"the game's HKCU key:\n%s",user);
    free(user);
    rec=get(data,"orbisdesk/registry-shipped-user.txt");
    CHECK(strstr(rec,"software\\\\foo\n")!=NULL,"user record: [%s]",rec);
    free(rec);
    snprintf(build,sizeof(build),"%s[Software\\\\Wine\\\\AppDefaults\\\\a.exe] 1\n\"Version\"=\"win7\"\n",uhead);
    put(app,"wine-prefix/user.reg",build);
    CHECK(!hw_install_user_reg(&list,"0123456789abcdef"),"user.reg merge 2");
    user=get(data,"wine-prefix/user.reg");
    CHECK(!strstr(user,"[Software\\\\Foo]"),"a build key the next build drops goes:\n%s",user);
    CHECK(occurrences(user,"[Software\\\\Eidos\\\\Soul Reaver]")==1,"the game's key stays");
    free(user);

    /* 4: no console copy */
    char path[PATH_MAX];snprintf(path,sizeof(path),"%s/wine-prefix/system.reg",data);unlink(path);
    CHECK(!hw_install_system_reg(NULL,"none"),"system.reg without a console copy");
    sys=get(data,"wine-prefix/system.reg");
    CHECK(!strcmp(sys,HEAD "[Software\\\\Classes\\\\.iso] 3\n@=\"new\"\n"),"the build's file as it is");
    free(sys);

    fprintf(stderr,"registry across updates: %s\n",failures?"FAILED":"ok");
    return failures?1:0;
}
