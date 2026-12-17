/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#ifndef FIONBIO
#define FIONBIO 0x8004667e /* FreeBSD _IOW('f',126,int); absent from the SDK headers */
#endif
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/Rtc.h>
#include <orbis/Pad.h>
#include <time.h>
#include "hw_text.h"
#include "pw_brand.h"
#include "pw_wine_fs.h"
#include "pw_wine_platform.h"
#include "pw_wine_context.h"
#include "pw_wine_net.h"
#include "pw_trace.h"
#include "pop_loader_spawn.h"
#include "hw_gpu_env.h"  /* 05.09: RADV/ACO/DXVK switches without a rebuild */
#include "hw_dxvk_defaults.h"  /* 05.18: DXVK options for every program in the title */
#include "hw_mangohud_exclude.h"  /* the programs MangoHud is never shown for (also kernelbase's, build-guest-hw.py) */
#include "home_link.h"  /* PS4 Home-screen tiles: a forwarder's request, the session marker (docs/HOME_TILES.md) */
#include <limits.h>
#include <pthread.h>
/* W001 and W002 sources and evidence: reports/wine-hardware-w00N/release-w00N. */
#define HW_BUILD "W303"
/* the release name shown next to the version on the start screen; HW_BUILD stays the technical identity
 * (logs, state folder, update ledger) */
#ifndef HW_RELEASE
#define HW_RELEASE "BETA-2"
#endif
#ifndef HW_VERSION
#define HW_VERSION "04.02"
#endif
/* the overlay's SHARE SETTINGS puts them in a compatibility report (native/hw_overlay.c, weak references) */
const char *pw_hw_app_version(void);
const char *pw_hw_app_version(void) {return HW_VERSION;}
const char *pw_hw_app_release(void);
const char *pw_hw_app_release(void) {return HW_RELEASE;}
/* the console's firmware for SHARE SETTINGS (native/hw_overlay.c, native/hw_share.h pw_share_firmware): the BCD
 * Version of sceKernelGetSystemSwVersion (0x11000001 for 11.00), 0 when it fails */
unsigned pw_hw_firmware(void);
unsigned pw_hw_firmware(void)
{
    OrbisKernelSwVersion version;
    memset(&version,0,sizeof(version));
    version.Size=sizeof(version);
    return sceKernelGetSystemSwVersion(&version)?0:version.Version;
}
#define HW_DIR "/data/orbisdesk/w303"
#define HW_EXE "C:\\windows\\explorer.exe"
#define HW_RESULT "text-result.txt"
/* The optional WoW64 yield path reads these native fields in win64 PE code. */
_Static_assert(SYS_getrusage==117 && SYS_sched_yield==331 && RUSAGE_THREAD==1,
               "The fast WoW64 scheduler syscall ABI changed");
_Static_assert(offsetof(struct rusage,ru_nvcsw)==128 && offsetof(struct rusage,ru_nivcsw)==136 &&
               sizeof(struct rusage)<=272,"The fast WoW64 rusage ABI changed");
#ifndef PW_MANGOHUD_LAYER_ENABLED
#define PW_MANGOHUD_LAYER_ENABLED 1
#endif

extern int pw_wine_boot_main(int,char **);
extern void pw_vk_probe(void);
/* W071-W072 (H2, H3): win32u's Vulkan entry and the headless swapchains' frames
 * (platform/ps4/pw_wine_unixlibs.c, native/wine_vk_runtime.c) */
extern void pw_vk_runtime_init(void);
extern void pw_native_heap_report(void);
extern void pw_telemetry_init(void);
int main(void);
extern int pw_wine_present(const void *,unsigned int,unsigned int,unsigned int);
extern void __real_exit(int) __attribute__((noreturn));
extern void __real__exit(int) __attribute__((noreturn));
extern ssize_t __real_write(int,const void *,size_t);
static int log_fd=-1,stderr_redirected;
static uint32_t *pixels;

/* Launcher markers go straight to the log file, so they survive a missing stderr redirect.
 * W027: no fsync per line. A write() already reaches the kernel, so the text survives the
 * process ending or being killed; only exit and crash records still sync. */
static void note(const char *format,...) __attribute__((format(printf,1,2)));
static void note(const char *format,...)
{
    char message[256];va_list ap;va_start(ap,format);int n=vsnprintf(message,sizeof(message),format,ap);va_end(ap);
    if(n<0)return;if(n>=(int)sizeof(message))n=sizeof(message)-1;
    if(log_fd>=0)write(log_fd,message,(size_t)n);
    /* The console copy bypasses the write wrap, which would log the line a second time. */
    if(!stderr_redirected)__real_write(STDERR_FILENO,message,(size_t)n);
}

/* A redirect must be proven by its effect: a probe written to fd 2 has to advance the log file. */
static int redirect_verified(void)
{
    off_t before=lseek(log_fd,0,SEEK_END);
    static const char probe[]=HW_BUILD " stderr_probe\n";
    ssize_t written=write(STDERR_FILENO,probe,sizeof(probe)-1);
    off_t after=lseek(log_fd,0,SEEK_END);
    return written==(ssize_t)sizeof(probe)-1&&after==before+written;
}
/* fcntl is the libkernel import, so it takes FreeBSD commands; the SDK header is musl's. */
enum {FREEBSD_F_DUP2FD=10};
/* W001 saw dup2 return -1 on hardware; record why and try fcntl(F_DUP2FD), which
 * replaces the target descriptor without closing anything first. */
static void redirect_stderr(void)
{
    errno=0;int out=dup2(log_fd,STDOUT_FILENO),out_errno=errno;
    errno=0;int err=dup2(log_fd,STDERR_FILENO),err_errno=errno;
    stderr_redirected=err==STDERR_FILENO&&redirect_verified();
    note(HW_BUILD " stderr_redirect method=dup2 out=%d errno=%d err=%d errno=%d verified=%d\n",out,out_errno,err,err_errno,stderr_redirected);
    if(stderr_redirected)goto done;
    errno=0;out=fcntl(log_fd,FREEBSD_F_DUP2FD,STDOUT_FILENO);out_errno=errno;
    errno=0;err=fcntl(log_fd,FREEBSD_F_DUP2FD,STDERR_FILENO);err_errno=errno;
    stderr_redirected=err==STDERR_FILENO&&redirect_verified();
    note(HW_BUILD " stderr_redirect method=f_dup2fd out=%d errno=%d err=%d errno=%d verified=%d\n",out,out_errno,err,err_errno,stderr_redirected);
    if(!stderr_redirected)return;
done:
    setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
}
enum {WIDTH=1280,HEIGHT=720};

static void record_exit(int status,const char *method)
{
    extern void pw_vk_perf_flush(const char *);
    pw_vk_perf_flush("process-exit");
    char message[160];int n=snprintf(message,sizeof(message),HW_BUILD " process_exit method=%s status=0x%08x t_ms=%llu\n",method,(unsigned)status,
                                     (unsigned long long)(sceKernelGetProcessTime()/1000));
    if(log_fd>=0){write(log_fd,message,(size_t)n);fsync(log_fd);}
}
/* Phase 10 (J001): a GoldHEN jailbreak when Root is chosen on the loading screen, so Wine can
 * reach the USB disks at /mnt/usbN, which the sandbox does not show. GoldHEN Plugins SDK (MIT,
 * github.com/GoldHEN/GoldHEN_Plugins_SDK): sys_sdk_cmd(cmd, data) is syscall(500, cmd, data)
 * through the indirect syscall 0; command 2 jailbreaks and fills the backup, command 3 restores it. */
struct hw_jailbreak_backup
{
    uint32_t cr_uid,cr_ruid,cr_rgid,cr_groups;
    uint64_t cr_paid,cr_caps[2];
    void *cr_prison,*fd_cdir,*fd_jdir,*fd_rdir;
};
static struct hw_jailbreak_backup jailbreak_backup;
static volatile int jailbroken;
static int boot_root;  /* Root chosen (boot_choose) */
/* the Steam client inside the title (native/steam/steam_client.cpp) logs whether GoldHEN's jailbreak is on */
int pw_hw_root_mode(void);
int pw_hw_root_mode(void) {return jailbroken;}
/* W292: the mode chosen at start, for explorer's Reset item (native/hw_pad.c "<root-mode>") */
int pw_hw_boot_root(void);
int pw_hw_boot_root(void) {return boot_root;}
extern int pw_wine_sigaction(int,const struct sigaction *,struct sigaction *);
static long goldhen_cmd(uint64_t cmd,void *data,int *error)
{
    long ret;unsigned char failed;
    __asm__ volatile("syscall\n\tsetc %1":"=a"(ret),"=q"(failed):"a"(0L),"D"(500L),"S"(cmd),"d"(data)
                     :"rcx","r8","r9","r10","r11","memory","cc");
    *error=failed?(int)ret:0;
    return failed?-1:ret;
}
static void jailbreak_line(const char *message,int n)
{
    if(log_fd>=0&&n>0){__real_write(log_fd,message,(size_t)n);fsync(log_fd);}
}
/* phase 10 hot plug: in ROOT, the USB drive letters follow the disks while Wine runs
 * (platform/ps4/pw_wine_fs.c); polled, every 2 s, until the jailbreak is undone. DVD (J002): the
 * same poll covers L:, the optical disc at /mnt/disc (its slot 8), on insert and eject. */
static void *usb_watch(void *unused)
{
    extern unsigned pw_wine_fs_usb_refresh(void);
    (void)unused;
    while(jailbroken) {
        sceKernelUsleep(2000000);
        if(jailbroken) pw_wine_fs_usb_refresh();
    }
    return NULL;
}
static void pw_hw_unjailbreak(const char *who);
static void pw_hw_jailbreak(void)
{
    struct stat st;struct sigaction ignore,previous;char message[200];int error=0;
    if(jailbroken) return;
    /* without GoldHEN, syscall 500 raises SIGSYS (the crash handler would end the title) */
    memset(&ignore,0,sizeof(ignore));ignore.sa_handler=SIG_IGN;sigemptyset(&ignore.sa_mask);
    int saved=pw_wine_sigaction(SIGSYS,&ignore,&previous);
    memset(&jailbreak_backup,0,sizeof(jailbreak_backup));
    long rc=goldhen_cmd(2,&jailbreak_backup,&error);
    if(!saved) pw_wine_sigaction(SIGSYS,&previous,NULL);
    jailbroken=!rc&&!error;
    errno=0;int usb=stat("/mnt/usb0",&st),usb_errno=usb?errno:0;
    int n=snprintf(message,sizeof(message),HW_BUILD " PWJB jailbreak rc=%ld errno=%d uid=%d mnt_usb0=%d errno=%d\n",
                   rc,error,getuid(),usb,usb_errno);
    jailbreak_line(message,n);
    if(!jailbroken) return;
    /* W228 (W227: "wineserver: lstat .../.wineserver/server-...: Permission denied"): GoldHEN's uid 0
     * does not override file permissions on the console, and Wine's own directories are 0700 of the
     * app's user. Back to that user (the backup's uid); the root directory and prison stay. */
    unsigned own=jailbreak_backup.cr_uid;
    saved=pw_wine_sigaction(SIGSYS,&ignore,&previous);
    errno=0;int id_rc=setuid((uid_t)own),id_errno=id_rc?errno:0;
    if(!saved) pw_wine_sigaction(SIGSYS,&previous,NULL);
    errno=0;int lookup=stat("/data/wine-prefix/.wineserver/pw-root-check",&st),lookup_errno=lookup?errno:0;
    n=snprintf(message,sizeof(message),HW_BUILD " PWJB identity setuid=%u rc=%d errno=%d uid=%d euid=%d wineserver_lookup=%d\n",
               own,id_rc,id_errno,getuid(),geteuid(),lookup_errno);
    jailbreak_line(message,n);
    if(id_rc) {pw_hw_unjailbreak("identity");return;}  /* Wine would stop at its server directory: start as Normal */
    pthread_t watcher;int watch_rc=pthread_create(&watcher,NULL,usb_watch,NULL);
    if(!watch_rc) pthread_detach(watcher);
    n=snprintf(message,sizeof(message),HW_BUILD " PWJB usb_watch rc=%d\n",watch_rc);
    jailbreak_line(message,n);
    /* Phase B / P014: watch for kernelbase's PW_EXEC_SEPARATE request and spawn the separate-process child
     * (native/pop_loader_spawn.h). Runs after setuid, so it publishes the title's app uid for the child. */
    pthread_t separate;int sep_rc=pthread_create(&separate,NULL,pop_separate_watch,NULL);
    if(!sep_rc) pthread_detach(separate);
    n=snprintf(message,sizeof(message),HW_BUILD " PWSEP separate_watch rc=%d\n",sep_rc);
    jailbreak_line(message,n);
}
static void pw_hw_unjailbreak(const char *who)
{
    char message[160];int error=0;
    if(!__sync_bool_compare_and_swap(&jailbroken,1,0)) return;
    long rc=goldhen_cmd(3,&jailbreak_backup,&error);
    int n=snprintf(message,sizeof(message),HW_BUILD " PWJB unjailbreak who=%s rc=%ld errno=%d uid=%d\n",who,rc,error,getuid());
    jailbreak_line(message,n);
}
static void return_to_desktop(void);
void __wrap_exit(int status)
{
    record_exit(status,"exit");
    pw_hw_unjailbreak("exit");
    return_to_desktop();
    __real_exit(status);
}
/* W013: libkernel's _exit raised SIGSYS (err=2, at the syscall instruction) on hardware;
 * a retail application is closed by the system instead. The first caller asks for that
 * and waits; if the request fails or nothing happens, the original _exit still runs. */
static void wait_for_system_close(const char *who)
{
    for(int i=0;i<100;i++) sceKernelUsleep(100000);
    char message[96];int n=snprintf(message,sizeof(message),HW_BUILD " system_close_timeout who=%s\n",who);
    if(log_fd>=0&&n>0){__real_write(log_fd,message,(size_t)n);fsync(log_fd);}
}
/* W043: a program started from the desktop runs in a relaunch of this title (see
 * pw_hw_switch_program); when it ends, the title relaunches again into the desktop. */
static int switched;
#define HW_NEXT "/data/orbisdesk/next.txt"
#define HW_SELF "/app0/eboot.bin"
/* W262 (W261: Prince of Persia's launcher starts POP.exe, which needs the launcher's base): the starter's working
 * directory and the variables it set, for the program a switch starts (pw_hw_switch_context, called by ntdll's
 * NtCreateUserProcess hook right before pw_hw_switch_program), beside HW_NEXT */
#define HW_NEXT_CONTEXT "/data/orbisdesk/next-context.txt"
#define MAX_SWITCH_ENV 8
static char switch_dir[400],switch_env[2048];
void pw_hw_switch_context(const char *dir,const char *env);
void pw_hw_switch_context(const char *dir,const char *env)
{
    snprintf(switch_dir,sizeof(switch_dir),"%s",dir?dir:"");
    snprintf(switch_env,sizeof(switch_env),"%s",env?env:"");
}
/* W045: asked from exit(), before atexit handlers and stdio teardown, as the switch into
 * the program is asked from a running title. In W044 it was asked from _exit and, after
 * taskmgr, the title stayed half closed: no new run started and the system menu could
 * not close it. Asked once; the marker is written before the request. */
static void return_to_desktop(void)
{
    static volatile int asked;
    if(!switched || __sync_lock_test_and_set(&asked,1)) return;
    {   /* a PS4 Home tile's game (home_link_claim) goes back to Home: the title just closes */
        struct stat tile;
        if(!stat(HL_SESSION,&tile)) {
            char line[96];int removed=unlink(HL_SESSION);
            int length=snprintf(line,sizeof(line),HW_BUILD " PWHOMELINK return_to_home session_removed=%d\n",!removed);
            if(log_fd>=0&&length>0){__real_write(log_fd,line,(size_t)length);fsync(log_fd);}
            return;
        }
    }
    char message[96];int n=snprintf(message,sizeof(message),HW_BUILD " return_to_desktop t_ms=%llu\n",
                                    (unsigned long long)(sceKernelGetProcessTime()/1000));
    if(log_fd>=0&&n>0){__real_write(log_fd,message,(size_t)n);fsync(log_fd);}
    int back=sceSystemServiceLoadExec(HW_SELF,NULL);
    n=snprintf(message,sizeof(message),HW_BUILD " return_to_desktop load_exec rc=0x%08x\n",(unsigned)back);
    if(log_fd>=0&&n>0){__real_write(log_fd,message,(size_t)n);fsync(log_fd);}
    if(!back) wait_for_system_close("return_to_desktop");
}
/* W236: the overlay's Salir (native/hw_overlay.c) in a run that is not the desktop: a program the
 * desktop relaunched the title for (W043) goes back to the desktop, as its own exit would. 0 for the
 * desktop's run, where explorer's kernelbase closes the program in front itself. With ask 0 it only
 * says which run this is. Returns only if the system did not close the title. */
int pw_hw_overlay_exit_title(int ask);
void __wrap__exit(int status);
int pw_hw_overlay_exit_title(int ask)
{
    if(!switched) return 0;
    if(!ask) return 1;
    {   /* a PS4 Home tile's game: Exit closes the title, back to Home (return_to_desktop drops the marker) */
        struct stat tile;
        if(!stat(HL_SESSION,&tile)) {note(HW_BUILD " PWHOMELINK overlay_exit return_to_home\n");__wrap__exit(0);}
    }
    note(HW_BUILD " overlay_exit return_to_desktop\n");
    pw_hw_unjailbreak("overlay");
    return_to_desktop();
    if(boot_root) pw_hw_jailbreak();
    return 1;
}
void __wrap__exit(int status)
{
    static volatile int closing;
    record_exit(status,"_exit");
    pw_hw_unjailbreak("_exit");
    if(__sync_lock_test_and_set(&closing,1)) {wait_for_system_close("_exit");__real__exit(status);}
    return_to_desktop();
    int rc=sceSystemServiceLoadExec("exit",NULL);
    char message[96];int n=snprintf(message,sizeof(message),HW_BUILD " system_close load_exec rc=0x%08x\n",(unsigned)rc);
    if(log_fd>=0&&n>0){__real_write(log_fd,message,(size_t)n);fsync(log_fd);}
    if(!rc) wait_for_system_close("load_exec");
    __real__exit(status);
}
/* W043: a title cannot start a second process. When a program is started from the
 * desktop (Start menu, Run), ntdll's NtCreateUserProcess hands its image and command line
 * here: they are written to HW_NEXT and the title relaunches itself, so the program
 * replaces the desktop until it exits. Returns only on failure, and the caller then
 * fails the process creation. */
