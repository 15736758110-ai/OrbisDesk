/* SPDX-License-Identifier: MIT */
/* Disc image reader: see disc_image.h. References: ECMA-119 (ISO 9660), Joliet, ECMA-167 and
 * OSTA UDF 2.60; label and serial as Wine's mountmgr computes them (dlls/mountmgr.sys/device.c:
 * VOLUME_FindCdRomDataBestVoldesc, VOLUME_GetSuperblockLabel, VOLUME_GetSuperblockSerial). */
#include "disc_image.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {SECTOR=2048,PATH_MAX_BYTES=4096,DIR_MAX_BYTES=64<<20,MAX_ENTRIES=2000000,MAX_DEPTH=64,MAX_AD_HOPS=4096};

static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t le64(const unsigned char *p){return (uint64_t)le32(p)|(uint64_t)le32(p+4)<<32;}

static int fail(struct di_image *image,const char *format,...)
{
    va_list args;va_start(args,format);
    vsnprintf(image->error,sizeof(image->error),format,args);
    va_end(args);
    return -1;
}

static int read_at(struct di_image *image,uint64_t offset,void *buffer,size_t len)
{
    if(offset>image->size || len>image->size-offset)
        return fail(image,"the image is shorter than its file system says (%llu bytes at %llu, image %llu)",
                    (unsigned long long)len,(unsigned long long)offset,(unsigned long long)image->size);
    if(image->read(image->ctx,offset,buffer,len)) return fail(image,"reading the image failed at %llu",(unsigned long long)offset);
    return 0;
}

const char *di_fs_name(enum di_fs fs){return fs==DI_FS_UDF?"UDF":fs==DI_FS_NONE?"":"CDFS";}

/* ---- names ---------------------------------------------------------------------------------- */

static size_t put_utf8(char *out,size_t at,size_t size,uint32_t c)
{
    unsigned char b[4];size_t n;
    if(c<0x80){b[0]=(unsigned char)c;n=1;}
    else if(c<0x800){b[0]=(unsigned char)(0xc0|c>>6);b[1]=(unsigned char)(0x80|(c&0x3f));n=2;}
    else if(c<0x10000){b[0]=(unsigned char)(0xe0|c>>12);b[1]=(unsigned char)(0x80|(c>>6&0x3f));b[2]=(unsigned char)(0x80|(c&0x3f));n=3;}
    else {b[0]=(unsigned char)(0xf0|c>>18);b[1]=(unsigned char)(0x80|(c>>12&0x3f));b[2]=(unsigned char)(0x80|(c>>6&0x3f));b[3]=(unsigned char)(0x80|(c&0x3f));n=4;}
    if(at+n>=size) return at;
    memcpy(out+at,b,n);
    return at+n;
}
/* big-endian UTF-16 (Joliet, UDF CS0 16-bit) to UTF-8; unpaired surrogates become U+FFFD */
static void utf16be(const unsigned char *p,size_t units,char *out,size_t size)
{
    size_t at=0;
    for(size_t i=0;i<units;++i) {
        uint32_t c=(uint32_t)(p[2*i]<<8|p[2*i+1]);
        if(c>=0xd800 && c<0xdc00 && i+1<units) {
            uint32_t d=(uint32_t)(p[2*i+2]<<8|p[2*i+3]);
            if(d>=0xdc00 && d<0xe000) {c=0x10000+((c-0xd800)<<10)+(d-0xdc00);++i;}
            else c=0xfffd;
        }
        else if(c>=0xd800 && c<0xe000) c=0xfffd;
        at=put_utf8(out,at,size,c);
    }
    out[at]=0;
}
static void latin1(const unsigned char *p,size_t n,char *out,size_t size)
{
    size_t at=0;
    for(size_t i=0;i<n;++i) at=put_utf8(out,at,size,p[i]);
    out[at]=0;
}
/* UDF CS0 d-characters: compression ID 8/254 (one byte each) or 16/255 (UTF-16BE) */
static int cs0(const unsigned char *p,size_t n,char *out,size_t size)
{
    out[0]=0;
    if(!n) return 0;
    if(p[0]==8 || p[0]==254) {latin1(p+1,n-1,out,size);return 0;}
    if(p[0]==16 || p[0]==255) {utf16be(p+1,(n-1)/2,out,size);return 0;}
    return -1;
}
static void trim_spaces(char *s)
{
    size_t n=strlen(s);
    while(n && s[n-1]==' ') s[--n]=0;
}
/* a name as a Windows file name: no separators, no reserved characters, not "." or ".." */
static void windows_name(char *name)
{
    for(char *p=name;*p;++p) {
        unsigned char c=(unsigned char)*p;
        if(c<0x20 || strchr("<>:\"/\\|?*",c)) *p='_';
    }
    if(!strcmp(name,".") || !strcmp(name,"..") || !name[0]) strcpy(name,"_");
}

