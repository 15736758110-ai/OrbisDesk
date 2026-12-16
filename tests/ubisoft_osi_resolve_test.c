/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main baseline_main
#include "ubisoft_osi_test.c"
#undef main
static DWORD __attribute__((thiscall)) fixture_id(void *object)
{ return ((DWORD*)object)[1]; }
static void put32(void *p,DWORD v) { memcpy(p,&v,4); }
int main(void)
{
    BYTE *base=VirtualAlloc(NULL,0x1f00000,MEM_RESERVE,PAGE_NOACCESS);
    CHECK(base!=NULL); if (!base) return 1;
    CHECK(VirtualAlloc(base+0x1e13000,4096,MEM_COMMIT,PAGE_READWRITE)!=NULL);
    DWORD manager[16]={0},step[0x140/4]={0},subscription[4]={0};
    DWORD child[4]={0,0,0,0x70d4e505},complete[4]={0,0,0,0x70d4e546};
    DWORD fail[4]={0,0,0,0x1234},checkpoint[4]={0,0,0,0x5678};
    DWORD array[2]={(DWORD)(ULONG_PTR)subscription,(DWORD)(ULONG_PTR)subscription};
    put32(base+0x1e133a4,(DWORD)(ULONG_PTR)manager);
    put32((BYTE*)manager+0x18,(DWORD)(ULONG_PTR)array);
    put32((BYTE*)manager+0x1c,2u<<16);
    subscription[0]=(DWORD)(ULONG_PTR)step+0xe8;subscription[2]=0x80000000;
    step[0]=(DWORD)(ULONG_PTR)base+0x18d08b8;step[1]=0x70d4e55f;
    put32((BYTE*)step+0x11c,(DWORD)(ULONG_PTR)child);
    put32((BYTE*)step+0x120,(DWORD)(ULONG_PTR)complete);
    put32((BYTE*)step+0x124,(DWORD)(ULONG_PTR)fail);
    put32((BYTE*)step+0x128,(DWORD)(ULONG_PTR)checkpoint);
    DWORD ids[16]; BYTE states[16];
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x70d4e546,ids,states)==1);
    CHECK(ids[0]==0x70d4e55f && states[0]==3);
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x1234,ids,states)==1 && states[0]==4);
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x5678,ids,states));
    CHECK(!osi_resolve_steps(base,fixture_id,0xdeadbeef,0x70d4e546,ids,states));
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states));
    DWORD child_object[4]={0,0x70d4e505,0,0};
    child[0]=(DWORD)(ULONG_PTR)child_object;child[2]=0x80000000;child[3]=0;
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x70d4e546,ids,states)==1);
    child[0]=1; /* Invalid object pointer is not called or dereferenced. */
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x70d4e546,ids,states));
    child[0]=0;child[2]=0;child[3]=0x70d4e505;
    put32((BYTE*)step+0x120,0);
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states)==1 && states[0]==3);
    step[0]=(DWORD)(ULONG_PTR)base+0x19dc7a8;
    put32((BYTE*)step+0x11c,0);put32((BYTE*)step+0x12c,(DWORD)(ULONG_PTR)child);
    put32((BYTE*)step+0x130,(DWORD)(ULONG_PTR)checkpoint);
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states)==1);
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x5678,ids,states));
    subscription[2]=0;
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states));
    /* Copy-on-write subscription storage and invalid counts/handles. */
    subscription[2]=0x80000000;
    ((BYTE*)manager)[0x21]=1;
    put32((BYTE*)manager+0x24,(DWORD)(ULONG_PTR)array);
    put32((BYTE*)manager+0x28,2u<<16);
    CHECK(osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states)==1);
    put32((BYTE*)manager+0x28,513u<<16);
    CHECK(!osi_resolve_steps(base,fixture_id,0x70d4e505,0x9876,ids,states));
    put32((BYTE*)manager+0x28,0);
    /* Relocated image guards: success with no subscribers must not execute
     * fixture code; altered signatures and absolute operands are refused. */
    CHECK(VirtualAlloc(base,4096,MEM_COMMIT,PAGE_READWRITE)!=NULL);
    CHECK(VirtualAlloc(base+0x10d4000,4096,MEM_COMMIT,PAGE_READWRITE)!=NULL);
    CHECK(VirtualAlloc(base+0x50c000,4096,MEM_COMMIT,PAGE_READWRITE)!=NULL);
    IMAGE_DOS_HEADER *dos=(void*)base;dos->e_magic=IMAGE_DOS_SIGNATURE;dos->e_lfanew=128;
    IMAGE_NT_HEADERS32 *nt=(void*)(base+128);
    nt->Signature=IMAGE_NT_SIGNATURE;nt->FileHeader.Machine=IMAGE_FILE_MACHINE_I386;
    nt->OptionalHeader.SizeOfImage=0x1f00000;
    memcpy(base+0x10d45e0,"\x6a\x01\x6a\x00\x51\xb9",6);
    put32(base+0x10d45e6,(DWORD)(ULONG_PTR)base+0x1e3e000);
    memcpy(base+0x10d45ea,"\xe8\x71\x1b\xfd\xff\xc3",6);
    memcpy(base+0x50cb60,"\x55\x8b\xec\x83\xec\x14\x33\xc0\x56\x8b\x75\x08\x57",13);
    CHECK(osi_resolve_module(base,1,2,ids,states)==0);
    base[0x50cb60]^=1;CHECK(osi_resolve_module(base,1,2,ids,states)==-1);base[0x50cb60]^=1;
    base[0x10d45e6]^=1;CHECK(osi_resolve_module(base,1,2,ids,states)==-1);base[0x10d45e6]^=1;
    nt->FileHeader.Machine=IMAGE_FILE_MACHINE_AMD64;
    CHECK(osi_resolve_module(base,1,2,ids,states)==-1);
    VirtualFree(base,0,MEM_RELEASE);
    /* An unsupported executable must not receive a speculative completion. */
    HANDLE game=osi_open(); CHECK(game!=INVALID_HANDLE_VALUE);
    const BYTE request[]={0,16,0,0,1,0,0,0,0,0x70,0xd4,0xe5,5,0,0,0,0,0x70,0xd4,0xe5,0x46};
    CHECK(server_write(game,request,sizeof(request)));osi_tick();
    DWORD available=1;
    CHECK(PeekNamedPipe(game,NULL,0,NULL,&available,NULL) && available==0);
    CHECK(osi_resolve(1,2,ids,states)==-1);
    osi_stop();CloseHandle(game);
    puts(failures?"FAILED":"OK");return failures!=0;
}