/* W265 (W263: PoP's launcher gave POP.exe as the application name and "-007" alone as the command line; Worms 3D's
 * gave "E:\PC\Worms 3D\bin\Worms3D.exe /W 1280 ..." unquoted): whether name[0..length) names the image: its full
 * path, a tail of it after a '\\' or its file name, with or without ".exe", letters in any case */
static char switch_fold(char c){return c=='/'?'\\':(c>='A'&&c<='Z')?(char)(c-'A'+'a'):c;}
static int switch_names_image(const char *image,const char *name,size_t length)
{
    size_t image_length=strlen(image);
    for(int exe=0;length && exe<2;exe++) {
        size_t full=length+(exe?4:0),i;
        if(full>image_length) continue;
        const char *tail=image+image_length-full;
        if(tail!=image && tail[-1]!='\\' && tail[-1]!='/') continue;
        for(i=0;i<full;i++) if(switch_fold(i<length?name[i]:".exe"[i-length])!=switch_fold(tail[i])) break;
        if(i==full) return 1;
    }
    return 0;
}
/* a first token is the program when it names the image, by its path or its file name, or is some ".exe"/".com" */
static int switch_token_is_program(const char *image,const char *name,size_t length)
{
    size_t base=length;
    while(base && name[base-1]!='\\' && name[base-1]!='/' && name[base-1]!=':') --base;
    if(switch_names_image(image,name,length) || switch_names_image(image,name+base,length-base)) return 1;
    return length>4 && name[length-4]=='.' && (switch_names_image(".exe",name+length-4,4) ||
                                              switch_names_image(".com",name+length-4,4));
}
/* how much of the command line is the program's own name; 0 when it does not start with it (with an application
 * name, Windows passes the command line as it is: PoP's "-007" is all arguments) */
static size_t switch_program_name_length(const char *image,const char *command_line)
{
    const char *at=command_line;
    while(*at==' ' || *at=='\t') ++at;
    if(*at=='"') {
        const char *end=strchr(at+1,'"');
        if(end && switch_token_is_program(image,at+1,(size_t)(end-at-1))) return (size_t)(end+1-command_line);
        return 0;
    }
    size_t first=strcspn(at," \t");
    if(switch_token_is_program(image,at,first)) return (size_t)(at+first-command_line);
    /* unquoted with spaces: the shortest prefix ending at a space that is the image path (as CreateProcess resolves
     * an unquoted program path) */
    for(const char *end=at+first;*end;) {
        end+=strspn(end," \t");
        end+=strcspn(end," \t");
        if(switch_names_image(image,at,(size_t)(end-at))) return (size_t)(end-command_line);
    }
    return 0;
}
/* W292: "Reset as Root" / "Reset as Sandbox" (explorer's Start menu, native/hw_pad.c "<reset-root>",
 * "<reset-sandbox>"): the title relaunches itself, as for a program (W043), and the next start takes that
 * mode once without the NORMAL/ROOT screen (boot_choose reads and removes HW_FORCE_MODE). Returns only
 * when that failed. */
#define HW_FORCE_MODE "/data/orbisdesk/force-mode.txt"
static void wait_for_system_close(const char *who);
const char *pw_hw_reset_mode(int root);
const char *pw_hw_reset_mode(int root)
{
    static char reply[128];
    const char *mode=root?"root":"normal";
    if(switched) return "error: not the desktop's run";
    if(!root==!boot_root) {snprintf(reply,sizeof(reply),"error: already in %s mode",root?"ROOT":"NORMAL");return reply;}
    FILE *force=fopen(HW_FORCE_MODE,"w");
    if(!force) {
        snprintf(reply,sizeof(reply),"error: cannot write %s (errno %d)",HW_FORCE_MODE,errno);
        note(HW_BUILD " PWROOT reset to=%s open_failed errno=%d\n",mode,errno);
        return reply;
    }
    int written=fprintf(force,"%s\n",mode)>0;
    if(fclose(force) || !written) {
        snprintf(reply,sizeof(reply),"error: cannot write %s (errno %d)",HW_FORCE_MODE,errno);
        note(HW_BUILD " PWROOT reset to=%s write_failed errno=%d\n",mode,errno);
        unlink(HW_FORCE_MODE);
        return reply;
    }
    note(HW_BUILD " PWROOT reset to=%s relaunch t_ms=%llu\n",mode,(unsigned long long)(sceKernelGetProcessTime()/1000));
    pw_hw_unjailbreak("reset");
    int rc=sceSystemServiceLoadExec(HW_SELF,NULL);
    note(HW_BUILD " PWROOT reset to=%s load_exec rc=0x%08x\n",mode,(unsigned)rc);
    if(rc) {
        unlink(HW_FORCE_MODE);
        if(boot_root) pw_hw_jailbreak();
        snprintf(reply,sizeof(reply),"error: the relaunch was refused (0x%08x)",(unsigned)rc);
        return reply;
    }
    wait_for_system_close("reset");
    unlink(HW_FORCE_MODE);
    if(boot_root) pw_hw_jailbreak();
    note(HW_BUILD " PWROOT reset to=%s still_running\n",mode);
    snprintf(reply,sizeof(reply),"error: the system did not close the title; close OrbisDesk and choose %s on its start screen",
             root?"ROOT":"NORMAL");
    return reply;
}
/* Steam Big Picture (docs/STEAM_BIG_PICTURE.md): which Explorer a start runs. HW_STARTUP's mode= (the Steam
 * client's Settings; desktop when missing), or once HW_NEXT_MODE (the client's Exit to desktop, Start's "Steam
 * Big Picture"). Big Picture is Explorer with a desktop not named "shell" (no taskbar, Start or icons) and the
 * Steam client opened on the first frame (native/steam/steam_ui.c). Such a start leaves HW_BIGPICTURE_FAILED
 * until the client's first frame is drawn (pw_hw_bigpicture_ready): still there at the next start, that start
 * is the desktop's. A relaunch keeps the mode chosen at start (ROOT/NORMAL) as for every relaunch. */
#define HW_STARTUP "/data/orbisdesk/startup.ini"
#define HW_NEXT_MODE "/data/orbisdesk/next-mode"
#define HW_BIGPICTURE_FAILED "/data/orbisdesk/bigpicture-failed"
static int bigpicture_boot;
int pw_hw_bigpicture_boot(void);
int pw_hw_bigpicture_boot(void) {return bigpicture_boot;}
void pw_hw_bigpicture_ready(void);
void pw_hw_bigpicture_ready(void)
{
    if(!bigpicture_boot) return;
    int removed=!unlink(HW_BIGPICTURE_FAILED);
    note(HW_BUILD " PWBIGPICTURE ready marker_removed=%d\n",removed);
}
static int startup_bigpicture(void)
{
    char line[64];
    int want=0;
    const char *source="default";
    struct stat st;
    FILE *file=fopen(HW_NEXT_MODE,"r");
    if(file) {
        if(fgets(line,sizeof(line),file)) {want=!strncmp(line,"bigpicture",10);source="next-mode";}
        fclose(file);
        unlink(HW_NEXT_MODE);
    } else if((file=fopen(HW_STARTUP,"r"))) {
        while(fgets(line,sizeof(line),file))
            if(!strncmp(line,"mode=",5)) {want=!strncmp(line+5,"bigpicture",10);source="startup.ini";}
        fclose(file);
    }
    if(want && !stat(HW_BIGPICTURE_FAILED,&st)) {
        unlink(HW_BIGPICTURE_FAILED);
        note(HW_BUILD " PWBIGPICTURE mode=desktop source=%s fallback=previous_start_failed\n",source);
        return 0;
    }
    if(want) {FILE *marker=fopen(HW_BIGPICTURE_FAILED,"w");if(marker) fclose(marker);}
    note(HW_BUILD " PWBIGPICTURE mode=%s source=%s\n",want?"bigpicture":"desktop",source);
    return want;
}
/* The Steam client's Exit to desktop and Start's "Steam Big Picture" (native/hw_pad.c "<bigpicture>"): the
 * title relaunches into `mode` ("desktop" or "bigpicture") once. Returns only when that failed. */
const char *pw_hw_restart_mode(const char *mode);
const char *pw_hw_restart_mode(const char *mode)
{
    static char reply[128];
    const int bigpicture=mode && !strcmp(mode,"bigpicture");
    if(!mode || (!bigpicture && strcmp(mode,"desktop"))) return "error: unknown mode";
    if(switched) return "error: not the desktop's run";
    FILE *next=fopen(HW_NEXT_MODE,"w");
    if(!next || fprintf(next,"%s\n",mode)<=0 || fclose(next)) {
        snprintf(reply,sizeof(reply),"error: cannot write %s (errno %d)",HW_NEXT_MODE,errno);
        unlink(HW_NEXT_MODE);
        return reply;
    }
    if(!bigpicture) unlink(HW_BIGPICTURE_FAILED);
    note(HW_BUILD " PWBIGPICTURE restart to=%s t_ms=%llu\n",mode,(unsigned long long)(sceKernelGetProcessTime()/1000));
    pw_hw_unjailbreak("restart");
    int rc=sceSystemServiceLoadExec(HW_SELF,NULL);
    note(HW_BUILD " PWBIGPICTURE restart load_exec rc=0x%08x\n",(unsigned)rc);
    if(!rc) wait_for_system_close("restart");
    unlink(HW_NEXT_MODE);
    if(boot_root) pw_hw_jailbreak();
    snprintf(reply,sizeof(reply),rc?"error: the relaunch was refused (0x%08x)":"error: the system did not close the title",
             (unsigned)rc);
    return reply;
}
/* The Steam client's Close OrbisDesk: the title closes as when Wine exits. */
void pw_hw_close_title(void);
void pw_hw_close_title(void)
{
    note(HW_BUILD " PWBIGPICTURE close_title\n");
    __wrap__exit(0);
}
/* 06.35 (GTA IV run alone for DXVK 3.1.1, run-0350: its gta4Browser.exe replaced the title): a program set to run in a
 * separate process, started by a title that runs alone (the stock kernelbase of a 32-bit program has no separate
 * route), is asked of the spawn watcher (pop_separate_watch) exactly as kernelbase asks it (tools/build-guest-hw.py:
 * "token\nimage\ncommand line\ndirectory\n"). Returns 0 with the new process's Windows ids, -1 when it did not start. */
int pw_hw_separate_child(const char *image,const char *command,const char *dir,unsigned int *pid,unsigned int *tid);
int pw_hw_separate_child(const char *image,const char *command,const char *dir,unsigned int *pid,unsigned int *tid)
{
    char path[128],failed[128],text[4096];
    unsigned long token=((unsigned long)time(NULL)*2654435761u^(unsigned long)getpid())&0x7fffffff;
    if(!token) token=1;
    *pid=*tid=0;
    int n=snprintf(text,sizeof(text),"%lu\n%s\n%s\n%s\n",token,image,command&&command[0]?command:image,dir?dir:"");
    if(n<=0||n>=(int)sizeof(text)) return -1;
    FILE *request=fopen(POP_SEP_REQUEST ".alone","wb");
    if(!request) {note(HW_BUILD " PWSEP alone_request_failed errno=%d\n",errno);return -1;}
    int ok=fwrite(text,1,(size_t)n,request)==(size_t)n;
    ok=!fclose(request)&&ok;
    if(!ok||rename(POP_SEP_REQUEST ".alone",POP_SEP_REQUEST)) {note(HW_BUILD " PWSEP alone_request_failed errno=%d\n",errno);return -1;}
    note(HW_BUILD " PWSEP alone_request token=%lu image=%s dir=%s\n",token,image,dir?dir:"");
    snprintf(path,sizeof(path),POP_SEP_DIR "/started-%lu",token);
    snprintf(failed,sizeof(failed),POP_SEP_DIR "/failed-%lu",token);
    for(int tries=0;tries<300;tries++) {   /* 30 s, as kernelbase waits */
        struct stat st;
        if(!stat(failed,&st)) {unlink(failed);note(HW_BUILD " PWSEP alone_failed token=%lu\n",token);return -1;}
        FILE *started=fopen(path,"rb");
        if(started) {
            char line[64];size_t got=fread(line,1,sizeof(line)-1,started);fclose(started);line[got]=0;
            if(got&&line[got-1]=='\n') {
                unsigned int a=0,b=0;
                if(sscanf(line,"%u %u",&a,&b)>=1&&a) {
                    unlink(path);*pid=a;*tid=b;
                    note(HW_BUILD " PWSEP alone_started token=%lu pid=%04x tid=%04x\n",token,a,b);
                    return 0;
                }
            }
        }
        usleep(100000);
    }
    note(HW_BUILD " PWSEP alone_timeout token=%lu\n",token);
    return -1;
}
int pw_hw_switch_program(const char *image,const char *command_line)
{
    enum {MAX_SWITCH_ARGS=16};  /* W265: was 6 (Worms 3D: /W 1280 /H 720 /FS /REFRESH 60) */
    FILE *next=fopen(HW_NEXT,"w");
    if(!next) {note(HW_BUILD " switch_program open_failed errno=%d\n",errno);return -1;}
    fprintf(next,"%s\n",image);
    /* W265: the program's own name, when the command line starts with it, then its arguments, split as the
     * Microsoft C runtime splits them (CommandLineToArgvW); Wine quotes them again when it rebuilds the command line */
    size_t name_length=switch_program_name_length(image,command_line);
    note(HW_BUILD " switch_program program_name=%.*s\n",(int)(name_length<200?name_length:200),command_line);
    const char *at=command_line+name_length;int args=0;
    while(args<MAX_SWITCH_ARGS) {
        while(*at==' ' || *at=='\t') ++at;
        if(!*at) break;
        char word[300];size_t n=0;int quoted=0;
        while(*at && (quoted || (*at!=' ' && *at!='\t'))) {
            size_t slashes=0;
            while(*at=='\\') {++slashes;++at;}
            if(*at=='"') {
                for(size_t i=0;i<slashes/2;i++) if(n<sizeof(word)-1) word[n++]='\\';
                if(slashes%2) {if(n<sizeof(word)-1) word[n++]='"';++at;}
                else if(quoted && at[1]=='"') {if(n<sizeof(word)-1) word[n++]='"';at+=2;}
                else {quoted=!quoted;++at;}
            } else {
                for(size_t i=0;i<slashes;i++) if(n<sizeof(word)-1) word[n++]='\\';
                if(*at && (quoted || (*at!=' ' && *at!='\t'))) {if(n<sizeof(word)-1) word[n++]=*at;++at;}
            }
        }
        word[n]=0;
        if(!n) continue;  /* an empty argument ("") has no line of its own in HW_NEXT */
        fprintf(next,"%s\n",word);++args;
        note(HW_BUILD " switch_program arg=%.200s\n",word);
    }
    fclose(next);
    /* W262: the starter's working directory and variables, when ntdll handed them */
    unlink(HW_NEXT_CONTEXT);
    if(switch_dir[0] || switch_env[0]) {
        FILE *context=fopen(HW_NEXT_CONTEXT,"w");int envs=0,written=context!=NULL;
        if(context) {
            if(switch_dir[0]) fprintf(context,"dir=%s\n",switch_dir);
            for(const char *at=switch_env;*at;) {
                const char *end=strchr(at,'\n');size_t n=end?(size_t)(end-at):strlen(at);
                if(n && envs<MAX_SWITCH_ENV) {
                    fprintf(context,"env=%.*s\n",(int)n,at);++envs;
                    note(HW_BUILD " switch_context env=%.*s\n",(int)(n<200?n:200),at);
                }
                at+=n+(end?1:0);
            }
            fclose(context);
        }
        note(HW_BUILD " switch_context dir=%s envs=%d written=%d\n",switch_dir,envs,written);
    }
    note(HW_BUILD " switch_program command=%.200s\n",command_line);
    note(HW_BUILD " switch_program image=%s args=%d t_ms=%llu\n",image,args,(unsigned long long)(sceKernelGetProcessTime()/1000));
    pw_hw_unjailbreak("switch_program");
    int rc=sceSystemServiceLoadExec(HW_SELF,NULL);
    note(HW_BUILD " switch_program load_exec rc=0x%08x\n",(unsigned)rc);
    if(rc) {if(boot_root) pw_hw_jailbreak();unlink(HW_NEXT);unlink(HW_NEXT_CONTEXT);return -1;}
    wait_for_system_close("switch_program");
    unlink(HW_NEXT);
    unlink(HW_NEXT_CONTEXT);
    return -1;
}
/* PS4 Home-screen tiles (native/home_link.h, docs/HOME_TILES.md): a tile's forwarder wrote HL_REQUEST and launched
 * this title. Claimed once (renamed away before anything else reads it), checked for form and freshness, and resolved
 * through OrbisDesk's own record of that tile, never through what the request says. The tile's game then becomes
 * this start's program as a program started from the desktop does (W043, W262): next-context.txt, then next.txt.
 * The session marker makes leaving it go back to Home (return_to_desktop). Runs before anything looks at HW_NEXT. */
static void home_link_write(const char *path,const char *text,int *ok)
{
    char tmp[160];size_t length=strlen(text);
    snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC,0644);
    int written=fd>=0&&write(fd,text,length)==(ssize_t)length&&!fsync(fd);
    if(fd>=0) close(fd);
    if(written&&!rename(tmp,path)) return;
    unlink(tmp);*ok=0;
}
/* the Steam client's launch plan of `appid` (Z:\orbisdesk\steam\launch\<id>.plan, RefreshLaunchPlan) says the client
 * starts it: state=online or state=client, or a ColdClient loader (ini=1) */
