/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* SHARE SETTINGS (native/hw_overlay.c): one EXE profile's settings as the compatibility report snippet
 * ("odc1;key=value;...", parsed by tools/compat_report.py parse_snippet, for the hand-typed form), the console
 * form's URL with every field filled in (.github/ISSUE_TEMPLATE/compat-report-console.yml field ids: text fields,
 * since GitHub fills no dropdown from a URL) and the text saved to C:\orbis\compat\<exe>.txt.
 * Only names and setting words leave the console: never a path, a registry value other than the DLL load
 * orders, an account or a console id. Pure functions, tested on the host (tests/test_overlay_share_host.py). */
#ifndef HW_SHARE_H
#define HW_SHARE_H
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define PW_SHARE_FORM "https://github.com/jl-casella/OrbisDesk/issues/new?template=compat-report.yml"
/* the console form: the same labels as PW_SHARE_FORM's, as text fields with short ids, so that the whole report
 * fits a QR code of version 20 (858 bytes at level L) */
#define PW_SHARE_FORM_CONSOLE "https://github.com/jl-casella/OrbisDesk/issues/new?template=compat-report-console.yml"
enum {PW_SHARE_DLLS=16, PW_SHARE_DLL_TEXT=800};
struct pw_share {
    char exe[64];
    int bits;                 /* 32 or 64; 0 when not known */
    char mode[16];            /* auto, guest, separate, exclusive, translator; "" when the registry was not read */
    char dlls[PW_SHARE_DLL_TEXT]; /* "name:order|name:order", up to 16 entries, from pw_share_dlls */
    int dlls_read;            /* 0 when the registry was not read */
    const char *render;       /* default, dxvk-vulkan, dxvk-gl, wined3d-vulkan, wined3d-gl; NULL to leave it out */
    const char *fps,*pad,*cursor,*keys;  /* overlay words: fpslimit, pad, cursor; keys none or custom */
    int fg,stretch,swapsticks,swapbuttons,rsmouse;
    char version[16],release[16];  /* HW_VERSION and HW_RELEASE; "" when not known */
    unsigned long steam_app;  /* the Steam game Big Picture started (its app id); 0 for none or a non-Steam game */
    char steam_mode[16];      /* its launch mode: direct, api, coldclient, compat, online; "" when not known */
    char game[81];            /* the game's name (Steam's, the store's or the one typed for it); "" when not known */
    const char *source;       /* Steam, GOG, Epic or Other (the form's words); NULL when not known */
    const char *status;       /* Works, Playable with issues, Menus only, Doesn't start; NULL until chosen */
    const char *model;        /* PS4 or PS4 Pro; NULL when not known */
    char firmware[8];         /* "11.00"; "" when not known */
    char launch_exe[121];     /* a Steam game's chosen executable, a path inside its folder; "" for Steam's own */
    unsigned layout_app;      /* KEY MAPPING's Steam app id for the controller layout (issue 278); 0 for none */
};
/* the word for a status index (the console's choice), NULL for none */
static __attribute__((unused)) const char *pw_share_status_word(int status)
{
    static const char *const words[]={"Works","Playable with issues","Menus only","Doesn't start"};
    return status>=0 && status<4?words[status]:NULL;
}
/* firmware as sceKernelGetSystemSwVersion's Version gives it (0x11000001 -> "11.00"); "" when it is not one */
static __attribute__((unused)) void pw_share_firmware(unsigned version,char *out,size_t size)
{
    unsigned major=version>>24,minor=(version>>16)&0xff;
    int bcd=(major>>4)<10 && (major&15)<10 && (minor>>4)<10 && (minor&15)<10;
    if(!bcd || !major) {if(size) out[0]=0;return;}
    snprintf(out,size,"%x.%02x",major,minor);
}
/* a name for the report: one line, printable, at most 80 bytes, spaces trimmed */
static __attribute__((unused)) void pw_share_line(const char *in,char *out,size_t size)
{
    size_t at=0;
    if(!size) return;
    while(in && *in==' ') in++;
    for(;in && *in && at+1<size && at<80;in++) out[at++]=(unsigned char)*in<0x20 || *in==0x7f?' ':*in;
    if(in && *in && ((unsigned char)*in&0xc0)==0x80)  /* cut inside a UTF-8 character: drop its first bytes */
        while(at && ((unsigned char)out[at-1]&0xc0)==0x80) at--;
    if(in && *in && at && (unsigned char)out[at-1]>=0xc0) at--;
    while(at && out[at-1]==' ') at--;
    out[at]=0;
}