/* days since 1970-01-01 of a proleptic Gregorian date */
static int64_t days_from_civil(int64_t y,unsigned m,unsigned d)
{
    y-=m<=2;
    int64_t era=(y>=0?y:y-399)/400;
    unsigned yoe=(unsigned)(y-era*400);
    unsigned doy=(153*(m+(m>2?-3:9))+2)/5+d-1;
    unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+(int64_t)doe-719468;
}
static int64_t unix_time(int year,unsigned month,unsigned day,unsigned hour,unsigned minute,unsigned second,int tz_minutes)
{
    if(month<1 || month>12 || day<1 || day>31 || hour>23 || minute>59 || second>60) return 0;
    return days_from_civil(year,month,day)*86400+hour*3600+minute*60+second-(int64_t)tz_minutes*60;
}

/* ---- ISO 9660 / Joliet ---------------------------------------------------------------------- */

static int volume_descriptor(const unsigned char *s){return !memcmp(s+1,"CD001",5);}
static int joliet(const unsigned char *s)
{
    return s[0]==2 && s[88]==0x25 && s[89]==0x2f && (s[90]==0x40 || s[90]==0x43 || s[90]==0x45);
}
/* Windows' CDFS serial: the bytes of the chosen descriptor summed by position modulo 4 (mountmgr) */
static uint32_t descriptor_sum(const unsigned char *s,int reversed)
{
    unsigned char sum[4]={0,0,0,0};
    for(int i=0;i<SECTOR;i+=4) {sum[0]+=s[i];sum[1]+=s[i+1];sum[2]+=s[i+2];sum[3]+=s[i+3];}
    if(reversed) return (uint32_t)sum[3]<<24|(uint32_t)sum[2]<<16|(uint32_t)sum[1]<<8|sum[0];
    return (uint32_t)sum[0]<<24|(uint32_t)sum[1]<<16|(uint32_t)sum[2]<<8|sum[3];
}

static int iso_open(struct di_image *image)
{
    unsigned char s[SECTOR],tree[SECTOR],best[SECTOR];
    int have_tree=0,have_best=0,best_type=0;
    for(unsigned sector=16;sector<16+64;++sector) {
        if(read_at(image,(uint64_t)sector*SECTOR,s,SECTOR)) return -1;
        if(!volume_descriptor(s)) break;
        if(s[0]==255) break;
        /* the label's and serial's descriptor: the highest type in sectors 16-19, as mountmgr */
        if(sector<20 && s[0]>best_type) {best_type=s[0];memcpy(best,s,SECTOR);have_best=1;}
        if(s[0]==1 && !have_tree) {memcpy(tree,s,SECTOR);have_tree=1;}
        if(joliet(s) && have_tree!=2) {memcpy(tree,s,SECTOR);have_tree=2;}
    }
    if(!have_tree) return fail(image,"no ISO 9660 or UDF file system was found (is it a disc image?)");
    const unsigned char *root=tree+156;
    if(root[0]<34 || (root[25]&2)==0) return fail(image,"the ISO 9660 root directory record is damaged");
    image->root_offset=((uint64_t)le32(root+2)+root[1])*SECTOR;
    image->root_length=le32(root+10);
    image->fs=have_tree==2?DI_FS_JOLIET:DI_FS_ISO9660;
    if(have_best) {
        if(joliet(best)) utf16be(best+40,16,image->label,sizeof(image->label));
        else latin1(best+40,32,image->label,sizeof(image->label));
        trim_spaces(image->label);
        image->serial=descriptor_sum(best,0);
    }
    return 0;
}

struct walk {struct di_image *image;di_visit_fn visit;void *ctx;char path[PATH_MAX_BYTES];};

