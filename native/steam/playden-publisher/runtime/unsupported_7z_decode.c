/* SPDX-License-Identifier: GPL-3.0-or-later
 * Playden's publisher_runtime.cpp decodes the supported Social Club installer codecs itself.
 * The generic 7-Zip archive API references this function, but OrbisDesk does not use that
 * decoder path; explicitly reject it instead of linking the unused LZMA2 codec.
 */
#include "7z.h"

SRes SzAr_DecodeFolder(const CSzAr *archive, UInt32 folder_index,
                       ILookInStreamPtr stream, UInt64 start_pos,
                       Byte *out_buffer, size_t out_size,
                       ISzAllocPtr allocator)
{
    (void)archive;
    (void)folder_index;
    (void)stream;
    (void)start_pos;
    (void)out_buffer;
    (void)out_size;
    (void)allocator;
    return SZ_ERROR_UNSUPPORTED;
}
