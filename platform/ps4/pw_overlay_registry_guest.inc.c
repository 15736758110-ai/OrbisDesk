/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Explorer's independent registry worker. The existing kernelbase closer may
 * also poll: native render_taken admits exactly one consumer per request. */
#include "pw_execution_mode.h"
#include "pw_dll_presets.h"
static int orbis_overlay_render_read(const WCHAR *exe,LSTATUS *status)
{
    WCHAR key[160],value[32];DWORD size=sizeof(value);int choice=0;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\Direct3D",exe);
    *status=RegGetValueW(HKEY_CURRENT_USER,key,L"renderer",RRF_RT_REG_SZ,NULL,value,&size);
    if(*status && *status!=ERROR_FILE_NOT_FOUND) return -1;
    if(!*status && !wcsicmp(value,L"gl")) choice|=1;
    else if(!*status && wcsicmp(value,L"vulkan")) choice=-1;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\DllOverrides",exe);size=sizeof(value);
    *status=RegGetValueW(HKEY_CURRENT_USER,key,L"d3d9",RRF_RT_REG_SZ,NULL,value,&size);
    if(*status==ERROR_FILE_NOT_FOUND) *status=0;
    else if(*status) return -1;
    else if(value[0]=='b' || value[0]=='B') {if(choice>=0) choice|=2;}
    else if(value[0]!='n' && value[0]!='N') choice=-1;
    return choice;
}
static LSTATUS orbis_overlay_render_write(const WCHAR *exe,int choice)
{
    static const WCHAR *const dlls[]={L"d3d8",L"d3d9"};
    WCHAR key[160];LSTATUS status;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\Direct3D",exe);
    if(choice&1) status=RegSetKeyValueW(HKEY_CURRENT_USER,key,L"renderer",REG_SZ,L"gl",sizeof(L"gl"));
    else if((status=RegDeleteKeyValueW(HKEY_CURRENT_USER,key,L"renderer"))==ERROR_FILE_NOT_FOUND) status=0;
    if(status) return status;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\DllOverrides",exe);
    for(unsigned i=0;i<ARRAY_SIZE(dlls) && !status;i++) {
        if(choice&2) status=RegSetKeyValueW(HKEY_CURRENT_USER,key,dlls[i],REG_SZ,L"builtin",sizeof(L"builtin"));
        else if((status=RegDeleteKeyValueW(HKEY_CURRENT_USER,key,dlls[i]))==ERROR_FILE_NOT_FOUND) status=0;
    }
    return status;
}
/* OrbisDesk's trace switch (PW_TRACE=0|1, platform/ps4/pw_trace.h); unset counts as on. Read once. */
static BOOL orbis_registry_traced(void)
{
    static LONG traced=-1;
    if(traced<0) {
        WCHAR value[4];
        traced=!(GetEnvironmentVariableW(L"PW_TRACE",value,ARRAY_SIZE(value))==1 && value[0]=='0');
    }
    return traced;
}
static const char *orbis_overlay_share_mode(const WCHAR *exe);
/* EXECUTION MODE and DLL PRESET (native/hw_overlay.c, SYSTEM): the settings winecfg keeps (native/winecfg_execution.h)
 * for the program the menu edits */
static BOOL orbis_wine_d3d9_name(const char *name)
{
    return !strcmp(name,"d3d8") || !strcmp(name,"d3d9");
}
/* The program's full path: the launch's (remembered under OrbisDesk\Programs\<exe>), else the remembered one, else
 * the one execution profile with that name; "" when none is known (then only the name is used) */