static int home_link_steam_via_launcher(unsigned long appid)
{
    char path[96],text[2048];
    snprintf(path,sizeof(path),HL_PLAN_DIR "/%lu.plan",appid);
    int fd=open(path,O_RDONLY);ssize_t got=fd>=0?read(fd,text,sizeof(text)-1):-1;
    if(fd>=0) close(fd);
    if(got<=0) return 0;
    text[got]=0;
    /* registry_seed: a title registry seed steam-open imports before the game's first start (STEAM_REGISTRY_SEEDS.md) */
    return !strncmp(text,"state=online\n",13) || !strncmp(text,"state=client\n",13) || strstr(text,"\nini=1\n")!=NULL ||
           strstr(text,"\nregistry_seed=")!=NULL;
}
/* the Steam client (native/steam/steam_client.cpp), weak: a build without it */
extern int pw_hw_steam_apply_pending(unsigned long app) __attribute__((weak));
static void home_link_claim(void)
{
    static const char claimed[]=HL_REQUEST ".claimed";
    struct stat st;struct hl_request request;struct hl_tile tile;
    char text[4096],record[96],next[4096],context[512],session[160];
    int status,ok=1;
    /* a marker with no program to run (power cut, crash): an ordinary start */
    if(stat(HW_NEXT,&st) && !stat(HL_SESSION,&st)) note(HW_BUILD " PWHOMELINK session_stale removed=%d\n",!unlink(HL_SESSION));
    if(rename(HL_REQUEST,claimed)) {if(errno!=ENOENT) note(HW_BUILD " PWHOMELINK claim errno=%d\n",errno);return;}
    int fd=open(claimed,O_RDONLY);ssize_t got=fd>=0?read(fd,text,sizeof(text)-1):-1;
    if(fd>=0) close(fd);
    unlink(claimed);
    text[got>0?got:0]=0;
    status=got>0?hl_request_parse(text,&request):HL_BAD_FORMAT;
    if(status==HL_OK) status=hl_request_check(&request,(long long)time(NULL));
    if(status!=HL_OK) {note(HW_BUILD " PWHOMELINK request rejected=%s bytes=%zd\n",hl_status_name(status),got);return;}
    if(!stat(HW_NEXT,&st)) {note(HW_BUILD " PWHOMELINK request=%s tile=%s ignored=switch_pending\n",request.id,request.tile);return;}
    snprintf(record,sizeof(record),HL_TILES "/%s.txt",request.tile);
    fd=open(record,O_RDONLY);got=fd>=0?read(fd,text,sizeof(text)-1):-1;
    if(fd>=0) close(fd);
    text[got>0?got:0]=0;
    status=got>0?hl_tile_parse(text,&tile):HL_BAD_FORMAT;
    if(status==HL_OK && strcmp(tile.tile,request.tile)) status=HL_BAD_TILE;
    if(status==HL_OK) status=hl_next_files(&tile,next,sizeof(next),context,sizeof(context));
    if(status!=HL_OK) {note(HW_BUILD " PWHOMELINK request=%s tile=%s record=%s\n",request.id,request.tile,hl_status_name(status));return;}
    unlink(HW_NEXT_CONTEXT);
    if(tile.kind==HL_KIND_STEAM && pw_hw_steam_apply_pending) {
        /* 05.84: a launch mode the overlay's STEAM tab kept for this game while it ran from its tile or shortcut
         * (native/hw_overlay.c), not applied yet: put in effect before its launch plan is read below */
        int applied=pw_hw_steam_apply_pending(tile.appid);
        if(applied) note(HW_BUILD " PWHOMELINK tile=%s launch_mode_pending=%d\n",request.tile,applied);
    }
    if(tile.kind==HL_KIND_STEAM && home_link_steam_via_launcher(tile.appid)) {
        /* 05.71: a Steam game the client starts (Valve Steam (Online), a Steam Cloud game, a ColdClient loader) goes
         * through steam-open as its Desktop shortcut does (ShortcutThroughLauncher); run directly it had no Steam
         * client and no SteamAppId (Alan Wake's American Nightmare ended with status 1, Silksong without its Cloud) */
        int n=snprintf(next,sizeof(next),HL_LAUNCHER "\n--play\n%lu\n--wait\n",tile.appid);
        int m=snprintf(context,sizeof(context),"dir=" HL_LAUNCHER_DIR "\n");
        if(n<0||(size_t)n>=sizeof(next)||m<0||(size_t)m>=sizeof(context)) ok=0;
        note(HW_BUILD " PWHOMELINK claim tile=%s steam_launcher=1 ok=%d\n",request.tile,ok);
    }
    if(tile.kind==HL_KIND_NON_STEAM) {
        /* a non-Steam tile runs steam-open --play <id> --wait (native/home_link.h hl_next_files): its plan, from the record */
        char plan[2048],plan_path[96];
        if(hl_plan_text(&tile,plan,sizeof(plan))!=HL_OK) ok=0;
        else {
            mkdir(HL_PLAN_PARENT,0777);mkdir(HL_PLAN_DIR,0777);
            snprintf(plan_path,sizeof(plan_path),HL_PLAN_DIR "/%lu.plan",tile.appid);
            home_link_write(plan_path,plan,&ok);
        }
        note(HW_BUILD " PWHOMELINK claim tile=%s non_steam=1 plan_written=%d\n",request.tile,ok);
    }
    if(ok && context[0]) home_link_write(HW_NEXT_CONTEXT,context,&ok);
    if(ok && hl_session_format(request.tile,request.id,session,sizeof(session))) home_link_write(HL_SESSION,session,&ok);
    if(ok) home_link_write(HW_NEXT,next,&ok);     /* last: without it nothing runs */
    if(!ok) {unlink(HW_NEXT);unlink(HW_NEXT_CONTEXT);unlink(HL_SESSION);}
    note(HW_BUILD " PWHOMELINK claim request=%s tile=%s appid=%lu exe=%s dir=%s written=%d age_s=%lld\n",request.id,
         request.tile,tile.appid,tile.exe,tile.dir,ok,(long long)time(NULL)-request.time);
}
/* W170: the loading screen. Black, the app logo (the PS4-shaped window of
 * tools/make-app-icon.py, same 512-unit geometry) and a green bar at the real boot stage:
 * the launcher's own steps, then Wine's PWBOOT markers as they reach the run log
 * (boot_marker). ps5drv's "PWBOOT gpu_layers=" line comes before its first frame: the bar is
 * drawn full there and never again. Each stage is one frame (the sink dumps changed frames). */
static pthread_mutex_t screen_lock=PTHREAD_MUTEX_INITIALIZER;
static volatile int screen_handed;
static int boot_percent;
static const char *boot_state="PREPARING WINE";  /* the stage the bar shows, for a redraw */
static void hw_manage_hint(void);  /* native/hw_manage.h: OPTIONS opens MANAGE INSTALLATION */
/* Started from a PS4 Home tile (home_link_claim, or a relaunch in its session): the screen is the game's. Its picture
 * where the logo is, the same height (the logo's 392 units at 0.6) and centred on it; no version, no stage text,
 * no MANAGE INSTALLATION hint; the bar stays. Without a kept picture, the logo. */
enum {TILE_COVER_SIDE=235};
static int tile_screen;
static uint32_t *tile_cover;
int pw_home_link_cover(const char *tile,uint32_t *out,int side,char *why,size_t why_size);  /* native/home_link_cover.c */
static void tile_screen_start(const char *tile)
{
    char why[128]="";
    tile_screen=1;
    tile_cover=malloc(TILE_COVER_SIDE*TILE_COVER_SIDE*4);
    int cover=tile_cover&&pw_home_link_cover(tile,tile_cover,TILE_COVER_SIDE,why,sizeof(why));
    if(!cover){free(tile_cover);tile_cover=NULL;}
    note(HW_BUILD " PWHOMELINK screen tile=%s cover=%d why=%s\n",tile,cover,why[0]?why:"-");
}
/* after home_link_claim: a tile session with a program pending is a tile's start (a claim, or its relaunch) */
static void tile_screen_check(void)
{
    struct stat st;char text[160]={0},tile[10]={0};
    if(stat(HW_NEXT,&st))return;
    int fd=open(HL_SESSION,O_RDONLY);
    if(fd<0)return;
    ssize_t got=read(fd,text,sizeof(text)-1);
    close(fd);
    if(got>0&&!strncmp(text,"tile=",5)){memcpy(tile,text+5,9);tile[9]=0;}
    if(hl_tile_id_valid(tile))tile_screen_start(tile);
}
typedef struct {float x,y;} LogoPoint;
static int logo_inside(const LogoPoint *p,float x,float y)
{
    int c=0;
    for(int i=0,j=3;i<4;j=i++)
        if((p[i].y>y)!=(p[j].y>y)&&x<p[j].x+(y-p[j].y)*(p[i].x-p[j].x)/(p[i].y-p[j].y))c=!c;
    return c;
}
static float logo_groove(float x){return 196.0f+0.1376f*(x-180.0f);}
static uint32_t logo_mix(uint32_t a,uint32_t b,float t)
{
    if(t<0)t=0;
    if(t>1)t=1;
    uint32_t out=0xff000000;
    for(int s=0;s<24;s+=8){float ca=(float)((a>>s)&255),cb=(float)((b>>s)&255);out|=(uint32_t)(ca+(cb-ca)*t+0.5f)<<s;}
    return out;
}
/* the logo with its top-left design corner (122,64) at left,top; scale: pixels per unit */
static void draw_logo(int left,int top,float scale)
{
    enum {L0=122,L1=166,R0=180,R1=392,TOP=64,TOP_R=112,FOOT=456,BASE_L=438,BASE_R=428};
    const float half=7;
    const LogoPoint panes[5][4]={
        {{L0,logo_groove(L0)-2},{R1,logo_groove(R1)-2},{R1,logo_groove(R1)+2},{L0,logo_groove(L0)+2}},  /* light bar */
        {{L0,TOP+6},{L1,TOP},{L1,logo_groove(L1)-half},{L0,logo_groove(L0)-half}},                         /* side, upper */
        {{L0,logo_groove(L0)+half},{L1,logo_groove(L1)+half},{L1,BASE_L},{L0,FOOT}},                       /* side, lower */
        {{R0,TOP},{R1,TOP_R},{R1,logo_groove(R1)-half},{R0,logo_groove(R0)-half}},                         /* face, upper */
        {{R0,logo_groove(R0)+half},{R1,logo_groove(R1)+half},{R1,BASE_R},{R0,BASE_L}}};                    /* face, lower */
    const uint32_t from[5]={0xffc8f0ff,0xff3a9cf0,0xff155cb8,0xff62c4ff,0xff2380ea};
    const uint32_t to[5]={0xffc8f0ff,0xff1866c4,0xff0a3d8a,0xff2a8af0,0xff0d4fb0};
    const float y0[5]={0,TOP,logo_groove(L0),TOP,logo_groove(R0)},y1[5]={1,logo_groove(L0),FOOT,logo_groove(R1),BASE_L};
    int width=(int)((R1-L0)*scale)+2,height=(int)((FOOT-TOP)*scale)+2;
    for(int py=0;py<height;py++)for(int px=0;px<width;px++){
        float r=0,g=0,b=0;
        for(int sy=0;sy<4;sy++)for(int sx=0;sx<4;sx++){
            float x=L0+(px+(sx+0.5f)/4)/scale,y=TOP+(py+(sy+0.5f)/4)/scale;uint32_t c=0;
            for(int i=0;i<5;i++)if(logo_inside(panes[i],x,y))c=logo_mix(from[i],to[i],(y-y0[i])/(y1[i]-y0[i]));
            r+=(c>>16)&255;g+=(c>>8)&255;b+=c&255;
        }
        int sx=left+px,sy=top+py;
        if(sx>=0&&sx<WIDTH&&sy>=0&&sy<HEIGHT)
            pixels[sy*WIDTH+sx]=0xff000000|(uint32_t)(r/16+0.5f)<<16|(uint32_t)(g/16+0.5f)<<8|(uint32_t)(b/16+0.5f);
    }
}
static void centred_text(int y,const char *text,uint32_t color,int scale)
{
    hw_text(pixels,WIDTH,HEIGHT,(WIDTH-((int)strlen(text)*6-1)*scale)/2,y,text,color,scale);
}
/* screen_lock held; percent<0: no bar (a stop screen) */
static void draw_screen(int percent,const char *state,const char *detail)
{
    if(!pixels)pixels=malloc(WIDTH*HEIGHT*4);
    if(!pixels)return;
    for(int i=0;i<WIDTH*HEIGHT;i++)pixels[i]=0xff000000;
    if(tile_cover) {  /* a tile's start: the game's picture where the logo is */
        const int left=WIDTH/2-TILE_COVER_SIDE/2,top=110;
        for(int y=0;y<TILE_COVER_SIDE;y++)
            memcpy(pixels+(top+y)*WIDTH+left,tile_cover+y*TILE_COVER_SIDE,TILE_COVER_SIDE*4);
    } else draw_logo(WIDTH/2-81,110,0.6f);
    centred_text(370,"ORBISDESK",0xffffffff,4);
    if(percent>=0){
        enum {BAR_X=390,BAR_Y=450,BAR_W=500,BAR_H=12};
        int fill=BAR_W*percent/100;char label[16];
        for(int y=0;y<BAR_H;y++)for(int x=0;x<BAR_W;x++)
            pixels[(BAR_Y+y)*WIDTH+BAR_X+x]=x<fill?(y<BAR_H/2?0xff5be36a:0xff2ebd40):0xff1e1e1e;
        snprintf(label,sizeof(label),"%d%%",percent);
        hw_text(pixels,WIDTH,HEIGHT,BAR_X+BAR_W+16,BAR_Y-1,label,0xffb0b0b0,2);
        if(!tile_screen) {  /* a tile's start shows the bar only */
            centred_text(484,state,0xff8a8a8a,2);
            /* the visible version, on the start screen since the NORMAL/ROOT screen is gone (04.10) */
            hw_text(pixels,WIDTH,HEIGHT,24,HEIGHT-30,"VERSION " HW_VERSION " " HW_RELEASE,0xff404040,2);
            hw_manage_hint();
        }
    } else {
        centred_text(450,state,0xffff6a6a,3);
        centred_text(500,detail,0xffffffff,2);
        centred_text(560,"IF THE APP CLOSES - REPORT BACK",0xff8a8a8a,2);
        centred_text(590,"LOGS: /DATA/ORBISDESK",0xff8a8a8a,2);
    }
    pw_wine_present(pixels,WIDTH,HEIGHT,WIDTH*4);
}
static void loading(int percent,const char *state)
{
    pthread_mutex_lock(&screen_lock);
    if(!screen_handed&&percent>boot_percent){boot_percent=percent;boot_state=state;draw_screen(percent,state,NULL);}
    if(percent>=100)screen_handed=1;
    pthread_mutex_unlock(&screen_lock);
}
static void panel(const char *state,const char *detail)
{
    pthread_mutex_lock(&screen_lock);
    draw_screen(-1,state,detail);
    pthread_mutex_unlock(&screen_lock);
}
/* Phase 10: the mode is remembered here for the relaunches of programs started from the desktop (W043).
 * 2026-11-16 (04.10): the NORMAL/ROOT screen is gone and every start is ROOT. Separate processes need the
 * GoldHEN jailbreak (the loader spawn and its watcher start only once jailbroken), so a NORMAL start only took
 * features away. Without GoldHEN the jailbreak fails and the start goes on as NORMAL (main, after
 * pw_hw_jailbreak). The Start menu's "Reset as Sandbox" / "Reset as Root" (pw_hw_reset_mode) still forces one start. */
#define HW_BOOT_MODE "/data/orbisdesk/boot-mode.txt"
static void boot_choose(void)
{
    struct stat st;
    /* W292: "Reset as Root" / "Reset as Sandbox" (pw_hw_reset_mode): that mode once, without the screen */
    if(!stat(HW_FORCE_MODE,&st)) {
        char mode[16]={0};FILE *file=fopen(HW_FORCE_MODE,"r");
        if(file){if(!fgets(mode,sizeof(mode),file))mode[0]=0;fclose(file);}
        int removed=unlink(HW_FORCE_MODE);
        int root=!strncmp(mode,"root",4),normal=!strncmp(mode,"normal",6);
        note(HW_BUILD " PWROOT force_mode=%.8s removed=%d\n",(root||normal)?mode:"(unknown)",removed);
        if(root||normal) {
            boot_root=root;
            file=fopen(HW_BOOT_MODE,"w");
            if(file){fputs(root?"root\n":"normal\n",file);fclose(file);}
            note(HW_BUILD " PWJB mode=%s source=reset\n",root?"root":"normal");
            return;
        }
    }
    /* a program started from the desktop relaunches the title (W043): it keeps the first start's mode */
    if(!stat(HW_NEXT,&st)) {
        char mode[16]={0};FILE *file=fopen(HW_BOOT_MODE,"r");
        if(file){if(!fgets(mode,sizeof(mode),file))mode[0]=0;fclose(file);}
        boot_root=!strncmp(mode,"root",4);
        note(HW_BUILD " PWJB mode=%s source=relaunch\n",boot_root?"root":"normal");
        return;
    }
    boot_root=1;
    FILE *file=fopen(HW_BOOT_MODE,"w");
    if(file){fputs("root\n",file);fclose(file);}
    note(HW_BUILD " PWJB mode=root source=default\n");
    pthread_mutex_lock(&screen_lock);
    if(!screen_handed) draw_screen(boot_percent,"PREPARING WINE",NULL);
    pthread_mutex_unlock(&screen_lock);
}

/* a run-log line from Wine: the boot stages it marks. Never one the sink writes under its
 * own lock (PWSINK), since loading() presents. */
