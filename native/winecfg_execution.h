/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "winnls.h"
#include "pw_execution_mode.h"
#include "pw_dll_presets.h"
#define IDC_ORBIS_EXECUTION 1290
#define IDC_ORBIS_EXECUTION_HELP 1291
#define IDC_ORBIS_DLL_HELP 1293
#define IDC_ORBIS_DLL_PRESET 1294
static const WCHAR *orbis_execution_target;
static WCHAR *orbis_added[64];
static unsigned int orbis_added_count;
static int orbis_execution_selection;
static char orbis_dll_preset_values[16][512];
static char orbis_dll_preset_labels[16][64];
static const struct pw_dll_preset *orbis_dll_presets_offered[16];  /* NULL: Custom */
static unsigned int orbis_dll_preset_count;
HWND orbis_appsheet;  /* the Applications page: Libraries selects programs through its list */
static BOOL orbis_path_target(void);
void orbis_lib_refresh(HWND dialog);
static void orbis_update_execution(HWND dialog);
static BOOL orbis_dlls_need_separate(const char *dlls);

static void orbis_preset_add(HWND dialog,const char *label,const struct pw_dll_preset *preset)
{
    WCHAR wide_label[80];if(orbis_dll_preset_count>=ARRAY_SIZE(orbis_dll_preset_values))return;
    snprintf(orbis_dll_preset_labels[orbis_dll_preset_count],sizeof(orbis_dll_preset_labels[0]),"%s",label);
    snprintf(orbis_dll_preset_values[orbis_dll_preset_count],sizeof(orbis_dll_preset_values[0]),"%s",preset?preset->value:"");
    orbis_dll_presets_offered[orbis_dll_preset_count]=preset;
    if(!MultiByteToWideChar(CP_UTF8,0,label,-1,wide_label,ARRAY_SIZE(wide_label)))return;
    SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_ADDSTRING,0,(LPARAM)wide_label);
    orbis_dll_preset_count++;
}
/* The selected program's file name, as AppDefaults keys it */
static const WCHAR *orbis_program_name(void)
{
    const WCHAR *name=current_app;
    if(orbis_path_target())
    {
        const WCHAR *slash=wcsrchr(orbis_execution_target,L'\\'),*other=wcsrchr(orbis_execution_target,L'/');
        if(other&&(!slash||other>slash))slash=other;
        if(slash&&slash[1])name=slash+1;
    }
    return name;
}
static BOOL orbis_program_name8(char *name,size_t size)
{
    const WCHAR *wide=orbis_program_name();
    return wide&&WideCharToMultiByte(CP_UTF8,0,wide,-1,name,(int)size,NULL,NULL);
}

/* The preset whose overrides are the program's (a known game's own first, issue 216), else Custom (the last one) */
static const struct pw_dll_preset *orbis_select_dll_preset(HWND dialog,const WCHAR *value)
{
    char current[2048],program[MAX_PATH];int selected=-1;
    const struct pw_dll_preset *found=NULL;
    if(!orbis_program_name8(program,sizeof(program)))program[0]=0;
    if(orbis_dll_preset_count&&WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,-1,current,sizeof(current),NULL,NULL)&&
       (found=pw_dll_preset_current(orbis_dll_presets_offered,orbis_dll_preset_count-1,program,current)))
        for(unsigned i=0;i+1<orbis_dll_preset_count;i++)if(orbis_dll_presets_offered[i]==found){selected=(int)i;break;}
    if(selected<0&&orbis_dll_preset_count)selected=(int)orbis_dll_preset_count-1;
    SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_SETCURSEL,selected,0);
    return found;
}

