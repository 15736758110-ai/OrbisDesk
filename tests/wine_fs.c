/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "pw_wine_fs.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* Real host filesystem for the path algorithms; the Orbis stat wire adapter
 * is exercised separately by the native diagnostics, not by these wrappers. */
int pw_wine_stat(const char *p,struct stat *s) {return stat(p,s);}
int pw_wine_lstat(const char *p,struct stat *s) {return lstat(p,s);}
int pw_wine_fstat(int fd,struct stat *s) {return fstat(fd,s);}
#include <stdio.h>
#include <sys/mman.h>
/* 05.18, disc images read in place: a logical (2048-byte sector) disc byte, and an image of 12 such sectors,
 * either as an .iso after `start` bytes of something else, or as raw MODE1 CD sectors (2352 bytes, data at 16) */
static unsigned char disc_byte(unsigned long long at) {return (unsigned char)((at/2048)*7+at%2048);}
static void write_disc(const char *path,unsigned sector,unsigned data,unsigned start)
{
    FILE *f=fopen(path,"wb");assert(f);
    for(unsigned i=0;i<start;++i) fputc(0xee,f);
    for(unsigned k=0;k<12;++k) {
        unsigned char raw[2352];memset(raw,0xcc,sizeof(raw));
        if(sector==2352) {memset(raw,0xff,12);raw[0]=raw[11]=0;raw[15]=1;}
        for(unsigned i=0;i<2048;++i) raw[data+i]=disc_byte((unsigned long long)k*2048+i);
        assert(fwrite(raw,1,sector,f)==sector);
    }
    assert(!fclose(f));
}
/* the file's 5000 bytes: 3000 from logical 6244, 1000 not recorded (zeros), 1000 from logical 20480 */
static unsigned char disc_expected(unsigned at)
{
    if(at<3000) return disc_byte(6244ull+at);
    if(at<4000) return 0;
    return disc_byte(20480ull+at-4000);
}
static void disc_in_place(const char *root,const char *prefix,const char *mounted,unsigned sector,unsigned data,unsigned start)
{
    char image[PATH_MAX],map[PATH_MAX],placeholder[PATH_MAX],drive_path[PATH_MAX];
    snprintf(image,sizeof(image),"%s/image-%u.bin",root,sector);write_disc(image,sector,data,start);
    snprintf(placeholder,sizeof(placeholder),"%s/Sub Dir",mounted);assert(!mkdir(placeholder,0700));
    snprintf(placeholder,sizeof(placeholder),"%s/Sub Dir/DATA.BIN",mounted);
    int fd=open(placeholder,O_CREAT|O_EXCL|O_WRONLY,0400);assert(fd>=0 && !ftruncate(fd,5000) && !close(fd));
    snprintf(map,sizeof(map),"%s.map",mounted);
    FILE *f=fopen(map,"w");assert(f);
    fprintf(f,"OrbisDiscMap 1\nimage\t%s\nformat\t%u\t%u\t%u\n",image,sector,data,start);
    fprintf(f,"f\t5000\t3\t6244:3000\t0:1000:z\t20480:1000\tSub Dir/DATA.BIN\n");
    fprintf(f,"f\t9\t1\t0:9\tMISSING.TXT\n");   /* no placeholder: left out */
    assert(!fclose(f));
    int rootfd=open(mounted,O_RDONLY|O_DIRECTORY);assert(rootfd>=0);
    char info[PATH_MAX],expected_info[PATH_MAX];
    snprintf(expected_info,sizeof(expected_info),"%s.txt",mounted);
    assert(pw_wine_fs_disc_image_fd(rootfd,info,sizeof(info))==1 && !strcmp(info,expected_info));
    assert(!close(rootfd));
    snprintf(drive_path,sizeof(drive_path),"%s/dosdevices/m:/Sub Dir/DATA.BIN",prefix);
    int a=pw_wine_open(0,drive_path,O_RDONLY);assert(a>=0);
    unsigned char got[5000];
    assert(pw_wine_pread(a,got,sizeof(got),0)==5000);
    for(unsigned i=0;i<5000;++i) assert(got[i]==disc_expected(i));
    assert(pw_wine_pread(a,got,100,2950)==100);   /* across the zero extent's start */
    for(unsigned i=0;i<100;++i) assert(got[i]==disc_expected(2950+i));
    assert(pw_wine_pread(a,got,100,4950)==50 && got[49]==disc_expected(4999));   /* the end */
    assert(pw_wine_pread(a,got,10,5000)==0);
    assert(pw_wine_read(a,got,1500)==1500 && pw_wine_read(a,got+1500,3600)==3500 && pw_wine_read(a,got,1)==0);
    assert(lseek(a,0,SEEK_CUR)==5000);
    assert(lseek(a,10,SEEK_SET)==10 && pw_wine_read(a,got,5)==5 && got[0]==disc_expected(10));
    assert(pw_wine_mmap(NULL,4096,PROT_READ,MAP_PRIVATE,a,0)==MAP_FAILED && errno==ENODEV);
    void *anonymous=pw_wine_mmap(NULL,4096,PROT_READ,MAP_PRIVATE|MAP_ANON,-1,0);
    assert(anonymous!=MAP_FAILED && !munmap(anonymous,4096));
    int b=pw_wine_dup(a);assert(b>=0 && pw_wine_pread(b,got,4,4000)==4 && got[3]==disc_expected(4003));
    /* a descriptor from the server: marked when it arrives */
    int c=open(placeholder,O_RDONLY);assert(c>=0);
    assert(pw_wine_pread(c,got,4,0)==4 && !got[0]);   /* not yet: the sparse file's zeros */
    pw_wine_fs_disc_received(c);assert(pw_wine_pread(c,got,4,0)==4 && got[0]==disc_expected(0));
    assert(pw_wine_fs_disc_image_fd(c,info,sizeof(info))==1 && !strcmp(info,expected_info));
    /* a plain file, and a closed descriptor's number, read as themselves */
    assert(!pw_wine_close(c));
    int plain=open(image,O_RDONLY);assert(plain>=0);
    assert(pw_wine_pread(plain,got,1,0)==1 && got[0]==(start?0xee:sector==2352?0:disc_byte(0)) && !close(plain));
    /* eject: the map goes; a new open under M: reads it again, and the old descriptors read nothing */
    assert(!unlink(map));
    int d=pw_wine_open(0,drive_path,O_RDONLY);assert(d>=0);
    assert(pw_wine_pread(d,got,4,0)==4 && !got[0]);
    errno=0;assert(pw_wine_pread(a,got,4,0)==-1 && errno==EIO);
    assert(!pw_wine_close(a) && !pw_wine_close(b) && !pw_wine_close(d));
    assert(!unlink(placeholder));snprintf(placeholder,sizeof(placeholder),"%s/Sub Dir",mounted);assert(!rmdir(placeholder));
    assert(!unlink(image));
}
int main(void)
{
    char root[PATH_MAX];const char *tmpdir=getenv("TMPDIR");
    if(!tmpdir || !*tmpdir) tmpdir="/tmp";
    assert(snprintf(root,sizeof(root),"%s/orbisdesk-fs-XXXXXX",tmpdir)<(int)sizeof(root) && mkdtemp(root));
    char client[PATH_MAX],server[PATH_MAX],sub[PATH_MAX],link[PATH_MAX],cycle1[PATH_MAX],cycle2[PATH_MAX];
    snprintf(client,sizeof(client),"%s/client",root);snprintf(server,sizeof(server),"%s/server",root);
    snprintf(sub,sizeof(sub),"%s/server/sub",root);snprintf(link,sizeof(link),"%s/client/link",root);
    snprintf(cycle1,sizeof(cycle1),"%s/client/cycle1",root);snprintf(cycle2,sizeof(cycle2),"%s/client/cycle2",root);
    assert(!mkdir(client,0700) && !mkdir(server,0700) && !mkdir(sub,0700));
    assert(!pw_wine_chdir(0,client) && !pw_wine_chdir(1,server));
    int a=pw_wine_open(0,"file",O_CREAT|O_EXCL|O_RDWR,0600);
    int b=pw_wine_open(1,"file",O_CREAT|O_EXCL|O_RDWR,0600);
    assert(a>=0 && b>=0 && write(a,"c",1)==1 && write(b,"s",1)==1);
    assert(!pw_wine_close(a) && !pw_wine_close(b));
    char cwd[PATH_MAX],resolved[PATH_MAX],expected[PATH_MAX];
    assert(pw_wine_getcwd(0,cwd,sizeof(cwd)) && !strcmp(cwd,client));
    assert(pw_wine_getcwd(1,cwd,sizeof(cwd)) && !strcmp(cwd,server));
    char tiny[]="abc";assert(!pw_wine_getcwd(0,tiny,1) && errno==ERANGE && !strcmp(tiny,"abc"));
    assert(!pw_wine_getcwd(0,NULL,1) && errno==ERANGE);
    char *allocated=pw_wine_getcwd(0,NULL,0);assert(allocated && !strcmp(allocated,client));free(allocated);
    assert(!symlink("../server/sub",link));
    snprintf(expected,sizeof(expected),"%s/server/file",root);
    assert(pw_wine_realpath(0,"link/../file",resolved) && !strcmp(resolved,expected));
    assert(!symlink("cycle2",cycle1) && !symlink("cycle1",cycle2));
    strcpy(resolved,"unchanged");assert(!pw_wine_realpath(0,"cycle1",resolved) && errno==ELOOP && !strcmp(resolved,"unchanged"));
    assert(pw_wine_chdir(0,"missing")==-1 && errno==ENOENT);
    assert(pw_wine_getcwd(0,cwd,sizeof(cwd)) && !strcmp(cwd,client));
    int directory=pw_wine_open(0,"../server",O_RDONLY);assert(directory>=0);
    int copy=pw_wine_dup(directory);assert(copy>=0 && copy!=directory);
    a=pw_wine_openat(0,copy,"file",O_RDONLY);assert(a>=0);
    char content=0;assert(read(a,&content,1)==1 && content=='s');assert(!pw_wine_close(a));
    a=pw_wine_openat(0,AT_FDCWD,"file",O_RDONLY);assert(a>=0);
    assert(read(a,&content,1)==1 && content=='c');assert(!pw_wine_close(a));
    assert(pw_wine_openat(0,-1,"file",O_RDONLY)==-1 && errno==EBADF);
    DIR *stream=pw_wine_fdopendir(copy);assert(stream && pw_wine_dirfd(stream)==copy);
    int found=0;struct dirent *entry;errno=0;
    while((entry=pw_wine_readdir(stream))) if(!strcmp(entry->d_name,"file")) found++;
    assert(errno==0 && found==1);pw_wine_rewinddir(stream);found=0;
    while((entry=pw_wine_readdir(stream))) if(!strcmp(entry->d_name,"file")) found++;
    assert(found==1 && !pw_wine_closedir(stream));
    assert(pw_wine_fchdir(0,copy)==-1 && errno==EBADF);
    /* Directory rename has been supported since WFM's later filesystem work.
     * An open directory must still resolve through the updated path. */
    int subdir=pw_wine_openat(0,directory,"sub",O_RDONLY|O_DIRECTORY);assert(subdir>=0);
    assert(!pw_wine_rename(0,"../server/sub","../server/moved"));
    int moved=pw_wine_openat(0,subdir,".",O_RDONLY|O_DIRECTORY);assert(moved>=0);
    struct stat before_move,after_move;
    assert(!pw_wine_fstat(subdir,&before_move) && !pw_wine_fstat(moved,&after_move));
    assert(before_move.st_dev==after_move.st_dev && before_move.st_ino==after_move.st_ino);
    assert(!pw_wine_close(moved));
    assert(!pw_wine_rename(0,"../server/moved","../server/sub"));
    assert(!pw_wine_close(subdir));
    assert(!pw_wine_fchdir(0,directory));
    assert(pw_wine_getcwd(0,cwd,sizeof(cwd)) && !strcmp(cwd,server));
    assert(!pw_wine_close(directory));assert(pw_wine_fchdir(0,directory)==-1 && errno==EBADF);
    a=pw_wine_open(0,"file",O_RDONLY);assert(a>=0);
    assert(pw_wine_fchdir(0,a)==-1 && errno==ENOTDIR);assert(!pw_wine_close(a));
    assert(!pw_wine_unlink(0,"file"));
    assert(pw_wine_unlink(0,"sub/../file")==-1 && errno==ENOENT);
    assert(!unlink(link) && !unlink(cycle1) && !unlink(cycle2));
    snprintf(expected,sizeof(expected),"%s/client/file",root);assert(!unlink(expected));
    /* Disc images (docs/DISC_IMAGES.md): M: is <the prefix's parent>/orbisdesk/discs/mounted, there only
     * while that folder exists; its descriptors are recognized, with the description file next to it. */
    char prefix[PATH_MAX],drive_m[PATH_MAX],discs[PATH_MAX],mounted[PATH_MAX],info[PATH_MAX],text[PATH_MAX];
    snprintf(prefix,sizeof(prefix),"%s/wine-prefix",root);snprintf(drive_m,sizeof(drive_m),"%s/dosdevices/m:/SETUP.EXE",prefix);
    snprintf(discs,sizeof(discs),"%s/orbisdesk",root);snprintf(mounted,sizeof(mounted),"%s/orbisdesk/discs/mounted",root);
    assert(!mkdir(prefix,0700) && !pw_wine_fs_drive_mounts(prefix));
    assert(pw_wine_open(0,drive_m,O_RDONLY)==-1 && errno==ENOENT);
    snprintf(text,sizeof(text),"%s/dosdevices/m:",prefix);
    ssize_t length=pw_wine_readlink(0,text,info,sizeof(info));assert(length==(ssize_t)strlen(mounted) && !memcmp(info,mounted,length));
    assert(!mkdir(discs,0700));snprintf(text,sizeof(text),"%s/discs",discs);assert(!mkdir(text,0700) && !mkdir(mounted,0700));
    a=pw_wine_open(0,drive_m,O_CREAT|O_EXCL|O_RDWR,0600);assert(a>=0);
    info[0]=0;assert(pw_wine_fs_disc_image_fd(a,info,sizeof(info))==1);
    snprintf(expected,sizeof(expected),"%s.txt",mounted);assert(!strcmp(info,expected));
    b=pw_wine_open(0,prefix,O_RDONLY);assert(b>=0 && !pw_wine_fs_disc_image_fd(b,info,sizeof(info)));
    assert(!pw_wine_fs_disc_image_fd(-1,NULL,0) && !pw_wine_close(a) && !pw_wine_close(b));
    disc_in_place(root,prefix,mounted,2048,0,4096);
    disc_in_place(root,prefix,mounted,2352,16,0);
    /* eject and mount rename M:'s folder (05.20 run-0022: refused as a drive root, the old disc stayed); C:'s root
     * is still refused */
    char ejecting[PATH_MAX],drive_c[PATH_MAX],moved_c[PATH_MAX];
    snprintf(ejecting,sizeof(ejecting),"%s/orbisdesk/discs/ejecting",root);
    assert(!pw_wine_rename(0,mounted,ejecting) && pw_wine_open(0,drive_m,O_RDONLY)==-1 && errno==ENOENT);
    assert(!pw_wine_rename(0,ejecting,mounted));
    a=pw_wine_open(0,drive_m,O_RDONLY);assert(a>=0 && !pw_wine_close(a));
    snprintf(drive_c,sizeof(drive_c),"%s/drive_c",prefix);snprintf(moved_c,sizeof(moved_c),"%s/moved_c",prefix);
    assert(!mkdir(drive_c,0700) && pw_wine_rename(0,drive_c,moved_c)==-1 && errno==EBUSY && !rmdir(drive_c));
    snprintf(expected,sizeof(expected),"%s/SETUP.EXE",mounted);assert(!unlink(expected));
    assert(!rmdir(mounted) && !rmdir(text) && !rmdir(discs) && !rmdir(prefix));
    assert(!rmdir(sub) && !rmdir(server) && !rmdir(client) && !rmdir(root));
    puts("{\"status\":\"passed\",\"environment\":\"host path algorithms, not PS4 ABI\",\"sanitizers\":[\"ASan\",\"UBSan\",\"leaks\"]}");
}