static int add_extent(struct di_image *image,struct di_extent **list,unsigned *count,unsigned *capacity,struct di_extent e)
{
    if(*count==*capacity) {
        unsigned grown=*capacity?*capacity*2:8;
        if(grown>1u<<20) return fail(image,"a file has too many extents");
        struct di_extent *more=realloc(*list,grown*sizeof(*more));
        if(!more) return fail(image,"out of memory");
        *list=more;*capacity=grown;
    }
    (*list)[(*count)++]=e;
    return 0;
}

/* name appended to w->path; returns the old length to restore, or -1 */
static int push_name(struct walk *w,const char *name)
{
    size_t old=strlen(w->path),n=strlen(name);
    if(old+n+2>sizeof(w->path)) return fail(w->image,"a path on the disc is too long: %s/%s",w->path,name);
    if(old) w->path[old]='/';
    memcpy(w->path+old+(old?1:0),name,n+1);
    return (int)old;
}

static int visit(struct walk *w,struct di_file *file)
{
    if(++w->image->entries>MAX_ENTRIES) return fail(w->image,"the disc has more than %d entries",MAX_ENTRIES);
    file->path=w->path;
    return w->visit(w->ctx,file);
}

static int iso_dir(struct walk *w,uint64_t offset,uint64_t length,unsigned depth);

static int iso_entry(struct walk *w,const unsigned char *r,const char *name,struct di_extent *extents,unsigned count,uint64_t size,unsigned depth)
{
    struct di_file file;memset(&file,0,sizeof(file));
    unsigned flags=r[25];
    int old=push_name(w,name),rc;
    if(old<0) return -1;
    file.directory=(flags&2)!=0;file.hidden=(flags&1)!=0;file.size=file.directory?0:size;
    file.mtime=unix_time(1900+r[18],r[19],r[20],r[21],r[22],r[23],(signed char)r[24]*15);
    file.extents=extents;file.extent_count=file.directory?0:count;
    rc=visit(w,&file);
    if(!rc && file.directory) rc=iso_dir(w,extents[0].offset,extents[0].length,depth+1);
    w->path[old]=0;
    return rc;
}

static int iso_dir(struct walk *w,uint64_t offset,uint64_t length,unsigned depth)
{
    struct di_image *image=w->image;
    if(depth>MAX_DEPTH) return fail(image,"the folders on the disc are nested more than %d deep",MAX_DEPTH);
    if(length>DIR_MAX_BYTES) return fail(image,"a folder on the disc is too large (%llu bytes)",(unsigned long long)length);
    unsigned char *buffer=malloc(length?length:1);
    if(!buffer) return fail(image,"out of memory");
    if(read_at(image,offset,buffer,length)) {free(buffer);return -1;}
    struct di_extent *extents=NULL;unsigned count=0,capacity=0;uint64_t size=0;
    char name[1024],pending[1024]="";int rc=0;
    for(uint64_t pos=0;pos<length;) {
        const unsigned char *r=buffer+pos;
        if(!r[0]) {pos=(pos/SECTOR+1)*SECTOR;continue;}
        if(r[0]<34 || pos+r[0]>length || 33u+r[32]>r[0]) {rc=fail(image,"a directory record of %s is damaged",w->path[0]?w->path:"the root");break;}
        unsigned name_len=r[32];
        if(name_len==1 && (r[33]==0 || r[33]==1)) {pos+=r[0];continue;}  /* . and .. */
        if(r[26] || r[27]) {rc=fail(image,"interleaved files are not supported (in %s)",w->path[0]?w->path:"the root");break;}
        if(image->fs==DI_FS_JOLIET) utf16be(r+33,name_len/2,name,sizeof(name));
        else latin1(r+33,name_len,name,sizeof(name));
        char *version=strrchr(name,';');
        if(version && !(r[25]&2)) *version=0;
        size_t n=strlen(name);
        if(image->fs==DI_FS_ISO9660 && n>1 && name[n-1]=='.') name[n-1]=0;  /* "README." */
        windows_name(name);
        struct di_extent e={((uint64_t)le32(r+2)+r[1])*SECTOR,le32(r+10),0};
        if(count && strcmp(pending,name)) {rc=fail(image,"a multi-extent file ends without its last part (%s)",pending);break;}
        if(add_extent(image,&extents,&count,&capacity,e)) {rc=-1;break;}
        size+=e.length;
        snprintf(pending,sizeof(pending),"%s",name);
        pos+=r[0];
        if(r[25]&0x80) continue;  /* more extents follow */
        if(e.offset>image->size || size>image->size) {rc=fail(image,"%s/%s lies past the end of the image",w->path,name);break;}
        rc=iso_entry(w,r,name,extents,count,size,depth);
        if(rc) break;
        count=0;size=0;pending[0]=0;
    }
    if(!rc && count) rc=fail(image,"a multi-extent file ends without its last part (%s)",pending);
    free(extents);free(buffer);
    return rc;
}