static void boot_marker(const void *buffer,size_t bytes)
{
    static const struct {const char *text;int percent;const char *state;} marks[]={
        {"PWBOOT server_ready",55,"WINE SERVER READY"},
        {"PWBOOT static_unixlib /data/wine/lib/wine/x86_64-unix/win32u.so",80,"LOADING THE DESKTOP"},
        {"PWBOOT gpu_layers=",100,"STARTING THE DESKTOP"}};
    if(screen_handed||bytes<7||memcmp(buffer,"PWBOOT ",7))return;
    for(unsigned i=0;i<sizeof(marks)/sizeof(marks[0]);i++){
        size_t length=strlen(marks[i].text);
        if(bytes>=length&&!memcmp(buffer,marks[i].text,length)){loading(marks[i].percent,marks[i].state);return;}
    }
}

/* PWBOOT progress markers use the kernel debug channel, invisible on retail hardware;
 * mirror them into the run log as well. */
extern int __real_sceKernelDebugOutText(int,const char *);
int __wrap_sceKernelDebugOutText(int channel,const char *text)
{
    if(log_fd>=0&&text){write(log_fd,text,strlen(text));boot_marker(text,strlen(text));}
    return __real_sceKernelDebugOutText(channel,text);
}

/* A retail PS4 application has no usable fd 1/2 and cannot dup2 onto them (EPERM,
 * W002). Wine reports its progress with fprintf(stderr) and write(2), so the link
 * wraps those entry points and sends console output to the run log instead. */
extern ssize_t __real_write(int,const void *,size_t);
static int console_fd(int fd){return (fd==STDOUT_FILENO||fd==STDERR_FILENO)&&log_fd>=0&&!stderr_redirected;}
ssize_t __wrap_write(int fd,const void *buffer,size_t bytes)
{
    if(!console_fd(fd))return __real_write(fd,buffer,bytes);
    ssize_t written=__real_write(log_fd,buffer,bytes);
    boot_marker(buffer,bytes);
    return written;
}
static int console_stream(FILE *stream){return (stream==stdout||stream==stderr)&&log_fd>=0&&!stderr_redirected;}
extern int __real_vfprintf(FILE *,const char *,va_list);
int __wrap_vfprintf(FILE *stream,const char *format,va_list ap)
{
    if(!console_stream(stream))return __real_vfprintf(stream,format,ap);
    /* alpha-4: a longer message is written whole (RADV_DEBUG=asm prints each shader's
     * disassembly with one fprintf: cut at 4 KB, run-0122). */
    char text[4096];va_list again;va_copy(again,ap);
    int n=vsnprintf(text,sizeof(text),format,ap);
    if(n<0){va_end(again);return n;}
    char *whole=n<(int)sizeof(text)?NULL:malloc((size_t)n+1);
    if(whole)vsnprintf(whole,(size_t)n+1,format,again);
    va_end(again);
    if(whole){__wrap_write(STDERR_FILENO,whole,(size_t)n);free(whole);return n;}
    __wrap_write(STDERR_FILENO,text,(size_t)(n<(int)sizeof(text)?n:(int)sizeof(text)-1));return n;
}
int __wrap_fprintf(FILE *stream,const char *format,...)
{
    va_list ap;va_start(ap,format);int n=__wrap_vfprintf(stream,format,ap);va_end(ap);return n;
}
extern int __real_fputs(const char *,FILE *);
int __wrap_fputs(const char *text,FILE *stream)
{
    if(!console_stream(stream))return __real_fputs(text,stream);
    return __wrap_write(STDERR_FILENO,text,strlen(text))<0?EOF:0;
}
extern size_t __real_fwrite(const void *,size_t,size_t,FILE *);
size_t __wrap_fwrite(const void *data,size_t size,size_t count,FILE *stream)
{
    if(!console_stream(stream))return __real_fwrite(data,size,count,stream);
    if(!size||!count)return 0;
    return __wrap_write(STDERR_FILENO,data,size*count)<0?0:count;
}

/* Before Wine installs its own handlers a fault ends the app with only CE-34878-0
 * on screen. Record the signal and the faulting context, then exit. */
extern int pw_wine_sigaction(int,const struct sigaction *,struct sigaction *);
static void crash_handler(int signal,siginfo_t *info,void *raw)
{
    (void)info;const PwOrbisMcontext *mc=&((const PwOrbisUcontext *)raw)->uc_mcontext;
    char text[320];int n=snprintf(text,sizeof(text),HW_BUILD " crash signal=%d code=%d trapno=%u err=0x%llx addr=0x%llx rip=0x%llx rsp=0x%llx rax=0x%llx rdi=0x%llx ret=0x%llx main=%p\n",
        signal,info?info->si_code:-1,mc->mc_trapno,(unsigned long long)mc->mc_err,(unsigned long long)mc->mc_addr,
        (unsigned long long)mc->mc_rip,(unsigned long long)mc->mc_rsp,(unsigned long long)mc->mc_rax,
        (unsigned long long)mc->mc_rdi,(unsigned long long)*(const uint64_t *)(uintptr_t)mc->mc_rsp,(void *)&main);
    if(log_fd>=0&&n>0){__real_write(log_fd,text,(size_t)n);fsync(log_fd);}
    /* PoP D.1 (2026-11-12): an abort inside libkernel at boot printed no caller. Words on the stack that point
     * into this image are the candidate return addresses (resolve them against wine.elf); the thread name says
     * which thread it was. Only the first fault of a cascade gets this line. */
    static int scanned;
    if(!scanned++){
        char name[40]={0};scePthreadGetname(scePthreadSelf(),name);
        const uint64_t *sp=(const uint64_t *)(uintptr_t)mc->mc_rsp;
        /* 04.85 (run-0187 of 20261126T003118Z: the scan read past the top of a short thread stack, at 0x7eecc4000,
         * and that second fault cascaded): only the words up to the end of rsp's 16 KiB page, which is mapped */
        const int words=(int)((((uintptr_t)sp|0x3fff)+1-(uintptr_t)sp)/8);
        n=snprintf(text,sizeof(text),HW_BUILD " crash_stack thread=%.32s",name);
        for(int i=0,hits=0;i<512&&i<words&&hits<16&&n<(int)sizeof(text)-24;i++)
            if(sp[i]>=0x1100000000ull&&sp[i]<0x1110000000ull){n+=snprintf(text+n,sizeof(text)-n," %llx",(unsigned long long)sp[i]);hits++;}
        if(n<(int)sizeof(text)-1)text[n++]='\n';
        if(log_fd>=0){__real_write(log_fd,text,(size_t)n);fsync(log_fd);}
    }
    pw_hw_unjailbreak("crash");
    /* A refused syscall (SIGSYS) would be refused again by _exit; let the system close the app. */
    if(signal==SIGSYS) {wait_for_system_close("sigsys");}
    __real__exit(0x80+signal);
}
#include "hw_hang.inc.c"  /* issue 284: the freeze report */
static void install_crash_handler(void)
{
    static const int signals[]={SIGSEGV,SIGBUS,SIGILL,SIGFPE,SIGSYS,SIGTRAP,SIGABRT};
    struct sigaction action;memset(&action,0,sizeof(action));
    action.sa_sigaction=crash_handler;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);
    for(unsigned i=0;i<sizeof(signals)/sizeof(signals[0]);i++){
        errno=0;int rc=pw_wine_sigaction(signals[i],&action,NULL);
        note(HW_BUILD " crash_handler signal=%d rc=%d errno=%d\n",signals[i],rc,rc?errno:0);
    }
}

/* Alpha-1 trace switch (platform/ps4/pw_trace.h): the build's default, then /data/orbisdesk/trace.txt.
 * Present and empty or "1": traces on; "0": off. The answer reaches Wine as PW_TRACE (main).
 * 04.15 (run-0207): the file was there (empty, rwx, owner 0) and libc's open still failed, so the run kept
 * the build's level; the kernel's own open first, as for framegen.txt (fg_read_config) and winedebug.txt (W271). */
static void trace_setup(void)
{
    const char *source="build";
    char text[8]={0};
    ssize_t n=-1;
    pw_trace_level=!ORBIS_RELEASE;
    int kernel_fd=sceKernelOpen(PW_TRACE_FILE,0 /* O_RDONLY */,0),fd=-1,open_errno=0;
    if(kernel_fd>=0) {
        n=sceKernelRead(kernel_fd,text,sizeof(text)-1);
        sceKernelClose(kernel_fd);
        source="trace.txt";
    } else if((fd=open(PW_TRACE_FILE,O_RDONLY))>=0) {
        n=read(fd,text,sizeof(text)-1);
        close(fd);
        source="trace.txt";
    } else open_errno=errno;
    if(kernel_fd>=0 || fd>=0) pw_trace_level=n>0&&text[0]>='0'&&text[0]<='9'?text[0]-'0':1;
    setenv("PW_TRACE",pw_trace_level?"1":"0",1);
    note(HW_BUILD " trace level=%d source=%s release=%d kernel_open=%#x libc_errno=%d\n",pw_trace_level,source,
         ORBIS_RELEASE,(unsigned)kernel_fd,open_errno);
}
/* 04.27 (docs/SHADER_CACHE.md): RADV's disk shader cache, for this process's Vulkan, DXVK and Zink pipelines.
 * Mesa reads these from this process's environment when the first Vulkan instance creates RADV's device. The
 * database type keeps its own size limit (256 MB, compiled into Mesa) and evicts what was used longest ago; 8 parts
 * keep it to 16 open files. A value already in the environment wins; /data/orbisdesk/shader-cache.off turns it off.
 * The kernel's own open, as for trace.txt (trace_setup). */
#define PW_SHADER_CACHE_DIR "/data/orbisdesk/shader-cache"
static void shader_cache_setup(void)
{
    int off_fd=sceKernelOpen(PW_SHADER_CACHE_DIR ".off",0 /* O_RDONLY */,0),dir_rc=0;
    if(off_fd>=0) {sceKernelClose(off_fd);setenv("MESA_SHADER_CACHE_DISABLE","1",0);}
    else {
        dir_rc=mkdir(PW_SHADER_CACHE_DIR,0777)?errno:0;
        if(dir_rc==EEXIST) dir_rc=0;
        setenv("MESA_SHADER_CACHE_DIR",PW_SHADER_CACHE_DIR,0);
        setenv("MESA_DISK_CACHE_DATABASE","1",0);
        setenv("MESA_DISK_CACHE_DATABASE_NUM_PARTS","8",0);
    }
    const char *dir=getenv("MESA_SHADER_CACHE_DIR"),*disable=getenv("MESA_SHADER_CACHE_DISABLE");
    note(HW_BUILD " shader_cache dir=%s disable=%s mkdir_errno=%d\n",dir?dir:"-",disable?disable:"-",dir_rc);
    /* alpha-4: ACO reads ACO_DEBUG once per process (aco::init, call_once), and the first RADV device (the
     * sink's, long before Wine starts) already calls it through aco_get_codegen_flags. As a --env= argument
     * (05.09) an ACO_ line of gpu-env.txt came too late and was never seen (05.15 runs 0130-0144: liveinfo
     * printed nothing). Those lines are set here too, before any Vulkan instance; the --env= copies stay. */
    FILE *file=fopen(HW_GPU_ENV,"r");
    if(file) {
        static char lines[HW_GPU_ENV_MAX][HW_GPU_ENV_LEN];
        int rejected=0,taken=hw_gpu_env_parse(file,lines,HW_GPU_ENV_MAX,&rejected);
        fclose(file);
        for(int i=0;i<taken;i++) {
            char *name=lines[i]+6,*eq=strchr(name,'=');  /* "--env=NAME=VALUE" */
            if(strncmp(name,"ACO_",4) || !eq) continue;
            *eq=0;
            int rc=setenv(name,eq+1,1);
            note(HW_BUILD " PWGPUENV early %s=%s rc=%d\n",name,eq+1,rc);
        }
    }
}
/* Platform facts the Wine path layer relies on, each with its own error code. */
static void platform_probes(void)
{
    struct stat st;char text[64],canonical[PATH_MAX];
    errno=0;int rc=lstat("/data/wine-prefix/drive_c",&st);
    note(HW_BUILD " probe libc_lstat rc=%d errno=%d dir=%d\n",rc,rc?errno:0,!rc&&S_ISDIR(st.st_mode));
    errno=0;rc=pw_wine_stat("/data/wine-prefix/drive_c",&st);
    note(HW_BUILD " probe kernel_stat rc=%d errno=%d dir=%d\n",rc,rc?errno:0,!rc&&S_ISDIR(st.st_mode));
    /* W002 died on hardware at a raw readlink probe: links are never queried directly. */
    errno=0;rc=pw_wine_lstat("/data/wine-prefix/drive_c",&st);
    note(HW_BUILD " probe wine_lstat rc=%d errno=%d dir=%d\n",rc,rc?errno:0,!rc&&S_ISDIR(st.st_mode));
    rc=pw_wine_fs_drive_mounts("/data/wine-prefix");
    errno=0;ssize_t n=pw_wine_readlink(0,"/data/wine-prefix/dosdevices/c:",text,sizeof(text));
    note(HW_BUILD " probe drive_c_mount mounts=%d readlink=%zd text=%.*s errno=%d\n",rc,n,n>0?(int)n:0,text,n<0?errno:0);
    errno=0;const char *real=pw_wine_realpath(0,"/data/wine-prefix/dosdevices/c:/orbis/console32.exe",canonical);
    note(HW_BUILD " probe drive_c_resolve ok=%d path=%s errno=%d\n",real!=NULL,real?canonical:"-",real?0:errno);
    /* W009: the wineserver's NLS mapping failed on hardware; it dups the file descriptor. */
    errno=0;int fd=open("/data/wine/share/wine/nls/locale.nls",O_RDONLY);int open_errno=errno;
    errno=0;int copy=fd>=0?dup(fd):-1;int dup_errno=errno;
    errno=0;int above=fd>=0?fcntl(fd,0 /* FreeBSD F_DUPFD */,64):-1;int dupfd_errno=errno;
    note(HW_BUILD " probe fd_dup open=%d errno=%d dup=%d errno=%d f_dupfd=%d errno=%d\n",fd,open_errno,copy,dup_errno,above,dupfd_errno);
    if(above>=0)close(above);if(copy>=0)close(copy);
    /* W011: the Wine client got EINVAL from recvmsg when the server passed a descriptor. */
    int pair[2]={-1,-1};errno=0;int pair_rc=socketpair(AF_UNIX,SOCK_STREAM,0,pair);int pair_errno=errno;
    char byte='x';struct iovec vec={&byte,1};
    union {struct cmsghdr header;char buffer[CMSG_SPACE(sizeof(int))];} control;memset(&control,0,sizeof(control));
    struct msghdr msg;memset(&msg,0,sizeof(msg));msg.msg_iov=&vec;msg.msg_iovlen=1;
    msg.msg_control=&control;msg.msg_controllen=CMSG_SPACE(sizeof(int));
    struct cmsghdr *header=CMSG_FIRSTHDR(&msg);header->cmsg_level=SOL_SOCKET;header->cmsg_type=SCM_RIGHTS;
    header->cmsg_len=CMSG_LEN(sizeof(int));memcpy(CMSG_DATA(header),&fd,sizeof(int));
    errno=0;ssize_t sent=pair_rc?-1:pw_wine_sendmsg(pair[0],&msg,0);int sent_errno=errno;
    char cbuf[256];memset(cbuf,0,sizeof(cbuf));msg.msg_control=cbuf;msg.msg_controllen=sizeof(cbuf);
    errno=0;ssize_t got=sent==1?pw_wine_recvmsg(pair[1],&msg,0):-1;int got_errno=errno;
    int received=-1;
    if(got>0) for(header=CMSG_FIRSTHDR(&msg);header;header=CMSG_NXTHDR(&msg,header))
        if(header->cmsg_level==SOL_SOCKET && header->cmsg_type==SCM_RIGHTS) memcpy(&received,CMSG_DATA(header),sizeof(int));
    errno=0;int getfd=received>=0?fcntl(received,F_GETFD):-1;int getfd_errno=errno;
    errno=0;int setfd=received>=0?fcntl(received,F_SETFD,FD_CLOEXEC):-1;int setfd_errno=errno;
    struct stat a,b;int same=received>=0 && !pw_wine_fstat(fd,&a) && !pw_wine_fstat(received,&b) && a.st_ino==b.st_ino && a.st_dev==b.st_dev;
    note(HW_BUILD " probe scm_rights pair=%d errno=%d send=%zd errno=%d recv=%zd errno=%d controllen=%u fd=%d same=%d getfd=%d errno=%d setfd=%d errno=%d\n",
         pair_rc,pair_errno,sent,sent_errno,got,got_errno,(unsigned)msg.msg_controllen,received,same,getfd,getfd_errno,setfd,setfd_errno);
    errno=0;ssize_t cloexec=-1;int cloexec_errno=0,second=-1;
    if(sent==1) {
        msg.msg_control=&control;msg.msg_controllen=CMSG_SPACE(sizeof(int));
        if(pw_wine_sendmsg(pair[0],&msg,0)==1) {
            msg.msg_control=cbuf;msg.msg_controllen=sizeof(cbuf);
            errno=0;cloexec=pw_wine_recvmsg(pair[1],&msg,MSG_CMSG_CLOEXEC);cloexec_errno=errno;
            if(cloexec>0) for(header=CMSG_FIRSTHDR(&msg);header;header=CMSG_NXTHDR(&msg,header))
                if(header->cmsg_level==SOL_SOCKET && header->cmsg_type==SCM_RIGHTS) memcpy(&second,CMSG_DATA(header),sizeof(int));
        }
    }
    note(HW_BUILD " probe scm_rights_cloexec recv=%zd errno=%d fd=%d\n",cloexec,cloexec_errno,second);
    /* W015: on hardware every caption was drawn with Marlett glyphs. win32u maps font
     * files read-only and private; check that for each staged font. W016 showed the
     * mappings work; W018 leaves the probe out because Wine then stopped in virtual_init. */
#ifdef HW_FONT_MAP_PROBE
    static const char *const fonts[]={"tahoma.ttf","tahomabd.ttf","marlett.ttf"};
    for(unsigned i=0;i<sizeof(fonts)/sizeof(fonts[0]);i++) {
        char font[96];snprintf(font,sizeof(font),"/data/wine-prefix/drive_c/windows/Fonts/%s",fonts[i]);
        errno=0;int ffd=open(font,O_RDONLY);int open_errno=errno;struct stat fst;
        int size=ffd>=0 && !pw_wine_fstat(ffd,&fst)?(int)fst.st_size:-1;
        errno=0;void *map=ffd>=0 && size>0?mmap(NULL,(size_t)size,PROT_READ,MAP_PRIVATE,ffd,0):MAP_FAILED;int map_errno=errno;
        unsigned magic=0;if(map!=MAP_FAILED){memcpy(&magic,map,sizeof(magic));munmap(map,(size_t)size);}
        note(HW_BUILD " probe font_map file=%s open=%d errno=%d size=%d map=%d errno=%d magic=%08x\n",
             fonts[i],ffd,open_errno,size,map!=MAP_FAILED,map==MAP_FAILED?map_errno:0,magic);
        if(ffd>=0)close(ffd);
    }
#endif
    /* W012: fcntl gave EINVAL even for F_GETFD. Wine also sets O_NONBLOCK through F_SETFL. */
    for(int i=0;i<2;++i) {
        int target=i?pair[0]:fd;
        errno=0;int getfl=fcntl(target,F_GETFL);int getfl_errno=errno;
        errno=0;int setfl=fcntl(target,F_SETFL,O_NONBLOCK);int setfl_errno=errno;
        int on=1;errno=0;int nbio=ioctl(target,FIONBIO,&on);int nbio_errno=errno;
        note(HW_BUILD " probe nonblock target=%s getfl=%d errno=%d setfl=%d errno=%d fionbio=%d errno=%d\n",
             i?"socket":"file",getfl,getfl_errno,setfl,setfl_errno,nbio,nbio_errno);
    }
    /* W019: Wine died in a MAP_FIXED of its own reservation at the top of the user
     * address space; record what the kernel has there and the flexible memory left. */
    size_t flexible=0;
    int flex_rc=((int (*)(size_t *))(uintptr_t)&sceKernelAvailableFlexibleMemorySize)(&flexible);
    note(HW_BUILD " probe flexible_memory rc=0x%08x available=%zu\n",(unsigned)flex_rc,flexible);
    const char *cursor=(const char *)0x7ff000000000;
    for(int i=0;i<8;i++) {
        OrbisKernelVirtualQueryInfo info;memset(&info,0,sizeof(info));
        int q=sceKernelVirtualQuery(cursor,1,&info,sizeof(info));
        if(q) {note(HW_BUILD " probe top_region rc=0x%08x\n",(unsigned)q);break;}
        note(HW_BUILD " probe top_region start=%p end=%p prot=%d type=%d flex=%u direct=%u stack=%u committed=%u name=%.32s\n",
             info.unk01,info.unk02,info.unk04,info.unk05,info.isFlexibleMemory,info.isDirectMemory,info.isStack,info.isCommitted,info.name);
        if((const char *)info.unk02<=cursor) break;
        cursor=(const char *)info.unk02;
    }
    if(second>=0)close(second);if(received>=0)close(received);
    if(pair[0]>=0)close(pair[0]);if(pair[1]>=0)close(pair[1]);if(fd>=0)close(fd);
}