static void orbis_wine_path(const WCHAR *exe,const WCHAR *given,WCHAR *path)
{
    WCHAR key[160],name[64],stored[MAX_PATH],found[MAX_PATH];
    DWORD size=MAX_PATH*sizeof(WCHAR);
    HKEY root,sub;
    int matches=0;
    swprintf(key,ARRAY_SIZE(key),L"Software\\OrbisDesk\\Programs\\%s",exe);
    path[0]=found[0]=0;
    if(given[0]) {
        const WCHAR *base=given;
        for(const WCHAR *at=given;*at;at++) if(*at=='\\' || *at=='/') base=at+1;
        if(base!=given && !wcsicmp(base,exe)) {
            lstrcpynW(path,given,MAX_PATH);
            RegSetKeyValueW(HKEY_CURRENT_USER,key,L"Path",REG_SZ,path,(DWORD)((wcslen(path)+1)*sizeof(WCHAR)));
            return;
        }
    }
    if(!RegGetValueW(HKEY_CURRENT_USER,key,L"Path",RRF_RT_REG_SZ,NULL,path,&size) && path[0]) return;
    path[0]=0;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\OrbisDesk\\Execution",0,KEY_READ,&root)) return;
    for(DWORD index=0;;index++) {
        size=ARRAY_SIZE(name);
        if(RegEnumKeyExW(root,index,name,&size,NULL,NULL,NULL,NULL)) break;
        if(RegOpenKeyExW(root,name,0,KEY_READ,&sub)) continue;
        size=sizeof(stored);
        if(!RegGetValueW(sub,NULL,L"ExecutablePath",RRF_RT_REG_SZ,NULL,stored,&size)) {
            const WCHAR *base=stored;
            for(const WCHAR *at=stored;*at;at++) if(*at=='\\' || *at=='/') base=at+1;
            if(!wcsicmp(base,exe)) {
                if(!matches) lstrcpynW(found,stored,MAX_PATH);
                else if(wcsicmp(found,stored)) matches=99;  /* two paths with this name: neither is chosen */
                matches++;
            }
        }
        RegCloseKey(sub);
    }
    RegCloseKey(root);
    if(matches==1) lstrcpynW(path,found,MAX_PATH);
}
/* The execution mode: the path's profile, else what SHARE SETTINGS reads for the name; -1 for two paths that differ */
static int orbis_wine_mode(const WCHAR *exe,const WCHAR *path)
{
    WCHAR normalized[MAX_PATH],key[MAX_PATH+64],stored[MAX_PATH],value[16];
    DWORD size=sizeof(stored);
    const char *name;
    if(path[0] && pw_execution_key(path,normalized,key) &&
       !RegGetValueW(HKEY_CURRENT_USER,key,L"ExecutablePath",RRF_RT_REG_SZ,NULL,stored,&size) && !wcsicmp(stored,normalized)) {
        size=sizeof(value);
        if(!RegGetValueW(HKEY_CURRENT_USER,key,L"Mode",RRF_RT_REG_SZ,NULL,value,&size)) return pw_execution_parse(value);
    }
    name=orbis_overlay_share_mode(exe);
    if(!strcmp(name,"-")) return -1;
    for(int i=0;i<PW_EXEC_COUNT;i++) {
        char word[16];
        if(WideCharToMultiByte(CP_UTF8,0,pw_execution_names[i],-1,word,sizeof(word),NULL,NULL) && !strcmp(word,name)) return i;
    }
    return PW_EXEC_AUTO;
}
/* AppDefaults\<exe>\DllOverrides as "name=order;..." (lower case): all of them, or without d3d8/d3d9 (RENDERER's) */
static void orbis_wine_dlls(const WCHAR *exe,BOOL d3d9,char *out,size_t size)
{
    WCHAR key[160],name[64],data[64];
    HKEY dlls;
    size_t at=0;
    out[0]=0;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\DllOverrides",exe);
    if(RegOpenKeyExW(HKEY_CURRENT_USER,key,0,KEY_READ,&dlls)) return;
    for(DWORD index=0;;index++) {
        DWORD name_size=ARRAY_SIZE(name),data_size=sizeof(data)-sizeof(WCHAR),type=0;
        char name8[64],data8[64];
        LSTATUS status;
        int written;
        memset(data,0,sizeof(data));
        status=RegEnumValueW(dlls,index,name,&name_size,NULL,&type,(BYTE *)data,&data_size);
        if(status==ERROR_NO_MORE_ITEMS) break;
        if(status || type!=REG_SZ || !data[0]) continue;
        if(!WideCharToMultiByte(CP_UTF8,0,name,-1,name8,sizeof(name8),NULL,NULL) ||
           !WideCharToMultiByte(CP_UTF8,0,data,-1,data8,sizeof(data8),NULL,NULL)) continue;
        for(char *c=name8;*c;c++) if(*c>='A' && *c<='Z') *c=(char)(*c-'A'+'a');
        for(char *c=data8;*c;c++) if(*c>='A' && *c<='Z') *c=(char)(*c-'A'+'a');
        if(!d3d9 && orbis_wine_d3d9_name(name8)) continue;
        written=snprintf(out+at,size-at,"%s%s=%s",at?";":"",name8,data8);
        if(written<0 || (size_t)written>=size-at) {out[at]=0;break;}
        at+=(size_t)written;
    }
    RegCloseKey(dlls);
}
/* The preset the overrides (d3d8/d3d9 aside) are, "custom" for none; and the ids offered, comma-separated, with the
 * current one even when its DLLs are gone */
