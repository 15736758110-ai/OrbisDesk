#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Explorer's SHARE SETTINGS registry reads (platform/ps4/pw_overlay_registry_guest.inc.c) against an in-memory model
of the Win32 registry calls they use; not Wine acceptance. With a MinGW compiler present, the whole file is also
compiled against the real Windows headers."""
from pathlib import Path
import shutil
import subprocess
import tempfile

r = Path(__file__).resolve().parents[1]
header = (r / 'platform/ps4/pw_overlay_registry_guest.inc.c').read_text()
a = header.index('/* SHARE SETTINGS (native/hw_overlay.c): the execution mode')
b = header.index('static void orbis_overlay_registry_poll(void)', a)
share = header[a:b]
assert 'orbis_overlay_registry_poll();orbis_overlay_share_poll();orbis_overlay_wine_poll();Sleep(150);' in header

code = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
typedef wchar_t WCHAR;typedef long LSTATUS;typedef unsigned long DWORD;typedef unsigned char BYTE;
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define MAX_PATH 260
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_MORE_DATA 234
#define ERROR_NO_MORE_ITEMS 259
#define ERROR_INVALID_NAME 123
#define KEY_READ 0x20019
#define REG_SZ 1
#define REG_DWORD 4
#define RRF_RT_REG_SZ 2
#define ERR(...) ((void)0)
#define wcsicmp wcscasecmp
#define debugstr_a(x) (x)
#include <stdarg.h>
/* Wine's wide printf reads %s as a wide string; glibc wants %ls */
static int win_swprintf(wchar_t *out,size_t n,const wchar_t *fmt,...){
 wchar_t f[256];size_t j=0;for(size_t i=0;fmt[i]&&j<250;i++){f[j++]=fmt[i];if(fmt[i]=='%'&&fmt[i+1]=='s'){f[j++]='l';}}f[j]=0;
 va_list ap;va_start(ap,fmt);int r=vswprintf(out,n,f,ap);va_end(ap);return r;}
#define swprintf win_swprintf
struct key {wchar_t path[300];};typedef struct key *HKEY;
static struct key hkcu={L""};
#define HKEY_CURRENT_USER (&hkcu)
struct value {const wchar_t *path,*name,*data;int type;};
static struct value values[64];static int nvalues;
static void put(const wchar_t *path,const wchar_t *name,const wchar_t *data,int type){values[nvalues++]=(struct value){path,name,data,type};}
static void join(wchar_t *out,const wchar_t *base,const wchar_t *sub){if(!sub||!*sub){wcscpy(out,base);return;}if(*base)swprintf(out,300,L"%ls\\%ls",base,sub);else wcscpy(out,sub);}
static int below(const wchar_t *path,const wchar_t *key){size_t n=wcslen(key);return !wcsncasecmp(path,key,n)&&(path[n]=='\\'||!path[n]);}
static LSTATUS RegOpenKeyExW(HKEY root,const wchar_t *sub,DWORD o,DWORD access,HKEY *out){
 wchar_t p[300];join(p,root->path,sub);
 for(int i=0;i<nvalues;i++)if(below(values[i].path,p)){*out=calloc(1,sizeof(struct key));wcscpy((*out)->path,p);return 0;}
 return ERROR_FILE_NOT_FOUND;}
static LSTATUS RegCloseKey(HKEY k){if(k!=&hkcu)free(k);return 0;}
static LSTATUS RegEnumKeyExW(HKEY k,DWORD index,wchar_t *name,DWORD *size,void *a,void *b,void *c,void *d){
 wchar_t seen[16][64];int n=0;size_t l=wcslen(k->path);
 for(int i=0;i<nvalues;i++){const wchar_t *p=values[i].path;if(!below(p,k->path)||!p[l])continue;p+=l+1;
  wchar_t child[64];int j=0;while(p[j]&&p[j]!='\\'){child[j]=p[j];j++;}child[j]=0;
  int dup=0;for(int s=0;s<n;s++)if(!wcscasecmp(seen[s],child))dup=1;if(!dup)wcscpy(seen[n++],child);}
 if((int)index>=n)return ERROR_NO_MORE_ITEMS;if(wcslen(seen[index])+1>*size)return ERROR_MORE_DATA;
 wcscpy(name,seen[index]);*size=wcslen(name);return 0;}
static LSTATUS RegGetValueW(HKEY k,const wchar_t *sub,const wchar_t *name,DWORD flags,DWORD *type,void *data,DWORD *size){
 wchar_t p[300];join(p,k->path,sub);
 for(int i=0;i<nvalues;i++)if(!wcscasecmp(values[i].path,p)&&!wcscasecmp(values[i].name,name)){
  if(values[i].type!=REG_SZ)return 13;
  DWORD need=(wcslen(values[i].data)+1)*sizeof(wchar_t);if(need>*size)return ERROR_MORE_DATA;
  memcpy(data,values[i].data,need);*size=need;return 0;}
 return ERROR_FILE_NOT_FOUND;}
static LSTATUS RegEnumValueW(HKEY k,DWORD index,wchar_t *name,DWORD *name_size,void *r,DWORD *type,BYTE *data,DWORD *data_size){
 DWORD seen=0;
 for(int i=0;i<nvalues;i++)if(!wcscasecmp(values[i].path,k->path)){
  if(seen++!=index)continue;
  if(wcslen(values[i].name)+1>*name_size)return ERROR_MORE_DATA;
  DWORD need=(wcslen(values[i].data)+1)*sizeof(wchar_t);if(need>*data_size)return ERROR_MORE_DATA;
  wcscpy(name,values[i].name);*name_size=wcslen(name);*type=values[i].type;memcpy(data,values[i].data,need);*data_size=need;return 0;}
 return ERROR_NO_MORE_ITEMS;}
static int WideCharToMultiByte(unsigned cp,DWORD f,const wchar_t *in,int n,char *out,int size,void *a,void *b){
 size_t l=wcslen(in);if((int)l>=size)return 0;for(size_t i=0;i<=l;i++){if(in[i]>127)return 0;out[i]=(char)in[i];}return (int)l+1;}
static int MultiByteToWideChar(unsigned cp,DWORD f,const char *in,int n,wchar_t *out,int size){
 size_t l=strlen(in);if((int)l>=size)return 0;for(size_t i=0;i<=l;i++){if((unsigned char)in[i]>127)return 0;out[i]=(unsigned char)in[i];}return (int)l+1;}
static char request[160],result[1024];static int render_choice=1;static LSTATUS render_status;
static int orbis_native_call(const char *req,char *reply,size_t size){
 if(!strcmp(req,"<overlay-share-poll>")){snprintf(reply,size,"%s",request);return 1;}
 assert(!strncmp(req,"<overlay-share-result>",22));assert(strlen(req)<1024);snprintf(result,sizeof(result),"%s",req+22);snprintf(reply,size,"-");return 1;}
static int orbis_overlay_render_read(const WCHAR *exe,LSTATUS *status){*status=render_status;return render_status?-1:render_choice;}
static int orbis_registry_traced(void){return 0;}
''' + share + r'''
static void ask(const char *exe){snprintf(request,sizeof(request),"get %s",exe);result[0]=0;orbis_overlay_share_poll();}
int main(void){
 const wchar_t *ex=L"Software\\OrbisDesk\\Execution";
 put(L"Software\\OrbisDesk\\Execution\\00aa",L"ExecutablePath",L"D:\\Games\\MDK\\MDK.EXE",REG_SZ);
 put(L"Software\\OrbisDesk\\Execution\\00aa",L"Mode",L"translator",REG_SZ);
 put(L"Software\\Wine\\AppDefaults\\mdk.exe\\DllOverrides",L"dxgi",L"native,builtin",REG_SZ);
 put(L"Software\\Wine\\AppDefaults\\mdk.exe\\DllOverrides",L"d3d9",L"builtin",REG_SZ);
 put(L"Software\\Wine\\AppDefaults\\mdk.exe\\DllOverrides",L"ddraw",L"",REG_SZ);
 put(L"Software\\Wine\\AppDefaults\\mdk.exe\\DllOverrides",L"number",L"1",REG_DWORD);
 ask("mdk.exe");assert(!strcmp(result,"0 translator 1 mdk.exe\tdxgi:native,builtin|d3d9:builtin|ddraw:"));
 /* an AppDefaults mode without a per-path profile; OrbisRunsAlone; nothing set; an unknown word is auto */
 put(L"Software\\Wine\\AppDefaults\\hl.exe",L"OrbisExecutionMode",L"Separate",REG_SZ);
 ask("hl.exe");assert(!strcmp(result,"0 separate 1 hl.exe\t"));
 put(L"Software\\Wine\\AppDefaults\\old.exe",L"OrbisRunsAlone",L"Y",REG_SZ);
 ask("old.exe");assert(!strcmp(result,"0 exclusive 1 old.exe\t"));
 put(L"Software\\Wine\\AppDefaults\\d3d11test64.exe",L"OrbisRunsAlone",L"Y",REG_SZ);
 ask("d3d11test64.exe");assert(!strcmp(result,"0 auto 1 d3d11test64.exe\t"));
 put(L"Software\\Wine\\AppDefaults\\odd.exe",L"OrbisExecutionMode",L"sideways",REG_SZ);
 ask("odd.exe");assert(!strcmp(result,"0 auto 1 odd.exe\t"));
 ask("none.exe");assert(!strcmp(result,"0 auto 1 none.exe\t"));
 /* the same name at two paths: same mode is fine, different modes give none */
 put(L"Software\\OrbisDesk\\Execution\\00bb",L"ExecutablePath",L"E:\\Copy\\mdk.exe",REG_SZ);
 put(L"Software\\OrbisDesk\\Execution\\00bb",L"Mode",L"translator",REG_SZ);
 ask("mdk.exe");assert(!strncmp(result,"0 translator 1 mdk.exe\t",23));
 values[nvalues-1].data=L"guest";
 ask("MDK.exe");assert(!strncmp(result,"0 - 1 MDK.exe\t",14));
 /* the renderer unread still sends the rest; an invalid name sends nothing else; idle sends nothing */
 render_status=5;ask("hl.exe");assert(!strcmp(result,"0 separate - hl.exe\t"));render_status=0;
 ask("x\\hl.exe");assert(!strcmp(result,"123 - - x\\hl.exe\t"));
 snprintf(request,sizeof(request),"-");result[0]=0;orbis_overlay_share_poll();assert(!result[0]);
 /* a long list stops at a whole entry, inside the worker's 800 bytes (the native call's buffer is 1024) */
 static wchar_t names[24][40];
 for(int i=0;i<24;i++){swprintf(names[i],40,L"averyveryverylongdllname%02d",i);put(L"Software\\Wine\\AppDefaults\\many.exe\\DllOverrides",names[i],L"native,builtin",REG_SZ);}
 ask("many.exe");char *tab=strchr(result,'\t');assert(tab && strlen(tab+1)<800 && strlen(tab+1)>700 && tab[strlen(tab)-1]=='n');
 (void)ex;
 puts("PASS: share registry reads: per-path mode, AppDefaults mode, OrbisRunsAlone, retired seeds, conflicting paths, DLL list with d3d8/d3d9, unread renderer, invalid name, idle, length bound");
 return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    (d / 'check.c').write_text(code)
    subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-misleading-indentation',
                    '-Wno-format-truncation', '-fsanitize=address,undefined', '-no-pie', str(d / 'check.c'), '-o',
                    str(d / 'check')], check=True)
    subprocess.run([str(d / 'check')], check=True, timeout=10)
    mingw = shutil.which('x86_64-w64-mingw32-gcc')
    if mingw:
        (d / 'pe.c').write_text('#define _WIN32_WINNT 0x0601\n#include <windows.h>\n#include <stdio.h>\n#include <wchar.h>\n'
                                '#define ERR(...) ((void)0)\n#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))\n'
                                '#define wcsicmp _wcsicmp\nstatic const char *debugstr_a(const char *s){return s;}\n'
                                'static BOOL orbis_native_call(const char *a,char *b,size_t c){return FALSE;}\n'
                                '#include "' + str(r / 'platform/ps4/pw_overlay_registry_guest.inc.c') + '"\n')
        subprocess.run([mingw, '-fsyntax-only', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-format-truncation',
                        str(d / 'pe.c')], check=True)
        print('PASS: the whole registry worker compiles against MinGW Windows headers')
    else:
        print('SKIP: no MinGW compiler; the PE compile check did not run')
