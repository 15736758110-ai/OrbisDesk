/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Issue 284: the freeze report's reading of the kernel's thread records (kern.proc.all), with no system calls, locks
 * or allocation, so tests/test_hang_report_host.py can run it on records it makes. The watch itself is
 * native/hw_hang.inc.c.
 *
 * A record is FreeBSD's struct kinfo_proc, one per thread of the system. The PS4's is longer than FreeBSD 9's (1088
 * bytes), so where its fields are is found in the watch thread's own record (hang_calibrate): the thread name it gave
 * itself, its process id and its thread id. The fields after the name sit where FreeBSD 9 has them relative to it:
 * ki_wmesg (what a sleeping thread waits on: umtxn a user mutex, nanslp a sleep, select, biord a disk read...) 17
 * bytes on, ki_lockname 44 on (with KI_LOCKBLOCK in ki_kiflag, 18 bytes before the name), ki_stat 6 before, and
 * ki_runtime (microseconds on CPU) 66 before. The watch thread is running when it reads its own record, so ki_stat
 * there must say SRUN; otherwise the layout is not the expected one and the report says so. */
#ifndef HW_HANG_H
#define HW_HANG_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {HANG_TDNAME_LEN=17,HANG_WMESG_LEN=9,HANG_LOCKNAME_LEN=9,HANG_KI_LOCKBLOCK=0x4};
enum {HANG_SIDL=1,HANG_SRUN,HANG_SSLEEP,HANG_SSTOP,HANG_SZOMB,HANG_SWAIT,HANG_SLOCK};
struct hang_layout {int size,pid,tid,tdname,wmesg,lockname,kiflag,stat,runtime,ok;};

static int hang_int(const unsigned char *record,int offset)
{
    int32_t v;memcpy(&v,record+offset,sizeof(v));return v;
}
static uint64_t hang_u64(const unsigned char *record,int offset)
{
    uint64_t v;memcpy(&v,record+offset,sizeof(v));return v;
}
/* the record size the buffer starts with (ki_structsize), or 0 when it is not a plausible kinfo_proc */
static int hang_record_size(const unsigned char *buffer,size_t length)
{
    if(length<4) return 0;
    int size=hang_int(buffer,0);
    return size>=1088 && size<=2048 && (size_t)size<=length?size:0;
}
/* the layout from the calling thread's own record, named name (at most 16 characters) */
static int hang_calibrate(struct hang_layout *layout,const unsigned char *buffer,size_t length,int pid,int tid,
                          const char *name)
{
    memset(layout,0,sizeof(*layout));
    int size=hang_record_size(buffer,length);
    size_t name_length=strlen(name);
    if(!size || !name_length || name_length>=HANG_TDNAME_LEN) return 0;
    for(size_t r=0;(r+1)*(size_t)size<=length;r++) {
        const unsigned char *record=buffer+r*(size_t)size;
        int pid_at=-1,tid_at=-1,name_at=-1;
        for(int o=48;o<=128 && pid_at<0;o+=4) if(hang_int(record,o)==pid) pid_at=o;
        if(pid_at<0) continue;
        for(int o=300;o+HANG_TDNAME_LEN<=size && o<=520 && name_at<0;o++)
            if(!memcmp(record+o,name,name_length+1)) name_at=o;
        if(name_at<0) continue;
        for(int o=(name_at+HANG_TDNAME_LEN+3)&~3;o+4<=size && tid_at<0;o+=4) if(hang_int(record,o)==tid) tid_at=o;
        if(tid_at<0) continue;
        layout->size=size;layout->pid=pid_at;layout->tid=tid_at;layout->tdname=name_at;
        layout->wmesg=name_at+HANG_TDNAME_LEN;layout->lockname=name_at+44;layout->kiflag=name_at-18;
        layout->stat=name_at-6;layout->runtime=name_at-66;
        layout->ok=record[layout->stat]==HANG_SRUN;
        return 1;
    }
    return 0;
}
static const char *hang_state(int stat)
{
    static const char *const names[]={"?","idle","run","sleep","stop","zombie","wait","lock"};
    return stat>=0 && stat<(int)(sizeof(names)/sizeof(names[0]))?names[stat]:"?";
}
/* a field of up to max characters, printable only */
static void hang_text(char *out,const unsigned char *field,int max)
{
    int n=0;
    for(;n<max && field[n];n++) out[n]=field[n]>=0x20 && field[n]<0x7f?(char)field[n]:'?';
    out[n]=0;
}
/* the runtime (microseconds) the thread tid had in an earlier read, or UINT64_MAX when it was not there */
static uint64_t hang_runtime_before(const struct hang_layout *layout,const unsigned char *buffer,size_t length,int pid,
                                    int tid)
{
    for(size_t r=0;(r+1)*(size_t)layout->size<=length;r++) {
        const unsigned char *record=buffer+r*(size_t)layout->size;
        if(hang_int(record,layout->pid)==pid && hang_int(record,layout->tid)==tid) return hang_u64(record,layout->runtime);
    }
    return UINT64_MAX;
}
/* one line per thread of process pid into out (at most size bytes, always terminated): its id, name, state, what it
 * waits on and its CPU time in the interval since before (another read, may be NULL), with the role a tid of roles
 * has; the number of threads */
struct hang_role {int tid;const char *name;};
static int hang_threads(char *out,size_t size,const struct hang_layout *layout,const unsigned char *now,size_t now_length,
                        const unsigned char *before,size_t before_length,int pid,const struct hang_role *roles,
                        int role_count)
{
    size_t at=0;int threads=0;
    if(size) out[0]=0;
    for(size_t r=0;(r+1)*(size_t)layout->size<=now_length;r++) {
        const unsigned char *record=now+r*(size_t)layout->size;
        if(hang_int(record,layout->pid)!=pid) continue;
        ++threads;
        int tid=hang_int(record,layout->tid),stat=record[layout->stat];
        char name[HANG_TDNAME_LEN+1],wmesg[HANG_WMESG_LEN+1],lockname[HANG_LOCKNAME_LEN+1],cpu[24]="-";
        hang_text(name,record+layout->tdname,HANG_TDNAME_LEN);
        hang_text(wmesg,record+layout->wmesg,HANG_WMESG_LEN);
        hang_text(lockname,record+layout->lockname,HANG_LOCKNAME_LEN);
        uint64_t runtime=hang_u64(record,layout->runtime);
        if(before) {
            uint64_t earlier=hang_runtime_before(layout,before,before_length,pid,tid);
            if(earlier!=UINT64_MAX && earlier<=runtime) snprintf(cpu,sizeof(cpu),"%llu",(unsigned long long)((runtime-earlier)/1000));
        }
        const char *role="";
        for(int i=0;i<role_count;i++) if(roles[i].tid==tid) role=roles[i].name;
        if(at>=size) continue;
        int n=snprintf(out+at,size-at,"  tid=%d name=%s state=%s wait=%s%s%s cpu_ms=%s total_s=%llu%s%s\n",tid,
                       name[0]?name:"-",hang_state(stat),stat==HANG_SSLEEP && wmesg[0]?wmesg:"-",
                       hang_int(record,layout->kiflag)&HANG_KI_LOCKBLOCK?" lock=":"",
                       hang_int(record,layout->kiflag)&HANG_KI_LOCKBLOCK?lockname:"",cpu,
                       (unsigned long long)(runtime/1000000),role[0]?" <- ":"",role);
        if(n<0) break;
        at+=(size_t)n;
        if(at>=size) {at=size;out[size-1]=0;}
    }
    return threads;
}
#endif
