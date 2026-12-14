/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* DLL override presets for one program, shared by winecfg's Libraries tab (native/winecfg_execution.h) and the
 * in-game menu's DLL PRESET (Explorer's registry worker, platform/ps4/pw_overlay_registry_guest.inc.c). A preset is
 * offered only when the program (its EXE or a DLL beside it) imports the API and the replacement DLL is there.
 * Include after the Win32 declarations. */
#ifndef PW_DLL_PRESETS_H
#define PW_DLL_PRESETS_H
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "pw_dll_preset_table.h"  /* the presets and the pair helpers, plain C */

/* Inspect a PE import table without loading the game DLL. The map and every RVA are bounds-checked because these
 * files can come from imported games. The mask avoids reopening the same DLL for each preset choice. */
static const char *const pw_preset_imports[]={"d3d8","d3d9","dxgi","d3d10","d3d10core","d3d11","d3d12","d3d12core",
    "ddraw","opengl32","dinput","dinput8","xinput1_1","xinput1_2","xinput1_3","xinput1_4","xinput9_1_0","dsound",
    "xaudio2_0","xaudio2_1","xaudio2_2","xaudio2_3","xaudio2_4","xaudio2_5","xaudio2_6","xaudio2_7",
    "xaudio2_8","xaudio2_9"};
enum {PW_PRESET_IMPORTS=sizeof(pw_preset_imports)/sizeof(pw_preset_imports[0])};
static inline DWORD pw_pe_import_mask(const WCHAR *path)
{
    HANDLE file=INVALID_HANDLE_VALUE,mapping=NULL;const BYTE *data=NULL;LARGE_INTEGER length;DWORD mask=0;
    DWORD pe_offset;const IMAGE_FILE_HEADER *coff;const BYTE *optional;WORD optional_size,magic;DWORD import_rva;
    const IMAGE_SECTION_HEADER *sections;WORD section_count;
    file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE||!GetFileSizeEx(file,&length)||length.QuadPart<(LONGLONG)sizeof(IMAGE_DOS_HEADER)||length.QuadPart>0x10000000)goto done;
    mapping=CreateFileMappingW(file,NULL,PAGE_READONLY,0,0,NULL);if(!mapping)goto done;
    data=MapViewOfFile(mapping,FILE_MAP_READ,0,0,0);if(!data)goto done;
    const IMAGE_DOS_HEADER *dos=(const IMAGE_DOS_HEADER *)data;
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<0||(ULONGLONG)dos->e_lfanew+24>(ULONGLONG)length.QuadPart)goto done;
    pe_offset=(DWORD)dos->e_lfanew;
    if(*(const DWORD *)(data+pe_offset)!=IMAGE_NT_SIGNATURE)goto done;
    coff=(const IMAGE_FILE_HEADER *)(data+pe_offset+4);optional=data+pe_offset+24;optional_size=coff->SizeOfOptionalHeader;
    if((ULONGLONG)pe_offset+24+optional_size>(ULONGLONG)length.QuadPart||optional_size<2)goto done;
    magic=*(const WORD *)optional;
    if(magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC){if(optional_size<96+8+8||*(const DWORD *)(optional+92)<=1)goto done;import_rva=*(const DWORD *)(optional+96+8);}
    else if(magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC){if(optional_size<112+8+8||*(const DWORD *)(optional+108)<=1)goto done;import_rva=*(const DWORD *)(optional+112+8);}
    else goto done;
    section_count=coff->NumberOfSections;
    if(!import_rva||!section_count||section_count>96)goto done;
    sections=(const IMAGE_SECTION_HEADER *)(optional+optional_size);
    const ULONGLONG table_size=(ULONGLONG)section_count*sizeof(*sections);
    const ULONGLONG section_file_offset=(ULONGLONG)pe_offset+24+optional_size;
    if(section_file_offset+table_size>(ULONGLONG)length.QuadPart)goto done;
    ULONGLONG table_offset=0;BOOL mapped=FALSE;
    for(WORD i=0;i<section_count;i++){
        const DWORD va=sections[i].VirtualAddress,raw=sections[i].PointerToRawData,raw_size=sections[i].SizeOfRawData;
        const DWORD span=sections[i].Misc.VirtualSize>raw_size?sections[i].Misc.VirtualSize:raw_size;
        if(import_rva>=va&&import_rva-va<span&&import_rva-va<raw_size&&(ULONGLONG)raw+(import_rva-va)<(ULONGLONG)length.QuadPart){table_offset=(ULONGLONG)raw+(import_rva-va);mapped=TRUE;break;}
    }
    if(!mapped)goto done;
    for(unsigned i=0;i<256;i++){
        const ULONGLONG at=table_offset+(ULONGLONG)i*sizeof(IMAGE_IMPORT_DESCRIPTOR);
        if(at+sizeof(IMAGE_IMPORT_DESCRIPTOR)>(ULONGLONG)length.QuadPart)break;
        const IMAGE_IMPORT_DESCRIPTOR *desc=(const IMAGE_IMPORT_DESCRIPTOR *)(data+at);
        if(!desc->Name)break;
        ULONGLONG name_offset=0;BOOL name_mapped=FALSE;
        for(WORD j=0;j<section_count;j++){
            const DWORD va=sections[j].VirtualAddress,raw=sections[j].PointerToRawData,raw_size=sections[j].SizeOfRawData;
            if(desc->Name>=va&&desc->Name-va<raw_size&&(ULONGLONG)raw+(desc->Name-va)<(ULONGLONG)length.QuadPart){name_offset=(ULONGLONG)raw+(desc->Name-va);name_mapped=TRUE;break;}
        }
        if(!name_mapped)continue;
        const char *name=(const char *)(data+name_offset);size_t max=(size_t)((ULONGLONG)length.QuadPart-name_offset),n=0;
        while(n<max&&n<260&&name[n])n++;
        if(!n||n>=260||n==max)continue;
        char imported[260];memcpy(imported,name,n);imported[n]=0;
        if(n>4&&!lstrcmpiA(imported+n-4,".dll"))imported[n-4]=0;
        for(unsigned k=0;k<PW_PRESET_IMPORTS;k++)if(!lstrcmpiA(imported,pw_preset_imports[k]))mask|=1u<<k;
    }