static const char *orbis_wine_presets(const WCHAR *exe,const WCHAR *path,char *ids,size_t size)
{
    const struct pw_dll_preset *offered[16],*all[PW_DLL_PRESETS],*found;
    const char *current="custom";
    char dlls[2048],program[64];
    unsigned count=pw_dll_presets(path[0]?path:NULL,exe,FALSE,offered,ARRAY_SIZE(offered)),listed=0,kinds=0;
    size_t at=0;
    orbis_wine_dlls(exe,FALSE,dlls,sizeof(dlls));
    if(!WideCharToMultiByte(CP_UTF8,0,exe,-1,program,sizeof(program),NULL,NULL)) program[0]=0;
    /* the whole table, so a preset whose DLLs are gone is still named; a known game's own first (issue 216) */
    for(unsigned i=0;i<PW_DLL_PRESETS;i++)
        if(strncmp(pw_dll_preset_table[i].id,"d3d8",4) && strncmp(pw_dll_preset_table[i].id,"d3d9",4))
            all[kinds++]=&pw_dll_preset_table[i];
    if((found=pw_dll_preset_current(all,kinds,program,dlls))) current=found->id;
    ids[0]=0;
    for(unsigned i=0;i<count;i++) {
        int written;
        if(!strcmp(offered[i]->id,current)) listed=1;
        written=snprintf(ids+at,size-at,"%s%s",at?",":"",offered[i]->id);
        if(written<0 || (size_t)written>=size-at) {ids[at]=0;break;}
        at+=(size_t)written;
    }
    if(!listed && strcmp(current,"custom")) snprintf(ids+at,size-at,"%s%s",at?",":"",current);
    return current;
}
/* DLL OVERRIDES' rows, "name=order;..." with an empty order for none: the DLLs of the presets offered (ids), then the
 * program's other overrides; d3d8/d3d9 aside (RENDERER's). At most 12, as the screen shows. */
static void orbis_wine_rows(const WCHAR *exe,const char *ids,char *rows,size_t size)
{
    enum {ROWS=12};
    char names[ROWS][32],values[ROWS][32],dlls[2048],list[512],*pairs[32];
    unsigned count=0,n;
    size_t at=0;
    lstrcpynA(list,ids,sizeof(list));
    for(char *id=strtok(list,",");id;id=strtok(NULL,",")) {
        const struct pw_dll_preset *preset=pw_dll_preset_find(id);
        char value[256];
        if(!preset) continue;
        lstrcpynA(value,preset->value,sizeof(value));
        n=pw_dll_split_pairs(value,pairs,32);
        for(unsigned i=0;i<n && count<ROWS;i++) {
            char *equals=strchr(pairs[i],'='),*name=pairs[i];
            unsigned j;
            if(equals) *equals=0;
            if(!*name || pw_dll_renderer_name(name)) continue;
            for(j=0;j<count && strcmp(names[j],name);j++) ;
            if(j==count) {lstrcpynA(names[count],name,sizeof(names[0]));values[count++][0]=0;}
        }
    }
    orbis_wine_dlls(exe,FALSE,dlls,sizeof(dlls));
    n=pw_dll_split_pairs(dlls,pairs,32);
    for(unsigned i=0;i<n;i++) {
        char *equals=strchr(pairs[i],'='),*name=pairs[i];
        unsigned j;
        if(!equals) continue;
        *equals++=0;
        for(j=0;j<count && strcmp(names[j],name);j++) ;
        if(j==count) {
            if(count==ROWS) continue;
            lstrcpynA(names[count++],name,sizeof(names[0]));
        }
        lstrcpynA(values[j],equals,sizeof(values[0]));
    }
    rows[0]=0;
    for(unsigned i=0;i<count;i++) {
        int written=snprintf(rows+at,size-at,"%s%s=%s",at?";":"",names[i],values[i]);
        if(written<0 || (size_t)written>=size-at) {rows[at]=0;break;}
        at+=(size_t)written;
    }
}
/* What the kept d3d8/d3d9 overrides alone ask of the mode: '0' none, +1 they need separate processes, +2 an exclusive
 * restart would not honor them. The screen adds its own rows to predict the mode a save leaves. */
static char orbis_wine_kept(const WCHAR *exe,const WCHAR *path)
{
    char all[2048],kept[256],*pairs[32];
    unsigned n;
    size_t at=0;
    orbis_wine_dlls(exe,TRUE,all,sizeof(all));
    n=pw_dll_split_pairs(all,pairs,32);
    kept[0]=0;
    for(unsigned i=0;i<n;i++) {
        char name[32];
        const char *equals=strchr(pairs[i],'=');
        if(!equals || (size_t)(equals-pairs[i])>=sizeof(name)) continue;
        lstrcpynA(name,pairs[i],(int)(equals-pairs[i])+1);
        if(!pw_dll_renderer_name(name)) continue;
        int written=snprintf(kept+at,sizeof(kept)-at,"%s%s",at?";":"",pairs[i]);
        if(written<0 || (size_t)written>=sizeof(kept)-at) break;
        at+=(size_t)written;
    }
    return (char)('0'+(pw_dlls_need_separate(path[0]?path:NULL,kept)?1:0)+(kept[0] && !pw_dlls_exclusive_ok(kept)?2:0));
}
/* Writes the mode for the name (AppDefaults, and each execution profile of a path with that name) and the path's own
 * profile; refused (ERROR_INVALID_DATA) for automatic or inside the desktop while the overrides need separate */
