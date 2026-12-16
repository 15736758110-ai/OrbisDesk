/* SPDX-License-Identifier: MIT */
/* Read-only reader of disc images (.iso): ISO 9660 with Joliet, and UDF 1.02 to 2.60 (ECMA-167),
 * for C:\orbis\disc-image.exe (native/disc_image/orbis_disc_image.c, docs/DISC_IMAGES.md).
 * Plain C with no Windows or console calls: the image is read through a callback, so the host
 * check (tests/test_disc_image_host.py) runs the same code on images it writes itself.
 *
 * What is chosen, as Windows and Wine's mountmgr choose (dlls/mountmgr.sys/device.c):
 * - UDF when the volume recognition sequence has an NSR descriptor and its file set can be read;
 *   a UDF bridge disc (DVD) then shows its UDF tree, which alone has files over 4 GiB;
 * - otherwise ISO 9660, through the Joliet tree when the disc has one (long Unicode names).
 * Label and serial number are those Windows reports for the same disc (see disc_image.c).
 * Not read: Rock Ridge, ISO 9660 interleaved files, UDF virtual (VAT) partitions, UDF streams. */
#ifndef ORBIS_DISC_IMAGE_H
#define ORBIS_DISC_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum di_fs {DI_FS_NONE=0,DI_FS_ISO9660=1,DI_FS_JOLIET=2,DI_FS_UDF=3};

/* 0 when len bytes at offset were read */
typedef int (*di_read_fn)(void *ctx,uint64_t offset,void *buffer,size_t len);

struct di_extent {uint64_t offset,length;int zero;};  /* zero: not recorded, reads as zeros */

struct di_file
{
    const char *path;          /* UTF-8, relative to the root, '/' between parts */
    int directory;
    int hidden;
    uint64_t size;
    int64_t mtime;             /* seconds since 1970 UTC; 0 unknown */
    unsigned extent_count;
    const struct di_extent *extents;
    const unsigned char *inline_data;  /* UDF data embedded in its file entry (size bytes) */
};

/* return 0 to go on; anything else stops the walk and is di_walk's result */
typedef int (*di_visit_fn)(void *ctx,const struct di_file *file);

struct di_image
{
    di_read_fn read;void *ctx;uint64_t size;
    enum di_fs fs;
    char label[128];           /* UTF-8, trailing spaces removed */
    uint32_t serial;
    char error[256];
    /* ISO 9660 */
    uint64_t root_offset,root_length;
    /* UDF */
    uint32_t block;
    uint32_t partition_start[2];   /* by partition map: physical start sector of its partition */
    int partition_metadata[2];     /* map is the metadata partition (UDF 2.50) */
    unsigned partition_maps;
    struct di_extent *metadata;unsigned metadata_count;  /* the metadata file's extents (physical) */
    uint32_t root_lbn;uint16_t root_part;
    unsigned depth_limit;
    unsigned long long entries;
};

/* 0 and the image described, or -1 with image->error */
int di_open(struct di_image *image,di_read_fn read,void *ctx,uint64_t size);
/* every file and directory, parents first; -1 with image->error on a damaged image */
int di_walk(struct di_image *image,di_visit_fn visit,void *ctx);
/* len bytes of file at offset, through its extents; 0 when read */
int di_file_read(struct di_image *image,const struct di_file *file,uint64_t offset,void *buffer,size_t len);
void di_close(struct di_image *image);
const char *di_fs_name(enum di_fs fs);  /* "UDF", "CDFS" (Joliet and ISO 9660, as Windows names them) */

#endif