done:
    if(data)UnmapViewOfFile(data);
    if(mapping)CloseHandle(mapping);
    if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);
    return mask;
}
/* path is a PE of target's architecture */
static inline BOOL pw_pe_matches(const WCHAR *target,const WCHAR *path)
{
    DWORD kind=0,read=0,signature=0;IMAGE_DOS_HEADER dos={0};IMAGE_FILE_HEADER image={0};LARGE_INTEGER offset={0};
    if(!GetBinaryTypeW(target,&kind))return FALSE;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE)return FALSE;
    BOOL ok=ReadFile(file,&dos,sizeof(dos),&read,NULL)&&read==sizeof(dos)&&dos.e_magic==IMAGE_DOS_SIGNATURE&&dos.e_lfanew>=0&&dos.e_lfanew<0x100000;
    offset.QuadPart=dos.e_lfanew;
    if(ok)ok=SetFilePointerEx(file,offset,NULL,FILE_BEGIN)&&ReadFile(file,&signature,sizeof(signature),&read,NULL)&&read==sizeof(signature)&&signature==IMAGE_NT_SIGNATURE&&
              ReadFile(file,&image,sizeof(image),&read,NULL)&&read==sizeof(image);
    CloseHandle(file);
    if(!ok)return FALSE;
    return kind==SCS_32BIT_BINARY?image.Machine==IMAGE_FILE_MACHINE_I386:
           kind==SCS_64BIT_BINARY?image.Machine==IMAGE_FILE_MACHINE_AMD64:FALSE;
}
/* The program's imports and those of the DLLs of its architecture beside it (at most 128), cached for the last path */
static inline DWORD pw_program_import_mask(const WCHAR *target)
{
    static WCHAR cached_path[MAX_PATH];static DWORD cached_mask;static BOOL cached;
    WCHAR pattern[MAX_PATH],directory[MAX_PATH],path[MAX_PATH];WIN32_FIND_DATAW entry;HANDLE find;unsigned inspected=0;
    if(!target||!target[0])return 0;
    if(cached&&!wcsicmp(cached_path,target))return cached_mask;
    lstrcpynW(cached_path,target,MAX_PATH);cached=TRUE;cached_mask=pw_pe_import_mask(target);
    lstrcpynW(directory,target,MAX_PATH);
    WCHAR *slash=wcsrchr(directory,L'\\');if(!slash)return cached_mask;
    slash[1]=0;
    int pattern_size=swprintf(pattern,MAX_PATH,L"%ls*.dll",directory);
    if(pattern_size<0||pattern_size>=MAX_PATH)return cached_mask;
    find=FindFirstFileW(pattern,&entry);if(find==INVALID_HANDLE_VALUE)return cached_mask;
    do{
        if(entry.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        if(++inspected>128)break;
        int written=swprintf(path,MAX_PATH,L"%ls%ls",directory,entry.cFileName);
        if(written<0||written>=MAX_PATH)continue;
        if(!pw_pe_matches(target,path))continue;
        WCHAR local_name[260];lstrcpynW(local_name,entry.cFileName,260);
        WCHAR *extension=wcsrchr(local_name,L'.');if(extension&&!wcsicmp(extension,L".dll"))*extension=0;
        for(unsigned k=0;k<PW_PRESET_IMPORTS;k++){
            WCHAR known[40];
            if(MultiByteToWideChar(CP_UTF8,0,pw_preset_imports[k],-1,known,40)&&!wcsicmp(local_name,known))cached_mask|=1u<<k;
        }
        cached_mask|=pw_pe_import_mask(path);
    }while(FindNextFileW(find,&entry));
    FindClose(find);return cached_mask;
}
static inline BOOL pw_import_has(DWORD mask,const char *wanted)
{
    for(unsigned i=0;i<PW_PRESET_IMPORTS;i++)if(!lstrcmpiA(wanted,pw_preset_imports[i]))return !!(mask&(1u<<i));
    return FALSE;
}
/* dll.dll beside the program (of its architecture) or in the system directory of its world */
static inline BOOL pw_native_dll_available(const WCHAR *target,const char *dll)
{
    DWORD kind=0;WCHAR path[MAX_PATH],local[MAX_PATH],name[40];const WCHAR *directory;
    if(!GetBinaryTypeW(target,&kind)||!MultiByteToWideChar(CP_UTF8,0,dll,-1,name,40))return FALSE;
    lstrcpynW(local,target,MAX_PATH);WCHAR *slash=wcsrchr(local,L'\\');
    WCHAR *other=wcsrchr(local,L'/');if(other&&(!slash||other>slash))slash=other;
    if(slash){
        slash[1]=0;
        int local_size=swprintf(path,MAX_PATH,L"%ls%ls.dll",local,name);
        if(local_size>=0&&local_size<MAX_PATH&&GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES&&pw_pe_matches(target,path))return TRUE;
    }
    directory=kind==SCS_32BIT_BINARY?L"C:\\windows\\syswow64\\":L"C:\\windows\\system32\\";
    int written=swprintf(path,MAX_PATH,L"%ls%ls.dll",directory,name);
    if(written<0||written>=MAX_PATH)return FALSE;
    return GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
}
static inline BOOL pw_dll_preset_offered(const WCHAR *target,DWORD mask,const char *id)
{
    if(!strcmp(id,"wine"))return TRUE;
    if(!strcmp(id,"d3d8"))return pw_import_has(mask,"d3d8")&&pw_native_dll_available(target,"d3d8");
    if(!strcmp(id,"d3d9"))return pw_import_has(mask,"d3d9")&&pw_native_dll_available(target,"d3d9");
    if(!strcmp(id,"d3d9dxgi"))return pw_import_has(mask,"d3d9")&&pw_native_dll_available(target,"d3d9")&&pw_import_has(mask,"dxgi");
    if(!strcmp(id,"d3d9wine"))return pw_import_has(mask,"d3d9");
    if(!strcmp(id,"d3d11"))
        return (pw_import_has(mask,"d3d11")||pw_import_has(mask,"d3d10")||pw_import_has(mask,"d3d10core"))&&
               pw_native_dll_available(target,"d3d10core")&&pw_native_dll_available(target,"d3d11")&&pw_native_dll_available(target,"dxgi");
    if(!strcmp(id,"d3d12"))
        return (pw_import_has(mask,"d3d12")||pw_import_has(mask,"d3d12core"))&&
               pw_native_dll_available(target,"d3d12")&&pw_native_dll_available(target,"d3d12core");
    if(!strcmp(id,"ddraw"))return pw_import_has(mask,"ddraw")&&pw_native_dll_available(target,"ddraw");
    if(!strcmp(id,"dinput"))return pw_import_has(mask,"dinput")&&pw_native_dll_available(target,"dinput");
    if(!strcmp(id,"opengl"))return pw_import_has(mask,"opengl32")&&pw_native_dll_available(target,"opengl32");
    if(!strcmp(id,"dinput8")){
        /* only a game's own dinput8.dll (a mod loader or wrapper) beside it */
        WCHAR local[MAX_PATH],directory[MAX_PATH];
        lstrcpynW(directory,target,MAX_PATH);WCHAR *slash=wcsrchr(directory,L'\\');
        if(!slash)return FALSE;
        slash[1]=0;
        int written=swprintf(local,MAX_PATH,L"%lsdinput8.dll",directory);
        return written>=0&&written<MAX_PATH&&GetFileAttributesW(local)!=INVALID_FILE_ATTRIBUTES&&
               pw_pe_matches(target,local)&&pw_import_has(mask,"dinput8");
    }
    return FALSE;
}
/* The presets offered for target (a full path; NULL or a bare name gets only the file-name ones): "wine", the known
 * games' presets for its file name (name, else target's), the ones its imports allow in table order, then the other
 * known games' (issue 216: a renamed EXE of a known game). d3d9: also the D3D8/D3D9 ones; the in-game menu leaves
 * d3d8/d3d9 to RENDERER. */
static inline unsigned pw_dll_presets(const WCHAR *target,const WCHAR *name,BOOL d3d9,const struct pw_dll_preset **out,
                                      unsigned max)
{
    unsigned count=0;DWORD kind=0,mask;char program[MAX_PATH];
    if(max)out[count++]=&pw_dll_preset_table[0];
    if(!name)name=target;
    if(!name||!WideCharToMultiByte(CP_UTF8,0,name,-1,program,sizeof(program),NULL,NULL))program[0]=0;
    for(unsigned i=1;i<PW_DLL_PRESETS&&count<max;i++)
        if(pw_dll_preset_for(&pw_dll_preset_table[i],program))out[count++]=&pw_dll_preset_table[i];
    if(target&&(wcschr(target,'\\')||wcschr(target,'/'))&&GetBinaryTypeW(target,&kind)){
        mask=pw_program_import_mask(target);
        for(unsigned i=1;i<PW_DLL_PRESETS&&count<max;i++){
            const char *id=pw_dll_preset_table[i].id;
            if(pw_dll_preset_known(&pw_dll_preset_table[i]))continue;
            if(!d3d9&&!strncmp(id,"d3d8",4))continue;
            if(!d3d9&&!strncmp(id,"d3d9",4))continue;
            if(pw_dll_preset_offered(target,mask,id))out[count++]=&pw_dll_preset_table[i];
        }
    }
    for(unsigned i=1;i<PW_DLL_PRESETS&&count<max;i++)
        if(pw_dll_preset_known(&pw_dll_preset_table[i])&&!pw_dll_preset_for(&pw_dll_preset_table[i],program))
            out[count++]=&pw_dll_preset_table[i];
    return count;
}
/* The preset a program's overrides ("name=order;...") are among the offered ones: a known game's own first (two
 * known games can share their DLLs), then any other but a known game's not its own; NULL for none (custom) */
static inline const struct pw_dll_preset *pw_dll_preset_current(const struct pw_dll_preset *const *offered,unsigned count,
                                                                const char *program,const char *dlls)
{
    for(unsigned i=0;i<count;i++)
        if(pw_dll_preset_for(offered[i],program)&&pw_dll_same_pairs(dlls,offered[i]->value))return offered[i];
    for(unsigned i=0;i<count;i++)
        if(!pw_dll_preset_known(offered[i])&&pw_dll_same_pairs(dlls,offered[i]->value))return offered[i];
    return NULL;
}
/* Overrides Wine cannot honor in the shared desktop guest: all but d3d8/d3d9 "builtin" of a 32-bit program (the
 * guest's own seed). target: a full path, or NULL when only the name is known (then d3d8/d3d9 builtin, which RENDERER
 * sets only for 32-bit programs, still counts as honored). */
static inline BOOL pw_dlls_need_separate(const WCHAR *target,const char *dlls)
{
    DWORD kind=0;char list[2048];
    if(!dlls||!*dlls)return FALSE;
    if(target&&(!GetBinaryTypeW(target,&kind)||kind!=SCS_32BIT_BINARY))return TRUE;
    lstrcpynA(list,dlls,sizeof(list));
    for(char *cursor=list;*cursor;){
        char *end=strchr(cursor,';');if(end)*end=0;
        char *equals=strchr(cursor,'=');if(!equals||equals==cursor||!equals[1])return TRUE;
        *equals++=0;
        if((strcmp(cursor,"d3d8")&&strcmp(cursor,"d3d9"))||strcmp(equals,"builtin"))return TRUE;
        if(!end)break;
        cursor=end+1;
    }
    return FALSE;
}
/* What an exclusive restart honors: dxgi through the relaunch profile (native/wine_hardware.c next-profile.txt),
 * d3d8/d3d9 "builtin" in the guest */
static inline BOOL pw_dlls_exclusive_ok(const char *dlls)
{
    char list[2048];lstrcpynA(list,dlls,sizeof(list));
    for(char *cursor=list;*cursor;){
        char *end=strchr(cursor,';');if(end)*end=0;
        char *equals=strchr(cursor,'=');if(!equals)return FALSE;
        *equals++=0;
        if(strcmp(cursor,"dxgi")&&((strcmp(cursor,"d3d8")&&strcmp(cursor,"d3d9"))||strcmp(equals,"builtin")))return FALSE;
        if(!end)break;
        cursor=end+1;
    }
    return TRUE;
}
#endif