static LSTATUS orbis_wine_mode_write(const WCHAR *exe,const WCHAR *path,int mode)
{
    WCHAR key[160],name[64],stored[MAX_PATH],normalized[MAX_PATH],profile[MAX_PATH+64];
    const WCHAR *word=pw_execution_names[mode];
    DWORD bytes=(DWORD)((wcslen(word)+1)*sizeof(WCHAR)),size;
    char dlls[2048];
    HKEY root,sub;
    LSTATUS status;
    orbis_wine_dlls(exe,TRUE,dlls,sizeof(dlls));
    if((mode==PW_EXEC_AUTO || mode==PW_EXEC_GUEST) && pw_dlls_need_separate(path[0]?path:NULL,dlls)) return ERROR_INVALID_DATA;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s",exe);
    if((status=RegSetKeyValueW(HKEY_CURRENT_USER,key,L"OrbisExecutionMode",REG_SZ,word,bytes))) return status;
    if((status=RegDeleteKeyValueW(HKEY_CURRENT_USER,key,L"OrbisRunsAlone"))==ERROR_FILE_NOT_FOUND) status=0;
    if(status) return status;
    if(path[0] && pw_execution_key(path,normalized,profile)) {
        if((status=RegSetKeyValueW(HKEY_CURRENT_USER,profile,L"ExecutablePath",REG_SZ,normalized,
                                   (DWORD)((wcslen(normalized)+1)*sizeof(WCHAR))))) return status;
        if((status=RegSetKeyValueW(HKEY_CURRENT_USER,profile,L"Mode",REG_SZ,word,bytes))) return status;
    }
    if(!RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\OrbisDesk\\Execution",0,KEY_READ,&root)) {
        for(DWORD index=0;!status;index++) {
            size=ARRAY_SIZE(name);
            if(RegEnumKeyExW(root,index,name,&size,NULL,NULL,NULL,NULL)) break;
            if(RegOpenKeyExW(root,name,0,KEY_READ|KEY_SET_VALUE,&sub)) continue;
            size=sizeof(stored);
            if(!RegGetValueW(sub,NULL,L"ExecutablePath",RRF_RT_REG_SZ,NULL,stored,&size)) {
                const WCHAR *base=stored;
                for(const WCHAR *at=stored;*at;at++) if(*at=='\\' || *at=='/') base=at+1;
                if(!wcsicmp(base,exe)) status=RegSetValueExW(sub,L"Mode",0,REG_SZ,(const BYTE *)word,bytes);
            }
            RegCloseKey(sub);
        }
        RegCloseKey(root);
    }
    RegFlushKey(HKEY_CURRENT_USER);
    return status;
}
/* A DLL name or order as winecfg writes them: letters, digits and "_.-" (an order also ","), at most 31 characters */
static BOOL orbis_wine_word(const char *word,BOOL order)
{
    size_t length=strlen(word);
    if(!length || length>31) return FALSE;
    for(const char *c=word;*c;c++)
        if(!((*c>='a' && *c<='z') || (*c>='A' && *c<='Z') || (*c>='0' && *c<='9') || *c=='_' || *c=='.' || *c=='-' ||
             (order && *c==','))) return FALSE;
    return TRUE;
}
/* DLL OVERRIDES' X: the overrides (d3d8/d3d9 kept) become "name=order;..." (empty: none); an automatic or desktop
 * program whose overrides then need it, or an exclusive one whose restart would not honor them, is set to Separate
 * processes, as winecfg does. The whole list is checked before anything is written. */
