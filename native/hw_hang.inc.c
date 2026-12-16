/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Issue 284: the freeze report. Included once, by native/wine_hardware.c (log_fd, note, HW_BUILD, HW_VERSION).
 *
 * A thread of its own watches two beats: the screen's flips (platform/ps4/pw_wine_sink_ps4.c, pw_hw_hang_flip) and
 * the input thread's loop (native/hw_pad.c, pw_hw_hang_input). The app is frozen when the input loop has not turned
 * for the limit, or when no flip came for the limit while the pad, mouse or keyboard kept changing (someone is
 * pressing buttons and the screen does not answer; an idle desktop that stops flipping is not a freeze). It then
 * reads every thread's kernel record twice, a second apart (native/hw_hang.h), and writes where each of the app's
 * threads is to /data/orbisdesk/hang.log: its state, what it sleeps on, the kernel lock it is blocked on and its CPU
 * time in that second, with which ones flip and read input. Once per freeze; the watch re-arms when the beats move
 * again. The kernel's records are read without signals, so threads blocked in the kernel do not stop the report
 * (WinePS4 found its signal-based dump stuck on them), and into buffers allocated at start.
 *
 * The report holds the build, the program name and thread names: no paths, accounts or game data.
 * /data/orbisdesk/hang.txt: "0" turns the watch off; a number of seconds (3-120) is the limit (default 6).
 * /data/orbisdesk/hang-test.txt: the screen's thread blocks for 12 s once, 20 s after the first button press (the
 * console test; 06.08's minute after start fell in the boot, before any input). */
#include "hw_hang.h"
extern int sysctl(const int *,unsigned int,void *,size_t *,const void *,size_t);
extern int pthread_getthreadid_np(void);
const char *pw_hw_pad_program(void);  /* native/hw_pad.c: the program whose key profile is loaded, or "" */

#define HANG_LOG "/data/orbisdesk/hang.log"
#define HANG_SWITCH "/data/orbisdesk/hang.txt"
#define HANG_TEST "/data/orbisdesk/hang-test.txt"
#define HANG_NAME "pwhang"
enum {HANG_BUFFER=3u<<20,HANG_DEFAULT_S=6,HANG_TEXT=64u<<10};
static volatile uint64_t hang_flips,hang_loops,hang_input_us,hang_first_input_us;
static volatile int hang_flip_tid,hang_input_tid,hang_test;
static uint64_t hang_start_us;