/* W130: the folder of a program started on its own, passed to Wine as PW_PROGRAM_DIR: the title
 * may not chdir (W129: EPERM), and ntdll's initial directory (tools/build-env-ps4.py) takes it
 * before the Unix cwd, so the program starts in its folder as Explorer would. */
static char program_cwd[400],program_dir_env[430];

/* Phase 10: a Windows path as a Unix one: C: is the prefix's drive_c, D:..K: the USB disks at
 * /mnt/usb0..7 and L: the optical disc at /mnt/disc (platform/ps4/pw_wine_fs.c, seen after the
 * jailbreak); S5: Z: is the prefix's parent, /data, where the Steam title (ORBS00001) installs games
 * as Z:\orbisdesk\steam-games\<app>; M: a mounted disc image. 0 for any other drive. */
static int windows_unix_path(const char *windows_path,char *out,size_t size)
{
    char drive=(char)(windows_path[0]|0x20);size_t n;
    if(windows_path[1]!=':') return 0;
    if(drive=='c') n=(size_t)snprintf(out,size,"/data/wine-prefix/drive_c");
    else if(drive>='d' && drive<='k') n=(size_t)snprintf(out,size,"/mnt/usb%d",drive-'d');
    else if(drive=='l') n=(size_t)snprintf(out,size,"/mnt/disc");
    else if(drive=='z') n=(size_t)snprintf(out,size,"/data");
    else if(drive=='m') n=(size_t)snprintf(out,size,"/data/orbisdesk/discs/mounted");   /* a disc image (DISC_IMAGES.md) */
    else return 0;
    for(const char *at=windows_path+2;*at && n<size-1;++at) out[n++]=*at=='\\'?'/':*at;
    out[n]=0;return 1;
}

/* A relaunch's own settings, which kernelbase writes right before the switch (tools/build-guest-hw.py, the program
 * reads them from its registry; this launcher reads none): "cpu=wowprospero.dll" for a 32-bit program set to
 * "Exclusive, x86 translator" in winecfg (platform/ps4/pw_execution_mode.h), "dxgi=<order>" for a program with its
 * own winecfg Libraries override of dxgi. Read once, only by the switch it was written for, and removed in any case. */
#define HW_NEXT_PROFILE "/data/orbisdesk/next-profile.txt"
static char profile_cpu[32],profile_dxgi[32];
static void relaunch_profile_read(int switched)
{
    char line[96];
    FILE *fp=switched?fopen(HW_NEXT_PROFILE,"r"):NULL;
    profile_cpu[0]=profile_dxgi[0]=0;
    if(fp) {
        while(fgets(line,sizeof(line),fp)) {
            line[strcspn(line,"\r\n")]=0;
            if(!strcmp(line,"cpu=wowprospero.dll")) snprintf(profile_cpu,sizeof(profile_cpu),"%s",line+4);
            else if(!strncmp(line,"dxgi=",5) && line[5] && strspn(line+5,"abcdefghijklmnopqrstuvwxyz,")==strlen(line+5))
                snprintf(profile_dxgi,sizeof(profile_dxgi),"%s",line+5);
        }
        fclose(fp);
        note(HW_BUILD " relaunch_profile cpu=%s dxgi=%s\n",profile_cpu[0]?profile_cpu:"-",profile_dxgi[0]?profile_dxgi:"-");
    }
    unlink(HW_NEXT_PROFILE);
}
static const char *pw_hw_guest_cpu(char *argument,size_t argument_size,const char **source)
{
    const char *backend=profile_cpu[0]?profile_cpu:"wow64native.dll";
    *source=profile_cpu[0]?"winecfg":"default";
    snprintf(argument,argument_size,"--wow64-cpu=%s",backend);
    return backend;
}

/* W116: the PE machine of a program given by its Windows path on drive C: (phase 10: or D:..K:, Z:, M:),
 * or 0 with the reason in the log (not found, not a PE). */
static int pe_machine(const char *windows_path)
{
    char path[400];
    if(!windows_unix_path(windows_path,path,sizeof(path))) {
        note(HW_BUILD " pe_machine unsupported_path=%s\n",windows_path);return 0;
    }
    /* through Wine's file layer: a program on M: is a placeholder whose bytes are in the disc image (pw_wine_fs.c),
     * which knows M: once the drive table is made (platform_probes makes it only with traces on) */
    if((windows_path[0]|0x20)=='m') pw_wine_fs_drive_mounts("/data/wine-prefix");
    int fd=pw_wine_open(0,path,O_RDONLY);
    if(fd<0) {note(HW_BUILD " pe_machine open_failed path=%s errno=%d\n",path,errno);return 0;}
    unsigned char header[64],signature[6];uint32_t offset=0;int machine=0;
    if(pw_wine_pread(fd,header,sizeof(header),0)==(ssize_t)sizeof(header) && header[0]=='M' && header[1]=='Z') {
        memcpy(&offset,header+60,4);
        if(pw_wine_pread(fd,signature,sizeof(signature),(off_t)offset)==(ssize_t)sizeof(signature) &&
           !memcmp(signature,"PE\0\0",4)) machine=signature[4]|signature[5]<<8;
    }
    pw_wine_close(fd);
    note(HW_BUILD " pe_machine path=%s machine=0x%x\n",path,(unsigned)machine);
    return machine;
}

/* W226: the build's system.reg keys that the live one lacks (wine-prefix/system.reg.build, written
 * by tools/build-wine-hardware.py), appended before Wine starts. W225's upload replaced system.reg,
 * but a Wine started during the upload saved its old registry back over it and DirectShow's
 * classes never reached the prefix. Keys the console has are not touched. */
/* W230: to the end of the file, without a size from fstat: the SDK libc's struct stat does not
 * match the kernel's, and W229 read 3 KB of each registry and wrote a 5 KB system.reg */
static char *read_whole(const char *path,size_t *size)
{
    int fd=open(path,O_RDONLY);
    if(fd<0) return NULL;
    size_t got=0,capacity=1<<20;
    char *data=malloc(capacity+1);
    while(data) {
        if(got==capacity) {
            char *grown=realloc(data,capacity*2+1);
            if(!grown) {free(data);data=NULL;break;}
            data=grown;capacity*=2;
        }
        ssize_t n=read(fd,data+got,capacity-got);
        if(n<0) {free(data);data=NULL;break;}
        if(!n) break;
        got+=(size_t)n;
    }
    close(fd);
    if(!data) return NULL;
    data[got]=0;*size=got;return data;
}
struct reg_key { const char *name; size_t len; };
static uint64_t reg_key_hash(const char *name,size_t len)
{
    uint64_t h=1469598103934665603ull;
    for(size_t i=0;i<len;i++){unsigned char c=(unsigned char)name[i];if(c>='A'&&c<='Z')c+=32;h=(h^c)*1099511628211ull;}
    return h;
}
static int reg_key_equal(const struct reg_key *a,const char *name,size_t len)
{
    if(a->len!=len) return 0;
    for(size_t i=0;i<len;i++){
        unsigned char x=(unsigned char)a->name[i],y=(unsigned char)name[i];
        if(x>='A'&&x<='Z')x+=32;
        if(y>='A'&&y<='Z')y+=32;
        if(x!=y) return 0;
    }
    return 1;
}
/* the key of a "[key] stamp" line at p, or 0 */
static size_t reg_key_at(const char *p,const char **name)
{
    if(*p!='[') return 0;
    const char *end=strchr(p,']'),*nl=strchr(p,'\n');
    if(!end || (nl && nl<end)) return 0;
    *name=p+1;return (size_t)(end-p-1);
}
/* Locate the default-value line in one registry block. */
static int reg_default_line(const char *data,size_t size,const char *key,const char **line,size_t *line_size)
{
    struct reg_key wanted={key,strlen(key)};
    for(size_t pos=0;pos<size;) {
        size_t end=pos;while(end<size && data[end]!='\n')end++;
        if(data[pos]=='[') {
            const char *name=NULL;size_t len=reg_key_at(data+pos,&name);
            if(len && reg_key_equal(&wanted,name,len)) {
                size_t block_end=end<size?end+1:end;
                while(block_end<size && data[block_end]!='[') {
                    size_t line_end=block_end;while(line_end<size && data[line_end]!='\n')line_end++;
                    if(line_end-block_end>=2 && data[block_end]=='@' && data[block_end+1]=='=') {
                        *line=data+block_end;*line_size=line_end+(line_end<size?1:0)-block_end;return 1;
                    }
                    block_end=line_end+(line_end<size?1:0);
                }
                return 0;
            }
        }
        pos=end+(end<size?1:0);
    }
    return 0;
}
/* Update only a chosen default command from the build registry. This deliberately
 * does not replace other values or keys in the user's persisted registry. */
static int reg_sync_default(char *out,size_t *used,size_t capacity,const char *build,size_t build_size,const char *key)
{
    const char *source=NULL,*target=NULL;size_t source_size=0,target_size=0;
    if(!reg_default_line(build,build_size,key,&source,&source_size) ||
       !reg_default_line(out,*used,key,&target,&target_size)) return 0;
    size_t offset=(size_t)(target-out);
    if(source_size==target_size && !memcmp(target,source,target_size)) return 0;
    if(source_size>capacity || *used-target_size>capacity-source_size) return -1;
    memmove(out+offset+source_size,out+offset+target_size,*used-offset-target_size+1);
    memcpy(out+offset,source,source_size);
    *used=*used-target_size+source_size;
    return 1;
}
/* One named value ("name"=...) in a registry block: 1 with its whole line, 0 when the key exists without it
 * (*line is then where a value goes: after the key line and its #time/#class lines), -1 when the key is absent. */
static int reg_value_line(const char *data,size_t size,const char *key,const char *value,const char **line,size_t *line_size)
{
    struct reg_key wanted={key,strlen(key)};
    size_t value_len=strlen(value);
    for(size_t pos=0;pos<size;) {
        size_t end=pos;while(end<size && data[end]!='\n')end++;
        const char *name=NULL;size_t len=data[pos]=='['?reg_key_at(data+pos,&name):0;
        if(len && reg_key_equal(&wanted,name,len)) {
            size_t at=end<size?end+1:end,insert=at;int values=0;
            while(at<size && data[at]!='[') {
                size_t line_end=at;while(line_end<size && data[line_end]!='\n')line_end++;
                if(data[at]=='#' && !values) insert=line_end+(line_end<size?1:0);
                else if(data[at]=='"' || data[at]=='@') values=1;
                if(line_end-at>value_len+2 && data[at]=='"' && data[at+1+value_len]=='"' &&
                   data[at+2+value_len]=='=') {
                    struct reg_key here={data+at+1,value_len};
                    if(reg_key_equal(&here,value,value_len)) {
                        *line=data+at;*line_size=line_end+(line_end<size?1:0)-at;return 1;
                    }
                }
                at=line_end+(line_end<size?1:0);
            }
            *line=data+insert;*line_size=0;return 0;
        }
        pos=end+(end<size?1:0);
    }
    return -1;
}
/* Add one build value to a key the live registry already has. The key merge below copies only keys the live file
 * lacks, so a value a newer package adds to an existing key (FontSubstitutes "Times New Roman") never reached
 * installed consoles. A value the live registry already has, the user's or Wine's, is kept. */