static LSTATUS orbis_wine_dlls_write(const WCHAR *exe,const WCHAR *path,const char *wanted)
{
    WCHAR key[160],name[64],order[64];
    char list[512],dlls[2048];
    HKEY root;
    LSTATUS status;
    int mode;
    if(strlen(wanted)>=sizeof(list)) return ERROR_INVALID_DATA;
    lstrcpynA(list,wanted,sizeof(list));
    for(char *cursor=list;*cursor;) {
        char *end=strchr(cursor,';'),*equals=strchr(cursor,'=');
        if(end) *end=0;
        if(!equals) return ERROR_INVALID_DATA;
        *equals=0;
        if(!orbis_wine_word(cursor,FALSE) || !orbis_wine_word(equals+1,TRUE)) return ERROR_INVALID_DATA;
        for(char *c=cursor;*c;c++) if(*c>='A' && *c<='Z') *c=(char)(*c-'A'+'a');
        if(pw_dll_renderer_name(cursor)) return ERROR_INVALID_DATA;  /* RENDERER's */
        *equals='=';
        if(!end) break;
        *end=';';cursor=end+1;
    }
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\DllOverrides",exe);
    if((status=RegCreateKeyExW(HKEY_CURRENT_USER,key,0,NULL,0,KEY_QUERY_VALUE|KEY_SET_VALUE,NULL,&root,NULL))) return status;
    for(DWORD index=0;;) {
        DWORD size=ARRAY_SIZE(name);
        char name8[64];
        status=RegEnumValueW(root,index,name,&size,NULL,NULL,NULL,NULL);
        if(status==ERROR_NO_MORE_ITEMS) {status=0;break;}
        if(status) break;
        if(WideCharToMultiByte(CP_UTF8,0,name,-1,name8,sizeof(name8),NULL,NULL)) {
            for(char *c=name8;*c;c++) if(*c>='A' && *c<='Z') *c=(char)(*c-'A'+'a');
            if(orbis_wine_d3d9_name(name8)) {index++;continue;}
        }
        if((status=RegDeleteValueW(root,name))) break;
    }
    for(char *cursor=list;!status && *cursor;) {
        char *end=strchr(cursor,';'),*equals=strchr(cursor,'=');
        if(end) *end=0;
        *equals++=0;
        MultiByteToWideChar(CP_UTF8,0,cursor,-1,name,ARRAY_SIZE(name));
        MultiByteToWideChar(CP_UTF8,0,equals,-1,order,ARRAY_SIZE(order));
        status=RegSetValueExW(root,name,0,REG_SZ,(const BYTE *)order,(DWORD)((wcslen(order)+1)*sizeof(WCHAR)));
        if(!end) break;
        cursor=end+1;
    }
    RegCloseKey(root);
    if(status) return status;
    orbis_wine_dlls(exe,TRUE,dlls,sizeof(dlls));
    mode=orbis_wine_mode(exe,path);
    if(mode<0) mode=PW_EXEC_AUTO;
    if(mode!=PW_EXEC_SEPARATE && !((mode==PW_EXEC_EXCLUSIVE || mode==PW_EXEC_TRANSLATOR) && pw_dlls_exclusive_ok(dlls)) &&
       pw_dlls_need_separate(path[0]?path:NULL,dlls))
        status=orbis_wine_mode_write(exe,path,PW_EXEC_SEPARATE);
    RegFlushKey(HKEY_CURRENT_USER);
    return status;
}
/* 05.83: one suggestion for DLL OVERRIDES' "+ ADD DLL", lowercase, once, not a row already nor RENDERER's */
static void orbis_wine_suggest_add(char names[][32],unsigned *count,const char *dll,const char *rows)
{
    char name[32];
    size_t length=strlen(dll);
    if(!length || length>=sizeof(name)) return;
    for(size_t i=0;i<=length;i++) name[i]=(char)(dll[i]>='A' && dll[i]<='Z'?dll[i]-'A'+'a':dll[i]);
    if(!orbis_wine_word(name,FALSE) || pw_dll_renderer_name(name)) return;
    for(const char *at=rows;at && *at;at=strchr(at,';')?strchr(at,';')+1:NULL)
        if(!strncmp(at,name,length) && at[length]=='=') return;
    for(unsigned i=0;i<*count;i++) if(!strcmp(names[i],name)) return;
    lstrcpynA(names[(*count)++],name,32);
}
/* 05.83: DLL OVERRIDES' "+ ADD DLL" suggestions, "a,b,...": the replaceable APIs the program imports (its EXE and the
 * DLLs beside it, pw_preset_imports, d3d8/d3d9 aside), then the DLLs of its architecture beside it; none already a
 * row; at most 24. Nothing without the program's path. */