/* ---- UDF ------------------------------------------------------------------------------------ */

static int tag_ok(const unsigned char *b,unsigned id)
{
    unsigned sum=0;
    if(le16(b)!=id) return 0;
    for(int i=0;i<16;++i) if(i!=4) sum+=b[i];
    return (sum&0xff)==b[4];
}

/* lbn of partition map part to a physical byte offset; *contiguous: bytes valid from there */
static int udf_offset(struct di_image *image,uint16_t part,uint64_t lbn,uint64_t *offset,uint64_t *contiguous)
{
    if(part>=image->partition_maps) return fail(image,"a UDF address names partition %u, which the disc does not have",part);
    if(!image->partition_metadata[part]) {
        *offset=((uint64_t)image->partition_start[part]+lbn)*SECTOR;
        *contiguous=UINT64_MAX;
        return 0;
    }
    uint64_t at=lbn*SECTOR;
    for(unsigned i=0;i<image->metadata_count;++i) {
        const struct di_extent *e=&image->metadata[i];
        if(at<e->length) {*offset=e->offset+at;*contiguous=e->length-at;return 0;}
        at-=e->length;
    }
    return fail(image,"a UDF metadata address lies past the metadata file");
}
static int udf_block(struct di_image *image,uint16_t part,uint32_t lbn,unsigned char *b)
{
    uint64_t offset,contiguous;
    if(udf_offset(image,part,lbn,&offset,&contiguous)) return -1;
    return read_at(image,offset,b,SECTOR);
}
/* a recorded extent of length bytes at (part,lbn), split where the metadata file is */
static int udf_extent(struct di_image *image,uint16_t part,uint32_t lbn,uint64_t length,int zero,
                      struct di_extent **list,unsigned *count,unsigned *capacity)
{
    if(zero) return add_extent(image,list,count,capacity,(struct di_extent){0,length,1});
    while(length) {
        uint64_t offset,contiguous;
        if(udf_offset(image,part,lbn,&offset,&contiguous)) return -1;
        uint64_t n=length<contiguous?length:contiguous;
        if(add_extent(image,list,count,capacity,(struct di_extent){offset,n,0})) return -1;
        length-=n;lbn+=(uint32_t)((n+SECTOR-1)/SECTOR);
    }
    return 0;
}

struct udf_entry
{
    int type;              /* ICB file type: 4 directory, 5 file */
    uint64_t size;
    int64_t mtime;
    struct di_extent *extents;unsigned count,capacity;
    unsigned char block[SECTOR];
    const unsigned char *inline_data;
};

static int64_t udf_time(const unsigned char *t)
{
    int tz=le16(t)&0xfff;
    if(tz&0x800) tz-=0x1000;
    if(tz==-2047 || (le16(t)>>12)!=1) tz=0;
    return unix_time((int16_t)le16(t+2),t[4],t[5],t[6],t[7],t[8],tz);
}

