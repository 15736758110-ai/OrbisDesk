/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* SHARE SETTINGS (native/hw_overlay.c): one EXE profile's settings as the compatibility report snippet
 * ("odc1;key=value;...", parsed by tools/compat_report.py parse_snippet), the prefilled issue form URL
 * (.github/ISSUE_TEMPLATE/compat-report.yml field ids) and the text saved to C:\orbis\compat\<exe>.txt.
 * Only names and setting words leave the console: never a path, a registry value other than the DLL load
 * orders, an account or a console id. Pure functions, tested on the host (tests/test_overlay_share_host.py). */
#ifndef HW_SHARE_H
#define HW_SHARE_H
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define PW_SHARE_FORM "https://github.com/jl-casella/OrbisDesk/issues/new?template=compat-report.yml"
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
};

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
/* the issue form with the snippet, the EXE and the version filled in; returns its length, 0 when it does not fit */
static size_t pw_share_url(const struct pw_share *s,const char *snippet,char *out,size_t size)
{
    size_t at=(size_t)snprintf(out,size,"%s",PW_SHARE_FORM);
    if(pw_share_exe_ok(s->exe)) at=pw_share_query(out,size,at,"exe",s->exe);
    if(pw_share_word(s->version,".")) at=pw_share_query(out,size,at,"orbisdesk_version",s->version);
    if(pw_share_word(s->release,"-")) at=pw_share_query(out,size,at,"orbisdesk_release",s->release);
    at=pw_share_query(out,size,at,"snippet",snippet);
    if(at>=size) {if(size) out[0]=0;return 0;}
    return at;
}
/* C:\orbis\compat\<exe>.txt, CRLF lines for Windows editors */
static size_t pw_share_text(const struct pw_share *s,const char *snippet,const char *url,char *out,size_t size)
{
    char dlls[sizeof(s->dlls)];
    snprintf(dlls,sizeof(dlls),"%s",s->dlls);
    for(char *c=dlls;*c;c++) {if(*c=='|') *c=' ';else if(*c==':') *c='=';}
    int w=snprintf(out,size,
        "OrbisDesk compatibility settings for %s\r\n"
        "OrbisDesk version: %s %s\r\n"
        "Architecture: %s\r\n"
        "Execution mode: %s\r\n"
        "DLL overrides: %s\r\n"
        "Renderer: %s\r\n"
        "FPS limit: %s\r\n"
        "Frame generation: %s\r\n"
        "Stretch: %s\r\n"
        "Controller: %s\r\n"
        "Cursor: %s\r\n"
        "Swap sticks: %s\r\n"
        "Swap A/B and X/Y: %s\r\n"
        "Right stick mouse: %s\r\n"
        "Key mapping: %s\r\n"
        "\r\n"
        "Paste this line into the report form's \"OrbisDesk settings snippet\" field:\r\n"
        "%s\r\n"
        "\r\n"
        "Or open the form with it already filled in:\r\n"
        "%s\r\n"
        "\r\n"
        "The form also asks for the game's name, the result, and your console model and firmware.\r\n"
        "Never add CD keys, account names, IP addresses or console IDs to a report.\r\n",
        s->exe,s->version[0]?s->version:"unknown",s->release,
        s->bits==32?"32-bit":s->bits==64?"64-bit":"unknown",
        s->mode[0]?s->mode:"not read",
        !s->dlls_read?"not read":dlls[0]?dlls:"none",
        s->render?s->render:s->bits==64?"not applicable (64-bit)":"not read",
        s->fps?s->fps:"30",s->fg?"on":"off",s->stretch?"on":"off",s->pad?s->pad:"generic",s->cursor?s->cursor:"game",
        s->swapsticks?"on":"off",s->swapbuttons?"on":"off",s->rsmouse?"on":"off",s->keys?s->keys:"none",
        snippet,url&&url[0]?url:"(too long for a link; use the snippet)");
    if(w<0 || (size_t)w>=size) {if(size) out[0]=0;return 0;}
    return (size_t)w;
}
#endif