static int pw_share_word(const char *s,const char *extra)
{
    if(!s || !*s) return 0;
    for(;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || (extra && strchr(extra,c)))) return 0;
    }
    return 1;
}
/* the EXE name the report form accepts: letters, digits, space and _.()+- (tools/compat_report.py EXE_RE) */
static int pw_share_exe_ok(const char *exe)
{
    size_t n=exe?strlen(exe):0;
    return n>4 && n<=64 && pw_share_word(exe," _.()+-") && !strcasecmp(exe+n-4,".exe");
}
/* DLL overrides as the registry worker sends them ("name:order|..."; an order may hold spaces or capitals):
 * lower case, no spaces, ".dll" dropped, an empty order is "disabled"; only valid names and Wine's orders kept.
 * d3d8/d3d9 are included: RENDERER and winecfg set them per executable. Returns the number kept. */
static int pw_share_dlls(const char *raw,char *out,size_t size)
{
    static const char *const orders[]={"native","builtin","native,builtin","builtin,native","disabled"};
    size_t at=0;int kept=0;
    if(size) out[0]=0;
    while(raw && *raw && kept<PW_SHARE_DLLS) {
        char item[96],name[40],order[40];
        size_t n=strcspn(raw,"|"),ni=0,oi=0;
        snprintf(item,sizeof(item),"%.*s",(int)(n<sizeof(item)-1?n:sizeof(item)-1),raw);
        raw+=n;if(*raw) raw++;
        char *colon=strchr(item,':');
        if(!colon) continue;
        *colon=0;
        const char *p=item;
        while(*p==' ') p++;
        for(;*p && ni<sizeof(name)-1;p++) name[ni++]=(char)(*p>='A' && *p<='Z'?*p-'A'+'a':*p);
        while(ni && name[ni-1]==' ') ni--;
        name[ni]=0;  /* a space inside the name fails pw_share_word below */
        for(p=colon+1;*p && oi<sizeof(order)-1;p++) if(*p!=' ') order[oi++]=(char)(*p>='A' && *p<='Z'?*p-'A'+'a':*p);
        order[oi]=0;
        if(ni>4 && !strcmp(name+ni-4,".dll")) name[ni-=4]=0;
        if(!oi) snprintf(order,sizeof(order),"disabled");
        if(!ni || ni>32 || !pw_share_word(name,"_.-")) continue;
        int known=0;
        for(unsigned i=0;i<sizeof(orders)/sizeof(orders[0]);i++) if(!strcmp(order,orders[i])) known=1;
        if(!known) continue;
        int w=snprintf(out+at,size-at,"%s%s:%s",kept?"|":"",name,order);
        if(w<0 || (size_t)w>=size-at) {out[at]=0;break;}
        at+=(size_t)w;kept++;
    }
    return kept;
}
/* a case-insensitive strstr */
static const char *pw_share_find(const char *in,const char *word)
{
    size_t n=strlen(word);
    for(;in && *in;in++) if(!strncasecmp(in,word,n)) return in;
    return NULL;
}
/* where a game comes from, by the Windows path it started from: Steam's library, OrbisDesk's GOG or Epic folders
 * (/data/orbisdesk/gog-games and epic-games, Z:\orbisdesk\... in Wine; "Epic Games" on a USB drive); "Other" for
 * any other path, NULL for none */