static int udf_entry_read(struct di_image *image,uint16_t part,uint32_t lbn,struct udf_entry *e)
{
    unsigned char *b=e->block,aed[SECTOR];
    e->type=0;e->size=0;e->mtime=0;e->extents=NULL;e->count=e->capacity=0;e->inline_data=NULL;
    if(udf_block(image,part,lbn,b)) return -1;
    unsigned base,l_ea,l_ad;
    if(tag_ok(b,261)) {l_ea=le32(b+168);l_ad=le32(b+172);base=176;e->mtime=udf_time(b+84);}
    else if(tag_ok(b,266)) {l_ea=le32(b+208);l_ad=le32(b+212);base=216;e->mtime=udf_time(b+92);}
    else return fail(image,"a UDF file entry is damaged (partition %u block %u)",part,lbn);
    if(base+(uint64_t)l_ea+l_ad>SECTOR) return fail(image,"a UDF file entry is damaged (partition %u block %u)",part,lbn);
    e->type=b[27];e->size=le64(b+56);
    unsigned ad_type=le16(b+34)&7;
    const unsigned char *ad=b+base+l_ea;
    if(ad_type==3) {
        if(e->size>l_ad) return fail(image,"a UDF embedded file is larger than its entry");
        e->inline_data=ad;
        return 0;
    }
    unsigned size=ad_type==0?8:ad_type==1?16:ad_type==2?20:0;
    if(!size) return fail(image,"a UDF file entry has an unknown allocation type %u",ad_type);
    for(unsigned hops=0;;) {
        int moved=0;
        for(unsigned i=0;i+size<=l_ad;i+=size) {
            const unsigned char *a=ad+i;
            uint32_t raw=le32(a),length=raw&0x3fffffff,kind=raw>>30,at;uint16_t in=part;
            if(!length) return 0;
            if(ad_type==0) at=le32(a+4);
            else if(ad_type==1) {at=le32(a+4);in=le16(a+8);}
            else {at=le32(a+12);in=le16(a+16);}
            if(kind==3) {   /* the descriptors go on in an allocation extent descriptor */
                if(++hops>MAX_AD_HOPS) return fail(image,"a UDF file has too many allocation extents");
                if(udf_block(image,in,at,aed)) return -1;
                if(!tag_ok(aed,258) || 24+(uint64_t)le32(aed+20)>SECTOR) return fail(image,"a UDF allocation extent is damaged");
                l_ad=le32(aed+20);ad=aed+24;moved=1;
                break;
            }
            if(udf_extent(image,in,at,length,kind!=0,&e->extents,&e->count,&e->capacity)) return -1;
        }
        if(!moved) return 0;
    }
    return 0;
}

static int udf_dir(struct walk *w,struct udf_entry *dir,unsigned depth)
{
    struct di_image *image=w->image;
    if(depth>MAX_DEPTH) return fail(image,"the folders on the disc are nested more than %d deep",MAX_DEPTH);
    if(dir->size>DIR_MAX_BYTES) return fail(image,"a folder on the disc is too large");
    unsigned char *data=malloc(dir->size?dir->size:1);
    if(!data) return fail(image,"out of memory");
    struct di_file as_file;memset(&as_file,0,sizeof(as_file));
    as_file.size=dir->size;as_file.extents=dir->extents;as_file.extent_count=dir->count;as_file.inline_data=dir->inline_data;
    if(di_file_read(image,&as_file,0,data,dir->size)) {free(data);return -1;}
    struct udf_entry *child=malloc(sizeof(*child));
    if(!child) {free(data);return fail(image,"out of memory");}
    int rc=0;char name[1024];
    for(uint64_t pos=0;pos+38<=dir->size;) {
        const unsigned char *f=data+pos;
        if(!tag_ok(f,257)) {rc=fail(image,"a UDF folder entry of %s is damaged",w->path[0]?w->path:"the root");break;}
        unsigned characteristics=f[18],l_fi=f[19],l_iu=le16(f+36);
        uint64_t next=pos+((38u+l_iu+l_fi+3)&~3u);
        if(next>dir->size+3) {rc=fail(image,"a UDF folder entry of %s is damaged",w->path[0]?w->path:"the root");break;}
        if(!(characteristics&(4|8))) {   /* not deleted, not the parent */
            if(cs0(f+38+l_iu,l_fi,name,sizeof(name))) {rc=fail(image,"a UDF name uses an unknown character set");break;}
            windows_name(name);
            uint32_t lbn=le32(f+24);uint16_t part=le16(f+28);
            if(udf_entry_read(image,part,lbn,child)) {rc=-1;break;}
            if(child->type==4 || child->type==5) {
                struct di_file file;memset(&file,0,sizeof(file));
                int old=push_name(w,name);
                if(old<0) {free(child->extents);rc=-1;break;}
                file.directory=child->type==4;file.hidden=(characteristics&1)!=0;
                file.size=file.directory?0:child->size;file.mtime=child->mtime;
                file.extents=child->extents;file.extent_count=child->count;file.inline_data=child->inline_data;
                if(!file.directory) {
                    uint64_t total=0;
                    for(unsigned i=0;i<child->count;++i) total+=child->extents[i].length;
                    if(!child->inline_data && total<child->size) rc=fail(image,"%s is shorter on the disc than its size",w->path);
                }
                if(!rc) rc=visit(w,&file);
                if(!rc && file.directory) {
                    struct udf_entry *copy=malloc(sizeof(*copy));
                    if(!copy) rc=fail(image,"out of memory");
                    else {
                        memcpy(copy,child,sizeof(*copy));
                        if(copy->inline_data) copy->inline_data=copy->block+(child->inline_data-child->block);
                        child->extents=NULL;
                        rc=udf_dir(w,copy,depth+1);
                        free(copy->extents);free(copy);
                    }
                }
                w->path[old]=0;
            }
            free(child->extents);child->extents=NULL;
            if(rc) break;
        }
        pos=next;
    }
    free(child);free(data);
    return rc;
}