static int reg_add_value(char *out,size_t *used,size_t capacity,const char *build,size_t build_size,
                         const char *key,const char *value)
{
    const char *source=NULL,*target=NULL;size_t source_size=0,target_size=0;
    if(reg_value_line(build,build_size,key,value,&source,&source_size)!=1 ||
       reg_value_line(out,*used,key,value,&target,&target_size)!=0) return 0;
    if(source[source_size-1]!='\n' || *used>capacity-source_size) return -1;
    size_t offset=(size_t)(target-out);
    memmove(out+offset+source_size,out+offset,*used-offset+1);
    memcpy(out+offset,source,source_size);
    *used+=source_size;
    return 1;
}
static void merge_system_reg(void)
{
    static const char live_path[]="/data/wine-prefix/system.reg",build_path[]="/data/wine-prefix/system.reg.build",
                      temp_path[]="/data/wine-prefix/system.reg.merge",
                      marker_path[]=HW_DIR "/system-reg-merged-" HW_VERSION ".txt";
    /* Add general build keys once per app version (a new package can add registry seeds; merging at each start
     * would rewrite system.reg every launch): Wine does not save every key back (value-less parents, device
     * keys it enumerates again). The two configured URL handlers are synchronized separately. */
    int marker=open(marker_path,O_RDONLY),already_done=marker>=0;
    if(marker>=0) close(marker);
    if(already_done) note(HW_BUILD " system_reg_merge already_done; syncing browser handlers\n");
    size_t live_size=0,build_size=0;
    char *build=read_whole(build_path,&build_size),*live=build?read_whole(live_path,&live_size):NULL;
    if(!build || !live || strncmp(live,"WINE REGISTRY Version 2",23) || strncmp(build,"WINE REGISTRY Version 2",23)) {
        note(HW_BUILD " system_reg_merge skipped build=%s live=%s\n",build?"read":"absent",live?"read":"absent");
        free(build);free(live);return;
    }
    /* the live keys, in an open-addressed table */
    unsigned live_keys=0,build_keys=0,added=0;
    size_t slots=1;
    unsigned build_lines=0;
    for(const char *p=live;p;p=strchr(p,'\n')) {if(*p=='\n')p++;if(*p=='[')live_keys++;}
    for(const char *p=build;p;p=strchr(p,'\n')) {if(*p=='\n')p++;if(*p=='['){build_lines++;build_keys++;}}
    /* W230: room for the live keys and every build key it may add; sized for the live ones
     * only, a small live file and a large build one filled the table and the probe never ended */
    while(slots<((size_t)live_keys+build_lines)*2+16) slots<<=1;
    struct reg_key *table=calloc(slots,sizeof(*table));
    /* W304: the two URL command values can grow when the configured browser profile is added. */
    size_t out_capacity=live_size+build_size+2048;
    char *out=table?malloc(out_capacity+1):NULL;
    if(!out) {note(HW_BUILD " system_reg_merge no_memory\n");free(table);free(build);free(live);return;}
    for(const char *p=live;p && *p;) {
        const char *name;size_t len=reg_key_at(p,&name);
        if(len) {
            size_t i=(size_t)reg_key_hash(name,len)&(slots-1);
            while(table[i].name && !reg_key_equal(&table[i],name,len)) i=(i+1)&(slots-1);
            table[i].name=name;table[i].len=len;
        }
        p=strchr(p,'\n');if(p)p++;
    }
    memcpy(out,live,live_size);size_t used=live_size;
    if(used && out[used-1]!='\n') out[used++]='\n';
    /* each build block runs from its key line to the next key line */
    for(const char *p=already_done?NULL:build;p && *p;) {
        const char *name;size_t len=reg_key_at(p,&name);
        const char *next=strchr(p,'\n');next=next?next+1:p+strlen(p);
        if(!len) {p=next;continue;}
        const char *end=next;int values=0;
        while(*end && *end!='[') {
            if(*end=='"' || *end=='@') values=1;
            const char *nl=strchr(end,'\n');end=nl?nl+1:end+strlen(end);
        }
        size_t i=(size_t)reg_key_hash(name,len)&(slots-1);
        while(table[i].name && !reg_key_equal(&table[i],name,len)) i=(i+1)&(slots-1);
        /* a key without values comes back with its subkeys; Wine does not save it on its own */
        if(!table[i].name && values) {
            out[used++]='\n';
            memcpy(out+used,p,(size_t)(end-p));used+=(size_t)(end-p);
            if(out[used-1]!='\n') out[used++]='\n';
            table[i].name=name;table[i].len=len;added++;
        }
        p=end;
    }
    out[used]=0;
    unsigned updated=0;
    static const char *const browser_keys[]={"Software\\\\Classes\\\\http\\\\shell\\\\open\\\\command",
                                            "Software\\\\Classes\\\\https\\\\shell\\\\open\\\\command"};
    for(unsigned i=0;i<sizeof(browser_keys)/sizeof(browser_keys[0]);i++) {
        int r=reg_sync_default(out,&used,out_capacity,build,build_size,browser_keys[i]);
        if(r<0) {note(HW_BUILD " system_reg_merge browser_handler_capacity key=%u\n",i);}
        else updated+=(unsigned)r;
    }
    /* Liberation Serif in place of Times New Roman (tools/wine_fonts.py stage_liberation_serif; GOG Diablo's
     * menus), once per app version with the key merge: Fonts and FontSubstitutes exist on every installed prefix. */
    static const char fonts_key[]="Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Fonts",
                      substitutes_key[]="Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\FontSubstitutes";
    static const struct {const char *key,*value;} build_values[]={
        {fonts_key,"Liberation Serif (TrueType)"},{fonts_key,"Liberation Serif Bold (TrueType)"},
        {fonts_key,"Liberation Serif Italic (TrueType)"},{fonts_key,"Liberation Serif Bold Italic (TrueType)"},
        {substitutes_key,"Times New Roman"}};
    unsigned values_added=0;
    for(unsigned i=0;!already_done && i<sizeof(build_values)/sizeof(build_values[0]);i++) {
        int r=reg_add_value(out,&used,out_capacity,build,build_size,build_values[i].key,build_values[i].value);
        if(r<0) note(HW_BUILD " system_reg_merge value_capacity value=%u\n",i);
        else values_added+=(unsigned)r;
    }
    int rc=0;
    /* W230: never write unless both files look whole (the prefix's registry is about 1.4 MB and
     * 7000 keys); a cut read would replace system.reg with a fragment (W229) */
    if(live_size<(256u<<10) || build_size<(256u<<10) || live[live_size-1]!='\n' || build[build_size-1]!='\n' ||
       live_keys<1000 || build_keys<1000) {
        note(HW_BUILD " system_reg_merge implausible live_bytes=%zu build_bytes=%zu live_keys=%u build_keys=%u\n",
             live_size,build_size,live_keys,build_keys);
        free(out);free(table);free(build);free(live);return;
    }
    if(added || updated || values_added) {
        int fd=open(temp_path,O_CREAT|O_TRUNC|O_WRONLY,0666);
        size_t done=0;
        while(fd>=0 && done<used) {ssize_t n=write(fd,out+done,used-done);if(n<=0)break;done+=(size_t)n;}
        if(fd<0 || done!=used || fsync(fd)) rc=-1;
        if(fd>=0) close(fd);
        if(!rc) rc=sceKernelRename(temp_path,live_path);
        if(rc) unlink(temp_path);
    }
    note(HW_BUILD " system_reg_merge live_keys=%u build_keys=%u added=%u values_added=%u browser_handlers_updated=%u bytes=%zu rc=0x%08x\n",
         live_keys,build_keys,added,values_added,updated,added||updated||values_added?used:live_size,(unsigned)rc);
    if(!rc && (!already_done || added || updated || values_added)) {
        marker=open(marker_path,O_CREAT|O_WRONLY|O_TRUNC,0644);
        if(marker>=0) {
            char line[96];int n=snprintf(line,sizeof(line),"%s added=%u\n",HW_BUILD,added);
            if(n>0 && write(marker,line,(size_t)n)!=n) note(HW_BUILD " system_reg_merge marker_short_write\n");
            close(marker);
        }
    }
    free(out);free(table);free(build);free(live);
}

#include "hw_install.h"  /* alpha-1: the first-run installer (uses note, read_whole and the loading screen) */
#include "hw_manage.h"  /* 2026-11-20: MANAGE INSTALLATION (OPTIONS on the loading screen) */
/* PoP D.7 (hardware 2026-11-13 and 14: forced restarts left the prefix's registry files at 0 bytes, and Wine's
 * boot stopped with "wine boot stopped"): a registry file that is empty or lost its header comes back from the
 * copy the last good start kept; a good one refreshes that copy.
 * 06.97 (runs 0560-0565): system.reg and system.reg.good were both 0 bytes after OrbisDesk was closed during a
 * black screen, though both had been written through an fsync'd temporary file; Wine's last save, whole, was left as
 * reg450000.tmp (killed between its write and its rename). So the good copy is never the only one: the previous
 * good copy moves to .good.prev before a new one is written, and a file that can't be used is looked for, in
 * order, in .good, .good.prev, then Wine's own leftover temporary files (regNNNN.tmp) of the same branch, the
 * largest. A file counts as whole when it has the header, its branch's line, ends with a full line, and (system.reg,
 * as merge_system_reg checks, W230) is at least 256 KiB. */
#define REG_PREFIX "/data/wine-prefix"
static int registry_whole(const char *data,size_t size,const char *branch,size_t minimum)
{
    static const char header[]="WINE REGISTRY Version 2\n;; All keys relative to ";
    const size_t header_len=sizeof(header)-1,branch_len=strlen(branch);
    if(!data || size<minimum || size<header_len+branch_len+1 || data[size-1]!='\n') return 0;
    if(strncmp(data,header,header_len) || strncmp(data+header_len,branch,branch_len)) return 0;
    const size_t rest=size-header_len-branch_len;  /* the branch line ends within 100 bytes (user.reg: its SID) */
    return memchr(data+header_len+branch_len,'\n',rest<100?rest:100)!=NULL;
}
/* data to path through path.tmp, fsync'd; 1 when written */
static int registry_write(const char *path,const char *data,size_t size)
{
    char temp[128];snprintf(temp,sizeof(temp),"%s.tmp",path);
    int fd=open(temp,O_CREAT|O_TRUNC|O_WRONLY,0666);
    size_t done=0;
    while(fd>=0 && done<size){ssize_t n=write(fd,data+done,size-done);if(n<=0)break;done+=(size_t)n;}
    int ok=fd>=0 && done==size && !fsync(fd);
    if(fd>=0) {fchmod(fd,0666);close(fd);}
    if(ok) ok=!rename(temp,path);
    if(!ok) unlink(temp);
    return ok;
}
static void guard_registry(void)
{
    static const struct {const char *name,*branch;size_t minimum;} files[]={
        {"system.reg","REGISTRY\\\\Machine",256u<<10},
        {"user.reg","REGISTRY\\\\User\\\\S-",64},
        {"userdef.reg","REGISTRY\\\\User\\\\.Default",64}};
    for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);i++){
        char live[96],good[104],prev[112];
        snprintf(live,sizeof(live),REG_PREFIX "/%s",files[i].name);
        snprintf(good,sizeof(good),"%s.good",live);
        snprintf(prev,sizeof(prev),"%s.good.prev",live);
        size_t size=0;char *data=read_whole(live,&size);
        if(registry_whole(data,size,files[i].branch,files[i].minimum)){
            /* the last good copy, if whole, becomes .good.prev (a rename: its data reached the disk long ago) */
            size_t good_size=0;char *good_data=read_whole(good,&good_size);
            int keep=registry_whole(good_data,good_size,files[i].branch,files[i].minimum);
            int same=keep && good_size==size && !memcmp(good_data,data,size);
            free(good_data);
            if(same) {note(HW_BUILD " registry_guard %s good_copy_current bytes=%lu\n",files[i].name,(unsigned long)size);free(data);continue;}
            int moved=keep && !rename(good,prev);
            int ok=registry_write(good,data,size);
            note(HW_BUILD " registry_guard %s good_copy_saved bytes=%lu ok=%d previous_kept=%d\n",files[i].name,
                 (unsigned long)size,ok,moved);
            free(data);continue;
        }
        free(data);data=NULL;
        const char *from=NULL;char found[96]={0};
        const char *const copies[]={good,prev};
        for(unsigned c=0;c<2 && !from;c++){
            data=read_whole(copies[c],&size);
            if(registry_whole(data,size,files[i].branch,files[i].minimum)) from=copies[c];
            else {free(data);data=NULL;}
        }
        if(!from){  /* Wine's leftover temporary files of this branch (server/registry.c save_branch), the largest */
            DIR *dir=pw_wine_opendir(0,REG_PREFIX);struct dirent *entry;
            while(dir && (entry=pw_wine_readdir(dir))){
                const size_t len=strlen(entry->d_name);
                if(len<8 || len>40 || strncmp(entry->d_name,"reg",3) || strcmp(entry->d_name+len-4,".tmp")) continue;
                char path[96];snprintf(path,sizeof(path),REG_PREFIX "/%s",entry->d_name);
                size_t tmp_size=0;char *tmp=read_whole(path,&tmp_size);
                if(registry_whole(tmp,tmp_size,files[i].branch,files[i].minimum) && (!data || tmp_size>size)){
                    free(data);data=tmp;size=tmp_size;snprintf(found,sizeof(found),"%s",path);from=found;
                } else free(tmp);
            }
            if(dir) pw_wine_closedir(dir);
        }
        if(!from){note(HW_BUILD " registry_guard %s damaged no_good_copy\n",files[i].name);continue;}
        int ok=registry_write(live,data,size);
        note(HW_BUILD " registry_guard %s restored from=%s bytes=%lu ok=%d\n",files[i].name,from,(unsigned long)size,ok);
        free(data);
    }
}
/* PoP D.7 (hardware 2026-11-14: a console that stopped answering had to be restarted, and the run log lost
 * its last lines): the run log reaches the disk every 2 seconds */
static void *log_sync(void *arg)
{
    (void)arg;
    for(;;){sceKernelUsleep(2000000);if(log_fd>=0)fsync(log_fd);}
    return NULL;
}
/* #354: one PWNEO line per start says what the console reports: whether it is a PS4 Pro (authentic Neo), whether
 * this process runs in Neo mode (the param.sfo Neo bit, set unless build-wine-hardware.py --no-neo), the SoC
 * id, the CPU frequency, the direct memory the title gets and, once RADV has loaded the GNM driver (after
 * pw_vk_probe), the GPU clock GNM reports. The CU count is not readable from an application: cu=unread; radv_cu and
 * radv_se are what RADV is told with PS4 PRO MODE on (docs/PS4_PRO_NEO.md). */
extern int32_t sceKernelGetMainSocId(void);
static void neo_report(void)
{
    const int authentic=sceKernelIsAuthenticNeo(),has=sceKernelHasNeoMode(),neo=sceKernelIsNeoMode();
    const unsigned soc=(unsigned)sceKernelGetMainSocId(),cpu_hz=(unsigned)sceKernelGetCpuFrequency();
    const unsigned long long dmem=(unsigned long long)sceKernelGetDirectMemorySize();
    /* sceGnmGetGpuCoreClockFrequency: no arguments, the clock in Hz; looked up in the modules already loaded */
    long long gpu_hz=-1;
    OrbisKernelModule handles[256];size_t count=0;
    if(!sceKernelGetModuleList(handles,sizeof(handles)/sizeof(handles[0]),&count))
        for(size_t i=0;i<count && i<sizeof(handles)/sizeof(handles[0]);i++){
            void *fn=NULL;
            if(!sceKernelDlsym((int32_t)handles[i],"sceGnmGetGpuCoreClockFrequency",&fn) && fn){
                gpu_hz=(long long)((uint32_t(*)(void))fn)();break;
            }
        }
    const char *model=authentic==1?"pro":authentic==0?"base":"unknown";
    note(HW_BUILD " PWNEO model=%s authentic_neo=%d has_neo=%d neo_mode=%d soc=%#x cpu_hz=%u gpu_hz=%lld dmem=%llu cu=unread radv_cu=%d radv_se=%d\n",
         model,authentic,has,neo,soc,cpu_hz,gpu_hz,dmem,
         neo==1?36:18,neo==1?4:2);  /* tools/vk-h0/patch-crema-neo.py: 4 engines of 9 CUs in Neo mode */
    /* #354: native/hw_overlay.c's PS4 PRO MODE is usable only on a Pro in Neo mode */
    {extern int pw_neo_pro,pw_neo_active;pw_neo_pro=authentic==1;pw_neo_active=neo==1;}
}
int main(void)
{
#if PW_IMAGE_VIEW_FD_RELEASE
    /* Development candidate only; the server reads this before releasing any image fd.
     * Respect an explicit environment override for the control run. Not access(): in this
     * title's libc it fails for every path (04.98 on hardware kept the release on with the
     * marker present); the kernel's stat with its own struct, as the other markers here. */
    OrbisKernelStat fd_release_marker;
    const int fd_release_off_rc=sceKernelStat("/data/orbisdesk/image-view-fd-release.off",&fd_release_marker);
    if(fd_release_off_rc==0)
        setenv("WINE_PS4_IMAGE_VIEW_FD_RELEASE","0",1);
    else setenv("WINE_PS4_IMAGE_VIEW_FD_RELEASE","1",0);
#endif
    /* 04.83: the native-fault lines of pw_wine_signals.c use thread-local storage, which the separate-process
     * PRX (pop-wine-child.prx, same object, no main here) cannot reach: only the title turns them on */
    extern int pw_native_fault_diag;
    pw_native_fault_diag=1;
    pw_brand_prepare_state();
    mkdir("/data/orbisdesk",0755);mkdir(HW_DIR,0777);
    char path[160];
    for(unsigned n=1;n<10000;n++){
        snprintf(path,sizeof(path),HW_DIR "/run-%04u.log",n);
        log_fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0644);
        if(log_fd>=0||errno!=EEXIST)break;
    }
    if(log_fd<0){panel("LOG OPEN FAILED","CLOSE THE APP AND REPORT THIS SCREEN");for(;;)sceKernelUsleep(1000000);}
    fchmod(log_fd,0644);
    {extern int pw_native_log_fd;pw_native_log_fd=log_fd;}  /* W253: platform/ps4/pw_wine_signals.c's lost-signal line */
    note(HW_BUILD " entered_launcher log=%s\n",path);
    note(HW_BUILD " app_version=" HW_VERSION " release=" HW_RELEASE "\n");
    /* 05.17: the stall sampler (platform/ps4/pw_stall_sample.c) runs only with its marker, next to this run's log */
    {
        struct stat marker;
        if(!stat("/data/orbisdesk/stallsample.on",&marker)) {
            char sample[192];
            snprintf(sample,sizeof(sample),"%.*s-sample.txt",(int)(strlen(path)-4),path);
            setenv("PW_STALLSAMPLE",sample,1);
            note(HW_BUILD " PWSAMPLE marker output=%s\n",sample);
        }
    }
    redirect_stderr();
#if PW_IMAGE_VIEW_FD_RELEASE
    {
        const char *applied=getenv("WINE_PS4_IMAGE_VIEW_FD_RELEASE");
        note(HW_BUILD " image_view_fd_release marker=/data/orbisdesk/image-view-fd-release.off stat_rc=0x%x marker_present=%d applied=%s\n",
             (unsigned)fd_release_off_rc,fd_release_off_rc==0,applied?applied:"(unset)");
        extern void pw_wine_resource_snapshot(const char *);
        pw_wine_resource_snapshot("title-start");
    }
