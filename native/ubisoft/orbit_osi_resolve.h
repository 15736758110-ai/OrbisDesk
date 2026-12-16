/* AC2 MissionStep resolution adapted from zwaetschge/assassins-creed-2-android,
 * runtime/src/ac2_orbit.c, commit 6c43065147e54043e8d3e34c9f61a84bee4a274d.
 * Copyright (c) 2026 zwaetschge
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
/* SPDX-License-Identifier: MIT */
#ifndef ORBIT_OSI_RESOLVE_H
#define ORBIT_OSI_RESOLVE_H
/* Validate a complete span before dereferencing the version-specific layout.
 * This is not a lifetime lock: enumeration runs synchronously from Orbit Update,
 * as in the upstream resolver, and is limited to the known AC2 build. */
static BOOL osi_memory_readable(const void *p,SIZE_T size)
{
    MEMORY_BASIC_INFORMATION m;
    ULONG_PTR at=(ULONG_PTR)p;
    if (!p || !size || at+size<at || !VirtualQuery(p,&m,sizeof(m))) return FALSE;
    return m.State==MEM_COMMIT && !(m.Protect&(PAGE_GUARD|PAGE_NOACCESS)) &&
        (m.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)) &&
        at+size<=(ULONG_PTR)m.BaseAddress+m.RegionSize;
}
typedef DWORD (__attribute__((thiscall)) *osi_get_id_fn)(void *);
static DWORD osi_resolve_u32(const void *p) { DWORD v; memcpy(&v,p,4); return v; }
static int osi_resolve_ids(DWORD handle,osi_get_id_fn get_id,DWORD empty,DWORD *hid,DWORD *gid)
{
    *hid=*gid=0;
    BYTE *h=(BYTE*)(ULONG_PTR)handle;
    if (!h || handle==empty || !osi_memory_readable(h,16)) return 0;
    *hid=osi_resolve_u32(h+12);
    if (osi_resolve_u32(h+8)&0x80000000u) {
        void *object=(void*)(ULONG_PTR)osi_resolve_u32(h);
        if (osi_memory_readable(object,16)) *gid=get_id(object);
    }
    return 1;
}
static int osi_resolve_match(DWORD hid,DWORD gid,DWORD target)
{ return target && (hid==target || gid==target); }
static unsigned osi_resolve_steps(BYTE *base,osi_get_id_fn get_id,DWORD scene,DWORD output,DWORD *steps,BYTE *values)
{
    if (!osi_memory_readable(base+0x1e133a4,4)) return 0;
    BYTE *manager=(BYTE*)(ULONG_PTR)osi_resolve_u32(base+0x1e133a4);
    if (!osi_memory_readable(manager,0x2c)) return 0;
    BYTE *src=manager+0x10;
    BYTE *array=src+(src[0x11]?0x14:0x08);
    DWORD count=(osi_resolve_u32(array+4)>>16)&0x3fff;
    DWORD *data=(DWORD*)(ULONG_PTR)osi_resolve_u32(array);
    if (!count || count>512 || !osi_memory_readable(data,count*4)) return 0;
    unsigned found=0;
    for (DWORD i=0;i<count;i++) {
        BYTE *h=(BYTE*)(ULONG_PTR)data[i];
        if (!osi_memory_readable(h,12) || !(osi_resolve_u32(h+8)&0x80000000u)) continue;
        DWORD sink=osi_resolve_u32(h);
        if (sink<0xe8) continue;
        BYTE *step=(BYTE*)(ULONG_PTR)(sink-0xe8);
        if (!osi_memory_readable(step,0x134)) continue;
        DWORD vt=osi_resolve_u32(step)-(DWORD)(ULONG_PTR)base;
        BOOL is_scene=vt==0x18d08b8, is_coord=vt==0x18d0e00 || vt==0x19dc7a8;
        if (!is_scene && !is_coord) continue;
        DWORD sid=get_id(step), ch=0,cg=0,p1h=0,p1g=0,p2h=0,p2g=0,p3h=0,p3g=0;
        DWORD axh=0,axg=0,axoh=0,axog=0,empty=(DWORD)(ULONG_PTR)base+0x1e3dcec;
        osi_resolve_ids(osi_resolve_u32(step+0x11c),get_id,empty,&ch,&cg);
        osi_resolve_ids(osi_resolve_u32(step+0x120),get_id,empty,&p1h,&p1g);
        osi_resolve_ids(osi_resolve_u32(step+0x124),get_id,empty,&p2h,&p2g);
        if (is_scene) osi_resolve_ids(osi_resolve_u32(step+0x128),get_id,empty,&p3h,&p3g);
        else {
            osi_resolve_ids(osi_resolve_u32(step+0x12c),get_id,empty,&axh,&axg);
            osi_resolve_ids(osi_resolve_u32(step+0x130),get_id,empty,&axoh,&axog);
        }
        if (!sid || (!osi_resolve_match(ch,cg,scene) &&
            !(is_coord && osi_resolve_match(axh,axg,scene)) && sid!=output)) continue;
        BYTE value=0;
        if (osi_resolve_match(p1h,p1g,output)) value=3;
        else if (osi_resolve_match(p2h,p2g,output)) value=4;
        else if (osi_resolve_match(p3h,p3g,output) || osi_resolve_match(axoh,axog,output)) continue;
        else if (!p1h && !p1g) value=3;
        else continue;
        BOOL duplicate=FALSE;
        for (unsigned j=0;j<found;j++) if (steps[j]==sid) duplicate=TRUE;
        if (!duplicate && found<16) { steps[found]=sid; values[found++]=value; }
    }
    return found;
}
/* -1 means unsupported executable; 0 means a known build with no matching step. */
static int osi_resolve_module(BYTE *base,DWORD scene,DWORD output,DWORD *steps,BYTE *values)
{
    static const BYTE signature[]={0x6a,0x01,0x6a,0x00,0x51,0xb9};
    static const BYTE receiver[]={0x55,0x8b,0xec,0x83,0xec,0x14,0x33,0xc0,0x56,0x8b,0x75,0x08,0x57};
    if (!base || !osi_memory_readable(base,4096)) return -1;
    const IMAGE_DOS_HEADER *dos=(const void*)base;
    if (dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 || dos->e_lfanew>3000) return -1;
    const IMAGE_NT_HEADERS32 *nt=(const void*)(base+dos->e_lfanew);
    if (nt->Signature!=IMAGE_NT_SIGNATURE || nt->FileHeader.Machine!=IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.SizeOfImage<=0x1e3dcf0 ||
        !osi_memory_readable(base+0x10d45e0,16) || memcmp(base+0x10d45e0,signature,sizeof(signature)) ||
        osi_resolve_u32(base+0x10d45e6)!=(DWORD)(ULONG_PTR)base+0x1e3e000 ||
        memcmp(base+0x10d45ea,"\xe8\x71\x1b\xfd\xff\xc3",6) ||
        !osi_memory_readable(base+0x50cb60,sizeof(receiver)) || memcmp(base+0x50cb60,receiver,sizeof(receiver))) return -1;
    union { BYTE *p; osi_get_id_fn fn; } get_id;
    get_id.p=base+0x10d45e0;
    return osi_resolve_steps(base,get_id.fn,scene,output,steps,values);
}
static int osi_resolve(DWORD scene,DWORD output,DWORD *steps,BYTE *values)
{
    return osi_resolve_module((BYTE*)GetModuleHandleA("AssassinsCreedIIGame.exe"),scene,output,steps,values);
}
static DWORD osi_resolve_be32(const BYTE *p)
{ return ((DWORD)p[0]<<24)|((DWORD)p[1]<<16)|((DWORD)p[2]<<8)|p[3]; }
#endif
