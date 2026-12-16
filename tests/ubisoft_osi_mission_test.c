/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise resolved mission replies over the real bounded overlapped writer. */
#define main transport_baseline_main
#include "ubisoft_osi_test.c"
#undef main
static int server_read(HANDLE game, BYTE *bytes, DWORD size)
{
    DWORD offset=0;
    while (offset<size) {
        OVERLAPPED ov={0}; DWORD got=0;
        ov.hEvent=CreateEventW(NULL,TRUE,FALSE,NULL);
        if (!ov.hEvent) return 0;
        BOOL ok=ReadFile(game,bytes+offset,size-offset,&got,&ov);
        if (!ok && GetLastError()==ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent,2000)!=WAIT_OBJECT_0) CancelIoEx(game,&ov);
            ok=GetOverlappedResult(game,&ov,&got,TRUE);
        }
        CloseHandle(ov.hEvent);
        if (!ok || !got) return 0;
        offset+=got;
    }
    return 1;
}

static const DWORD resolved[]={0x70d4e55f,0xd97d1560};
static const BYTE states[]={3,4};
static int resolved_frame(void *unused,uint16_t id,unsigned char flags,const BYTE *body,size_t length)
{
    (void)unused;
    if (id!=1 || flags || length!=16) return 1;
    return osi_mission_enqueue(body,resolved,states,2);
}
static void check_reply(const BYTE *reply,const BYTE *pair)
{
    const BYTE transition[]={0,18,0,0,2},retired[]={0,16,0,0,4};
    for (unsigned i=0;i<2;i++) {
        const BYTE *m=reply+23*i;
        CHECK(!memcmp(m,transition,5) && !memcmp(m+5,pair,8));
        CHECK(osi_resolve_be32(m+13)==0 && osi_resolve_be32(m+17)==resolved[i]);
        CHECK(m[21]==0 && m[22]==states[i]);
    }
    CHECK(!memcmp(reply+46,retired,5) && !memcmp(reply+51,pair,16));
}
int main(void)
{
    if (transport_baseline_main()) return 1;
    const BYTE request[]={0,16,0,0,1,0x12,0x34,0x56,0x78,0x70,0xd4,0xe5,5,0,0,0,0,0x70,0xd4,0xe5,0x46};
    /* Feed resolved fixture frames through the production parser and writer.
     * The EXE-memory resolver has separate synthetic-object tests. */
    for (unsigned split=0;split<=sizeof(request);split++) {
        HANDLE game=osi_open();CHECK(game!=INVALID_HANDLE_VALUE);
        if (game==INVALID_HANDLE_VALUE) return 1;
        CHECK(osi_feed(&osi.decoder,request,split,resolved_frame,NULL));
        CHECK(osi_feed(&osi.decoder,request+split,sizeof(request)-split,resolved_frame,NULL));
        CHECK(osi_mission_flush(osi.peer));
        BYTE reply[67]={0};CHECK(server_read(game,reply,sizeof(reply)));check_reply(reply,request+5);
        BYTE repeated[42];memcpy(repeated,request,21);memcpy(repeated+21,request,21);
        CHECK(osi_feed(&osi.decoder,repeated,sizeof(repeated),resolved_frame,NULL));
        CHECK(osi_mission_flush(osi.peer));
        BYTE two[134]={0};CHECK(server_read(game,two,sizeof(two)));
        check_reply(two,request+5);check_reply(two+67,request+5);
        CHECK(osi_mission_queue(3,0,request+5,16));
        CHECK(osi_mission_queue(1,1,request+5,16));
        CHECK(osi_mission_queue(1,0,request+5,15));
        DWORD available=1;
        CHECK(PeekNamedPipe(game,NULL,0,NULL,&available,NULL) && !available);
        CloseHandle(game);osi_tick();CHECK(osi.peer==INVALID_HANDLE_VALUE);
    }
    HANDLE game=osi_open();CHECK(game!=INVALID_HANDLE_VALUE);
    /* Stop reading: eventually the persistent write is pending and the queue
     * fills. Closing must cancel that write before recycling its storage. */
    for (unsigned n=0;n<5000 && osi.peer!=INVALID_HANDLE_VALUE;n++) {
        if (!osi_mission_enqueue(request+5,resolved,states,2) || !osi_mission_flush(osi.peer)) osi_close();
    }
    CHECK(osi.peer==INVALID_HANDLE_VALUE);CHECK(!osi_tx.pending && !osi_tx.count);
    CloseHandle(game);
    game=osi_open();CHECK(game!=INVALID_HANDLE_VALUE);
    DWORD steps[16];BYTE values[16];
    for (unsigned i=0;i<16;i++) {steps[i]=i+1;values[i]=3;}
    CHECK(osi_mission_enqueue(request+5,steps,values,16));
    CHECK(osi_mission_flush(osi.peer));
    BYTE maximum[389];CHECK(server_read(game,maximum,sizeof(maximum)));
    CHECK(osi_resolve_be32(maximum+15*23+17)==16 && maximum[16*23+4]==4);
    CHECK(!osi_mission_enqueue(request+5,steps,values,17));
    osi_stop();CHECK(osi.peer==INVALID_HANDLE_VALUE);CloseHandle(game);
    puts(failures?"FAILED":"OK");return failures!=0;
}