#endif
    {pthread_t sync_thread;int sync_rc=pthread_create(&sync_thread,NULL,log_sync,NULL);note(HW_BUILD " log_sync rc=%d\n",sync_rc);}
    install_crash_handler();
    hang_start();
    trace_setup();
    /* Deliberately independent of trace.txt: bounded performance summaries, no verbose Wine channels. */
    {
        extern int pw_perf_level;
#if PW_PERF_DIAGNOSTICS
        pw_perf_level=1;
#endif
        struct stat control;
        int cpu=stat("/data/orbisdesk/perf-empty-submit-cpu.txt",&control)==0;
        /* Experimental process-local alert path. Control is read only at boot. */
        extern void pw_wine_thread_alert_configure(int,int);
        int native_alerts=stat("/data/orbisdesk/perf-thread-alert-server.txt",&control)!=0;
        pw_wine_thread_alert_configure(native_alerts,pw_perf_on());
        if(!native_alerts||pw_perf_on()) note(HW_BUILD " PWALERT config backend=%s\n",native_alerts?"kernel-event":"server-control");
        setenv("ORBISDESK_EMPTY_SUBMIT_CPU",cpu?"1":"0",1);
        if(pw_perf_on()||cpu) note(HW_BUILD " PWPERF config summaries=%d empty_submit=%s\n",pw_perf_on(),cpu?"cpu-control":"async-gfx");
        extern void pw_optrace_configure(uint64_t,int);
        pw_optrace_configure(sceKernelGetTscFrequency(),pw_perf_on());
        extern int pw_vk_perf_monitor_start(void);
        if(pw_perf_level) note(HW_BUILD " PWPERF monitor rc=%d\n",pw_vk_perf_monitor_start());
    }
    shader_cache_setup();
    home_link_claim();  /* a PS4 Home tile's game becomes this start's program (next.txt), before anything reads it */
    tile_screen_check();  /* and the start screen is the game's, from the first frame */
    loading(5,"PREPARING WINE");
    /* not in a relaunch that runs a program from the desktop (W043): a game's OPTIONS is not this menu's */
    {struct stat next;if(stat(HW_NEXT,&next))hw_manage_start();else manage_accepting=0;}
    boot_choose();  /* phase 10: Root, a forced mode, or the relaunch's mode */
    int net=(int)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    note(HW_BUILD " sysmodule_net rc=0x%08x\n",(unsigned)net);
    if(pw_trace_on()) platform_probes();  /* diagnostics of W001-W030; the paths they checked are in use since */
    /* W135: phase 5, whether 32-bit code can run natively (compatibility mode) on this
     * console; once per build (native/compat32_probe.c) */
    {
        extern int pw_compat32_probe(const char *marker,char *detail,size_t size);
        char detail[200];
        int native32=pw_compat32_probe(HW_DIR "/compat32-probe.txt",detail,sizeof(detail));
        note(HW_BUILD " compat32_probe native32=%d %s\n",native32,detail);
    }
    /* W070 (H1): Vulkan (Mesa RADV on GNM) in this ELF: the G001 probe, off screen, before
     * Wine starts; its device stays open while Wine runs. Lines start with PWVK. */
    note(HW_BUILD " vk_probe_start t_ms=%llu\n",(unsigned long long)(sceKernelGetProcessTime()/1000));
    pw_vk_probe();
    note(HW_BUILD " vk_probe_end t_ms=%llu\n",(unsigned long long)(sceKernelGetProcessTime()/1000));
    neo_report();
    pw_vk_runtime_init();
    pw_native_heap_report();
    pw_telemetry_init();
    note(HW_BUILD " experiment mangohud_layer=%s\n",PW_MANGOHUD_LAYER_ENABLED?"enabled":"disabled");
    /* Keep result evidence from earlier attempts, never accept it as this run. */
    const char *result="/data/wine-prefix/drive_c/orbis/" HW_RESULT;
    OrbisKernelStat previous;
    if(sceKernelStat(result,&previous)==0){
        char archived[192];snprintf(archived,sizeof(archived),"%s." HW_RESULT,path);
        int moved=sceKernelRename(result,archived);
        note(HW_BUILD " result_archived rc=0x%08x to=%s\n",(unsigned)moved,archived);
        if(moved){panel("RESULT ARCHIVE FAILED","READ THE FTP LOG");for(;;)sceKernelUsleep(1000000);}
    }
    /* alpha-1: the runtime the package carries, into /data on the first start of a build (native/hw_install.h).
     * Before the jailbreak: GoldHEN's escape from the sandbox takes /app0 away (W303's Root start found no
     * /app0/runtime, errno 2); the sandbox writes /data as Wine does there. */
    {
        char detail[96]={0};
        if(hw_install_runtime(detail,sizeof(detail))) {panel("INSTALL FAILED",detail);for(;;)sceKernelUsleep(1000000);}
    }
    if(boot_root) pw_hw_jailbreak();  /* phase 10: Root on the loading screen */
    if(boot_root && !jailbroken) {
        /* 04.10: no GoldHEN (or its jailbreak refused): the start goes on in the sandbox instead of failing */
        boot_root=0;
        FILE *mode=fopen(HW_BOOT_MODE,"w");
        if(mode){fputs("normal\n",mode);fclose(mode);}
        note(HW_BUILD " PWJB root_unavailable: continuing as normal\n");
    }
    hw_manage_checkpoint("after_jailbreak");  /* as root, before anything opens the prefix */
    guard_registry();
    merge_system_reg();
    /* W015: first GUI program on hardware, the PE64 window fixture of increment 24. */
    /* W038: the program comes from /data/orbisdesk/launch.txt when present: the first line
     * is the Windows path of the EXE, each further non-empty line one argument. A title
     * cannot start a second process, so this is how another program is chosen without
     * rebuilding. Without the file it is the explorer desktop at the 1280x720 output size,
     * with controller input (native/hw_pad.c); explorer runs until the app closes. */
    enum {MAX_LAUNCH_ARGS=16};  /* W265 (W263: PoP, Worms 3D): was 6, as the switch's */
    static char exe_arg[300],wine_args[MAX_LAUNCH_ARGS][300];
    char *args[30+MAX_LAUNCH_ARGS+MAX_SWITCH_ENV+HW_GPU_ENV_MAX]={"wine-" HW_BUILD,"--prepared-prefix",exe_arg,"--env=WINE_PS5_DESKTOP=1280x720"};
    int argc=4;
    snprintf(exe_arg,sizeof(exe_arg),"--wine-exe=" HW_EXE);
    /* W043: a program started from the desktop (HW_NEXT) comes first, once */
    FILE *launch=fopen(HW_NEXT,"r");
    if(launch) {switched=1;unlink(HW_NEXT);note(HW_BUILD " switched_program\n");}
    /* W262: the starter's working directory and variables for that program (pw_hw_switch_context) */
    static char context_dir[400],context_env[MAX_SWITCH_ENV][300];
    int context_envs=0;
    if(switched) {
        FILE *context=fopen(HW_NEXT_CONTEXT,"r");
        if(context) {
            char line[600];
            while(fgets(line,sizeof(line),context)) {
                line[strcspn(line,"\r\n")]=0;
                if(!strncmp(line,"dir=",4)) snprintf(context_dir,sizeof(context_dir),"%s",line+4);
                else if(!strncmp(line,"env=",4) && context_envs<MAX_SWITCH_ENV)
                    snprintf(context_env[context_envs++],sizeof(context_env[0]),"--env=%s",line+4);
            }
            fclose(context);
            unlink(HW_NEXT_CONTEXT);
            note(HW_BUILD " switch_context read dir=%s envs=%d\n",context_dir,context_envs);
        }
    }
    else launch=fopen("/data/orbisdesk/launch.txt","r");
    if(launch) {
        char line[320];int lines=0;  /* W265: arguments up to 299 characters, as the switch writes them */
        while(fgets(line,sizeof(line),launch)) {
            line[strcspn(line,"\r\n")]=0;
            if(!line[0]) continue;
            if(!lines++) snprintf(exe_arg,sizeof(exe_arg),"--wine-exe=%s",line);
            else if(argc<4+MAX_LAUNCH_ARGS) {
                snprintf(wine_args[argc-4],sizeof(wine_args[0]),"--wine-arg=%s",line);args[argc]=wine_args[argc-4];++argc;
            }
        }
        fclose(launch);
        note(HW_BUILD " launch_file lines=%d\n",lines);
        for(int i=0;i<context_envs;i++) args[argc++]=context_env[i];  /* W262 */
    } else {
        static char desktop[]="--wine-arg=/desktop=shell,1280x720";
        static char bigpicture[]="--wine-arg=/desktop=bigpicture,1280x720";
        bigpicture_boot=startup_bigpicture();
        args[argc++]=bigpicture_boot?bigpicture:desktop;
    }
    /* W044: the console's local time for Wine's clock, as a POSIX TZ (west of UTC is
     * positive). W047: on hardware the C library's clock, which Wine reads, is not the
     * time the console shows (W045: 9:11 PM in the taskbar at 2:30 AM local), so the zone
     * alone is not enough. The offset is the console's local time (sceRtc) minus the
     * C library's time, to the second; local times in Wine then match the console, UTC
     * ones keep the C library's error. The zone parameter remains the fallback. */
    static char tz_arg[48];int32_t zone=0,summer=0;
    TimeTable now_local;memset(&now_local,0,sizeof(now_local));
    time_t libc_now=time(NULL);
    long long east=LLONG_MIN;
    int rtc=sceRtcGetCurrentClockLocalTime(&now_local);
    if(!rtc) {
        /* days from 1970-01-01 to the console's local date (proleptic Gregorian) */
        long long y=now_local.year-(now_local.month<=2),era=(y>=0?y:y-399)/400,yoe=y-era*400;
        long long doy=(153*(now_local.month+(now_local.month>2?-3:9))+2)/5+now_local.day-1;
        long long days=era*146097+yoe*365+yoe/4-yoe/100+doy-719468;
        long long local=days*86400+now_local.hour*3600+now_local.minute*60+now_local.second;
        east=local-(long long)libc_now;
    } else if(!sceSystemServiceParamGetInt(ORBIS_SYSTEM_SERVICE_PARAM_ID_TIME_ZONE,&zone)) {
        if(sceSystemServiceParamGetInt(ORBIS_SYSTEM_SERVICE_PARAM_ID_SUMMERTIME,&summer)) summer=0;
        east=(long long)(zone+(summer?60:0))*60;
    }
    note(HW_BUILD " time_source rtc=0x%08x local=%04u-%02u-%02u %02u:%02u:%02u libc=%lld\n",(unsigned)rtc,now_local.year,now_local.month,
         now_local.day,now_local.hour,now_local.minute,now_local.second,(long long)libc_now);
    if(east!=LLONG_MIN) {
        long long west=-east,magnitude=west<0?-west:west;
        snprintf(tz_arg,sizeof(tz_arg),"TZ=LCL%c%lld:%02lld:%02lld",west<0?'-':'+',magnitude/3600,magnitude/60%60,magnitude%60);
        /* the C library here must honour it: check with its own localtime */
        setenv("TZ",tz_arg+3,1);tzset();
        struct tm shown;localtime_r(&libc_now,&shown);
        note(HW_BUILD " time_zone east_s=%lld tz=%s localtime=%02d:%02d:%02d\n",east,tz_arg+3,shown.tm_hour,shown.tm_min,shown.tm_sec);
        memmove(tz_arg+6,tz_arg,strlen(tz_arg)+1);memcpy(tz_arg,"--env=",6);
        args[argc++]=tz_arg;
    } else note(HW_BUILD " time_zone unavailable\n");
    /* W045: the user driver draws the wallpaper under every window (the desktop window
     * itself has no surface); the same file the registry names. */
    static char wallpaper[]="--env=WINE_PS5_WALLPAPER=/data/wine-prefix/drive_c/windows/orbis-hills.bmp";
    /* A PS4 Home tile's game (home_link_claim wrote HL_SESSION) runs without explorer, which is what puts the user's
     * own wallpaper over this default (orbis_restore_wallpaper): 05.28 showed orbis-hills around NFSMW. No desktop
     * belongs there, so no wallpaper: black around the game, as PLAY's full screen shows it. */
    static char no_wallpaper[]="--env=WINE_PS5_WALLPAPER=";
    struct stat home_session;
    const int home_tile=!stat(HL_SESSION,&home_session);
    args[argc++]=home_tile?no_wallpaper:wallpaper;
    if(home_tile) note(HW_BUILD " PWHOMELINK wallpaper none\n");
    /* W052: 64-bit GUI programs started from the desktop run as guests of this process
     * (kernelbase/ntdll of tools/build-guest-hw.py) instead of relaunching the title */
    static char guests[]="--env=WINE_PS4_GUESTS=1";
    args[argc++]=guests;
    /* off unless /data/orbisdesk/wow64-fast-crossings.txt holds "1\n" (docs/INPROC_SYNC.md) */
    static char fast_qpc[64]="--env=PW_WOW64_FAST_QPC_HZ=0";
    int qpc_fd=sceKernelOpen("/data/orbisdesk/wow64-fast-crossings.txt",O_RDONLY,0);
    if(qpc_fd>=0) {
        char value[3];
        ssize_t n=sceKernelRead(qpc_fd,value,sizeof(value));
        sceKernelClose(qpc_fd);
        if(n==2 && value[0]=='1' && value[1]=='\n') {
            extern uint64_t sceKernelGetTscFrequency(void);
            snprintf(fast_qpc,sizeof(fast_qpc),"--env=PW_WOW64_FAST_QPC_HZ=%llu",
                     (unsigned long long)sceKernelGetTscFrequency());
            note(HW_BUILD " PWWOW %s\n",fast_qpc+6);
        }
    }
    args[argc++]=fast_qpc;
    /* W078: Mesa's WGL/Zink (opengl32.dll) reports on Windows through stderr and
     * OutputDebugString (util/log ignores MESA_LOG_FILE there, W077); Wine logs the latter
     * as a warning of its seh channel, which goes to the run log. */
    /* W092: and which DLL fails to initialise (warn+module): loading MangoHud's layer gave
     * ERROR_DLL_INIT_FAILED (1114) in W091. W151: warn+module, not trace+module, which logged
     * every resource lookup (the Start menu's icons on each opening). */
    static char mesa_log[]="--env=WINEDEBUG=warn+module,trace+seh,trace+loaddll,warn+debugstr";
    /* alpha-1 (pw_trace.h): without traces, Wine's errors and warn+module (a DLL that fails to load or
     * initialise) only. Off: fixme (dozens of lines per program start), trace+seh (lines per exception,
     * on the faulting thread), trace+loaddll and debugstr (each OutputDebugString). */
    /* 04.70 (GTA IV's launcher, run-0056 of 20261125T004143Z: vc_redist.x86's MSI stopped in InstallFiles, "compressed
     * file wasn't installed", with no line saying why): warn+msi and warn+cabinet, which a working install never hits.
     * 04.72 (run-0062 of 20261125T025118Z: FDICopy succeeded but extracted nothing, silently; the same MSI and cab install
     * under the host's Wine, 32- and 64-bit): trace+msi and trace+cabinet, about 9000 lines per install, none otherwise.
     * 04.73: the trace (run-0081 of 20261125T104317Z) showed every file extracted and SetFileTime failing (futimens was
     * an SDK stub, now pw_wine_signals.c); back to warn+msi and warn+cabinet */
    static char release_log[]="--env=WINEDEBUG=fixme-all,warn+module,warn+msi,warn+cabinet";
    int debug_arg=argc;
    args[argc++]=pw_trace_on()?mesa_log:release_log;
    static char trace_env[]="--env=PW_TRACE=0";
    trace_env[sizeof(trace_env)-2]=pw_trace_on()?'1':'0';
    args[argc++]=trace_env;
    /* alpha-1: DXVK (64-bit programs, and 32-bit ones relaunched alone) unset logs at info into <exe>_d3d9.log and
     * friends in the program's folder. Never files; warnings with traces, errors without, to the run log (stderr).
     * The 32-bit world sets its own per program (fixtures/win32/orbis32host.c, C:\orbis\dxvkdebug.txt). */
    static char dxvk_path[]="--env=DXVK_LOG_PATH=none";
    static char dxvk_warn[]="--env=DXVK_LOG_LEVEL=warn",dxvk_error[]="--env=DXVK_LOG_LEVEL=error";
    static char dxvk_info[]="--env=DXVK_LOG_LEVEL=info",dxvk_workers[]="--env=PW_DXVK_WORKERS_TRACE=1";
    int dxvk_worker_trace=0;
#if PW_PERF_DIAGNOSTICS
    dxvk_worker_trace=pw_perf_on();