static void orbis_populate_dll_presets(HWND dialog)
{
    const struct pw_dll_preset *presets[16];unsigned count,i;char program[MAX_PATH],label[64];
    SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_RESETCONTENT,0,0);orbis_dll_preset_count=0;
    if(!current_app){EnableWindow(GetDlgItem(dialog,IDC_ORBIS_DLL_PRESET),FALSE);return;}
    EnableWindow(GetDlgItem(dialog,IDC_ORBIS_DLL_PRESET),TRUE);
    if(!orbis_program_name8(program,sizeof(program)))program[0]=0;
    count=pw_dll_presets(orbis_path_target()?orbis_execution_target:NULL,orbis_program_name(),TRUE,presets,ARRAY_SIZE(presets));
    for(i=0;i<count;i++)
    {
        /* issue 216: a known game's preset says whose it is; its own one is recommended */
        if(pw_dll_preset_for(presets[i],program))snprintf(label,sizeof(label),"%s (%s), recommended",presets[i]->label,presets[i]->exe);
        else if(pw_dll_preset_known(presets[i]))snprintf(label,sizeof(label),"Known game: %s (%s)",presets[i]->label,presets[i]->exe);
        else snprintf(label,sizeof(label),"%s",presets[i]->label);
        orbis_preset_add(dialog,label,presets[i]);
    }
    orbis_preset_add(dialog,"Custom",NULL);
    SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_SETCURSEL,0,0);
}
static void orbis_dll_registry_key(WCHAR *key,size_t count)
{
    const WCHAR *name=current_app;
    if(orbis_path_target())
    {
        const WCHAR *slash=wcsrchr(orbis_execution_target,L'\\');
        const WCHAR *other=wcsrchr(orbis_execution_target,L'/');
        if(other&&(!slash||other>slash))slash=other;
        if(slash&&slash[1])name=slash+1;
    }
    swprintf(key,count,L"Software\\Wine\\AppDefaults\\%ls\\DllOverrides",name?name:L"");
}
static BOOL orbis_path_target(void)
{
    return orbis_execution_target && (wcschr(orbis_execution_target,'\\') || wcschr(orbis_execution_target,'/'));
}
static int orbis_execution_mode(void)
{
    WCHAR path[MAX_PATH],key[MAX_PATH+64],*value=NULL,*stored;
    int mode;
    if(!current_app)return PW_EXEC_AUTO;
    if(orbis_path_target() && pw_execution_key(orbis_execution_target,path,key))
    {
        stored=get_reg_key(HKEY_CURRENT_USER,key,L"ExecutablePath",NULL);
        if(stored && !wcsicmp(stored,path))value=get_reg_key(HKEY_CURRENT_USER,key,L"Mode",NULL);
        free(stored);
    }
    if(!value)value=get_reg_key(config_key,keypath(L""),L"OrbisExecutionMode",NULL);
    if(value){mode=pw_execution_parse(value);free(value);return mode;}
    value=get_reg_key(config_key,keypath(L""),L"OrbisRunsAlone",L"");
    mode=!pw_execution_retired_seed(current_app) && value && (value[0]=='Y' || value[0]=='y')?PW_EXEC_EXCLUSIVE:PW_EXEC_AUTO;
    free(value);return mode;
}
static void orbis_update_execution(HWND dialog)
{
    static const WCHAR *help[]={L"Uses desktop guests; asks before an exclusive restart.",
        L"Keeps desktop apps open; fails instead of restarting.",
        L"Runs in its own native process (needs the GoldHEN loader); per-program DLL overrides apply.",
        L"Closes desktop apps and restarts OrbisDesk for this program.",
        L"As Exclusive; a 32-bit program uses the x86 translator instead of native WoW64."};
    orbis_execution_selection=orbis_execution_mode();
    EnableWindow(GetDlgItem(dialog,IDC_ORBIS_EXECUTION),current_app!=NULL);
    SendDlgItemMessageW(dialog,IDC_ORBIS_EXECUTION,CB_SETCURSEL,orbis_execution_selection,0);
    SetDlgItemTextW(dialog,IDC_ORBIS_EXECUTION_HELP,current_app?help[orbis_execution_selection]:L"Select an application. Added EXEs use their full path.");
}
/* The selected program's DLL overrides as "name=order;..." from winecfg's settings (unapplied edits included, the
 * same view as the Libraries list). The Wine key is AppDefaults\<basename>\DllOverrides either way. */
