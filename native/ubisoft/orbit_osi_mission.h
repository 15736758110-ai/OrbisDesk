/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded asynchronous replies for AC2's local ServerBox mission gates. */
#ifndef ORBIT_OSI_MISSION_H
#define ORBIT_OSI_MISSION_H
#include "orbit_osi_resolve.h"
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
WINBASEAPI BOOL WINAPI CancelIoEx(HANDLE,LPOVERLAPPED);
#endif
#define OSI_MISSION_MAX_STEPS 16u
#define OSI_MISSION_REPLY_BYTES (OSI_MISSION_MAX_STEPS*23u+21u)
#define OSI_MISSION_QUEUE 32u
typedef struct osi_mission_tx {
    BYTE bytes[OSI_MISSION_QUEUE][OSI_MISSION_REPLY_BYTES];
    DWORD lengths[OSI_MISSION_QUEUE];
    unsigned head,count;
    DWORD offset,active;
    OVERLAPPED ov;
    BOOL pending;
} osi_mission_tx;
static osi_mission_tx osi_tx;
static void osi_mission_stop(HANDLE peer)
{
    if (osi_tx.pending) {
        DWORD ignored;
        CancelIoEx(peer,&osi_tx.ov);
        GetOverlappedResult(peer,&osi_tx.ov,&ignored,TRUE);
    }
    if (osi_tx.ov.hEvent) CloseHandle(osi_tx.ov.hEvent);
    memset(&osi_tx,0,sizeof(osi_tx));
}
static int osi_mission_enqueue(const BYTE *body,const DWORD *steps,const BYTE *values,unsigned count)
{
    if (!count || count>OSI_MISSION_MAX_STEPS || osi_tx.count==OSI_MISSION_QUEUE) {
        ubi_log("OSI policy=ac2-active-mission queue_rejected=1 closed=1");return 0;
    }
    unsigned slot=(osi_tx.head+osi_tx.count)%OSI_MISSION_QUEUE;
    BYTE *p=osi_tx.bytes[slot];
    for (unsigned i=0;i<count;i++) {
        BYTE *m=p+i*23;
        const BYTE transition[]={0,18,0,0,2};
        memcpy(m,transition,5);memcpy(m+5,body,8);memset(m+13,0,4);
        m[17]=(BYTE)(steps[i]>>24);m[18]=(BYTE)(steps[i]>>16);
        m[19]=(BYTE)(steps[i]>>8);m[20]=(BYTE)steps[i];m[21]=0;m[22]=values[i];
        ubi_log("OSI policy=ac2-active-mission step=%08lx state=%u",(unsigned long)steps[i],values[i]);
    }
    const BYTE retire[]={0,16,0,0,4};
    memcpy(p+count*23,retire,5);memcpy(p+count*23+5,body,16);
    osi_tx.lengths[slot]=count*23+21;osi_tx.count++;
    return 1;
}
static int osi_mission_queue(uint16_t id,unsigned char flags,const BYTE *body,size_t length)
{
    if (id!=1 || flags || length!=16) return 1;
    DWORD steps[OSI_MISSION_MAX_STEPS];BYTE values[OSI_MISSION_MAX_STEPS];
    DWORD scene=osi_resolve_be32(body+4),output=osi_resolve_be32(body+12);
    int count=osi_resolve(scene,output,steps,values);
    ubi_log("OSI policy=ac2-active-mission scene=%08lx output=%08lx matched=%d",(unsigned long)scene,(unsigned long)output,count);
    if (count<0) return 1; /* Different executable: no guessed offsets or reply. */
    /* Preserve the upstream PC stripped-data fallback for the verified build. */
    if (!count) {steps[0]=output;values[0]=3;count=1;}
    return osi_mission_enqueue(body,steps,values,(unsigned)count);
}
static int osi_mission_flush(HANDLE peer)
{
    /* Pending buffers remain stable. A non-reading game cannot block Update. */
    for (unsigned step=0;step<OSI_MISSION_QUEUE;step++) {
        DWORD wrote=0;
        if (osi_tx.pending) {
            if (!GetOverlappedResult(peer,&osi_tx.ov,&wrote,FALSE)) {
                if (GetLastError()==ERROR_IO_INCOMPLETE) return 1;
                return 0;
            }
            osi_tx.pending=FALSE;
        } else {
            if (!osi_tx.count) return 1;
            if (!osi_tx.ov.hEvent) osi_tx.ov.hEvent=CreateEventW(NULL,TRUE,FALSE,NULL);
            if (!osi_tx.ov.hEvent) return 0;
            ResetEvent(osi_tx.ov.hEvent);
            osi_tx.active=osi_tx.lengths[osi_tx.head]-osi_tx.offset;
            if (!WriteFile(peer,osi_tx.bytes[osi_tx.head]+osi_tx.offset,osi_tx.active,&wrote,&osi_tx.ov)) {
                if (GetLastError()!=ERROR_IO_PENDING) return 0;
                osi_tx.pending=TRUE;return 1;
            }
        }
        if (!wrote || wrote>osi_tx.active) return 0;
        osi_tx.offset+=wrote;
        if (osi_tx.offset==osi_tx.lengths[osi_tx.head]) {
            osi_tx.head=(osi_tx.head+1)%OSI_MISSION_QUEUE;
            osi_tx.count--;osi_tx.offset=0;
        }
    }
    return 1;
}
#endif