static int udf_open(struct di_image *image)
{
    unsigned char b[SECTOR],pvd[SECTOR];
    int nsr=0,have_pvd=0,have_lvd=0;
    for(unsigned sector=16;sector<16+64;++sector) {
        if(read_at(image,(uint64_t)sector*SECTOR,b,SECTOR)) {image->error[0]=0;return 1;}
        if(!memcmp(b+1,"NSR02",5) || !memcmp(b+1,"NSR03",5)) nsr=1;
        if(!memcmp(b+1,"TEA01",5)) break;
        if(memcmp(b+1,"BEA01",5) && memcmp(b+1,"CD001",5) && memcmp(b+1,"NSR0",4) && memcmp(b+1,"BOOT2",5) && memcmp(b+1,"CDW02",5)) break;
    }
    if(!nsr) return 1;
    uint64_t last=image->size/SECTOR;
    const uint64_t anchors[3]={256,last>0?last-1:0,last>256?last-257:0};
    int found=0;
    for(int i=0;i<3 && !found;++i) {
        if(!anchors[i] || read_at(image,anchors[i]*SECTOR,b,SECTOR)) continue;
        found=tag_ok(b,2) && le32(b+12)==anchors[i];
    }
    if(!found) return fail(image,"the UDF anchor is missing");
    uint32_t vds_length=le32(b+16),vds=le32(b+20);
    uint16_t pd_number[8];uint32_t pd_start[8];unsigned pds=0;
    unsigned char lvd[SECTOR];
    for(uint32_t i=0;i<vds_length/SECTOR && i<256;++i) {
        if(read_at(image,((uint64_t)vds+i)*SECTOR,b,SECTOR)) return -1;
        if(tag_ok(b,8)) break;
        if(tag_ok(b,1) && !have_pvd) {memcpy(pvd,b,SECTOR);have_pvd=1;}
        else if(tag_ok(b,5) && pds<8) {pd_number[pds]=le16(b+22);pd_start[pds]=le32(b+188);++pds;}
        else if(tag_ok(b,6) && !have_lvd) {memcpy(lvd,b,SECTOR);have_lvd=1;}
    }
    if(!have_lvd || !pds) return fail(image,"the UDF volume descriptors are incomplete");
    if(le32(lvd+212)!=SECTOR) return fail(image,"UDF blocks of %u bytes are not supported",le32(lvd+212));
    uint32_t table=le32(lvd+264),maps=le32(lvd+268);
    if(maps<1 || maps>2 || 440+(uint64_t)table>SECTOR) return fail(image,"the UDF volume has %u partition maps; 1 or 2 are supported",maps);
    uint32_t metadata_file=0;int metadata_map=-1;
    const unsigned char *m=lvd+440;
    for(unsigned i=0;i<maps;++i) {
        unsigned type=m[0],len=m[1];uint16_t number;
        if(!len || m+len>lvd+440+table) return fail(image,"a UDF partition map is damaged");
        if(type==1) number=le16(m+4);
        else if(type==2 && !memcmp(m+5,"*UDF Metadata Partition",23)) {number=le16(m+38);metadata_file=le32(m+40);metadata_map=(int)i;}
        else if(type==2 && !memcmp(m+5,"*UDF Sparable Partition",23)) number=le16(m+38);
        else return fail(image,"this UDF partition type is not supported (a packet-written or rewritable disc)");
        unsigned j;
        for(j=0;j<pds && pd_number[j]!=number;++j);
        if(j==pds) return fail(image,"the UDF partition %u is not described",number);
        image->partition_start[i]=pd_start[j];
        m+=len;
    }
    image->partition_maps=maps;
    if(metadata_map>=0) {
        /* the metadata partition's blocks are the metadata file's data, in the physical partition */
        struct udf_entry *e=malloc(sizeof(*e));
        if(!e) return fail(image,"out of memory");
        if(udf_entry_read(image,0,metadata_file,e)) {free(e->extents);free(e);return -1;}
        image->metadata=e->extents;image->metadata_count=e->count;
        image->partition_start[metadata_map]=0;image->partition_metadata[metadata_map]=1;
        free(e);
    }
    uint32_t fsd_lbn=le32(lvd+252);uint16_t fsd_part=le16(lvd+256);
    if(udf_block(image,fsd_part,fsd_lbn,b)) return -1;
    if(!tag_ok(b,256)) return fail(image,"the UDF file set descriptor is damaged");
    image->root_lbn=le32(b+404);image->root_part=le16(b+408);
    image->serial=descriptor_sum(b,1);
    if(have_pvd) {
        unsigned used=pvd[24+31];
        if(used>31) used=31;
        cs0(pvd+24,used,image->label,sizeof(image->label));
        trim_spaces(image->label);
    }
    image->fs=DI_FS_UDF;
    return 0;
}