static void orbis_collect_dll_text(WCHAR *text,size_t count)
{
    WCHAR **names,**p,*value,pair[144];
    text[0]=0;
    if(!current_app||!(names=enumerate_values(config_key,keypath(L"DllOverrides"))))return;
    for(p=names;*p;p++)
    {
        value=get_reg_key(config_key,keypath(L"DllOverrides"),*p,NULL);
        if(value&&value[0]&&wcslen(*p)<64&&wcslen(value)<64)
        {
            swprintf(pair,ARRAY_SIZE(pair),L"%ls=%ls",*p,value);
            if(wcslen(text)+wcslen(pair)+2<count){if(text[0])wcscat(text,L";");wcscat(text,pair);}
        }
        free(value);free(*p);
    }
    free(names);
}
/* Libraries tab, right half: the preset that matches the program's overrides, and what they need */
void orbis_lib_refresh(HWND dialog)
{
    WCHAR text[1024];char current[2048];
    if(!current_app)
    {
        SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_RESETCONTENT,0,0);orbis_dll_preset_count=0;
        EnableWindow(GetDlgItem(dialog,IDC_ORBIS_DLL_PRESET),FALSE);
        SetDlgItemTextW(dialog,IDC_ORBIS_DLL_HELP,L"Every program without its own overrides uses these.");
        return;
    }
    orbis_collect_dll_text(text,ARRAY_SIZE(text));
    orbis_populate_dll_presets(dialog);
    const struct pw_dll_preset *preset=orbis_select_dll_preset(dialog,text);
    WCHAR known_mode[16];
    if(pw_dll_preset_known(preset)&&MultiByteToWideChar(CP_UTF8,0,preset->mode,-1,known_mode,ARRAY_SIZE(known_mode))&&
       orbis_execution_mode()==(int)pw_execution_parse(known_mode))
    {
        WCHAR note[160],game[48],exe[48],mode[16];
        MultiByteToWideChar(CP_UTF8,0,preset->label,-1,game,ARRAY_SIZE(game));
        MultiByteToWideChar(CP_UTF8,0,preset->exe,-1,exe,ARRAY_SIZE(exe));
        MultiByteToWideChar(CP_UTF8,0,preset->mode,-1,mode,ARRAY_SIZE(mode));
        swprintf(note,ARRAY_SIZE(note),L"Known preset for %ls (%ls). It also sets Applications > Execution mode to %ls.",
                 game,exe,mode);
        SetDlgItemTextW(dialog,IDC_ORBIS_DLL_HELP,note);
    }
    else if(!text[0])SetDlgItemTextW(dialog,IDC_ORBIS_DLL_HELP,L"None of its own: Default settings apply.");
    else if(WideCharToMultiByte(CP_UTF8,0,text,-1,current,sizeof(current),NULL,NULL)&&!orbis_dlls_need_separate(current))
        SetDlgItemTextW(dialog,IDC_ORBIS_DLL_HELP,L"Only this program uses these.");
    else SetDlgItemTextW(dialog,IDC_ORBIS_DLL_HELP,L"Only this program; needs Separate processes or Exclusive.");
}

