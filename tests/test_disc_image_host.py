#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host check of native/disc_image/disc_image.c, the reader behind C:\\orbis\\disc-image.exe (docs/DISC_IMAGES.md).

Compiled with ASan/UBSan, on images written here byte by byte (no tools needed):
- ISO 9660 alone and with Joliet: names (";1" and trailing "." removed, Unicode in Joliet), a folder whose records fill
  more than one sector, a file in two extents (multi-extent), dates, the label and Windows' CDFS serial number;
- UDF (type 1 partition): Unicode names (CS0 16-bit), a file embedded in its entry, a file whose descriptors go on in an
  allocation extent descriptor, an unrecorded (sparse) extent that reads as zeros, label and serial;
- refusals: a file that is not a disc image, an image cut short.
Not a console test: the copy to drive M: and the CD-ROM answers are checked on hardware (docs/DISC_IMAGES.md).
"""
import hashlib, pathlib, struct, subprocess, sys, tempfile, datetime

ROOT = pathlib.Path(__file__).resolve().parents[1]
S = 2048

DRIVER = r'''
#include "disc_image.h"
#include <stdio.h>
#include <stdlib.h>
static FILE *in;
static struct di_image image;
static int rd(void *c, uint64_t o, void *b, size_t n) { (void)c; return fseek(in, (long)o, SEEK_SET) || fread(b, 1, n, in) != n; }
static int visit(void *c, const struct di_file *f)
{
    (void)c;
    if (f->directory) { printf("D|%s|%lld\n", f->path, (long long)f->mtime); return 0; }
    unsigned char *data = malloc(f->size ? f->size : 1);
    if (!data || di_file_read(&image, f, 0, data, f->size)) { free(data); return 1; }
    /* also a read from the middle, across extents */
    if (f->size > 3) { unsigned char two[2]; if (di_file_read(&image, f, f->size / 2 - 1, two, 2) || two[0] != data[f->size / 2 - 1] || two[1] != data[f->size / 2]) return 1; }
    printf("F|%s|%llu|%lld|", f->path, (unsigned long long)f->size, (long long)f->mtime);
    for (uint64_t i = 0; i < f->size; ++i) printf("%02x", data[i]);
    printf("\n");
    free(data);
    return 0;
}
int main(int argc, char **argv)
{
    (void)argc;
    in = fopen(argv[1], "rb");
    fseek(in, 0, SEEK_END);
    long size = ftell(in);
    if (di_open(&image, rd, NULL, (uint64_t)size)) { printf("ERROR|%s\n", image.error); return 0; }
    printf("FS|%s|%d|%s|%08x\n", di_fs_name(image.fs), image.fs, image.label, image.serial);
    if (di_walk(&image, visit, NULL)) printf("ERROR|%s\n", image.error);
    di_close(&image);
    return 0;
}
'''

WHEN = datetime.datetime(2026, 12, 5, 19, 33, 9, tzinfo=datetime.timezone.utc)
EPOCH = int(WHEN.timestamp())


def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)


def iso_date():
    # 7 bytes: years since 1900 ... and the offset in 15-minute units: local time 10:33 at -9 h (-36)
    return bytes([WHEN.year - 1900, WHEN.month, WHEN.day, 10, 33, 9, (256 - 36)])


def windows_serial(sector, reversed_order):
    s = [0, 0, 0, 0]
    for i in range(0, S, 4):
        for k in range(4): s[k] = (s[k] + sector[i + k]) & 255
    return (s[3] << 24 | s[2] << 16 | s[1] << 8 | s[0]) if reversed_order else (s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3])


def iso_image(joliet):
    """root: SETUP.EXE, README. (one name, trailing dot), DATA/ (many entries: two sectors), DATA/SPLIT.BIN in 2 extents"""
    files = {'SETUP.EXE': b'MZ' + bytes(range(256)) * 3, 'README.': b'read me\r\n',
             'DATA/SPLIT.BIN': bytes((i * 13) & 255 for i in range(2 * S + 100))}
    for i in range(40): files['DATA/F%02d.TXT' % i] = b'file %d' % i
    jnames = {'SETUP.EXE': 'Setup.exe', 'README.': 'Read me ünïcode 𝄞.txt', 'DATA': 'Data Files', 'DATA/SPLIT.BIN': 'Split.bin'}
    image = bytearray(S * 400)
    nxt = [60]

    def alloc(n):
        at = nxt[0]; nxt[0] += max(1, (n + S - 1) // S); return at

    data_at = {name: alloc(len(content)) for name, content in files.items()}
    for name, content in files.items(): image[data_at[name] * S:data_at[name] * S + len(content)] = content

    def record(name_bytes, lba, size, flags):
        n = len(name_bytes); length = 33 + n + (1 - n % 2)
        r = bytes([length, 0]) + both32(lba) + both32(size) + iso_date() + bytes([flags, 0, 0]) + both16(1) + bytes([n]) + name_bytes
        return r + b'\0' * (length - len(r))

    def name_of(path, unicode):
        base = path.split('/')[-1]
        if not unicode: return (base + (';1' if '.' in base or not base.startswith('DATA') else '')).encode()
        j = jnames.get(path, base.lower())
        return (j + (';1' if path in files else '')).encode('utf-16-be')

    def directory(prefix, unicode, self_lba, parent_lba, sizes):
        children = sorted({p[len(prefix):].split('/')[0] for p in files if p.startswith(prefix)})
        recs = [record(b'\0', self_lba, sizes[0], 2), record(b'\1', parent_lba, sizes[1], 2)]
        for child in children:
            path = prefix + child
            if path in files:
                content = files[path]
                if path == 'DATA/SPLIT.BIN':   # two extents: the first marked "more follow" (0x80)
                    nm = name_of(path, unicode)
                    recs.append(record(nm, data_at[path], S, 0x80))
                    recs.append(record(nm, data_at[path] + 1, len(content) - S, 0))
                else:
                    recs.append(record(name_of(path, unicode), data_at[path], len(content), 0))
            else:
                recs.append(record(name_of(path, unicode), dirs[(unicode, path)], dir_sizes[(unicode, path)], 2))
        out = bytearray()
        for r in recs:   # records never cross a sector
            if len(out) // S != (len(out) + len(r) - 1) // S: out += b'\0' * (S - len(out) % S)
            out += r
        return bytes(out) + b'\0' * (-len(out) % S)

    trees = (False, True) if joliet else (False,)
    dirs, dir_sizes = {}, {}
    for unicode in trees:
        for path in ('', 'DATA'):
            dirs[(unicode, path)] = alloc(3 * S); dir_sizes[(unicode, path)] = 2 * S if path else S
    for unicode in trees:
        root, data = dirs[(unicode, '')], dirs[(unicode, 'DATA')]
        for path, at, parent in (('', root, root), ('DATA', data, root)):
            blob = directory(path + '/' if path else '', unicode, at, parent,
                             (dir_sizes[(unicode, path)], dir_sizes[(unicode, '' if path else '')]))
            assert len(blob) <= dir_sizes[(unicode, path)], (path, len(blob))
            image[at * S:at * S + len(blob)] = blob

    def descriptor(kind, unicode):
        d = bytearray(S)
        d[0] = kind; d[1:6] = b'CD001'; d[6] = 1
        label = 'Tomb Raider' if unicode else 'TOMB_RAIDER'
        d[40:72] = (label.encode('utf-16-be').ljust(32, b'\0') if unicode else label.encode().ljust(32, b' '))
        d[80:88] = both32(len(image) // S)
        if unicode: d[88:91] = b'%/E'
        d[120:124] = both16(1); d[124:128] = both16(1); d[128:132] = both16(S)
        root = record(b'\0', dirs[(unicode, '')], dir_sizes[(unicode, '')], 2)
        d[156:156 + 34] = root
        return d

    image[16 * S:17 * S] = descriptor(1, False)
    if joliet: image[17 * S:18 * S] = descriptor(2, True)
    term = bytearray(S); term[0] = 255; term[1:6] = b'CD001'; term[6] = 1
    image[(18 if joliet else 17) * S:(19 if joliet else 18) * S] = term
    best = bytes(image[(17 if joliet else 16) * S:(18 if joliet else 17) * S])
    if joliet:
        label = 'Tomb Raider'
        expect = {'': None, 'Data Files': None, 'Data Files/Split.bin': files['DATA/SPLIT.BIN'],
                  'Read me ünïcode 𝄞.txt': files['README.'], 'Setup.exe': files['SETUP.EXE']}
        for i in range(40): expect['Data Files/f%02d.txt' % i] = files['DATA/F%02d.TXT' % i]
    else:
        label = 'TOMB_RAIDER'
        expect = {'DATA': None, 'DATA/SPLIT.BIN': files['DATA/SPLIT.BIN'], 'README': files['README.'], 'SETUP.EXE': files['SETUP.EXE']}
        for i in range(40): expect['DATA/F%02d.TXT' % i] = files['DATA/F%02d.TXT' % i]
    expect.pop('', None)
    return bytes(image), label, windows_serial(best, False), expect


def tag(ident, body, location):
    t = bytearray(16 + len(body))
    struct.pack_into('<HHBBHHHI', t, 0, ident, 2, 0, 0, 0, 0, len(body), location)
    t[16:] = body
    t[4] = sum(t[i] for i in range(16) if i != 4) & 255
    return bytes(t)


def udf_time():
    return struct.pack('<HhBBBBBBBB', (1 << 12) | ((-540) & 0xfff), WHEN.year, WHEN.month, WHEN.day, 10, 33, 9, 0, 0, 0)


def dstring(text, size):
    b = bytes([16]) + text.encode('utf-16-be')
    return b.ljust(size - 1, b'\0') + bytes([len(b)])


def udf_image():
    PART = 300
    image = bytearray(S * 520)
    for i, ident in enumerate((b'BEA01', b'NSR02', b'TEA01')):
        image[(16 + i) * S + 1:(16 + i) * S + 6] = ident; image[(16 + i) * S + 6] = 1

    def put(sector, blob): image[sector * S:sector * S + len(blob)] = blob

    avdp = struct.pack('<II', 16 * S, 32) + struct.pack('<II', 16 * S, 48)
    put(256, tag(2, avdp.ljust(512 - 16, b'\0'), 256))
    pvd = bytearray(512 - 16)
    pvd[8:40] = dstring('Tomb Raider 2', 32)   # volume identifier at 24 of the descriptor
    put(32, tag(1, bytes(pvd), 32))
    pd = bytearray(512 - 16)
    struct.pack_into('<H', pd, 22 - 16, 0)
    struct.pack_into('<II', pd, 188 - 16, PART, 200)
    put(33, tag(5, bytes(pd), 33))
    lvd = bytearray(446 - 16 + 6)
    struct.pack_into('<I', lvd, 212 - 16, S)
    struct.pack_into('<IIH', lvd, 248 - 16, S, 0, 0)    # FSD at partition block 0
    struct.pack_into('<II', lvd, 264 - 16, 6, 1)
    lvd[440 - 16:446 - 16] = bytes([1, 6]) + struct.pack('<HH', 1, 0)
    put(34, tag(6, bytes(lvd), 34))
    put(35, tag(8, bytes(512 - 16), 35))

    blocks = [0]
    def alloc(n=1):
        at = blocks[0] + 1; blocks[0] += n; return at

    def put_block(lbn, blob): put(PART + lbn, blob)

    def entry(lbn, ftype, size, ad_type, ads):
        b = bytearray(176 - 16)
        b[0:4] = struct.pack('<I', 0); struct.pack_into('<H', b, 4, 4); struct.pack_into('<H', b, 8, 1)
        b[11] = ftype
        struct.pack_into('<H', b, 18, ad_type)
        struct.pack_into('<Q', b, 56 - 16, size)
        b[84 - 16:96 - 16] = udf_time()
        struct.pack_into('<II', b, 168 - 16, 0, len(ads))
        put_block(lbn, tag(261, bytes(b) + ads, lbn))

    def short(length, lbn, kind=0): return struct.pack('<II', length | kind << 30, lbn)

    def fid(name, lbn, characteristics=0):
        n = b'' if name is None else bytes([16]) + name.encode('utf-16-be')
        body = struct.pack('<HBB', 1, characteristics, len(n)) + struct.pack('<IIH6s', S, lbn, 0, b'') + struct.pack('<H', 0) + n
        whole = tag(257, body, 0)
        return whole + b'\0' * (-len(whole) % 4)

    files = {}
    def file(name, content, mode):
        fe = alloc()
        if mode == 'embedded':
            entry(fe, 5, len(content), 3, content)
        elif mode == 'sparse':      # recorded, unrecorded (zeros), recorded
            a, c = alloc(), alloc()
            put_block(a, content[:S]); put_block(c, content[2 * S:])
            entry(fe, 5, len(content), 0, short(S, a) + short(S, 0, 1) + short(len(content) - 2 * S, c))
        elif mode == 'continued':   # two extents in the entry's AD area via an allocation extent descriptor
            aed, a, c = alloc(), alloc(), alloc(2)
            put_block(a, content[:S]); put_block(c, content[S:])
            ads = short(S, a) + short(len(content) - S, c)
            put_block(aed, tag(258, struct.pack('<II', 0, len(ads)) + ads, aed))
            entry(fe, 5, len(content), 0, short(S, aed, 3))
        else:
            n = (len(content) + S - 1) // S; at = alloc(n)
            put_block(at, content); entry(fe, 5, len(content), 0, short(len(content), at))
        return fe

    sub_content = {'Save Game 1.dat': bytes((i * 7) & 255 for i in range(S * 2 + 17))}
    root_content = {'Setup.exe': b'MZ' + bytes(range(256)) * 9, 'Read me.txt': b'tiny',
                    'Sparse.bin': b'\x11' * S + b'\0' * S + b'\x22' * 33, 'Ünïcode 𝄞.txt': b'unicode name'}
    fsd = 0; alloc()   # block 0
    root_fe = alloc()
    sub_fe = alloc()
    sub_entries = fid(None, root_fe, 8)
    for name, content in sub_content.items():
        sub_entries += fid(name, file(name, content, 'continued'))
    sub_data = alloc(); put_block(sub_data, sub_entries); entry(sub_fe, 4, len(sub_entries), 0, short(len(sub_entries), sub_data))
    root_entries = fid(None, root_fe, 8) + fid('Saves', sub_fe)
    modes = {'Setup.exe': 'plain', 'Read me.txt': 'embedded', 'Sparse.bin': 'sparse', 'Ünïcode 𝄞.txt': 'plain'}
    for name, content in root_content.items():
        root_entries += fid(name, file(name, content, modes[name]))
    root_entries += fid('Deleted.txt', file('x', b'gone', 'plain'), 4)   # deleted: not listed
    root_data = alloc(); put_block(root_data, root_entries); entry(root_fe, 4, len(root_entries), 0, short(len(root_entries), root_data))
    fsd_body = bytearray(512 - 16)
    struct.pack_into('<IIH', fsd_body, 400 - 16, S, root_fe, 0)
    fsd_block = tag(256, bytes(fsd_body), fsd)
    put_block(fsd, fsd_block)
    expect = {'Saves': None, 'Saves/Save Game 1.dat': sub_content['Save Game 1.dat']}
    expect.update(root_content)
    return bytes(image), 'Tomb Raider 2', windows_serial(bytes(image[PART * S:PART * S + S]), True), expect


def run(binary, image, work, name):
    path = work / name
    path.write_bytes(image)
    out = subprocess.run([str(binary), str(path)], capture_output=True, text=True, timeout=60)
    if out.returncode or out.stderr: raise SystemExit('%s: exit %d\n%s%s' % (name, out.returncode, out.stdout, out.stderr))
    return out.stdout.splitlines()


def check(lines, fs, label, serial, expect, name):
    head = lines[0].split('|')
    assert head[0] == 'FS' and head[1] == fs and head[3] == label and int(head[4], 16) == serial, (name, lines[0], label, '%08x' % serial)
    got = {}
    for line in lines[1:]:
        assert not line.startswith('ERROR'), (name, line)
        parts = line.split('|')
        if parts[0] == 'D': got[parts[1]] = None; assert int(parts[2]) == EPOCH, (name, line)
        else:
            got[parts[1]] = bytes.fromhex(parts[4]); assert int(parts[2]) == len(got[parts[1]])
            assert int(parts[3]) == EPOCH, (name, line)
    assert got == expect, (name, sorted(set(got) ^ set(expect)) or [k for k in got if got[k] != expect.get(k)])
    order = [l.split('|')[1] for l in lines[1:]]
    for i, p in enumerate(order):   # parents first
        if '/' in p: assert p.rsplit('/', 1)[0] in order[:i], (name, p)


def main():
    with tempfile.TemporaryDirectory(prefix='orbisdesk-disc-image-') as temp:
        work = pathlib.Path(temp)
        (work / 'driver.c').write_text(DRIVER)
        binary = work / 'driver'
        subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-g', '-O1', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native/disc_image'), str(work / 'driver.c'),
                        str(ROOT / 'native/disc_image/disc_image.c'), '-o', str(binary)], check=True)
        image, label, serial, expect = iso_image(False)
        check(run(binary, image, work, 'iso.iso'), 'CDFS', label, serial, expect, 'iso9660')
        image, label, serial, expect = iso_image(True)
        check(run(binary, image, work, 'joliet.iso'), 'CDFS', label, serial, expect, 'joliet')
        image, label, serial, expect = udf_image()
        check(run(binary, image, work, 'udf.iso'), 'UDF', label, serial, expect, 'udf')
        lines = run(binary, b'not a disc' * 4000, work, 'text.iso')
        assert lines[0].startswith('ERROR|no ISO 9660 or UDF file system'), lines
        image, *_ = iso_image(True)
        lines = run(binary, image[:70 * S], work, 'short.iso')
        assert any(l.startswith('ERROR|the image is shorter') for l in lines), lines
        lines = run(binary, image[:10 * S], work, 'tiny.iso')
        assert lines[0].startswith('ERROR|the file is too small'), lines
    print('{"status":"passed","images":["iso9660","joliet","udf"],"refusals":3,"sanitizers":["ASan","UBSan"]}')


if __name__ == '__main__':
    main()