static __attribute__((unused)) const char *pw_share_source(const char *path)
{
    if(!path || !path[0] || !strcmp(path,"-")) return NULL;
    if(pw_share_find(path,"\\steamapps\\common\\")) return "Steam";
    if(pw_share_find(path,"\\orbisdesk\\gog-games\\")) return "GOG";
    if(pw_share_find(path,"\\orbisdesk\\epic-games\\") || pw_share_find(path,"\\Epic Games\\")) return "Epic";
    return "Other";
}
/* a Steam game's executable inside its folder (steamapps\common\<game>\...), "" outside one */
static __attribute__((unused)) void pw_share_launch_exe(const char *path,char *out,size_t size)
{
    const char *at=pw_share_find(path,"\\steamapps\\common\\");
    if(size) out[0]=0;
    if(!at) return;
    at=strchr(at+strlen("\\steamapps\\common\\"),'\\');
    if(at && at[1]) snprintf(out,size,"%s",at+1);
}
/* a Steam game's chosen executable as tools/compat_report.py takes it: a path inside the game's folder */
static int pw_share_launch_exe_ok(const char *exe)
{
    size_t n=exe?strlen(exe):0;
    return n>4 && n<=120 && pw_share_word(exe," _.()+\\/-") && !strcasecmp(exe+n-4,".exe") && !strstr(exe,"..")
           && exe[0]!='\\' && exe[0]!='/';
}
static size_t pw_share_add(char *out,size_t size,size_t at,const char *key,const char *value)
{
    if(at>=size) return at;
    int w=snprintf(out+at,size-at,";%s=%s",key,value);
    return w<0?at:at+(size_t)w;
}
/* the snippet; returns its length, 0 when it does not fit */
static size_t pw_share_snippet(const struct pw_share *s,char *out,size_t size)
{
    size_t at=(size_t)snprintf(out,size,"odc1");
    if(pw_share_exe_ok(s->exe)) {
        char exe[64];
        for(int i=0;(exe[i]=(char)(s->exe[i]>='A' && s->exe[i]<='Z'?s->exe[i]-'A'+'a':s->exe[i]));i++) ;
        at=pw_share_add(out,size,at,"exe",exe);
    }
    at=pw_share_add(out,size,at,"bits",s->bits==32?"32":s->bits==64?"64":"unknown");
    if(pw_share_word(s->mode,NULL)) at=pw_share_add(out,size,at,"mode",s->mode);
    /* a Steam game: tools/compat_report.py takes them over the form's Steam app id and Steam launch mode */
    if(s->steam_app && s->steam_app<10000000000UL) {
        char app[16];
        snprintf(app,sizeof(app),"%lu",s->steam_app);
        at=pw_share_add(out,size,at,"app",app);
        if(pw_share_word(s->steam_mode,NULL)) at=pw_share_add(out,size,at,"steam",s->steam_mode);
    }
    if(s->dlls[0] && pw_share_word(s->dlls,"_.-:,|")) at=pw_share_add(out,size,at,"dll",s->dlls);
    if(s->layout_app) {
        char app[16];
        snprintf(app,sizeof(app),"%u",s->layout_app);
        at=pw_share_add(out,size,at,"lapp",app);
    }
    if(pw_share_word(s->render,"-")) at=pw_share_add(out,size,at,"render",s->render);
    if(pw_share_word(s->fps,NULL)) at=pw_share_add(out,size,at,"fps",s->fps);
    at=pw_share_add(out,size,at,"fg",s->fg?"1":"0");
    at=pw_share_add(out,size,at,"stretch",s->stretch?"1":"0");
    if(pw_share_word(s->pad,NULL)) at=pw_share_add(out,size,at,"pad",s->pad);
    if(pw_share_word(s->cursor,NULL)) at=pw_share_add(out,size,at,"cursor",s->cursor);
    at=pw_share_add(out,size,at,"swapsticks",s->swapsticks?"1":"0");
    at=pw_share_add(out,size,at,"swapbuttons",s->swapbuttons?"1":"0");
    at=pw_share_add(out,size,at,"rsmouse",s->rsmouse?"1":"0");
    if(pw_share_word(s->keys,NULL)) at=pw_share_add(out,size,at,"keys",s->keys);
    if(pw_share_word(s->version,".")) at=pw_share_add(out,size,at,"ver",s->version);
    if(pw_share_word(s->release,"-")) at=pw_share_add(out,size,at,"rel",s->release);
    if(at>=size) {if(size) out[0]=0;return 0;}
    return at;
}
/* a query value: unreserved characters and ":,;" stay, everything else is %XX */
static size_t pw_share_query(char *out,size_t size,size_t at,const char *key,const char *value)
{
    static const char hex[]="0123456789ABCDEF";
    if(at>=size) return at;
    int w=snprintf(out+at,size-at,"&%s=",key);
    if(w<0 || (size_t)w>=size-at) return size;
    at+=(size_t)w;
    for(const unsigned char *p=(const unsigned char *)value;*p;p++) {
        int plain=(*p>='a' && *p<='z') || (*p>='A' && *p<='Z') || (*p>='0' && *p<='9') || strchr("-._~:,;",*p);
        if(at+(plain?1:3)>=size) return size;
        if(plain) out[at++]=(char)*p;
        else {out[at++]='%';out[at++]=hex[*p>>4];out[at++]=hex[*p&15];}
    }
    out[at]=0;
    return at;
}
/* the console form with every field the console knows (.github/ISSUE_TEMPLATE/compat-report-console.yml ids);
 * values in the words tools/compat_report.py takes. The snippet field only marks the report as exported. Without
 * with_dlls the DLL overrides are left out: a long list does not fit a QR code with the rest. Returns its length, 0
 * when it does not fit */