static void orbis_wine_suggest(const WCHAR *path,const char *rows,char *out,size_t size)
{
    enum {MAX=24};
    char names[MAX][32];
    unsigned count=0,inspected=0;
    size_t at=0;
    WCHAR directory[MAX_PATH],pattern[MAX_PATH],file[MAX_PATH],*slash;
    WIN32_FIND_DATAW entry;
    HANDLE find;
    out[0]=0;
    if(!path[0]) return;
    DWORD mask=pw_program_import_mask(path);
    for(unsigned k=0;k<PW_PRESET_IMPORTS && count<MAX;k++)
        if(mask&(1u<<k)) orbis_wine_suggest_add(names,&count,pw_preset_imports[k],rows);
    lstrcpynW(directory,path,MAX_PATH);
    if((slash=wcsrchr(directory,L'\\'))) {
        int written;
        slash[1]=0;
        written=swprintf(pattern,MAX_PATH,L"%ls*.dll",directory);
        if(written>0 && written<MAX_PATH && (find=FindFirstFileW(pattern,&entry))!=INVALID_HANDLE_VALUE) {
            do {
                char name[64];
                size_t length;
                if(entry.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) continue;
                if(++inspected>128) break;
                written=swprintf(file,MAX_PATH,L"%ls%ls",directory,entry.cFileName);
                if(written<0 || written>=MAX_PATH || !pw_pe_matches(path,file)) continue;
                if(!WideCharToMultiByte(CP_UTF8,0,entry.cFileName,-1,name,sizeof(name),NULL,NULL)) continue;
                length=strlen(name);
                if(length>4 && !lstrcmpiA(name+length-4,".dll")) name[length-4]=0;
                orbis_wine_suggest_add(names,&count,name,rows);
            } while(count<MAX && FindNextFileW(find,&entry));
            FindClose(find);
        }
    }
    for(unsigned i=0;i<count;i++) {
        int written=snprintf(out+at,size-at,"%s%s",at?",":"",names[i]);
        if(written<0 || (size_t)written>=size-at) {out[at]=0;break;}
        at+=(size_t)written;
    }
}
/* "<overlay-wine-poll>": "-", or "get <exe>\t<path|->", "mode <n> <exe>\t<path|->", "save <exe>\t<path|->\t<list>[\t<n>]";
 * answered "<what> <status> <mode|-> <preset|custom|-> <kept|-> <exe>\t<ids>\t<rows>\t<suggestions>" (orbis_wine_kept,
 * orbis_wine_rows, orbis_wine_suggest: cut at a comma to fit) in the 1024-byte xinput profile buffer */
static void orbis_overlay_wine_poll(void)
{
    char request[1024],result[1024],ids[200],rows[512],suggest[400],word[16]={0},kept='-',*tab,*list=NULL,*name=NULL;
    const char *what=NULL,*preset="-";
    WCHAR exe[64],given[MAX_PATH],path[MAX_PATH];
    LSTATUS status=0;
    int mode=-1,value=-1;
    if(!orbis_native_call("<overlay-wine-poll>",request,sizeof(request)) || !(tab=strchr(request,'\t'))) return;
    *tab++=0;
    if(!strncmp(request,"get ",4)) {what="get";name=request+4;}
    else if(!strncmp(request,"mode ",5) && request[5]>='0' && request[5]<'0'+PW_EXEC_COUNT && request[6]==' ') {
        what="mode";value=request[5]-'0';name=request+7;
    } else if(!strncmp(request,"save ",5) && (list=strchr(tab,'\t'))) {
        char *wanted;
        what="save";name=request+5;*list++=0;
        /* issue 216: a known game's preset brings its execution mode, "\t<n>" after the list */
        if((wanted=strchr(list,'\t'))) {
            *wanted++=0;
            if(wanted[0]<'0' || wanted[0]>='0'+PW_EXEC_COUNT || wanted[1]) what=NULL;
            else value=wanted[0]-'0';
        }
    }
    if(!what) return;
    ids[0]=rows[0]=suggest[0]=0;path[0]=0;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,exe,ARRAY_SIZE(exe)) || !exe[0] || wcspbrk(exe,L"\\/") ||
       (strcmp(tab,"-") && !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,tab,-1,given,ARRAY_SIZE(given))))
        status=ERROR_INVALID_NAME;
    else {
        if(!strcmp(tab,"-")) given[0]=0;
        orbis_wine_path(exe,given,path);
        if(!strcmp(what,"mode")) status=orbis_wine_mode_write(exe,path,value);
        else if(!strcmp(what,"save")) {
            /* the mode first: the list's own check then sees the mode it goes with (exclusive keeps dxgi) */
            if(value>=0 && orbis_wine_mode(exe,path)!=value) status=orbis_wine_mode_write(exe,path,value);
            if(!status) status=orbis_wine_dlls_write(exe,path,list);
        }
        mode=orbis_wine_mode(exe,path);
        preset=orbis_wine_presets(exe,path,ids,sizeof(ids));
        orbis_wine_rows(exe,ids,rows,sizeof(rows));
        kept=orbis_wine_kept(exe,path);
        orbis_wine_suggest(path,rows,suggest,sizeof(suggest));
    }
    if(strcmp(what,"get") || status || orbis_registry_traced())
        ERR("PWOVERLAY registry worker wine %s exe=%s path=%s known=%d mode=%d preset=%s offered=%s rows=%s kept=%c "
            "suggest=%s status=%ld\n",what,debugstr_a(name),debugstr_a(tab),path[0]!=0,mode,preset,ids,rows,kept,suggest,
            status);
    snprintf(result,sizeof(result),"<overlay-wine-result>%s %ld %c %s %c %s\t%s\t%s\t",what,status,mode<0?'-':'0'+mode,
             preset,kept,name,ids,rows);
    {
        size_t used=strlen(result),room=used+1<sizeof(result)?sizeof(result)-used-1:0;
        if(strlen(suggest)>room) {  /* whole names only */
            char *comma;
            suggest[room]=0;
            comma=strrchr(suggest,',');
            if(comma) *comma=0;
            else suggest[0]=0;
        }
        lstrcpynA(result+used,suggest,(int)(sizeof(result)-used));
    }
    orbis_native_call(result,word,sizeof(word));
}
/* SHARE SETTINGS (native/hw_overlay.c): the execution mode winecfg keeps for an EXE name, read as winecfg reads it
 * (native/winecfg_execution.h): a per-path profile whose ExecutablePath ends in that name, then AppDefaults'
 * OrbisExecutionMode, then the older OrbisRunsAlone. Two paths with that name and different modes give "-". */