void pw_hw_hang_flip(void)
{
    if(!hang_flip_tid) hang_flip_tid=pthread_getthreadid_np();
    __atomic_add_fetch(&hang_flips,1,__ATOMIC_RELAXED);
    if(hang_test==1 && hang_first_input_us && sceKernelGetProcessTime()-hang_first_input_us>20000000ull) {
        hang_test=2;
        note(HW_BUILD " PWHANG test_block tid=%d s=12\n",pthread_getthreadid_np());
        sceKernelUsleep(12000000);
    }
}
void pw_hw_hang_input(int changed)
{
    if(!hang_input_tid) hang_input_tid=pthread_getthreadid_np();
    __atomic_add_fetch(&hang_loops,1,__ATOMIC_RELAXED);
    if(changed) {
        hang_input_us=sceKernelGetProcessTime();
        if(!hang_first_input_us) hang_first_input_us=hang_input_us;
    }
}
/* a switch file's first bytes, or -1 when it is not there */
static int hang_read_switch(const char *path,char *text,int size)
{
    int fd=sceKernelOpen(path,0 /* O_RDONLY */,0);
    if(fd<0) return -1;
    int n=(int)sceKernelRead(fd,text,(size_t)size-1);
    sceKernelClose(fd);
    text[n>0?n:0]=0;
    return n>0?n:0;
}
static int hang_read_kernel(unsigned char *buffer,size_t *length)
{
    int mib[3]={1 /* CTL_KERN */,14 /* KERN_PROC */,0 /* KERN_PROC_ALL: a record per thread on the PS4 */};
    *length=HANG_BUFFER;
    /* ENOMEM: more threads than the buffer holds; the kernel filled it and *length says how much, so the records
     * read are still used (the app's threads may be among them) and the report says the list is partial */
    return sysctl(mib,3,buffer,length,NULL,0)?errno:0;
}
static void hang_write(int fd,const char *text)
{
    sceKernelWrite(fd,text,strlen(text));
}
static void hang_report(const char *reason,uint64_t stalled_us,unsigned char *before,unsigned char *now,char *text,
                        struct hang_layout *layout)
{
    size_t before_length=0,now_length=0;
    int before_rc=hang_read_kernel(before,&before_length);
    sceKernelUsleep(1000000);
    int now_rc=hang_read_kernel(now,&now_length);
    int pid=getpid();
    /* the layout is found once, from this thread's record (it named itself HANG_NAME) */
    const int now_ok=!now_rc || (now_rc==ENOMEM && now_length>0);
    if(!layout->size && now_ok) {
        hang_calibrate(layout,now,now_length,pid,pthread_getthreadid_np(),HANG_NAME);
        note(HW_BUILD " PWHANG layout size=%d pid=%d tid=%d name=%d stat=%d runtime=%d ok=%d\n",layout->size,layout->pid,
             layout->tid,layout->tdname,layout->stat,layout->runtime,layout->ok);
    }
    const uint64_t now_us=sceKernelGetProcessTime();
    const char *program=pw_hw_pad_program();
    int fd=sceKernelOpen(HANG_LOG,0x1 /* O_WRONLY */|0x200 /* O_CREAT */|0x400 /* O_TRUNC */,0666);
    char line[512];
    snprintf(line,sizeof(line),"OrbisDesk %s (%s) freeze report\nreason=%s stalled_s=%.1f uptime_s=%llu program=%s\n"
             "flips=%llu flip_tid=%d input_loops=%llu input_tid=%d last_input_s_ago=%.1f\n",HW_VERSION,HW_BUILD,reason,
             stalled_us/1e6,(unsigned long long)((now_us-hang_start_us)/1000000),program[0]?program:"-",
             (unsigned long long)hang_flips,hang_flip_tid,(unsigned long long)hang_loops,hang_input_tid,
             hang_input_us?(now_us-hang_input_us)/1e6:-1.0);
    if(fd>=0) hang_write(fd,line);
    int threads=0;
    if(!now_ok || !layout->size) {
        snprintf(text,HANG_TEXT,"kernel records: read=%d size=%d (no thread list)\n",now_rc,
                 now_rc?0:hang_record_size(now,now_length));
    } else {
        struct hang_role roles[]={{hang_flip_tid,"screen"},{hang_input_tid,"input"},{pthread_getthreadid_np(),"report"}};
        int n=snprintf(text,HANG_TEXT,"threads of pid %d (layout %s; cpu_ms over 1 s)%s:\n",pid,
                       layout->ok?"checked":"UNCHECKED",now_rc?" PARTIAL: more threads than the buffer holds":"");
        const int before_ok=!before_rc || (before_rc==ENOMEM && before_length>0);
        threads=hang_threads(text+n,HANG_TEXT-(size_t)n,layout,now,now_length,before_ok?before:NULL,before_length,pid,
                             roles,(int)(sizeof(roles)/sizeof(roles[0])));
    }
    if(fd>=0) {hang_write(fd,text);sceKernelClose(fd);}
    note(HW_BUILD " PWHANG report reason=%s stalled_s=%.1f threads=%d written=%d (" HANG_LOG ")\n",reason,stalled_us/1e6,
         threads,fd>=0);
}
static void *hang_watch(void *argument)
{
    const uint64_t limit_us=(uint64_t)(uintptr_t)argument*1000000ull;
    scePthreadRename(scePthreadSelf(),HANG_NAME);
    unsigned char *before=malloc(HANG_BUFFER),*now=malloc(HANG_BUFFER);
    char *text=malloc(HANG_TEXT);
    static struct hang_layout layout;
    if(!before || !now || !text) {note(HW_BUILD " PWHANG no_memory\n");return NULL;}
    uint64_t flips=0,loops=0,flip_at=sceKernelGetProcessTime(),loop_at=flip_at;
    int reported=0;
    for(;;) {
        sceKernelUsleep(500000);
        const uint64_t t=sceKernelGetProcessTime(),f=hang_flips,l=hang_loops,input=hang_input_us;
        if(f!=flips) {flips=f;flip_at=t;}
        if(l!=loops) {loops=l;loop_at=t;}
        const int screen=f && t-flip_at>=limit_us && input>flip_at+1000000;
        const int input_stuck=l && t-loop_at>=limit_us;
        if(!screen && !input_stuck) {reported=0;continue;}
        if(reported) continue;
        reported=1;
        hang_report(input_stuck?"input":"screen",t-(input_stuck?loop_at:flip_at),before,now,text,&layout);
    }
    return NULL;
}
static void hang_start(void)
{
    char text[16];
    hang_start_us=sceKernelGetProcessTime();
    int limit=HANG_DEFAULT_S;
    if(hang_read_switch(HANG_SWITCH,text,sizeof(text))>0) {
        limit=atoi(text);
        if(limit && limit<3) limit=3;
        if(limit>120) limit=120;
    }
    hang_test=hang_read_switch(HANG_TEST,text,sizeof(text))>=0;
    if(!limit) {note(HW_BUILD " PWHANG off (" HANG_SWITCH ")\n");return;}
    pthread_t thread;
    int rc=pthread_create(&thread,NULL,hang_watch,(void *)(uintptr_t)limit);
    note(HW_BUILD " PWHANG watch rc=%d limit_s=%d test=%d\n",rc,limit,hang_test);
}