static size_t pw_share_url(const struct pw_share *s,int with_dlls,char *out,size_t size)
{
    char dlls[sizeof(s->dlls)],toggles[96]="",number[16];
    size_t at=(size_t)snprintf(out,size,"%s",PW_SHARE_FORM_CONSOLE);
    if(s->game[0]) at=pw_share_query(out,size,at,"g",s->game);
    if(pw_share_exe_ok(s->exe)) at=pw_share_query(out,size,at,"x",s->exe);
    if(s->steam_app && s->steam_app<10000000000UL) {
        snprintf(number,sizeof(number),"%lu",s->steam_app);
        at=pw_share_query(out,size,at,"app",number);
        if(pw_share_word(s->steam_mode,NULL)) at=pw_share_query(out,size,at,"sm",s->steam_mode);
        if(pw_share_launch_exe_ok(s->launch_exe)) at=pw_share_query(out,size,at,"sx",s->launch_exe);
    }
    if(s->source) at=pw_share_query(out,size,at,"src",s->source);
    if(s->status) at=pw_share_query(out,size,at,"st",s->status);
    if(pw_share_word(s->version,".")) at=pw_share_query(out,size,at,"v",s->version);
    if(pw_share_word(s->release,"-")) at=pw_share_query(out,size,at,"rel",s->release);
    if(s->model) at=pw_share_query(out,size,at,"m",s->model);
    if(pw_share_word(s->firmware,".")) at=pw_share_query(out,size,at,"fw",s->firmware);
    at=pw_share_query(out,size,at,"b",s->bits==32?"32-bit":s->bits==64?"64-bit":"Unknown");
    if(pw_share_word(s->mode,NULL)) at=pw_share_query(out,size,at,"mode",s->mode);
    if(with_dlls && s->dlls[0] && pw_share_word(s->dlls,"_.-:,|")) {
        snprintf(dlls,sizeof(dlls),"%s",s->dlls);
        for(char *c=dlls;*c;c++) {if(*c=='|') *c='\n';else if(*c==':') *c='=';}
        at=pw_share_query(out,size,at,"dll",dlls);
    }
    if(pw_share_word(s->render,"-")) at=pw_share_query(out,size,at,"r",s->render);
    if(pw_share_word(s->fps,NULL)) at=pw_share_query(out,size,at,"fps",s->fps);
    {
        const int on[]={s->fg,s->stretch,s->swapsticks,s->swapbuttons,s->rsmouse};
        static const char *const names[]={"frame_gen","stretch","swap_sticks","swap_buttons","right_stick_mouse"};
        for(int i=0;i<5;i++) if(on[i]) snprintf(toggles+strlen(toggles),sizeof(toggles)-strlen(toggles),"%s%s",
                                                toggles[0]?", ":"",names[i]);
        at=pw_share_query(out,size,at,"tg",toggles[0]?toggles:"none");
    }
    if(pw_share_word(s->pad,NULL)) at=pw_share_query(out,size,at,"pad",s->pad);
    if(s->layout_app) {
        snprintf(number,sizeof(number),"%u",s->layout_app);
        at=pw_share_query(out,size,at,"lapp",number);
    }
    if(pw_share_word(s->cursor,NULL)) at=pw_share_query(out,size,at,"cur",s->cursor);
    if(pw_share_word(s->keys,NULL)) at=pw_share_query(out,size,at,"keys",s->keys);
    at=pw_share_query(out,size,at,"snip","odc1");
    if(at>=size) {if(size) out[0]=0;return 0;}
    return at;
}
/* C:\orbis\compat\<exe>.txt, CRLF lines for Windows editors */
static size_t pw_share_text(const struct pw_share *s,const char *snippet,const char *url,char *out,size_t size)
{
    char dlls[sizeof(s->dlls)],layout[16];
    snprintf(dlls,sizeof(dlls),"%s",s->dlls);
    for(char *c=dlls;*c;c++) {if(*c=='|') *c=' ';else if(*c==':') *c='=';}
    if(s->layout_app) snprintf(layout,sizeof(layout),"%u",s->layout_app);
    else snprintf(layout,sizeof(layout),"none");
    int w=snprintf(out,size,
        "OrbisDesk compatibility settings for %s\r\n"
        "Game: %s\r\n"
        "Where it comes from: %s\r\n"
        "Result: %s\r\n"
        "Console: %s, firmware %s\r\n"
        "OrbisDesk version: %s %s\r\n"
        "Architecture: %s\r\n"
        "Execution mode: %s\r\n"
        "DLL overrides: %s\r\n"
        "Renderer: %s\r\n"
        "FPS limit: %s\r\n"
        "Frame generation: %s\r\n"
        "Stretch: %s\r\n"
        "Controller: %s\r\n"
        "Controller layout Steam app id: %s\r\n"
        "Cursor: %s\r\n"
        "Swap sticks: %s\r\n"
        "Swap A/B and X/Y: %s\r\n"
        "Right stick mouse: %s\r\n"
        "Key mapping: %s\r\n"
        "\r\n"
        "Open the report with every field filled in (choose the result on the console first):\r\n"
        "%s\r\n"
        "\r\n"
        "Or paste this line into the hand-typed report form's \"OrbisDesk settings snippet\" field:\r\n"
        "%s\r\n"
        "\r\n"
        "Never add CD keys, account names, IP addresses or console IDs to a report.\r\n",
        s->exe,s->game[0]?s->game:"unknown",s->source?s->source:"unknown",s->status?s->status:"not chosen",
        s->model?s->model:"unknown",s->firmware[0]?s->firmware:"unknown",
        s->version[0]?s->version:"unknown",s->release,
        s->bits==32?"32-bit":s->bits==64?"64-bit":"unknown",
        s->mode[0]?s->mode:"not read",
        !s->dlls_read?"not read":dlls[0]?dlls:"none",
        s->render?s->render:s->bits==64?"not applicable (64-bit)":"not read",
        s->fps?s->fps:"30",s->fg?"on":"off",s->stretch?"on":"off",s->pad?s->pad:"generic",layout,s->cursor?s->cursor:"game",
        s->swapsticks?"on":"off",s->swapbuttons?"on":"off",s->rsmouse?"on":"off",s->keys?s->keys:"none",
        url&&url[0]?url:"(too long for a link; use the snippet)",snippet);
    if(w<0 || (size_t)w>=size) {if(size) out[0]=0;return 0;}
    return (size_t)w;
}
#endif