static int orbis_share_mode_index(const WCHAR *value)
{
    static const WCHAR *const names[]={L"auto",L"guest",L"separate",L"exclusive",L"translator"};
    for(unsigned i=0;i<ARRAY_SIZE(names);i++) if(!wcsicmp(value,names[i])) return (int)i;
    return 0;  /* pw_execution_parse: anything else is auto */
}
static const char *orbis_overlay_share_mode(const WCHAR *exe)
{
    static const char *const names[]={"auto","guest","separate","exclusive","translator"};
    WCHAR name[64],path[MAX_PATH],value[16],key[160];
    HKEY root,sub;
    DWORD size;
    int found=-1,conflict=0;
    if(!RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\OrbisDesk\\Execution",0,KEY_READ,&root)) {
        for(DWORD index=0;;index++) {
            size=ARRAY_SIZE(name);
            if(RegEnumKeyExW(root,index,name,&size,NULL,NULL,NULL,NULL)) break;
            if(RegOpenKeyExW(root,name,0,KEY_READ,&sub)) continue;
            size=sizeof(path);
            if(!RegGetValueW(sub,NULL,L"ExecutablePath",RRF_RT_REG_SZ,NULL,path,&size)) {
                const WCHAR *base=path;
                for(const WCHAR *at=path;*at;at++) if(*at=='\\' || *at=='/') base=at+1;
                size=sizeof(value);
                if(!wcsicmp(base,exe) && !RegGetValueW(sub,NULL,L"Mode",RRF_RT_REG_SZ,NULL,value,&size)) {
                    int mode=orbis_share_mode_index(value);
                    if(found>=0 && found!=mode) conflict=1;
                    found=mode;
                }
            }
            RegCloseKey(sub);
        }
        RegCloseKey(root);
    }
    if(conflict) return "-";
    if(found>=0) return names[found];
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s",exe);
    size=sizeof(value);
    if(!RegGetValueW(HKEY_CURRENT_USER,key,L"OrbisExecutionMode",RRF_RT_REG_SZ,NULL,value,&size))
        return names[orbis_share_mode_index(value)];
    size=sizeof(value);
    if(!wcsicmp(exe,L"d3d11test64.exe") || !wcsicmp(exe,L"d3d11tests64.exe")) return "auto";  /* retired seeds */
    if(!RegGetValueW(HKEY_CURRENT_USER,key,L"OrbisRunsAlone",RRF_RT_REG_SZ,NULL,value,&size) && (value[0]=='Y' || value[0]=='y'))
        return "exclusive";
    return "auto";
}
/* AppDefaults\<exe>\DllOverrides as "name:order|...", raw. The native side (native/hw_share.h pw_share_dlls)
 * normalizes and keeps only valid names and Wine's load orders, including per-program d3d8/d3d9 overrides. */
