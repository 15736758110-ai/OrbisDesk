/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* winecfg's Libraries tab in two halves (tools/build-winecfg-hw.py): the program at the left, its DLL overrides at
 * the right, in the page's own 260x220 dialog units so the window keeps its size. Wine edits the overrides of the
 * program selected in Applications; the left list is that list, and choosing in it selects there, so both tabs
 * always edit the same program. The overrides stay where Wine keeps them, AppDefaults\<exe>\DllOverrides (and
 * DllOverrides for Default settings): nothing moves for a prefix that already has them. */
#include <commctrl.h>
#define IDC_ORBIS_DLL_HELP 1293
#define IDC_ORBIS_DLL_PRESET 1294
#define IDC_ORBIS_LIB_APPS 1295
#define IDC_ORBIS_LIB_ADD 1296
#define IDC_ORBIS_LIB_REMOVE 1297
#define IDC_ORBIS_LIB_GROUP 1298
extern HWND orbis_appsheet;                 /* appdefaults.c (native/winecfg_execution.h) */
void orbis_lib_refresh(HWND dialog);
void orbis_lib_changed(HWND dialog);
BOOL orbis_lib_preset(HWND dialog);
static void load_library_settings(HWND dialog);

static HWND orbis_lib_control(HWND dialog,const WCHAR *type,const WCHAR *text,DWORD style,DWORD ex,int id,RECT r)
{
    HWND control;
    MapDialogRect(dialog,&r);
    control=CreateWindowExW(ex,type,text,WS_CHILD|WS_VISIBLE|style,r.left,r.top,r.right-r.left,r.bottom-r.top,dialog,
                            (HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
    SendMessageW(control,WM_SETFONT,SendMessageW(dialog,WM_GETFONT,0,0),FALSE);
    return control;
}
/* the dialog's font at seven eighths of its height, made once and kept for the process */
static void orbis_lib_small_font(HWND control)
{
    static HFONT small;
    if(!control)return;
    if(!small)
    {
        LOGFONTW font;
        HFONT base=(HFONT)SendMessageW(GetParent(control),WM_GETFONT,0,0);
        if(!base||!GetObjectW(base,sizeof(font),&font))return;
        font.lfHeight=font.lfHeight*7/8;
        font.lfWidth=0;
        if(!(small=CreateFontIndirectW(&font)))return;
    }
    SendMessageW(control,WM_SETFONT,(WPARAM)small,FALSE);
}
static void orbis_lib_move(HWND dialog,HWND control,RECT r)
{
    if(!control)return;
    MapDialogRect(dialog,&r);
    SetWindowPos(control,0,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
}
/* WM_INITDIALOG. IDD_DLLCFG's unnamed statics come in template order: the group box, the explanation, "New
 * override for library:", "Existing overrides:". */
static void orbis_lib_layout(HWND dialog)
{
    HWND child,statics[4]={0};unsigned count=0;
    for(child=GetWindow(dialog,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
        if(GetDlgCtrlID(child)==IDC_STATIC||GetDlgCtrlID(child)==0xffff){if(count<ARRAY_SIZE(statics))statics[count]=child;count++;}
    if(count!=4)return;  /* not the template this was written for: leave Wine's layout */
    orbis_lib_move(dialog,statics[0],(RECT){134,4,252,214});
    SetWindowLongPtrW(statics[0],GWLP_ID,IDC_ORBIS_LIB_GROUP);
    ShowWindow(statics[1],SW_HIDE);
    orbis_lib_move(dialog,statics[2],(RECT){140,43,246,51});
    orbis_lib_move(dialog,GetDlgItem(dialog,IDC_DLLCOMBO),(RECT){140,53,212,113});
    orbis_lib_move(dialog,GetDlgItem(dialog,IDC_DLLS_ADDDLL),(RECT){215,53,246,66});
    orbis_lib_move(dialog,statics[3],(RECT){140,71,246,79});
    orbis_lib_move(dialog,GetDlgItem(dialog,IDC_DLLS_LIST),(RECT){140,81,246,164});
    orbis_lib_move(dialog,GetDlgItem(dialog,IDC_DLLS_EDITDLL),(RECT){140,167,191,181});
    orbis_lib_move(dialog,GetDlgItem(dialog,IDC_DLLS_REMOVEDLL),(RECT){195,167,246,181});
    orbis_lib_control(dialog,L"Static",L"&Preset:",0,0,-1,(RECT){140,15,246,23});
    orbis_lib_control(dialog,L"ComboBox",L"",WS_TABSTOP|WS_VSCROLL|WS_DISABLED|CBS_DROPDOWNLIST,0,IDC_ORBIS_DLL_PRESET,
                      (RECT){140,25,246,105});
    /* three lines of a slightly smaller font: the longest note wraps to three in this width (console capture) */
    orbis_lib_small_font(orbis_lib_control(dialog,L"Static",L"",0,0,IDC_ORBIS_DLL_HELP,(RECT){140,184,246,212}));
    /* behind the list it frames, as a template's group box is */
    SetWindowPos(orbis_lib_control(dialog,L"Button",L"Program",BS_GROUPBOX,0,-1,(RECT){8,4,128,214}),HWND_BOTTOM,0,0,0,0,
                 SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    orbis_lib_control(dialog,L"Static",L"Pick a program, or add one:",0,0,-1,(RECT){14,15,122,23});
    orbis_lib_control(dialog,L"ListBox",L"",WS_TABSTOP|WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,WS_EX_CLIENTEDGE,
                      IDC_ORBIS_LIB_APPS,(RECT){14,26,122,176});
    orbis_lib_control(dialog,L"Button",L"Add appli&cation...",WS_TABSTOP|BS_PUSHBUTTON,0,IDC_ORBIS_LIB_ADD,(RECT){14,180,122,194});
    orbis_lib_control(dialog,L"Button",L"&Remove application",WS_TABSTOP|BS_PUSHBUTTON,0,IDC_ORBIS_LIB_REMOVE,(RECT){14,197,122,211});
}
static HWND orbis_lib_listview(void)
{
    return orbis_appsheet?GetDlgItem(orbis_appsheet,IDC_APP_LISTVIEW):NULL;
}
static int orbis_lib_selection(HWND listview)
{
    int i,count=(int)SendMessageW(listview,LVM_GETITEMCOUNT,0,0);
    for(i=0;i<count;i++)if(SendMessageW(listview,LVM_GETITEMSTATE,i,LVIS_SELECTED))return i;
    return -1;
}
/* The group box's title and the right half for the selected program */
static void orbis_lib_show(HWND dialog)
{
    WCHAR title[MAX_PATH+32];
    swprintf(title,ARRAY_SIZE(title),L"DLL overrides: %ls",current_app?current_app:L"Default settings");
    SetDlgItemTextW(dialog,IDC_ORBIS_LIB_GROUP,title);
    EnableWindow(GetDlgItem(dialog,IDC_ORBIS_LIB_REMOVE),current_app!=NULL);
    load_library_settings(dialog);
    orbis_lib_refresh(dialog);
}
/* PSN_SETACTIVE, and after Add or Remove: the left list again from Applications' list. A path profile shows its
 * file name; the item data is the Applications row. */
static void orbis_lib_fill(HWND dialog)
{
    HWND listview=orbis_lib_listview(),list=GetDlgItem(dialog,IDC_ORBIS_LIB_APPS);
    WCHAR text[MAX_PATH+64],*leaf;LVITEMW item;int i,count,index,selected;
    if(!list)return;
    SendMessageW(list,LB_RESETCONTENT,0,0);
    EnableWindow(GetDlgItem(dialog,IDC_ORBIS_LIB_ADD),listview!=NULL);
    if(!listview){EnableWindow(list,FALSE);orbis_lib_show(dialog);return;}
    count=(int)SendMessageW(listview,LVM_GETITEMCOUNT,0,0);
    selected=orbis_lib_selection(listview);
    for(i=0;i<count;i++)
    {
        memset(&item,0,sizeof(item));
        item.mask=LVIF_TEXT;item.iItem=i;item.pszText=text;item.cchTextMax=ARRAY_SIZE(text);
        if(!SendMessageW(listview,LVM_GETITEMW,0,(LPARAM)&item))continue;
        leaf=wcsrchr(text,L'\\');
        index=(int)SendMessageW(list,LB_ADDSTRING,0,(LPARAM)(leaf&&leaf[1]?leaf+1:text));
        SendMessageW(list,LB_SETITEMDATA,index,i);
        if(i==selected)SendMessageW(list,LB_SETCURSEL,index,0);
    }
    orbis_lib_show(dialog);
}
/* A program chosen at the left: select it in Applications, whose handler sets current_app for every tab */
static void orbis_lib_pick(HWND dialog)
{
    HWND listview=orbis_lib_listview();LVITEMW item;
    int index=(int)SendDlgItemMessageW(dialog,IDC_ORBIS_LIB_APPS,LB_GETCURSEL,0,0),row;
    if(!listview||index<0)return;
    row=(int)SendDlgItemMessageW(dialog,IDC_ORBIS_LIB_APPS,LB_GETITEMDATA,index,0);
    memset(&item,0,sizeof(item));
    item.mask=LVIF_STATE;item.state=LVIS_SELECTED|LVIS_FOCUSED;item.stateMask=LVIS_SELECTED|LVIS_FOCUSED;
    SendMessageW(listview,LVM_SETITEMSTATE,row,(LPARAM)&item);
    SendMessageW(listview,LVM_ENSUREVISIBLE,row,FALSE);
    orbis_lib_show(dialog);
}
/* Add or Remove application: Applications' own buttons, so a path profile is kept exactly as there */
static void orbis_lib_forward(HWND dialog,int id)
{
    if(!orbis_appsheet)return;
    SendMessageW(orbis_appsheet,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),(LPARAM)GetDlgItem(orbis_appsheet,id));
    orbis_lib_fill(dialog);
    SetFocus(GetDlgItem(dialog,IDC_ORBIS_LIB_APPS));
}