/* The execution mode, in winecfg's settings and on disk at once (issue 216: a known game's preset sets its own) */
static void orbis_write_mode(HWND dialog,int mode)
{
    WCHAR path[MAX_PATH],key[MAX_PATH+64];
    const WCHAR *word=pw_execution_names[mode];
    DWORD bytes=(DWORD)((wcslen(word)+1)*sizeof(WCHAR));
    if(orbis_path_target())
    {
        if(pw_execution_key(orbis_execution_target,path,key))
        {
            set_reg_key(HKEY_CURRENT_USER,key,L"ExecutablePath",path);
            set_reg_key(HKEY_CURRENT_USER,key,L"Mode",word);
            /* 05.83: on disk at once, as the DLL list it goes with (orbis_write_dll_registry); Cancel used to
             * leave the overrides saved and the mode unchanged */
            RegSetKeyValueW(HKEY_CURRENT_USER,key,L"ExecutablePath",REG_SZ,path,(DWORD)((wcslen(path)+1)*sizeof(WCHAR)));
            RegSetKeyValueW(HKEY_CURRENT_USER,key,L"Mode",REG_SZ,word,bytes);
        }
    }
    else
    {
        set_reg_key(config_key,keypath(L""),L"OrbisExecutionMode",word);
        set_reg_key(config_key,keypath(L""),L"OrbisRunsAlone",NULL);
        if(current_app && wcslen(current_app)<MAX_PATH)  /* 05.83: on disk at once, as above */
        {
            HKEY app;
            swprintf(key,ARRAY_SIZE(key),L"Software\\Wine\\AppDefaults\\%ls",current_app);
            if(!RegCreateKeyExW(HKEY_CURRENT_USER,key,0,NULL,0,KEY_SET_VALUE,NULL,&app,NULL))
            {
                RegSetValueExW(app,L"OrbisExecutionMode",0,REG_SZ,(const BYTE *)word,bytes);
                RegDeleteValueW(app,L"OrbisRunsAlone");
                RegCloseKey(app);
            }
        }
    }
    RegFlushKey(HKEY_CURRENT_USER);
    orbis_execution_selection=mode;
    SendDlgItemMessageW(dialog,IDC_ORBIS_EXECUTION,CB_SETCURSEL,mode,0);
}
static void orbis_force_separate(HWND dialog) {orbis_write_mode(dialog,PW_EXEC_SEPARATE);}
/* A program added by name alone (not by path) needs Separate for any override */
static BOOL orbis_dlls_need_separate(const char *dlls)
{
    if(!orbis_path_target())return dlls && *dlls;
    return pw_dlls_need_separate(orbis_execution_target,dlls);
}
/* "name=order;..." checked and normalized into pairs (lower case, no .dll); dialog owns the warnings */
static BOOL orbis_normalize_dll_text(HWND dialog,const WCHAR *input,char *pairs)
{
    char ascii[2048],validate[2048];unsigned count=0;
    if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,input,-1,ascii,sizeof(ascii),NULL,NULL))
    {MessageBoxW(dialog,L"DLL overrides must use ASCII DLL names and supported load orders.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
    for(char *p=ascii;*p;++p)if(*p>='A'&&*p<='Z')*p=(char)(*p-'A'+'a');
    strcpy(validate,ascii);pairs[0]=0;
    for(char *cursor=validate;*cursor;)
    {
        char *end=strchr(cursor,';');if(end)*end=0;
        if(end&&!end[1]){MessageBoxW(dialog,L"Remove the trailing semicolon from the DLL override list.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        char *equals=strchr(cursor,'=');if(!equals || equals==cursor || !equals[1])
            {MessageBoxW(dialog,L"Use dll=order pairs separated by semicolons, for example d3d9=native;dxgi=builtin.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        *equals++=0;size_t length=strlen(cursor);
        if(length>4 && !strcmp(cursor+length-4,".dll")){cursor[length-4]=0;length-=4;}
        if(length>32)
            {MessageBoxW(dialog,L"DLL names may contain at most 32 letters, digits, dots, underscores or hyphens.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        for(char *c=cursor;*c;++c)if(!((*c>='a'&&*c<='z')||(*c>='0'&&*c<='9')||*c=='.'||*c=='_'||*c=='-'))
            {MessageBoxW(dialog,L"DLL names may contain only letters, digits, dots, underscores or hyphens.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        if(strcmp(equals,"native")&&strcmp(equals,"builtin")&&strcmp(equals,"native,builtin")&&strcmp(equals,"builtin,native")&&strcmp(equals,"disabled"))
            {MessageBoxW(dialog,L"Supported load orders are native, builtin, native,builtin, builtin,native, or disabled.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        for(char *scan=pairs;*scan;)
        {
            char *end=strchr(scan,';');size_t have=end?(size_t)(end-scan):strlen(scan);
            if(have>length && scan[length]=='=' && !strncmp(scan,cursor,length))
                {MessageBoxW(dialog,L"Each DLL can appear only once.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
            if(!end)break;scan=end+1;
        }
        if(++count>16){MessageBoxW(dialog,L"At most 16 DLL overrides can be set.",L"OrbisDesk",MB_OK|MB_ICONWARNING);return FALSE;}
        if(*pairs)strcat(pairs,";");
        strcat(pairs,cursor);strcat(pairs,"=");strcat(pairs,equals);
        if(!end)break;cursor=end+1;
    }
    return TRUE;
}
/* The selected program's DllOverrides key becomes exactly pairs (normalized), on disk at once (a separate process
 * or the overlay reads it before any Apply) and in winecfg's settings, so the Libraries list and Apply
 * agree with it. */
static BOOL orbis_write_dll_registry(const char *pairs)
{
    WCHAR key[MAX_PATH+64],name[64],order[64],**names,**p;char list[2048];
    if(!current_app)return FALSE;
    orbis_dll_registry_key(key,ARRAY_SIZE(key));
    HKEY root;LONG rc=RegCreateKeyExW(HKEY_CURRENT_USER,key,0,NULL,0,KEY_SET_VALUE|KEY_QUERY_VALUE,NULL,&root,NULL);
    if(rc)return FALSE;
    for(DWORD index=0;;)
    {
        WCHAR old[64];DWORD size=ARRAY_SIZE(old);
        rc=RegEnumValueW(root,index,old,&size,NULL,NULL,NULL,NULL);
        if(rc==ERROR_NO_MORE_ITEMS)break;
        if(rc){RegCloseKey(root);return FALSE;}
        if(RegDeleteValueW(root,old)){RegCloseKey(root);return FALSE;}
    }
    if((names=enumerate_values(config_key,keypath(L"DllOverrides"))))
    {
        for(p=names;*p;p++){set_reg_key(config_key,keypath(L"DllOverrides"),*p,NULL);free(*p);}
        free(names);
    }
    lstrcpynA(list,pairs,sizeof(list));
    char *cursor=list;
    while(*cursor)
    {
        char *end=strchr(cursor,';');if(end)*end=0;char *equals=strchr(cursor,'=');
        if(!equals){RegCloseKey(root);return FALSE;}
        *equals++=0;
        MultiByteToWideChar(CP_UTF8,0,cursor,-1,name,ARRAY_SIZE(name));MultiByteToWideChar(CP_UTF8,0,equals,-1,order,ARRAY_SIZE(order));
        rc=RegSetValueExW(root,name,0,REG_SZ,(const BYTE *)order,(DWORD)((wcslen(order)+1)*sizeof(WCHAR)));
        if(rc){RegCloseKey(root);return FALSE;}
        set_reg_key(config_key,keypath(L"DllOverrides"),name,order);
        if(!end)break;cursor=end+1;
    }
    RegCloseKey(root);
    RegFlushKey(HKEY_CURRENT_USER);
    return TRUE;
}
static BOOL orbis_save_dll_text(HWND dialog,const WCHAR *input)
{
    char pairs[2048];
    if(!current_app||!orbis_normalize_dll_text(dialog,input,pairs))return FALSE;
    if(!orbis_write_dll_registry(pairs))
    {MessageBoxW(dialog,L"The DLL overrides could not be saved to the Wine registry.",L"OrbisDesk",MB_OK|MB_ICONERROR);return FALSE;}
    /* An exclusive restart keeps its mode when it honors every override: dxgi through the relaunch profile
     * (native/wine_hardware.c next-profile.txt), d3d8/d3d9 "builtin" in the guest (TQ.exe's seed) */
    const int mode=orbis_execution_mode();
    if(!((mode==PW_EXEC_EXCLUSIVE||mode==PW_EXEC_TRANSLATOR)&&pw_dlls_exclusive_ok(pairs))&&
       orbis_dlls_need_separate(pairs))
    {
        orbis_force_separate(orbis_appsheet);
        MessageBoxW(dialog,L"This program has custom DLL overrides. Execution mode is set to Separate processes so Wine can apply its per-program AppDefaults.",L"OrbisDesk",MB_OK|MB_ICONINFORMATION);
    }
    RegFlushKey(HKEY_CURRENT_USER);
    return TRUE;
}
/* Libraries tab: an override was added, edited or removed in the list (already in winecfg's settings) */
void orbis_lib_changed(HWND dialog)
{
    WCHAR text[1024];
    if(!current_app)return;
    orbis_collect_dll_text(text,ARRAY_SIZE(text));
    orbis_save_dll_text(dialog,text);
    orbis_lib_refresh(dialog);
    SendMessageW(GetParent(dialog),PSM_CHANGED,(WPARAM)dialog,0);
}
/* Libraries tab: a preset was chosen; returns TRUE when the overrides changed */
BOOL orbis_lib_preset(HWND dialog)
{
    WCHAR value[512];
    int selected=(int)SendDlgItemMessageW(dialog,IDC_ORBIS_DLL_PRESET,CB_GETCURSEL,0,0);
    if(selected<0||(unsigned)selected>=orbis_dll_preset_count)return FALSE;
    if(!orbis_dll_presets_offered[selected])return FALSE;  /* Custom */
    MultiByteToWideChar(CP_UTF8,0,orbis_dll_preset_values[selected],-1,value,ARRAY_SIZE(value));
    /* issue 216: a known game's preset sets its mode first, so the list's own check sees the mode it goes with */
    if(pw_dll_preset_known(orbis_dll_presets_offered[selected]))
    {
        WCHAR mode[16];
        MultiByteToWideChar(CP_UTF8,0,orbis_dll_presets_offered[selected]->mode,-1,mode,ARRAY_SIZE(mode));
        if(orbis_execution_mode()!=(int)pw_execution_parse(mode))orbis_write_mode(orbis_appsheet,pw_execution_parse(mode));
    }
    if(!orbis_save_dll_text(dialog,value))return FALSE;
    SendMessageW(GetParent(dialog),PSM_CHANGED,(WPARAM)dialog,0);
    if(orbis_appsheet)orbis_update_execution(orbis_appsheet);
    return TRUE;
}
static void orbis_on_execution_change(HWND dialog)
{
    int mode=(int)SendDlgItemMessageW(dialog,IDC_ORBIS_EXECUTION,CB_GETCURSEL,0,0);
    WCHAR path[MAX_PATH],key[MAX_PATH+64],*stored;
    WCHAR dll_input[1024];
    if(!current_app || mode<0 || mode>=PW_EXEC_COUNT)return;
    orbis_collect_dll_text(dll_input,ARRAY_SIZE(dll_input));
    char dll_ascii[2048];
    if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,dll_input,-1,dll_ascii,sizeof(dll_ascii),NULL,NULL))dll_ascii[0]=1,dll_ascii[1]=0;
    if((mode==PW_EXEC_AUTO || mode==PW_EXEC_GUEST) && orbis_dlls_need_separate(dll_ascii))
    {
        orbis_force_separate(dialog);
        MessageBoxW(dialog,L"This program has DLL overrides that Wine cannot honor inside the shared desktop guest. Its execution mode stays at Separate processes until the overrides are cleared.",L"OrbisDesk",MB_OK|MB_ICONINFORMATION);
        orbis_update_execution(dialog);return;
    }
    if(orbis_path_target())
    {
        if(!pw_execution_key(orbis_execution_target,path,key))return;
        stored=get_reg_key(HKEY_CURRENT_USER,key,L"ExecutablePath",NULL);
        if(stored && wcsicmp(stored,path))
        {
            free(stored);MessageBoxW(dialog,L"This execution profile belongs to a different path. No setting was changed.",L"OrbisDesk",MB_OK|MB_ICONERROR);
            orbis_update_execution(dialog);return;
        }
        free(stored);set_reg_key(HKEY_CURRENT_USER,key,L"ExecutablePath",path);
        set_reg_key(HKEY_CURRENT_USER,key,L"Mode",pw_execution_names[mode]);
    }
    else
    {
        set_reg_key(config_key,keypath(L""),L"OrbisExecutionMode",pw_execution_names[mode]);
        set_reg_key(config_key,keypath(L""),L"OrbisRunsAlone",NULL);
    }
    orbis_update_execution(dialog);SendMessageW(GetParent(dialog),PSM_CHANGED,(WPARAM)dialog,0);
}
static void orbis_create_execution(HWND dialog)
{
    RECT list,rect,row={0,0,0,42},label={17,174,98,184},combo={100,171,245,247},help={17,190,245,212};
    HWND listview=GetDlgItem(dialog,IDC_APP_LISTVIEW),child,control;
    static const WCHAR *choices[]={L"Automatic (recommended)",L"Inside the desktop",L"Separate processes (GoldHEN loader)",L"Exclusive (restart desktop)",L"Exclusive, x86 translator (32-bit)"};unsigned i;
    if(!listview)return;
    orbis_appsheet=dialog;
    MapDialogRect(dialog,&row);MapDialogRect(dialog,&label);MapDialogRect(dialog,&combo);MapDialogRect(dialog,&help);
    GetWindowRect(listview,&list);MapWindowPoints(NULL,dialog,(POINT *)&list,2);
    for(child=GetWindow(dialog,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
    {
        if(child==listview)continue;
        GetWindowRect(child,&rect);MapWindowPoints(NULL,dialog,(POINT *)&rect,2);
        if(rect.top>=list.bottom)SetWindowPos(child,0,rect.left,rect.top-row.bottom,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    SetWindowPos(listview,0,0,0,list.right-list.left,list.bottom-list.top-row.bottom,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    control=CreateWindowExW(0,L"Static",L"Execution &mode:",WS_CHILD|WS_VISIBLE,label.left,label.top,label.right-label.left,label.bottom-label.top,dialog,0,GetModuleHandleW(NULL),NULL);
    SendMessageW(control,WM_SETFONT,SendMessageW(dialog,WM_GETFONT,0,0),FALSE);
    control=CreateWindowExW(0,L"ComboBox",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_DISABLED|WS_VSCROLL|CBS_DROPDOWNLIST,
        combo.left,combo.top,combo.right-combo.left,combo.bottom-combo.top,dialog,(HMENU)(INT_PTR)IDC_ORBIS_EXECUTION,GetModuleHandleW(NULL),NULL);
    SendMessageW(control,WM_SETFONT,SendMessageW(dialog,WM_GETFONT,0,0),FALSE);
    for(i=0;i<PW_EXEC_COUNT;i++)SendMessageW(control,CB_ADDSTRING,0,(LPARAM)choices[i]);
    control=CreateWindowExW(0,L"Static",L"",WS_CHILD|WS_VISIBLE,help.left,help.top,help.right-help.left,help.bottom-help.top,dialog,(HMENU)(INT_PTR)IDC_ORBIS_EXECUTION_HELP,GetModuleHandleW(NULL),NULL);
    SendMessageW(control,WM_SETFONT,SendMessageW(dialog,WM_GETFONT,0,0),FALSE);
}
static void orbis_load_profiles(HWND listview)
{
    HKEY root,key;DWORD i=0,size;WCHAR name[64],path[MAX_PATH],normalized[MAX_PATH],identity[MAX_PATH+64];
    if(RegOpenKeyW(HKEY_CURRENT_USER,L"Software\\OrbisDesk\\Execution",&root))return;
    for(;;i++)
    {
        size=ARRAY_SIZE(name);if(RegEnumKeyExW(root,i,name,&size,NULL,NULL,NULL,NULL))break;
        if(RegOpenKeyW(root,name,&key))continue;
        size=sizeof(path);
        if(!RegGetValueW(key,NULL,L"ExecutablePath",RRF_RT_REG_SZ,NULL,path,&size) && pw_execution_key(path,normalized,identity))
        {
            const WCHAR *leaf=wcsrchr(identity,'\\');
            if(leaf && !wcsicmp(leaf+1,name))add_listview_item(listview,path,wcsdup(path));
        }
        RegCloseKey(key);
    }
    RegCloseKey(root);
}
static void orbis_create_added_keys(void)
{
    HKEY root,key;unsigned i;
    if(!RegCreateKeyExW(config_key,L"AppDefaults",0,NULL,0,MAXIMUM_ALLOWED,NULL,&root,NULL))
    {
        for(i=0;i<orbis_added_count;i++)
            if(!RegCreateKeyExW(root,orbis_added[i],0,NULL,0,MAXIMUM_ALLOWED,NULL,&key,NULL))RegCloseKey(key);
        RegCloseKey(root);
    }
    for(i=0;i<orbis_added_count;i++)free(orbis_added[i]);
    orbis_added_count=0;
}