static void orbis_overlay_share_dlls(const WCHAR *exe,char *out,size_t size)
{
    WCHAR key[160],name[64],data[64];
    HKEY dlls;
    size_t at=0;
    out[0]=0;
    swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%s\\DllOverrides",exe);
    if(RegOpenKeyExW(HKEY_CURRENT_USER,key,0,KEY_READ,&dlls)) return;
    for(DWORD index=0;;index++) {
        DWORD name_size=ARRAY_SIZE(name),data_size=sizeof(data)-sizeof(WCHAR),type=0;
        char name8[64],data8[64];
        LSTATUS status;
        memset(data,0,sizeof(data));
        status=RegEnumValueW(dlls,index,name,&name_size,NULL,&type,(BYTE *)data,&data_size);
        if(status==ERROR_NO_MORE_ITEMS) break;
        if(status || type!=REG_SZ) continue;
        if(!WideCharToMultiByte(CP_UTF8,0,name,-1,name8,sizeof(name8),NULL,NULL) ||
           !WideCharToMultiByte(CP_UTF8,0,data,-1,data8,sizeof(data8),NULL,NULL)) continue;
        int written=snprintf(out+at,size-at,"%s%s:%s",at?"|":"",name8,data8);
        if(written<0 || (size_t)written>=size-at) {out[at]=0;break;}
        at+=(size_t)written;
    }
    RegCloseKey(dlls);
}
/* "<overlay-share-poll>": "get <exe>" or "-"; answered "<status> <mode> <renderer choice> <exe>\t<dlls>", at most
 * the 1024-byte xinput profile buffer */
static void orbis_overlay_share_poll(void)
{
    char request[160],result[1024],dlls[800],ignore[8];
    const char *name,*mode="-";
    WCHAR exe[64];
    LSTATUS status=0;
    int choice=-1;
    if(!orbis_native_call("<overlay-share-poll>",request,sizeof(request)) || strncmp(request,"get ",4)) return;
    name=request+4;dlls[0]=0;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,exe,ARRAY_SIZE(exe)) || !exe[0] || wcspbrk(exe,L"\\/"))
        status=ERROR_INVALID_NAME;
    else {
        LSTATUS render_status;
        choice=orbis_overlay_render_read(exe,&render_status);
        if(render_status) choice=-1;  /* the renderer unread; the mode and DLLs still go */
        mode=orbis_overlay_share_mode(exe);
        orbis_overlay_share_dlls(exe,dlls,sizeof(dlls));
    }
    if(status || orbis_registry_traced())
        ERR("PWOVERLAY registry worker share exe=%s mode=%s choice=%d dlls=%u status=%ld\n",debugstr_a(name),mode,choice,
            (unsigned)strlen(dlls),status);
    snprintf(result,sizeof(result),"<overlay-share-result>%ld %s %c %s\t%s",status,mode,choice<0?'-':'0'+choice,name,dlls);
    orbis_native_call(result,ignore,sizeof(ignore));
}
static void orbis_overlay_registry_poll(void)
{
    char request[160],result[200],ignore[8];const char *name=NULL;
    WCHAR exe[64];LSTATUS status=0;int choice=-1,set=0;
    if(!orbis_native_call("<overlay-render-poll>",request,sizeof(request))) return;
    if(!strncmp(request,"get ",4)) name=request+4;
    else if(!strncmp(request,"set ",4) && request[4]>='0' && request[4]<='3' && request[5]==' ') {
        name=request+6;set=1;choice=request[4]-'0';
    }
    if(!name) return;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,exe,ARRAY_SIZE(exe)) || !exe[0] || wcspbrk(exe,L"\\/")) {
        status=ERROR_INVALID_NAME;choice=-1;
    } else if(!set || !(status=orbis_overlay_render_write(exe,choice))) choice=orbis_overlay_render_read(exe,&status);
    else choice=-1;
    if(set || status || orbis_registry_traced())
        ERR("PWOVERLAY registry worker %s exe=%s choice=%d status=%ld\n",set?"set":"get",debugstr_a(name),choice,status);
    snprintf(result,sizeof(result),"<overlay-render-result>%s %c %ld %s",set?"set":"get",choice<0?'-':'0'+choice,status,name);
    orbis_native_call(result,ignore,sizeof(ignore));
}
static DWORD WINAPI orbis_overlay_registry_worker(void *unused)
{
    (void)unused;
    if(orbis_registry_traced()) ERR("PWOVERLAY registry worker ready startup=desktop poll_ms=150\n");
    for(;;) {orbis_overlay_registry_poll();orbis_overlay_share_poll();orbis_overlay_wine_poll();Sleep(150);}
    return 0;
}
void orbis_overlay_registry_start(void);
void orbis_overlay_registry_start(void)
{
    static LONG started;HANDLE thread;
    if(InterlockedCompareExchange(&started,1,0)) return;
    thread=CreateThread(NULL,0,orbis_overlay_registry_worker,NULL,0,NULL);
    if(thread) CloseHandle(thread);
    else {InterlockedExchange(&started,0);ERR("PWOVERLAY registry worker start failed error=%lu\n",GetLastError());}
}