#endif
    args[argc++]=dxvk_path;
    args[argc++]=dxvk_worker_trace?dxvk_info:pw_trace_on()?dxvk_warn:dxvk_error;
    if(dxvk_worker_trace)args[argc++]=dxvk_workers;
    /* W086: the MangoHud Vulkan layer (implicit, registered in the prefix) is on for every
     * Vulkan and OpenGL (Zink) program */
    static char mangohud[]="--env=MANGOHUD=1";
    args[argc++]=mangohud;
    /* Hardware 2026-11-16: MangoJuice saved the HUD options and MangoHud ignored every one of them, drawing
     * its own defaults (fps, frametime, frame_timing, cpu_stats, gpu_stats). MangoHud looks for
     * $XDG_CONFIG_HOME, or $HOME/.config, plus /MangoHud/MangoHud.conf (src/config.cpp
     * enumerate_config_files, src/file_utils.cpp get_config_dir). HOME is /data/wine-home here
     * (platform/ps4/pw_wine_platform.c), a Unix path, and the layer is a PE inside the guest, so that name
     * resolves against the current drive and no candidate exists; MangoHud then kept its defaults. Name the
     * file MangoJuice writes and the overlay's Estadisticas reads, %APPDATA%\\MangoHud\\MangoHud.conf
     * (tools/build-wine-hardware.py, tools/console_state.py CONSOLE_OWNED_FILES). Where
     * C:\\mangohud\\MangoHud.conf exists MangoHud still reads that one first (its own Windows candidate, tried
     * before this variable): an escape hatch, and not a path anything here writes. */
    static char mangohud_conf[]="--env=MANGOHUD_CONFIGFILE=C:\\users\\orbis\\AppData\\Roaming\\MangoHud\\MangoHud.conf";
    args[argc++]=mangohud_conf;
    {   /* 06.01: a program on MangoHud's exclusion list (tools/build-guest-hw.py ps4_guest_no_hud) started on its own
         * gets DISABLE_MANGOHUD=1 here, which the layer's manifest honours. The kernelbase answer for such a program
         * did not reach its Vulkan loader: MDK (MDKD3D.EXE, translator mode, alone) loaded the i386 layer and faulted at
         * libMangoHud.dll+0x9352 again (06.00 run-0233, no "PWGUEST mangohud excluded" line; 05.07 run-0230 the same). */
        static const char *const no_hud[]={HW_MANGOHUD_EXCLUDED};  /* hw_mangohud_exclude.h, kernelbase's list too */
        static char disable_hud[]="--env=DISABLE_MANGOHUD=1";
        const char *path=exe_arg+sizeof("--wine-exe=")-1,*base=path;
        for(const char *at=path;*at;at++) if(*at=='\\' || *at=='/') base=at+1;
        for(unsigned i=0;i<sizeof(no_hud)/sizeof(no_hud[0]);i++) {
            const char *a=base,*b=no_hud[i];
            while(*a && *b && (*a|0x20)==*b) a++,b++;
            if(!*a && !*b) {
                args[argc++]=disable_hud;
                note(HW_BUILD " PWHUD excluded program=%s: DISABLE_MANGOHUD=1\n",base);
                break;
            }
        }
    }
    /* W087: wined3d without 3D, so dxgi only enumerates (the Khronos loader verifies registry
     * drivers with a DXGI factory, and MangoHud asks it for the GPU); its OpenGL init failed
     * and left no adapter (W086: VK_ERROR_INCOMPATIBLE_DRIVER).
     * W092: the loader's VK_* variables are gone: it reports running elevated under Wine and
     * ignores them (W091); it finds the driver and the layer through the registry. */
    static char d3d_config[]="--env=WINE_D3D_CONFIG=renderer=no3d";
    int d3d_arg=argc;
    args[argc++]=d3d_config;
    /* W116: a 32-bit program (PE32) runs under WoW64 with prospero-win's IA-32 translator.
     * Without the option wow64 falls back to wow64cpu.dll, which the prefix does not ship
     * (W015 dropped it with the PE64 fixture; W013/W014 passed it). */
    /* W137: phase 5A, 32-bit code runs natively in compatibility mode (wow64native, W135 probe);
     * wow64.dll falls back to wowprospero.dll when wow64native does not start */
    static char wow64_cpu[40]="--wow64-cpu=wow64native.dll";
    relaunch_profile_read(switched);
    int machine=pe_machine(exe_arg+11);
    /* W129: a program started on its own (relaunch or launch.txt) starts in its own folder, as
     * Explorer would open it; Wine takes the process's current directory from the Unix one.
     * W128: SuperMarioKart.exe (Blitz3D) loads SMK\*.x and its images by relative path and read
     * through a NULL pointer when they were not found. Only drive C: maps to the prefix. */
    if(switched || machine==0x14c) {
        const char *win=exe_arg+11;
        /* W181: the pad's key profile for this program, if C:\orbis\padmaps has one (native/hw_pad.c) */
        {extern void pw_hw_pad_profile(const char *exe);pw_hw_pad_profile(win);}
        /* W261: and the overlay's cursor mode for it (native/hw_overlay.c) */
        {extern void pw_hw_overlay_program(const char *exe,int load);pw_hw_overlay_program(win,1);}
        /* W262: the starter's working directory (next-context.txt), else the program's own folder */
        char starter_dir[420];
        if(context_dir[0]) snprintf(starter_dir,sizeof(starter_dir),"%s\\.",context_dir);
        if(windows_unix_path(context_dir[0]?starter_dir:win,program_cwd,sizeof(program_cwd))) {  /* phase 10: C: or D:..K: */
            char *dir=program_cwd;
            char *slash=strrchr(dir,'/');
            if(slash) *slash=0;
            /* W130: chdir is refused to the title (W129: EPERM); Wine gets the folder instead */
            struct stat st;
            if(stat(dir,&st) || !S_ISDIR(st.st_mode)) note(HW_BUILD " program_cwd missing dir=%s errno=%d\n",dir,errno);
            else {
                snprintf(program_dir_env,sizeof(program_dir_env),"--env=PW_PROGRAM_DIR=%s",dir);
                args[argc++]=program_dir_env;
                note(HW_BUILD " program_cwd dir=%s via=PW_PROGRAM_DIR\n",dir);
            }
        }
    }
    const char *cpu="native";
    /* W117: the first PE32 GUI run (W116) ended in a win32u system call that jumped to
     * address 0 right after Vulkan initialised; trace win32u OpenGL/Vulkan and the WoW64
     * system calls of 32-bit runs to name it. */
    /* W131: ddraw calls and file opens of 32-bit programs (SuperMarioKart.exe: an image Blitz loads comes
     * back NULL, W130); the Vulkan trace of W117 is no longer needed.
     * W155: those traces are gone too (warn for ddraw, file, virtual, section): with them SuperMarioKart
     * wrote 429,000 lines in 80 s (W153), one per draw call, texture change and file read. */
    static char pe32_log[]="--env=WINEDEBUG=warn+module,trace+seh,trace+loaddll,warn+debugstr,warn+ddraw,warn+file,warn+virtual,warn+section,warn+d3d,warn+vulkan,warn+dmloader,warn+dmsynth,warn+dmime,warn+dmusic";
    /* W127: a 32-bit program runs alone (no explorer, Khronos loader or MangoHud in its
     * process), so wined3d can render through its Vulkan renderer: DirectDraw and Direct3D 7
     * and older (SuperMarioKart.exe, Blitz3D), with fixed-function emulated in HLSL. */
    static char d3d_vulkan[]="--env=WINE_D3D_CONFIG=renderer=vulkan";
    /* W136: phase 5A, native 32-bit code needs signals the kernel delivers to Wine's own entry
     * (ntdll signal_x86_64.c, platform/ps4/pw_wine_signals.c); first on its own, with the
     * translator still running the program */
    static char native_signals[]="--env=PW_NATIVE_SIGNALS=1";
    /* W155: a 32-bit program runs as a title: the screen shows the area its windows cover
     * (ps5drv.c present_screen), so a game in an 800x600 window fills the screen */
    static char fit[]="--env=WINE_PS5_FIT=1";
    /* W167: prospero-win's 32-bit Vulkan call batching (W166, tools/build-winevulkan-batch.py) is
     * opt-in: without PW_VK_BATCH=1 its winevulkan sends every call as before (W166 was tested so).
     * W178: without its counters (PW_VK_BATCH_STATS, PW_VK_BATCH_FALLBACK_PROFILE) and without
     * wow64native's profiler (PW_NATIVE_PROFILE, PW_QPC_TSC_HZ), which measured the W159-W167 work. */
    static char vk_batch[]="--env=PW_VK_BATCH=1";
    if(machine==0x14c) {
        /* PR 147: wowprospero.dll for a relaunch set to "Exclusive, x86 translator" (relaunch_profile_read); its
         * signals are prospero-win's own, so PW_NATIVE_SIGNALS (wow64native's) is not set for it */
        const char *source;
        const char *backend=pw_hw_guest_cpu(wow64_cpu,sizeof(wow64_cpu),&source);
        int translator=!strcmp(backend,"wowprospero.dll");
        {extern void pw_cpu_profile_set_backend(int);pw_cpu_profile_set_backend(!translator);}
        args[argc++]=wow64_cpu;cpu=translator?"wowprospero":"wow64native";
        note(HW_BUILD " wow64_cpu backend=%s source=%s\n",backend,source);
        if(pw_trace_on()) args[debug_arg]=pe32_log;args[d3d_arg]=d3d_vulkan;
        if(!translator) args[argc++]=native_signals;
        args[argc++]=fit;args[argc++]=vk_batch;
    }
    /* B0 of the plan for 32-bit guests of explorer (pe32-en-explorer-plan.md): explorer with the raw
     * signal entry 32-bit code needs, while C:\orbis\wow64probe.txt exists; C:\orbis\wow64probe64.exe
     * then measures the low address space and initializes wow64native in this process */
    /* W235 (P8): explorer always has them now, for its 32-bit world (opening a PE32 runs it there,
     * tools/build-guest-hw.py); C:\orbis\pe32relaunch.txt brings back the relaunch for every PE32 and
     * explorer without them, as before B0 */
    else {
        OrbisKernelStat relaunch_marker;
        {extern void pw_cpu_profile_set_backend(int);pw_cpu_profile_set_backend(1);}
        if(sceKernelStat("/data/wine-prefix/drive_c/orbis/pe32relaunch.txt",&relaunch_marker)!=0) {
            args[argc++]=native_signals;
            args[argc++]=wow64_cpu;
            note(HW_BUILD " wow64world native_signals=1 cpu=wow64native.dll\n");
            /* 04.28 (docs/SHADER_CACHE.md): Alan Wake (32-bit, Zink) runs in this world at 11-17 fps with the GPU
             * 15-23% busy, and the world has never had W167's 32-bit Vulkan call batching: every Zink Vulkan call
             * is its own 32->64-bit crossing. Two opt-in markers for an A/B run, both read once here:
             * C:\orbis\vkbatch32.txt turns the batching on for the world's 32-bit programs (tested only in the
             * relaunch, W167-W169, never next to explorer's 64-bit guests); C:\orbis\nativeprofile.txt turns on
             * wow64native's per-thread profile (PW_NATIVE_PROFILE lines every ~2 s per 32-bit thread: time in
             * Unix calls, syscalls and FS switches; W165), which names the thread that limits the frame rate. */
            static char world_vk_batch[]="--env=PW_VK_BATCH=1",world_profile[]="--env=PW_NATIVE_PROFILE=1";
            OrbisKernelStat world_marker;
            /* 04.35: batching is on by default in the world (04.33 run-0275: zink's calls -58%, no PW_VK_BATCH
             * fatal in Alan Wake or GTA SA); C:\orbis\vkbatch32.off turns it off. vkbatch32.txt is no longer needed. */
            const int world_batch=sceKernelStat("/data/wine-prefix/drive_c/orbis/vkbatch32.off",&world_marker)!=0;
            const int world_prof=pw_perf_level>0 || sceKernelStat("/data/wine-prefix/drive_c/orbis/nativeprofile.txt",&world_marker)==0;
            if(world_batch) args[argc++]=world_vk_batch;
            if(world_prof) args[argc++]=world_profile;
            /* 04.30: without PW_QPC_TSC_HZ wow64native times its profile against a 20 ms measurement, which said
             * 3.43 GHz on the console (run-0252) where the TSC runs at ~1.6 GHz (W160): the shares were right, the
             * per-second rates and seconds about 2x off. The kernel's TSC frequency, as W160-W177 passed it. */
            static char world_tsc[48];
            if(world_prof) {
                snprintf(world_tsc,sizeof(world_tsc),"--env=PW_QPC_TSC_HZ=%llu",
                         (unsigned long long)sceKernelGetTscFrequency());
                args[argc++]=world_tsc;
            }
            note(HW_BUILD " wow64world vk_batch=%d native_profile=%d tsc_hz=%s\n",world_batch,world_prof,
                 world_prof?world_tsc+20:"-");
        } else note(HW_BUILD " wow64world off: pe32relaunch.txt\n");
    }
    /* W256: C:\orbis\winedebug.txt adds Wine debug channels to this run (W254: Vice City's second filter
     * graph, "trace+quartz,trace+devenum"); its first line, letters, digits and "+-,_" only */
    {
        static char user_debug[512];
        char extra[200];
        int fd=open("/data/wine-prefix/drive_c/orbis/winedebug.txt",O_RDONLY),kernel_fd=-1,open_errno=errno;
        /* W271 (W270: the file was there, rwx, and no line said so): the kernel's own open when libc's fails */
        if(fd<0) kernel_fd=sceKernelOpen("/data/wine-prefix/drive_c/orbis/winedebug.txt",0,0);
        if(fd>=0 || kernel_fd>=0) {
            ssize_t n=fd>=0?read(fd,extra,sizeof(extra)-1):sceKernelRead(kernel_fd,extra,sizeof(extra)-1);
            size_t len=0;
            if(fd>=0) close(fd); else {
                sceKernelClose(kernel_fd);
                note(HW_BUILD " PWBOOT winedebug libc open errno=%d, read with sceKernelOpen\n",open_errno);
            }
            if(n<0) n=0;
            extra[n]=0;
            while(len<(size_t)n && ((extra[len]>='a'&&extra[len]<='z')||(extra[len]>='A'&&extra[len]<='Z')||
                  (extra[len]>='0'&&extra[len]<='9')||strchr("+-,_",extra[len]))) len++;
            extra[len]=0;
            if(len && snprintf(user_debug,sizeof(user_debug),"%s,%s",args[debug_arg],extra)<(int)sizeof(user_debug)) {
                args[debug_arg]=user_debug;
                note(HW_BUILD " PWBOOT winedebug extra=%s\n",extra);
            } else note(HW_BUILD " PWBOOT winedebug ignored (empty or too long)\n");
        }
        /* W271 (W270: the file was there, rwx, and no line said so) */
        else {
            OrbisKernelStat debug_marker;
            if(sceKernelStat("/data/wine-prefix/drive_c/orbis/winedebug.txt",&debug_marker)==0)
                note(HW_BUILD " PWBOOT winedebug open_failed errno=%d kernel=%#x (the kernel sees the file)\n",
                     open_errno,(unsigned)kernel_fd);
        }
    }
    /* W264 (W262: every 32-bit program that loaded Mesa's i386 opengl32 ended the app; W263 went back to Wine's builtin):
     * C:\\orbis\\opengl32native.txt gives 32-bit programs Mesa's opengl32 (Zink) from syswow64; the 64-bit view has no
     * builtin opengl32 and keeps Mesa's either way
     * Alpha 2: Mesa's opengl32 is the default for 32-bit programs (every console run since W264 had the marker, which
     * an install never created, so a fresh install had no 32-bit OpenGL); C:\\orbis\\opengl32builtin.txt goes back to
     * Wine's builtin, and opengl32native.txt is no longer read. */
    {
        /* W267 (W266: Call of Duty alone stopped in zink's screen: the Khronos loader loaded DXVK's dxgi, which started
         * DXVK inside it): Wine's builtin dxgi, as explorer's world (AppDefaults\\explorer.exe, W190) */
        static char gl32_native[]="--env=WINEDLLOVERRIDES=opengl32=n,b;dxgi=b";
        OrbisKernelStat gl32_marker;
        /* PR 147: a relaunch with its own winecfg Libraries override of dxgi keeps it (relaunch_profile_read; MDK's
         * Direct3D 11 device is DXVK's and needs DXVK's dxgi, run-0155): each mode by its first letter (n, b) */
        static char gl32_profile[80];
        if(sceKernelStat("/data/wine-prefix/drive_c/orbis/opengl32builtin.txt",&gl32_marker)!=0) {
            if(profile_dxgi[0]) {
                char order[16];size_t n=0;
                for(const char *at=profile_dxgi;*at && n<sizeof(order)-2;) {
                    if(n) order[n++]=',';
                    order[n++]=*at;
                    while(*at && *at!=',') ++at;
                    if(*at==',') ++at;
                }
                order[n]=0;
                snprintf(gl32_profile,sizeof(gl32_profile),"--env=WINEDLLOVERRIDES=opengl32=n,b;dxgi=%s",order);
                args[argc++]=gl32_profile;
            } else args[argc++]=gl32_native;
            note(HW_BUILD " PWGL opengl32 native (default; opengl32builtin.txt turns it off) dxgi=%s\n",
                 profile_dxgi[0]?profile_dxgi:"b");
        }
    }
    if(pw_perf_level>0) {
        static char batch_stats[]="--env=PW_VK_BATCH_STATS=1";
        static char batch_fallback[]="--env=PW_VK_BATCH_FALLBACK_PROFILE=1";
        args[argc++]=batch_stats;args[argc++]=batch_fallback;
    }
    {
        struct stat control;
        static char descriptor_on[]="--env=PW_VK_DESCRIPTOR_CACHE=1";
        static char descriptor_off[]="--env=PW_VK_DESCRIPTOR_CACHE=0";
        int use_cache=stat("/data/orbisdesk/perf-descriptor-cache.off",&control)!=0;
        args[argc++]=use_cache?descriptor_on:descriptor_off;
        if(!use_cache||pw_perf_on()) note(HW_BUILD " PW_DESCRIPTOR_CACHE requested=%d\n",use_cache);
    }
    {   /* 05.09: driver switches from /data/orbisdesk/gpu-env.txt (hw_gpu_env.h), last so they win */
        static char gpu_env[HW_GPU_ENV_MAX][HW_GPU_ENV_LEN];
        FILE *file=fopen(HW_GPU_ENV,"r");
        if(file) {
            int rejected=0,taken=hw_gpu_env_parse(file,gpu_env,HW_GPU_ENV_MAX,&rejected);
            fclose(file);
            for(int i=0;i<taken;i++) args[argc++]=gpu_env[i];
            note(HW_BUILD " PWGPUENV file=%s taken=%d rejected=%d\n",HW_GPU_ENV,taken,rejected);
        }
    }
    {   /* 05.18: DXVK's defaults (hw_dxvk_defaults.h), after gpu-env.txt and the starter's variables: an explicit
         * DXVK_CONFIG keeps the options it names and gets the others */
        static char dxvk_config[1024];
        const char *user=NULL;
        for(int i=4;i<argc;i++) if(!strncmp(args[i],"--env=DXVK_CONFIG=",18)) user=args[i]+18;
        if(hw_dxvk_config(user,dxvk_config,sizeof(dxvk_config))) args[argc++]=dxvk_config;
        else note(HW_BUILD " PWDXVKCONFIG kept=user reason=too_long\n");
    }
    args[argc]=NULL;
    for(int i=2;i<argc;i++) note(HW_BUILD " launch_arg %s\n",args[i]);
    note(HW_BUILD " calling_wine_boot_main cpu=%s machine=0x%x t_ms=%llu\n",cpu,(unsigned)machine,(unsigned long long)(sceKernelGetProcessTime()/1000));
    loading(30,"STARTING WINE");
    {
        extern int pw_hw_framegen_prewarm(void);
        struct stat control;
        int prepare=stat("/data/orbisdesk/perf-fg-prewarm.off",&control)!=0;
        int prewarm=prepare?pw_hw_framegen_prewarm():0;
        if(prewarm<0||!prepare||pw_perf_on()) note(HW_BUILD " PWFG prewarm enabled=%d result=%d\n",prepare,prewarm);
    }
    sceKernelUsleep(1000000);
    hw_manage_checkpoint("before_wine");
    manage_accepting=0;  /* from here the pad is Wine's (native/hw_pad.c) */
    int rc=pw_wine_boot_main(argc,args);
    note(HW_BUILD " boot_main_return rc=%d\n",rc);
    char detail[96];snprintf(detail,sizeof(detail),"BOOT RETURNED CODE 0X%08X - READ THE FTP LOG",(unsigned)rc);
    panel("WINE BOOT STOPPED",detail);
    for(;;)sceKernelUsleep(1000000);
}