/* ---- the interface -------------------------------------------------------------------------- */

int di_open(struct di_image *image,di_read_fn read,void *ctx,uint64_t size)
{
    memset(image,0,sizeof(*image));
    image->read=read;image->ctx=ctx;image->size=size;
    if(size<17*SECTOR) return fail(image,"the file is too small to be a disc image");
    int udf=udf_open(image);
    if(!udf) return 0;
    /* a damaged or unsupported UDF part: the ISO 9660 tree of a bridge disc may still be read */
    char udf_error[sizeof(image->error)];
    snprintf(udf_error,sizeof(udf_error),"%s",image->error);
    free(image->metadata);image->metadata=NULL;image->metadata_count=0;image->partition_maps=0;
    memset(image->partition_metadata,0,sizeof(image->partition_metadata));image->error[0]=0;
    if(!iso_open(image)) return 0;
    if(udf<0) snprintf(image->error,sizeof(image->error),"%s",udf_error);
    return -1;
}

int di_walk(struct di_image *image,di_visit_fn visit_fn,void *ctx)
{
    struct walk *w=calloc(1,sizeof(*w));
    if(!w) return fail(image,"out of memory");
    w->image=image;w->visit=visit_fn;w->ctx=ctx;image->entries=0;
    int rc;
    if(image->fs==DI_FS_UDF) {
        struct udf_entry *root=malloc(sizeof(*root));
        if(!root) rc=fail(image,"out of memory");
        else {
            rc=udf_entry_read(image,image->root_part,image->root_lbn,root);
            if(!rc && root->type!=4) rc=fail(image,"the UDF root is not a folder");
            if(!rc) rc=udf_dir(w,root,0);
            free(root->extents);free(root);
        }
    }
    else if(image->fs==DI_FS_ISO9660 || image->fs==DI_FS_JOLIET) rc=iso_dir(w,image->root_offset,image->root_length,0);
    else rc=fail(image,"no file system");
    free(w);
    return rc;
}

int di_file_read(struct di_image *image,const struct di_file *file,uint64_t offset,void *buffer,size_t len)
{
    unsigned char *out=buffer;
    if(offset>file->size || len>file->size-offset) return fail(image,"a read past the end of %s",file->path?file->path:"a file");
    if(file->inline_data) {memcpy(out,file->inline_data+offset,len);return 0;}
    for(unsigned i=0;i<file->extent_count && len;++i) {
        const struct di_extent *e=&file->extents[i];
        if(offset>=e->length) {offset-=e->length;continue;}
        size_t n=(size_t)(e->length-offset<len?e->length-offset:len);
        if(e->zero) memset(out,0,n);
        else if(read_at(image,e->offset+offset,out,n)) return -1;
        out+=n;len-=n;offset=0;
    }
    if(len) return fail(image,"%s is shorter on the disc than its size",file->path?file->path:"a file");
    return 0;
}

void di_close(struct di_image *image)
{
    free(image->metadata);
    image->metadata=NULL;image->metadata_count=0;
}
