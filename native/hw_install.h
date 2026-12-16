/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* alpha-1: the first-run installer. OrbisDesk.pkg carries the runtime as /app0/runtime (wine/, wine-prefix/,
 * wine-home/, console32.exe) and its list, /app0/runtime/install.txt (tools/build-wine-hardware.py). On the
 * first start of each build the launcher brings /data up to that list with the rules tools/upload-hardware.py
 * applies over FTP, before Wine starts. The package keeps each distinct file content once, in one file,
 * /app0/runtime/runtime.pack (an L line gives each content's offset there): the package's file system rounds every
 * file up to a 64 KB block, and many runtime files are small or the same bytes under two names. A file without an
 * L line (the registry files, which their merges read from the package in place) is /app0/runtime/<path> as before:
 *   - a file is copied when it is missing or differs (size, then SHA-256); a copy goes to <path>.pwinstall,
 *     is checked against the list's SHA-256 while it is written, then renamed over the old file;
 *   - user.reg is merged, never copied: the console keeps its blocks under the console-owned keys
 *     (tools/console_state.py), and a build-only block the user deleted stays deleted (the ledger
 *     /data/orbisdesk/user-reg-delivered.json, shared with the uploader);
 *   - system.reg and user.reg keep the keys made on the console (2026-12-07): a key in the console's copy that
 *     neither this build nor the last one installed shipped was made by a program the user installed (its
 *     Add/Remove Programs entry, the game's own keys) and is kept after the build's keys. The keys each build
 *     shipped are recorded in /data/orbisdesk/registry-shipped-{system,user}.txt; without a record, the last
 *     build's system.reg.build stands for system.reg (docs/REGISTRY_ACROSS_UPDATES.md);
 *   - a console-owned file (P lines, tools/console_state.py CONSOLE_OWNED_FILES: MangoHud.conf, which
 *     MangoJuice edits) is copied only when it is missing; the user's copy is never replaced;
 *   - a Visual C++ runtime DLL of system32/syswow64 (V lines, tools/console_state.py is_vcrt_file) that is not a
 *     Wine builtin belongs to a Microsoft redistributable a game installed and is kept; one that is missing (that
 *     redistributable's uninstall or a failed install's rollback deleted it) gets Wine's copy back from
 *     /data/wine/lib/wine/vcrt-fallback on every start, also when the build is already installed or the runtime
 *     came over FTP (docs/VCRUNTIME_FALLBACK.md);
 *   - files earlier builds shipped and this one does not (obsolete) are deleted;
 *   - the files of the build PC's profile folder (C:\users\<host>, shipped by builds before alpha-1, whose
 *     registry pointed Documents and the rest there) move to C:\users\orbis without replacing anything;
 *   - nothing outside the list is touched: documents, saves, Steam games and /data/orbisdesk stay.
 * Only when every step succeeded is the list copied to /data/orbisdesk/runtime-installed.txt; the next start
 * of the same build does nothing, and a failed install runs again. A package without install.txt
 * (--runtime-outside-package) leaves /data as the uploader made it.
 * Included by native/wine_hardware.c after its note(), read_whole() and loading screen. */
#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include <sys/statvfs.h>

#ifndef HW_INSTALL_ROOT
#define HW_INSTALL_ROOT "/app0/runtime"
#endif
#ifndef HW_INSTALL_DATA
#define HW_INSTALL_DATA "/data"   /* tests/vcrt_fallback_host_check.c points both at temporary folders */
#endif
#define HW_INSTALL_LIST HW_INSTALL_ROOT "/install.txt"
#define HW_INSTALL_PACK HW_INSTALL_ROOT "/runtime.pack"
#define HW_INSTALL_RECORD HW_INSTALL_DATA "/orbisdesk/runtime-installed.txt"
#define HW_INSTALL_LEDGER HW_INSTALL_DATA "/orbisdesk/user-reg-delivered.json"
#define HW_INSTALL_USER_REG "wine-prefix/user.reg"
#define HW_INSTALL_SYSTEM_REG "wine-prefix/system.reg"
#define HW_INSTALL_SYSTEM_REG_BUILD "wine-prefix/system.reg.build"
#define HW_INSTALL_SHIPPED_SYSTEM HW_INSTALL_DATA "/orbisdesk/registry-shipped-system.txt"
#define HW_INSTALL_SHIPPED_USER HW_INSTALL_DATA "/orbisdesk/registry-shipped-user.txt"

/* ---- SHA-256 (FIPS 180-4) ---- */
typedef struct {uint32_t h[8];uint64_t bytes;uint8_t block[64];size_t used;} hw_sha256;
static const uint32_t hw_sha_k[64]={
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define HW_ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void hw_sha_compress(hw_sha256 *s,const uint8_t *p)
{
    uint32_t w[64],a,b,c,d,e,f,g,h;
    for(int i=0;i<16;i++)w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
    for(int i=16;i<64;i++){
        uint32_t s0=HW_ROR(w[i-15],7)^HW_ROR(w[i-15],18)^(w[i-15]>>3),s1=HW_ROR(w[i-2],17)^HW_ROR(w[i-2],19)^(w[i-2]>>10);
        w[i]=w[i-16]+s0+w[i-7]+s1;
    }
    a=s->h[0];b=s->h[1];c=s->h[2];d=s->h[3];e=s->h[4];f=s->h[5];g=s->h[6];h=s->h[7];
    for(int i=0;i<64;i++){
        uint32_t t1=h+(HW_ROR(e,6)^HW_ROR(e,11)^HW_ROR(e,25))+((e&f)^(~e&g))+hw_sha_k[i]+w[i];
        uint32_t t2=(HW_ROR(a,2)^HW_ROR(a,13)^HW_ROR(a,22))+((a&b)^(a&c)^(b&c));
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
static void hw_sha_init(hw_sha256 *s)
{
    static const uint32_t iv[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h,iv,sizeof(iv));s->bytes=0;s->used=0;
}
static void hw_sha_update(hw_sha256 *s,const void *data,size_t n)
{
    const uint8_t *p=data;s->bytes+=n;
    while(n){
        size_t take=64-s->used;if(take>n)take=n;
        memcpy(s->block+s->used,p,take);s->used+=take;p+=take;n-=take;
        if(s->used==64){hw_sha_compress(s,s->block);s->used=0;}
    }
}
static void hw_sha_hex(hw_sha256 *s,char out[65])
{
    uint64_t bits=s->bytes*8;uint8_t pad=0x80,zero=0,len[8];
    hw_sha_update(s,&pad,1);
    while(s->used!=56)hw_sha_update(s,&zero,1);
    for(int i=0;i<8;i++)len[i]=(uint8_t)(bits>>(56-8*i));
    hw_sha_update(s,len,8);
    for(int i=0;i<8;i++)snprintf(out+8*i,9,"%08x",s->h[i]);
}

/* ---- the list ---- */
enum {HW_INSTALL_MAX_ROOTS=16};
struct hw_install_file {const char *sha,*path;uint64_t bytes;int action;};
struct hw_install_packed {const char *sha;uint64_t offset;};   /* where a content is in runtime.pack */
struct hw_install_list {
    char *text;size_t size;const char *build,*host;uint64_t total;
    const char *writable[HW_INSTALL_MAX_ROOTS],*owned[HW_INSTALL_MAX_ROOTS],*reset[HW_INSTALL_MAX_ROOTS],*kept[HW_INSTALL_MAX_ROOTS];
    unsigned writables,owneds,resets,keeps,dirs,files,obsoletes,vcrts,packs;
    const char **dir,**obsolete,**vcrt;struct hw_install_file *file;struct hw_install_packed *packed;  /* packed: by sha */
};
static void hw_install_free(struct hw_install_list *l)
{free(l->text);free(l->dir);free(l->obsolete);free(l->vcrt);free(l->file);free(l->packed);memset(l,0,sizeof(*l));}
static int hw_install_packed_order(const void *a,const void *b)
{return strcmp(((const struct hw_install_packed *)a)->sha,((const struct hw_install_packed *)b)->sha);}
/* the offset in runtime.pack of the content with this sha; 0 and no offset: the file is shipped by its own path */
static int hw_install_packed_at(const struct hw_install_list *l,const char *sha,uint64_t *offset)
{
    struct hw_install_packed key={sha,0};
    const struct hw_install_packed *hit=l->packs?bsearch(&key,l->packed,l->packs,sizeof(*l->packed),hw_install_packed_order):NULL;
    if(hit)*offset=hit->offset;
    return hit!=NULL;
}
/* "ORBISDESK-INSTALL 1" then one record per line: B build, H host profile, T total bytes, W writable root,
 * K console-owned key, R reset key, P console-owned file, V Visual C++ runtime file, D directory,
 * F sha256 bytes path, L sha256 offset (that content's place in runtime.pack), O obsolete path (paths last: spaces).
 * An install record an earlier build wrote has no L lines; a build before L lines refuses this one's record as a
 * previous install (it then hashes what it finds), never as its own list. */
static int hw_install_parse(struct hw_install_list *l,char *text,size_t size)
{
    memset(l,0,sizeof(*l));l->text=text;l->size=size;
    unsigned lines=0;for(size_t i=0;i<size;i++)if(text[i]=='\n')lines++;
    l->dir=calloc(lines+1,sizeof(*l->dir));l->obsolete=calloc(lines+1,sizeof(*l->obsolete));l->file=calloc(lines+1,sizeof(*l->file));
    l->vcrt=calloc(lines+1,sizeof(*l->vcrt));l->packed=calloc(lines+1,sizeof(*l->packed));
    if(!l->dir||!l->obsolete||!l->file||!l->vcrt||!l->packed)return -1;
    if(size<20||memcmp(text,"ORBISDESK-INSTALL 1\n",20))return -1;
    for(char *line=text+20;line<text+size&&*line;){
        char *end=memchr(line,'\n',(size_t)(text+size-line));
        if(!end)return -1;
        *end=0;
        char kind=line[0];const char *value=line+2;
        if(line[1]!=' ')return -1;
        switch(kind){
        case 'B':l->build=value;break;
        case 'H':l->host=value;break;
        case 'T':l->total=strtoull(value,NULL,10);break;
        case 'W':if(l->writables<HW_INSTALL_MAX_ROOTS)l->writable[l->writables++]=value;break;
        case 'K':if(l->owneds<HW_INSTALL_MAX_ROOTS)l->owned[l->owneds++]=value;break;
        case 'R':if(l->resets<HW_INSTALL_MAX_ROOTS)l->reset[l->resets++]=value;break;
        case 'P':if(l->keeps<HW_INSTALL_MAX_ROOTS)l->kept[l->keeps++]=value;break;
        case 'V':l->vcrt[l->vcrts++]=value;break;
        case 'D':l->dir[l->dirs++]=value;break;
        case 'O':l->obsolete[l->obsoletes++]=value;break;
        case 'F':{
            char *size_end;
            if(strlen(value)<67||value[64]!=' ')return -1;
            line[2+64]=0;
            uint64_t bytes=strtoull(value+65,&size_end,10);
            if(*size_end!=' ')return -1;
            l->file[l->files++]=(struct hw_install_file){value,size_end+1,bytes,0};
            break;}
        case 'L':{
            char *offset_end;
            if(strlen(value)<66||value[64]!=' ')return -1;
            line[2+64]=0;
            uint64_t offset=strtoull(value+65,&offset_end,10);
            if(*offset_end||offset_end==value+65)return -1;
            l->packed[l->packs++]=(struct hw_install_packed){value,offset};
            break;}
        default:return -1;
        }
        line=end+1;
    }
    if(l->packs)qsort(l->packed,l->packs,sizeof(*l->packed),hw_install_packed_order);
    return l->build&&l->files?0:-1;
}

/* ---- file helpers ---- */
static int hw_install_kept(const struct hw_install_list *l,const char *path)
{
    for(unsigned i=0;i<l->keeps;i++)if(!strcmp(l->kept[i],path))return 1;
    return 0;
}
/* 04.92 (docs/VCRUNTIME_FALLBACK.md): a Visual C++ runtime DLL of system32/syswow64 (V lines) */
static int hw_install_vcrt(const struct hw_install_list *l,const char *path)
{
    for(unsigned i=0;i<l->vcrts;i++)if(!strcmp(l->vcrt[i],path))return 1;
    return 0;
}
/* 1: winebuild made the PE file at path (tools/winebuild/spec32.c writes builtin_signature after the 64-byte DOS
 * header); 0: another file, such as the copy a Microsoft redistributable installed; -1: absent or unreadable */
static int hw_install_wine_builtin(const char *path)
{
    static const char signature[]="Wine builtin DLL";
    char head[0x40+sizeof(signature)-1];size_t got=0;
    int fd=open(path,O_RDONLY);if(fd<0)return -1;
    while(got<sizeof(head)){ssize_t n=read(fd,head+got,sizeof(head)-got);if(n<0){close(fd);return -1;}if(!n)break;got+=(size_t)n;}
    close(fd);
    return got==sizeof(head)&&!memcmp(head+0x40,signature,sizeof(signature)-1);
}
static int hw_install_writable(const struct hw_install_list *l,const char *path)
{
    for(unsigned i=0;i<l->writables;i++){
        size_t n=strlen(l->writable[i]);
        if(!strncmp(path,l->writable[i],n)&&(path[n]=='/'||!path[n]))return 1;
    }
    return 0;
}
static int hw_install_mkdirs(const char *path,mode_t mode)
{
    char buffer[PATH_MAX];
    if(snprintf(buffer,sizeof(buffer),"%s",path)>=(int)sizeof(buffer))return -1;
    for(char *p=buffer+1;;p++){
        if(*p=='/'||!*p){
            char c=*p;*p=0;
            if(mkdir(buffer,mode)&&errno!=EEXIST)return -1;
            if(!c)break;
            *p=c;
        }
    }
    return 0;
}
static int hw_install_hash(const char *path,char out[65])
{
    static uint8_t buffer[1<<20];
    int fd=open(path,O_RDONLY);if(fd<0)return -1;
    hw_sha256 s;hw_sha_init(&s);
    for(;;){ssize_t n=read(fd,buffer,sizeof(buffer));if(n<0){close(fd);return -1;}if(!n)break;hw_sha_update(&s,buffer,(size_t)n);}
    close(fd);hw_sha_hex(&s,out);return 0;
}
/* A PRX is loaded with dlopen (the separate-process child loads /data/orbisdesk/pop-wine-child.prx): the
 * kernel refuses a module without the execute bit with EACCES, so PRX files are installed 0755, and files a
 * previous install left 0644 get the bit back even when their content is unchanged. */
static int hw_install_is_prx(const char *path){size_t n=strlen(path);return n>4&&!strcmp(path+n-4,".prx");}
static mode_t hw_install_mode(const struct hw_install_list *l,const char *path)
{return hw_install_writable(l,path)?0666:hw_install_is_prx(path)?0755:0644;}
/* write data (a buffer) or the file at source to target through <target>.pwinstall, checking sha; from source,
 * `length` bytes at `offset` (a file in runtime.pack), or with length -1 the whole file */
static int hw_install_write_range(const char *source,uint64_t offset,int64_t length,const void *data,size_t size,
                                  const char *target,const char *sha,mode_t mode)
{
    static uint8_t buffer[1<<20];
    char temp[PATH_MAX];
    if(snprintf(temp,sizeof(temp),"%s.pwinstall",target)>=(int)sizeof(temp)){errno=ENAMETOOLONG;return -1;}
    int in=source?open(source,O_RDONLY):-1;
    if(source&&in<0)return -1;
    if(source&&offset&&lseek(in,(off_t)offset,SEEK_SET)!=(off_t)offset){int e=errno;close(in);errno=e;return -1;}
    uint64_t left=length<0?UINT64_MAX:(uint64_t)length;
    int out=open(temp,O_CREAT|O_TRUNC|O_WRONLY,mode);
    if(out<0){int e=errno;if(in>=0)close(in);errno=e;return -1;}
    hw_sha256 s;hw_sha_init(&s);int failed=0;
    for(size_t done=0;!failed;){
        const uint8_t *chunk;ssize_t n;
        if(source){n=left?read(in,buffer,left<sizeof(buffer)?(size_t)left:sizeof(buffer)):0;chunk=buffer;if(n>0)left-=(uint64_t)n;}
        else{n=(ssize_t)(size-done>sizeof(buffer)?sizeof(buffer):size-done);chunk=(const uint8_t *)data+done;}
        if(n<0){failed=1;break;}
        if(!n)break;
        hw_sha_update(&s,chunk,(size_t)n);done+=(size_t)n;
        for(ssize_t off=0;off<n;){ssize_t w=write(out,chunk+off,(size_t)(n-off));if(w<=0){failed=1;break;}off+=w;}
    }
    int e=errno;
    if(in>=0)close(in);
    if(!failed&&length>=0&&left)failed=1,e=EILSEQ;   /* the pack ended before the file did: a damaged package */
    if(!failed&&fsync(out))failed=1,e=errno;
    if(close(out)&&!failed)failed=1,e=errno;
    if(!failed&&sha){char got[65];hw_sha_hex(&s,got);if(strcmp(got,sha))failed=1,e=EILSEQ;}
    if(!failed){chmod(temp,mode);if(sceKernelRename(temp,target))failed=1,e=errno?errno:EIO;}
    if(failed){unlink(temp);errno=e;return -1;}
    chmod(target,mode);
    return 0;
}
static int hw_install_write(const char *source,const void *data,size_t size,const char *target,const char *sha,mode_t mode)
{return hw_install_write_range(source,0,-1,data,size,target,sha,mode);}

/* ---- user.reg (tools/upload-hardware.py merge_user_reg) ---- */
struct hw_reg_block {const char *key;size_t key_len;const char *start;size_t len;};
/* a key line: [name] or [name] <digits> */
static int hw_reg_key_line(const char *line,size_t len,const char **key,size_t *key_len)
{
    if(!len||line[0]!='[')return 0;
    size_t close_at=len;
    while(close_at>0&&line[close_at-1]!=']')close_at--;
    if(!close_at)return 0;
    size_t i=close_at;
    if(i<len){if(line[i]!=' '||i+1==len)return 0;for(i++;i<len;i++)if(line[i]<'0'||line[i]>'9')return 0;}
    *key=line+1;*key_len=close_at-2;return 1;
}
/* head length and blocks; blocks run to the next key line (each ends with its newline) */
static struct hw_reg_block *hw_reg_blocks(const char *text,size_t size,size_t *head,unsigned *count)
{
    unsigned lines=1;for(size_t i=0;i<size;i++)if(text[i]=='\n')lines++;
    struct hw_reg_block *b=calloc(lines,sizeof(*b));if(!b)return NULL;
    *count=0;*head=size;
    for(size_t pos=0;pos<size;){
        const char *nl=memchr(text+pos,'\n',size-pos);size_t len=nl?(size_t)(nl-(text+pos)):size-pos;
        const char *key;size_t key_len;
        if(hw_reg_key_line(text+pos,len,&key,&key_len)){
            if(!*count)*head=pos;
            if(*count)b[*count-1].len=(size_t)(text+pos-b[*count-1].start);
            b[(*count)++]=(struct hw_reg_block){key,key_len,text+pos,0};
        }
        pos+=len+(nl?1:0);
    }
    if(*count)b[*count-1].len=(size_t)(text+size-b[*count-1].start);
    return b;
}
static int hw_reg_ieq(const char *a,size_t an,const char *b,size_t bn)
{
    if(an!=bn)return 0;
    for(size_t i=0;i<an;i++)if(tolower((unsigned char)a[i])!=tolower((unsigned char)b[i]))return 0;
    return 1;
}
/* the console-owned root (single backslashes) a .reg key (double backslashes) is or lies under, else -1 */
static int hw_reg_owner(const char *key,size_t key_len,const char *const *roots,unsigned count)
{
    for(unsigned r=0;r<count;r++){
        char stored[256];size_t n=0;
        for(const char *p=roots[r];*p&&n+2<sizeof(stored);p++){stored[n++]=*p;if(*p=='\\')stored[n++]='\\';}
        if(key_len<n||!hw_reg_ieq(key,n,stored,n))continue;
        if(key_len==n||(key_len>=n+2&&key[n]=='\\'&&key[n+1]=='\\'))return (int)r;
    }
    return -1;
}
/* the ledger's "keys" (lower case .reg spelling); absent: none */
static char **hw_ledger_keys(unsigned *count)
{
    size_t size=0;char *text=read_whole(HW_INSTALL_LEDGER,&size);*count=0;
    if(!text)return NULL;
    char *p=strstr(text,"\"keys\"");
    char **keys=calloc(size/4+1,sizeof(*keys));
    if(!p||!keys||!(p=strchr(p,'['))){free(text);free(keys);return NULL;}
    for(p++;*p&&*p!=']';p++){
        if(*p!='"')continue;
        char *out=p+1,*key=out;
        for(p++;*p&&*p!='"';p++){if(*p=='\\'&&p[1])p++;*out++=*p;}
        *out=0;keys[(*count)++]=strdup(key);
        if(!*p)break;
    }
    free(text);return keys;
}
static int hw_ledger_has(char **keys,unsigned count,const char *key,size_t len)
{
    for(unsigned i=0;i<count;i++)if(hw_reg_ieq(keys[i],strlen(keys[i]),key,len))return 1;
    return 0;
}
/* ---- the keys made on the console (2026-12-07, docs/REGISTRY_ACROSS_UPDATES.md) ---- */
/* a set of registry keys, lower case, in .reg spelling (double backslashes) */
struct hw_keyset {char **key;size_t slots,count;};
static uint64_t hw_keyset_hash(const char *key,size_t len)
{
    uint64_t h=1469598103934665603ull;
    for(size_t i=0;i<len;i++)h=(h^(unsigned char)tolower((unsigned char)key[i]))*1099511628211ull;
    return h;
}
static int hw_keyset_init(struct hw_keyset *s,size_t expected)
{
    s->count=0;s->slots=16;
    while(s->slots<expected*2+16)s->slots<<=1;
    s->key=calloc(s->slots,sizeof(*s->key));
    return s->key?0:-1;
}
static void hw_keyset_free(struct hw_keyset *s)
{
    for(size_t i=0;s->key&&i<s->slots;i++)free(s->key[i]);
    free(s->key);s->key=NULL;s->slots=s->count=0;
}
static int hw_keyset_has(const struct hw_keyset *s,const char *key,size_t len)
{
    if(!s->key)return 0;
    for(size_t i=(size_t)hw_keyset_hash(key,len)&(s->slots-1);s->key[i];i=(i+1)&(s->slots-1))
        if(hw_reg_ieq(s->key[i],strlen(s->key[i]),key,len))return 1;
    return 0;
}
static int hw_keyset_add(struct hw_keyset *s,const char *key,size_t len)
{
    if(hw_keyset_has(s,key,len))return 0;
    if((s->count+1)*2>s->slots)return -1;  /* sized by hw_keyset_init for every key it is given */
    char *copy=malloc(len+1);if(!copy)return -1;
    for(size_t i=0;i<len;i++)copy[i]=(char)tolower((unsigned char)key[i]);
    copy[len]=0;
    size_t i=(size_t)hw_keyset_hash(key,len)&(s->slots-1);
    while(s->key[i])i=(i+1)&(s->slots-1);
    s->key[i]=copy;s->count++;return 0;
}
/* the keys of a registry file's text; -1 when it is not one */
static int hw_keyset_of_reg(struct hw_keyset *s,const char *text,size_t size)
{
    if(!text||size<23||memcmp(text,"WINE REGISTRY Version 2",23))return -1;
    size_t head;unsigned n;struct hw_reg_block *b=hw_reg_blocks(text,size,&head,&n);
    if(!b||hw_keyset_init(s,n)){free(b);return -1;}
    for(unsigned i=0;i<n;i++)if(hw_keyset_add(s,b[i].key,b[i].key_len)){free(b);hw_keyset_free(s);return -1;}
    free(b);return 0;
}
/* a record: one key per line; -1 when it is absent or unreadable */
static int hw_keyset_read(struct hw_keyset *s,const char *path)
{
    size_t size=0;char *text=read_whole(path,&size);
    if(!text)return -1;
    size_t lines=1;for(size_t i=0;i<size;i++)lines+=text[i]=='\n';
    if(hw_keyset_init(s,lines)){free(text);return -1;}
    for(size_t pos=0;pos<size;){
        const char *nl=memchr(text+pos,'\n',size-pos);size_t len=nl?(size_t)(nl-(text+pos)):size-pos;
        if(len&&hw_keyset_add(s,text+pos,len)){free(text);hw_keyset_free(s);return -1;}
        pos+=len+1;
    }
    free(text);return 0;
}
/* the record of the keys a build's registry file ships; a failure is noted, not fatal: without a record the
 * next install falls back as on a first one */
static int hw_keyset_record(const char *text,size_t size,const char *path)
{
    hw_install_mkdirs(HW_INSTALL_DATA "/orbisdesk",0777);
    size_t head;unsigned n=0;struct hw_reg_block *b=hw_reg_blocks(text,size,&head,&n);
    char *out=b?malloc(size+n+1):NULL;size_t used=0;
    if(!out){free(b);note(HW_BUILD " PWINSTALL failed registry_record no_memory\n");return -1;}
    for(unsigned i=0;i<n;i++){
        for(size_t k=0;k<b[i].key_len;k++)out[used++]=(char)tolower((unsigned char)b[i].key[k]);
        out[used++]='\n';
    }
    int rc=hw_install_write(NULL,out,used,path,NULL,0644);
    if(rc)note(HW_BUILD " PWINSTALL failed registry_record %s errno=%d\n",path,errno);
    free(out);free(b);return rc;
}
/* merged (the build's file, as the installer made it) followed by the console's blocks that are neither in the
 * build nor in what the last build shipped (previous) nor under a root in skip: the keys made on the console. A
 * new buffer, or NULL when there is no memory; *kept counts the blocks */
static char *hw_reg_keep_console(const char *merged,size_t merged_size,const char *build,size_t build_size,
                                 const char *live,size_t live_size,const struct hw_keyset *previous,
                                 const char *const *skip,unsigned nskip,size_t *out_size,unsigned *kept)
{
    *kept=0;*out_size=0;
    struct hw_keyset shipped={0};
    size_t bh,lh;unsigned bn=0,ln=0;
    struct hw_reg_block *bb=hw_reg_blocks(build,build_size,&bh,&bn),*lb=hw_reg_blocks(live,live_size,&lh,&ln);
    char *out=bb&&lb&&!hw_keyset_init(&shipped,bn)?malloc(merged_size+live_size+2*ln+2):NULL;
    for(unsigned i=0;out&&i<bn;i++)if(hw_keyset_add(&shipped,bb[i].key,bb[i].key_len)){free(out);out=NULL;}
    if(!out){free(bb);free(lb);hw_keyset_free(&shipped);return NULL;}
    memcpy(out,merged,merged_size);size_t used=merged_size;
    for(unsigned j=0;j<ln;j++){
        if(hw_keyset_has(&shipped,lb[j].key,lb[j].key_len)||hw_keyset_has(previous,lb[j].key,lb[j].key_len))continue;
        if(nskip&&hw_reg_owner(lb[j].key,lb[j].key_len,skip,nskip)>=0)continue;
        if(used&&out[used-1]!='\n')out[used++]='\n';
        if(used<2||out[used-2]!='\n')out[used++]='\n';  /* a blank line before each key, as Wine writes them */
        memcpy(out+used,lb[j].start,lb[j].len);used+=lb[j].len;
        (*kept)++;
    }
    if(used&&out[used-1]!='\n')out[used++]='\n';
    free(bb);free(lb);hw_keyset_free(&shipped);
    *out_size=used;return out;
}
static int hw_install_user_reg(const struct hw_install_list *l,const char *build_sha)
{
    static const char build_path[]=HW_INSTALL_ROOT "/" HW_INSTALL_USER_REG,live_path[]=HW_INSTALL_DATA "/" HW_INSTALL_USER_REG;
    size_t build_size=0,live_size=0;
    char *build=read_whole(build_path,&build_size),*live=read_whole(live_path,&live_size);
    if(!build){free(live);note(HW_BUILD " PWINSTALL failed user_reg read_build errno=%d\n",errno);return -1;}
    const char *roots[HW_INSTALL_MAX_ROOTS];unsigned nroots=0;
    for(unsigned i=0;i<l->owneds;i++){
        int reset=0;for(unsigned j=0;j<l->resets;j++)if(!strcasecmp(l->owned[i],l->reset[j]))reset=1;
        if(!reset)roots[nroots++]=l->owned[i];
    }
    char *merged=NULL;size_t merged_size=0;const char *source="merged";
    unsigned kept=0,added=0,left_deleted=0,ledger_count=0;
    char **ledger=hw_ledger_keys(&ledger_count);
    if(!live||live_size<23||memcmp(live,"WINE REGISTRY Version 2",23)){
        source=live?"build (console copy not a registry file)":"build (console copy absent)";
        merged=build;merged_size=build_size;build=NULL;
    } else {
        size_t bh,lh;unsigned bn,ln;
        struct hw_reg_block *bb=hw_reg_blocks(build,build_size,&bh,&bn),*lb=hw_reg_blocks(live,live_size,&lh,&ln);
        merged=bb&&lb?malloc(build_size+live_size+1):NULL;
        if(!merged){free(bb);free(lb);free(build);free(live);note(HW_BUILD " PWINSTALL failed user_reg no_memory\n");return -1;}
        int inserted[HW_INSTALL_MAX_ROOTS]={0};
        #define HW_EMIT(p,n) do{memcpy(merged+merged_size,(p),(n));merged_size+=(n);}while(0)
        HW_EMIT(build,bh);
        for(unsigned i=0;i<bn;i++){
            int root=hw_reg_owner(bb[i].key,bb[i].key_len,roots,nroots);
            if(root<0){HW_EMIT(bb[i].start,bb[i].len);continue;}
            if(!inserted[root]){
                for(unsigned j=0;j<ln;j++)if(hw_reg_owner(lb[j].key,lb[j].key_len,roots,nroots)==root){HW_EMIT(lb[j].start,lb[j].len);kept++;}
                inserted[root]=1;
            }
            int on_console=0;
            for(unsigned j=0;j<ln&&!on_console;j++)on_console=hw_reg_ieq(lb[j].key,lb[j].key_len,bb[i].key,bb[i].key_len);
            if(on_console)continue;
            if(hw_ledger_has(ledger,ledger_count,bb[i].key,bb[i].key_len)){left_deleted++;continue;}
            HW_EMIT(bb[i].start,bb[i].len);added++;
        }
        for(unsigned r=0;r<nroots;r++)if(!inserted[r])
            for(unsigned j=0;j<ln;j++)if(hw_reg_owner(lb[j].key,lb[j].key_len,roots,nroots)==(int)r){HW_EMIT(lb[j].start,lb[j].len);kept++;}
        #undef HW_EMIT
        free(bb);free(lb);
    }
    for(unsigned i=0;i<ledger_count;i++)free(ledger[i]);
    free(ledger);
    /* 2026-12-07: the keys programs made on the console (not under the console-owned roots, handled above) */
    unsigned made=0;
    if(build&&strcmp(source,"merged")==0){
        struct hw_keyset previous={0};
        const char *const *owned=(const char *const *)l->owned;
        int recorded=!hw_keyset_read(&previous,HW_INSTALL_SHIPPED_USER);
        size_t out_size=0;
        char *out=hw_reg_keep_console(merged,merged_size,build,build_size,live,live_size,&previous,owned,l->owneds,&out_size,&made);
        hw_keyset_free(&previous);
        if(!out){free(merged);free(build);free(live);note(HW_BUILD " PWINSTALL failed user_reg no_memory\n");return -1;}
        free(merged);merged=out;merged_size=out_size;
        if(!recorded)note(HW_BUILD " PWINSTALL user_reg no_record (every console key not in the build is kept)\n");
    }
    int rc=hw_install_write(NULL,merged,merged_size,live_path,NULL,0666);
    int e=errno;
    note(HW_BUILD " PWINSTALL user_reg source=%s kept=%u added=%u left_deleted=%u console_made=%u build_sha=%.16s rc=%d errno=%d\n",
         source,kept,added,left_deleted,made,build_sha,rc,rc?e:0);
    free(merged);free(live);
    if(rc){free(build);return -1;}
    if(!build)build=read_whole(build_path,&build_size);
    if(build)hw_keyset_record(build,build_size,HW_INSTALL_SHIPPED_USER);
    /* the ledger: the build's blocks under every console-owned key, lower case (tools/upload-hardware.py W207) */
    if(!build)build=read_whole(build_path,&build_size);
    size_t bh;unsigned bn=0;
    struct hw_reg_block *bb=build?hw_reg_blocks(build,build_size,&bh,&bn):NULL;
    size_t cap=256+build_size*2;char *json=bb?malloc(cap):NULL;size_t n=0;
    if(!json){free(bb);free(build);note(HW_BUILD " PWINSTALL failed ledger no_memory\n");return -1;}
    n+=(size_t)snprintf(json+n,cap-n,"{\n \"schema_version\": 1,\n \"build\": \"%s\",\n \"keys\": [",l->build);
    unsigned written=0;
    for(unsigned i=0;i<bn;i++){
        if(hw_reg_owner(bb[i].key,bb[i].key_len,l->owned,l->owneds)<0)continue;
        int dup=0;
        for(unsigned j=0;j<i&&!dup;j++)dup=hw_reg_owner(bb[j].key,bb[j].key_len,l->owned,l->owneds)>=0&&hw_reg_ieq(bb[j].key,bb[j].key_len,bb[i].key,bb[i].key_len);
        if(dup)continue;
        n+=(size_t)snprintf(json+n,cap-n,"%s\n  \"",written++?",":"");
        for(size_t k=0;k<bb[i].key_len;k++){
            char c=(char)tolower((unsigned char)bb[i].key[k]);
            if(c=='\\'||c=='"')json[n++]='\\';
            json[n++]=c;
        }
        json[n++]='"';
    }
    n+=(size_t)snprintf(json+n,cap-n,"\n ]\n}\n");
    rc=hw_install_write(NULL,json,n,HW_INSTALL_LEDGER,NULL,0644);
    note(HW_BUILD " PWINSTALL ledger keys=%u rc=%d errno=%d\n",written,rc,rc?errno:0);
    free(json);free(bb);free(build);
    return rc;
}

/* ---- system.reg (2026-12-07): the build's, with the keys made on the console ----
 * previous: the keys the last build shipped (its record, else its system.reg.build, read before this install
 * copied the new one); NULL: none known, every console key not in the build is kept */
static int hw_install_system_reg(const struct hw_keyset *previous,const char *previous_from)
{
    static const char build_path[]=HW_INSTALL_ROOT "/" HW_INSTALL_SYSTEM_REG,live_path[]=HW_INSTALL_DATA "/" HW_INSTALL_SYSTEM_REG;
    size_t build_size=0,live_size=0;
    char *build=read_whole(build_path,&build_size),*live=read_whole(live_path,&live_size);
    if(!build||build_size<23||memcmp(build,"WINE REGISTRY Version 2",23)){
        free(build);free(live);note(HW_BUILD " PWINSTALL failed system_reg read_build errno=%d\n",errno);return -1;}
    char *out=build;size_t out_size=build_size;unsigned made=0;const char *source="build (console copy absent)";
    if(live&&live_size>=23&&!memcmp(live,"WINE REGISTRY Version 2",23)){
        struct hw_keyset none={0};
        out=hw_reg_keep_console(build,build_size,build,build_size,live,live_size,previous?previous:&none,NULL,0,&out_size,&made);
        if(!out){free(build);free(live);note(HW_BUILD " PWINSTALL failed system_reg no_memory\n");return -1;}
        source="merged";
    } else if(live)source="build (console copy not a registry file)";
    int rc=hw_install_write(NULL,out,out_size,live_path,NULL,0666);
    int e=errno;
    note(HW_BUILD " PWINSTALL system_reg source=%s console_made=%u previous=%s bytes=%zu rc=%d errno=%d\n",
         source,made,previous_from,out_size,rc,rc?e:0);
    if(!rc)hw_keyset_record(build,build_size,HW_INSTALL_SHIPPED_SYSTEM);
    if(out!=build)free(out);
    free(build);free(live);
    return rc;
}

/* ---- the build PC's profile (builds before alpha-1) ---- */
static void hw_install_migrate_profile(const char *host)
{
    static const char *const folders[]={"Desktop","Documents","Downloads","Favorites","Music","Pictures","Videos"};
    if(!host||!*host||!strcmp(host,"orbis")||strchr(host,'/'))return;
    unsigned moved=0,kept=0;
    for(unsigned f=0;f<sizeof(folders)/sizeof(*folders);f++){
        char from[PATH_MAX],to[PATH_MAX];
        snprintf(from,sizeof(from),HW_INSTALL_DATA "/wine-prefix/drive_c/users/%s/%s",host,folders[f]);
        DIR *dir=opendir(from);if(!dir)continue;
        snprintf(to,sizeof(to),HW_INSTALL_DATA "/wine-prefix/drive_c/users/orbis/%s",folders[f]);
        hw_install_mkdirs(to,0777);
        for(struct dirent *e;(e=readdir(dir));){
            if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
            char a[PATH_MAX],b[PATH_MAX];struct stat st;
            snprintf(a,sizeof(a),"%s/%s",from,e->d_name);snprintf(b,sizeof(b),"%s/%s",to,e->d_name);
            if(!pw_wine_stat(b,&st)){kept++;note(HW_BUILD " PWINSTALL migrate kept users/%s/%s/%.80s (orbis has one)\n",host,folders[f],e->d_name);continue;}
            if(sceKernelRename(a,b)){kept++;note(HW_BUILD " PWINSTALL migrate failed users/%s/%s/%.80s errno=%d\n",host,folders[f],e->d_name,errno);}
            else moved++;
        }
        closedir(dir);
    }
    if(moved||kept)note(HW_BUILD " PWINSTALL migrate profile=%s moved=%u kept=%u\n",host,moved,kept);
}

/* ---- the Visual C++ runtime (04.92, docs/VCRUNTIME_FALLBACK.md) ---- */
/* On every start, before Wine, whether the runtime came in the package or over FTP (--runtime-outside-package): a
 * VC++ runtime DLL missing from the prefix's system32/syswow64 gets Wine's copy back from
 * /data/wine/lib/wine/vcrt-fallback, a second copy of the build's that no installer owns (tools/build-wine-hardware.py
 * writes it and its list.txt, "ORBISDESK-VCRT 1" then "<sha256> <bytes> <folder>/<name>" per line). A
 * redistributable deletes the copies it put in place when it is uninstalled or when a failed install rolls back
 * (Wine's MSI, dlls/msi/files.c ACTION_RemoveFiles, keeps no backup of what they replaced), and Wine's loader does not
 * fall back to lib/wine outside the prefix bootstrap (dlls/ntdll/loader.c find_builtin_without_file): without this
 * every program importing vcruntime140.dll fails. A present copy, Microsoft's or Wine's, is never touched here.
 * Returns how many failed; a missing list (a runtime from before this rule) restores nothing. */
#define HW_VCRT_FALLBACK HW_INSTALL_DATA "/wine/lib/wine/vcrt-fallback"
static unsigned hw_install_vcrt_repair(void)
{
    size_t size=0;char *text=read_whole(HW_VCRT_FALLBACK "/list.txt",&size);
    if(!text){note(HW_BUILD " PWINSTALL vcrt no_fallback_list errno=%d\n",errno);return 0;}
    unsigned checked=0,restored=0,failed=0,present=0,refused=0;
    if(size<17||memcmp(text,"ORBISDESK-VCRT 1\n",17)){note(HW_BUILD " PWINSTALL vcrt fallback_list_unreadable\n");free(text);return 1;}
    for(char *line=text+17;line<text+size&&*line;){
        char *end=memchr(line,'\n',(size_t)(text+size-line));
        if(!end)break;
        *end=0;
        /* <64 hex> <bytes> system32|syswow64/<name> */
        char *size_end=NULL,*path=NULL;
        if(strlen(line)>66&&line[64]==' '){line[64]=0;strtoull(line+65,&size_end,10);if(size_end&&*size_end==' ')path=size_end+1;}
        const char *name=path?strchr(path,'/'):NULL;
        if(!path||!name||strchr(name+1,'/')||strstr(path,"..")||!name[1]||
           (strncmp(path,"system32/",9)&&strncmp(path,"syswow64/",9))){refused++;line=end+1;continue;}
        checked++;
        char source[PATH_MAX],target[PATH_MAX];struct stat st;
        snprintf(source,sizeof(source),HW_VCRT_FALLBACK "/%s",path);
        snprintf(target,sizeof(target),HW_INSTALL_DATA "/wine-prefix/drive_c/windows/%s",path);
        if(!pw_wine_stat(target,&st)){present++;line=end+1;continue;}
        if(hw_install_write(source,NULL,0,target,line,0666)){
            failed++;note(HW_BUILD " PWINSTALL vcrt restore_failed %s errno=%d\n",path,errno);
        } else {restored++;note(HW_BUILD " PWINSTALL vcrt restored %s (missing; Wine's copy from vcrt-fallback)\n",path);}
        line=end+1;
    }
    if(restored||failed||refused||pw_trace_on())
        note(HW_BUILD " PWINSTALL vcrt checked=%u present=%u restored=%u failed=%u refused=%u\n",checked,present,restored,failed,refused);
    free(text);
    return failed+refused;
}

/* ---- the installer ---- */
static void hw_install_screen(int percent,const char *state)
{
    pthread_mutex_lock(&screen_lock);
    draw_screen(percent,state,NULL);
    pthread_mutex_unlock(&screen_lock);
}
/* ---- free space of HW_INSTALL_DATA ----
 * The SDK's statvfs can return 0 without filling its struct in this title's sandbox: what it left was the stack's,
 * 15 EB free on one start and 0 on the next (06.32's first start refused to install, "FREE 376 MB MORE", with the
 * drive far from full). On the console the installer measures as the Steam client does (native/steam/steam_install.cpp
 * MeasureFreeSpace): statfs by path (FreeBSD syscall 396), then getfsstat (395) and the mount that holds the folder,
 * each record checked before it is believed. fstatfs is left out: the sandbox answers it with EPERM. 1: measured;
 * 0: unknown, and `how` says what was read. */
#if defined(__FreeBSD__)||defined(__ORBIS__)
#define HW_STATFS_BYTES 0x1d8   /* FreeBSD struct statfs, STATFS_VERSION 0x20030518 */
static long hw_install_syscall(long number,long a1,long a2,long a3,int *error)
{
    long ret;unsigned char failed;
    register long r10 __asm__("r10")=a3;
    __asm__ volatile("syscall\n\tsetc %1":"=a"(ret),"=q"(failed):"a"(0L),"D"(number),"S"(a1),"d"(a2),"r"(r10)
                     :"rcx","r8","r9","r11","memory","cc");
    *error=failed?(int)ret:0;
    return failed?-1:ret;
}
/* one struct statfs: f_bsize at 0x10, f_blocks 0x20, f_bfree 0x28, f_bavail 0x30 (signed), f_mntonname 0x180 */
static int hw_install_statfs_read(const uint8_t *fs,uint64_t *free_bytes,char on[89])
{
    uint32_t version;uint64_t bsize,blocks,bfree;int64_t bavail;
    memcpy(&version,fs,4);memcpy(&bsize,fs+0x10,8);memcpy(&blocks,fs+0x20,8);memcpy(&bfree,fs+0x28,8);memcpy(&bavail,fs+0x30,8);
    memcpy(on,fs+0x180,88);on[88]=0;
    if(version!=0x20030518||bsize<512||bsize>(1u<<20)||(bsize&(bsize-1))||!blocks||bfree>blocks||blocks>UINT64_MAX/bsize)return 0;
    *free_bytes=bavail>0&&(uint64_t)bavail<=blocks?(uint64_t)bavail*bsize:0;
    return 1;
}
#endif
static int hw_install_free_space(uint64_t *free_bytes,char *how,size_t how_size)
{
#if defined(__FreeBSD__)||defined(__ORBIS__)
    _Alignas(8) uint8_t fs[HW_STATFS_BYTES+64];char on[89];int error=0;
    memset(fs,0,sizeof(fs));
    long rc=hw_install_syscall(396,(long)HW_INSTALL_DATA,(long)fs,0,&error);
    if(!rc&&hw_install_statfs_read(fs,free_bytes,on)){snprintf(how,how_size,"statfs");return 1;}
    const long statfs_rc=rc;const int statfs_errno=error;
    enum {MOUNTS=64};
    uint8_t *list=calloc(MOUNTS,HW_STATFS_BYTES);
    if(!list){snprintf(how,how_size,"statfs rc=%ld errno=%d getfsstat no_memory",statfs_rc,statfs_errno);return 0;}
    long count=hw_install_syscall(395,(long)list,(long)MOUNTS*HW_STATFS_BYTES,2 /* MNT_NOWAIT */,&error);
    size_t best=0;uint64_t chosen=0;
    for(long i=0;i<count&&i<MOUNTS;i++){
        uint64_t bytes;size_t n;
        if(!hw_install_statfs_read(list+i*HW_STATFS_BYTES,&bytes,on)||!(n=strlen(on)))continue;
        const int holds=!strncmp(HW_INSTALL_DATA,on,n)&&(HW_INSTALL_DATA[n]==0||HW_INSTALL_DATA[n]=='/'||!strcmp(on,"/"));
        if(holds&&n>best){best=n;chosen=bytes;}
    }
    free(list);
    if(best){*free_bytes=chosen;snprintf(how,how_size,"getfsstat");return 1;}
    snprintf(how,how_size,"statfs rc=%ld errno=%d getfsstat rc=%ld errno=%d",statfs_rc,statfs_errno,count,count<0?error:0);
    return 0;
#else
    struct statvfs vfs;memset(&vfs,0,sizeof(vfs));
    const int rc=statvfs(HW_INSTALL_DATA,&vfs);
    if(!rc&&vfs.f_frsize&&vfs.f_blocks&&vfs.f_bavail<=vfs.f_blocks){
        *free_bytes=(uint64_t)vfs.f_bavail*vfs.f_frsize;snprintf(how,how_size,"statvfs");return 1;}
    snprintf(how,how_size,"statvfs rc=%d errno=%d",rc,rc?errno:0);
    return 0;
#endif
}
/* 0: /data matches the package (or the package has no runtime); -1: failed, detail says why */
static int hw_install_runtime(char *detail,size_t detail_size)
{
    size_t size=0;char *text=read_whole(HW_INSTALL_LIST,&size);
    /* 04.92: the VC++ runtime check runs on every start, in all three outcomes */
    if(!text){note(HW_BUILD " PWINSTALL no_embedded_runtime errno=%d (the uploaded /data runtime is used)\n",errno);hw_install_vcrt_repair();return 0;}
    size_t record_size=0;char *record=read_whole(HW_INSTALL_RECORD,&record_size);
    if(record&&record_size==size&&!memcmp(record,text,size)){free(record);free(text);note(HW_BUILD " PWINSTALL up_to_date\n");hw_install_vcrt_repair();return 0;}
    struct hw_install_list list,previous;memset(&previous,0,sizeof(previous));
    char *copy=malloc(size+1);
    if(!copy||(memcpy(copy,text,size),copy[size]=0,hw_install_parse(&list,copy,size))){
        free(text);free(record);snprintf(detail,detail_size,"INSTALL LIST UNREADABLE");
        note(HW_BUILD " PWINSTALL failed list_unreadable\n");return -1;
    }
    if(record&&hw_install_parse(&previous,record,record_size))hw_install_free(&previous),record=NULL;
    note(HW_BUILD " PWINSTALL begin build=%s files=%u packed=%u bytes=%llu previous=%s\n",list.build,list.files,list.packs,
         (unsigned long long)list.total,previous.build?previous.build:"none");
    hw_install_screen(0,"INSTALLING ORBISDESK");
    uint64_t start=sceKernelGetProcessTime();
    /* pass 1: what must be copied (missing, other size), what is trusted (same size and the same sha the
     * last successful install wrote), what must be hashed */
    enum {HW_SKIP,HW_HASH,HW_COPY,HW_USER_REG,HW_SYSTEM_REG};
    /* 2026-12-07: the keys the last build shipped in system.reg, read before its system.reg.build is replaced */
    struct hw_keyset system_previous={0};const char *system_previous_from="record";
    if(hw_keyset_read(&system_previous,HW_INSTALL_SHIPPED_SYSTEM)){
        size_t old_size=0;char *old=read_whole(HW_INSTALL_DATA "/" HW_INSTALL_SYSTEM_REG_BUILD,&old_size);
        system_previous_from=old&&!hw_keyset_of_reg(&system_previous,old,old_size)?"system.reg.build":"none";
        free(old);
    }
    uint64_t copy_bytes=0,hash_bytes=0;unsigned to_copy=0,to_hash=0,trusted=0,kept=0;
    for(unsigned i=0;i<list.files;i++){
        struct hw_install_file *f=&list.file[i];char target[PATH_MAX];struct stat st;
        snprintf(target,sizeof(target),HW_INSTALL_DATA "/%s",f->path);
        if(!strcmp(f->path,HW_INSTALL_USER_REG)){f->action=HW_USER_REG;continue;}
        if(!strcmp(f->path,HW_INSTALL_SYSTEM_REG)){f->action=HW_SYSTEM_REG;continue;}
        /* pw_wine_stat, not stat (2026-11-20): the SDK's struct stat is not the kernel's layout (32-bit mode_t), so
         * st_size came from the wrong bytes and every update copied the whole runtime again (copy=3742 of 3749) */
        if(hw_install_kept(&list,f->path)&&!pw_wine_stat(target,&st)){f->action=HW_SKIP;kept++;continue;}  /* the user's copy */
        /* 04.92: a VC++ runtime DLL that is not Wine's is a Microsoft redistributable's, kept while it is installed
         * (a missing one is copied below like any other file) */
        if(hw_install_vcrt(&list,f->path)&&hw_install_wine_builtin(target)==0){
            f->action=HW_SKIP;kept++;note(HW_BUILD " PWINSTALL vcrt kept_native %s\n",f->path);continue;}
        if(pw_wine_stat(target,&st)||(uint64_t)st.st_size!=f->bytes){f->action=HW_COPY;copy_bytes+=f->bytes;to_copy++;continue;}
        int same=0;
        for(unsigned j=0;j<previous.files&&!same;j++)
            same=!strcmp(previous.file[j].path,f->path)&&!strcmp(previous.file[j].sha,f->sha)&&previous.file[j].bytes==f->bytes;
        if(same){f->action=HW_SKIP;trusted++;}else{f->action=HW_HASH;hash_bytes+=f->bytes;to_hash++;}
    }
    /* A drive that can't be measured doesn't stop the install: one that really is full stops the copy with NOT ENOUGH
     * SPACE (ENOSPC) as before. */
    uint64_t free_bytes=0;char space_how[128];
    if(hw_install_free_space(&free_bytes,space_how,sizeof(space_how))){
        const uint64_t needed=copy_bytes+hash_bytes+(256ull<<20);
        note(HW_BUILD " PWINSTALL space free_mb=%llu needed_mb=%llu by=%s\n",(unsigned long long)(free_bytes>>20),
             (unsigned long long)(needed>>20),space_how);
        if(free_bytes<needed){
            snprintf(detail,detail_size,"NOT ENOUGH SPACE: FREE %llu MB MORE",(unsigned long long)((needed-free_bytes+(1<<20)-1)>>20));
            hw_install_free(&list);hw_install_free(&previous);free(text);return -1;
        }
    } else note(HW_BUILD " PWINSTALL space unknown %s\n",space_how);
    note(HW_BUILD " PWINSTALL plan copy=%u copy_mb=%llu hash=%u hash_mb=%llu trusted=%u kept=%u\n",to_copy,
         (unsigned long long)(copy_bytes>>20),to_hash,(unsigned long long)(hash_bytes>>20),trusted,kept);
    int failed=0;
    for(unsigned i=0;i<list.dirs&&!failed;i++){
        char target[PATH_MAX];snprintf(target,sizeof(target),HW_INSTALL_DATA "/%s",list.dir[i]);
        int writable=hw_install_writable(&list,list.dir[i]);
        if(hw_install_mkdirs(target,writable?0777:0755)){failed=1;snprintf(detail,detail_size,"CANNOT CREATE A FOLDER (%d)",errno);
            note(HW_BUILD " PWINSTALL failed mkdir %s errno=%d\n",list.dir[i],errno);}
        else if(writable)chmod(target,0777);
    }
    /* pass 2 */
    uint64_t work=copy_bytes+hash_bytes+1,done=0;unsigned copied=0,present=0;int last_percent=-1;
    for(unsigned i=0;i<list.files&&!failed;i++){
        struct hw_install_file *f=&list.file[i];
        char source[PATH_MAX],target[PATH_MAX];
        snprintf(source,sizeof(source),HW_INSTALL_ROOT "/%s",f->path);snprintf(target,sizeof(target),HW_INSTALL_DATA "/%s",f->path);
        if(f->action==HW_SKIP&&hw_install_is_prx(f->path))chmod(target,hw_install_mode(&list,f->path));
        if(f->action==HW_SKIP||f->action==HW_USER_REG||f->action==HW_SYSTEM_REG){present+=f->action==HW_SKIP;continue;}
        if(f->action==HW_HASH){
            char got[65];
            if(!hw_install_hash(target,got)&&!strcmp(got,f->sha)){if(hw_install_is_prx(f->path))chmod(target,hw_install_mode(&list,f->path));present++;done+=f->bytes;goto progress;}
            f->action=HW_COPY;
        }
        {char *slash=strrchr(target,'/');if(slash){*slash=0;hw_install_mkdirs(target,hw_install_writable(&list,f->path)?0777:0755);*slash='/';}}
        uint64_t packed_at=0;
        const int packed=hw_install_packed_at(&list,f->sha,&packed_at);
        if(packed)snprintf(source,sizeof(source),"%s",HW_INSTALL_PACK);
        if(hw_install_write_range(source,packed_at,packed?(int64_t)f->bytes:-1,NULL,0,target,f->sha,hw_install_mode(&list,f->path))){
            int e=errno;failed=1;
            if(e==ENOSPC)snprintf(detail,detail_size,"NOT ENOUGH SPACE");
            else if(e==EILSEQ)snprintf(detail,detail_size,"PACKAGE FILE DAMAGED - REINSTALL");
            else if(e==EACCES||e==EPERM)snprintf(detail,detail_size,"PERMISSION DENIED (%d) - REPORT THIS SCREEN",e);
            else snprintf(detail,detail_size,"COPY FAILED (%d)",e);
            errno=e;
            note(HW_BUILD " PWINSTALL failed copy %s errno=%d\n",f->path,errno);break;
        }
        copied++;done+=f->bytes;
    progress:{
        int percent=(int)(done*95/work);
        if(percent!=last_percent){
            char state[64];snprintf(state,sizeof(state),"INSTALLING ORBISDESK %u/%u",i+1,list.files);
            hw_install_screen(percent,state);last_percent=percent;
        }}
    }
    for(unsigned i=0;i<list.files&&!failed;i++)
        if(list.file[i].action==HW_USER_REG&&hw_install_user_reg(&list,list.file[i].sha)){failed=1;snprintf(detail,detail_size,"USER REGISTRY MERGE FAILED");}
    for(unsigned i=0;i<list.files&&!failed;i++)
        if(list.file[i].action==HW_SYSTEM_REG&&hw_install_system_reg(strcmp(system_previous_from,"none")?&system_previous:NULL,system_previous_from)){
            failed=1;snprintf(detail,detail_size,"SYSTEM REGISTRY MERGE FAILED");}
    hw_keyset_free(&system_previous);
    unsigned deleted=0;
    for(unsigned i=0;i<list.obsoletes&&!failed;i++){
        const char *p=list.obsolete[i];char target[PATH_MAX];
        /* the builder checks this too; wine/lib/wine/: library copies the prefix now holds alone (2026-11-20) */
        if((strncmp(p,"wine-prefix/",12)&&strncmp(p,"wine/lib/wine/",14))||strstr(p,".."))continue;
        snprintf(target,sizeof(target),HW_INSTALL_DATA "/%s",p);
        if(!unlink(target))deleted++;
        else if(errno!=ENOENT)note(HW_BUILD " PWINSTALL obsolete %s errno=%d\n",p,errno);
    }
    if(!failed)hw_install_migrate_profile(list.host);
    if(!failed&&hw_install_write(NULL,text,size,HW_INSTALL_RECORD,NULL,0644)){
        failed=1;snprintf(detail,detail_size,"CANNOT WRITE /DATA/ORBISDESK (%d)",errno);
        note(HW_BUILD " PWINSTALL failed record errno=%d\n",errno);
    }
    note(HW_BUILD " PWINSTALL %s copied=%u present=%u obsolete_deleted=%u copied_mb=%llu ms=%llu\n",failed?"failed":"done",
         copied,present,deleted,(unsigned long long)(copy_bytes>>20),(unsigned long long)((sceKernelGetProcessTime()-start)/1000));
    if(!failed)hw_install_vcrt_repair();   /* the copy above already filled what was missing: this only logs the state */
    if(!failed)hw_install_screen(100,"ORBISDESK INSTALLED");
    hw_install_free(&list);hw_install_free(&previous);free(text);
    return failed?-1:0;
}
