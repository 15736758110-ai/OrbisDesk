#!/usr/bin/env python3
"""生成覆盖层用的 16x16 简体中文字模（native/hw_text_cjk.h）。

覆盖层的菜单是裸机手写点阵（native/hw_overlay.c 的 text()/text_small()），不能用 TrueType，
所以把中文词条里出现的字先栅格化成点阵、编成 C 头文件。改了中文文案后重跑本脚本。

    python3 tools/gen-hw-cjk.py

需要 Pillow 和 Noto Sans CJK（Debian/Ubuntu: fonts-noto-cjk）。字形来源 Noto Sans CJK SC Bold，
SIL OFL 1.1；只收录源码字符串里实际出现的字，字体数据不随仓库分发。
"""
import os
import re
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'native', 'hw_overlay.c')
OUT = os.path.join(ROOT, 'native', 'hw_text_cjk.h')
FONT = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
FONT_INDEX = 2          # ttc 内的简体中文（SC）面：JP=0 KR=1 SC=2 TC=3 HK=4
SIZE = 16
THRESHOLD = 110


def wanted(c):
    o = ord(c)
    return (0x4e00 <= o <= 0x9fff or 0x3000 <= o <= 0x303f or 0xff01 <= o <= 0xff5e
            or o in (0x2014, 0x2018, 0x2019, 0x201c, 0x201d, 0x2026, 0x00b7))


def collect():
    text = open(SRC, encoding='utf-8').read()
    chars = set()
    for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', text):
        chars |= {c for c in lit if wanted(c)}
    return sorted(ord(c) for c in chars)


def bitmap(ch, font, size=SIZE, threshold=THRESHOLD):
    """把字画进 size×size 的方格：按墨迹外框居中，避免不同字的上/下伸部被裁掉。"""
    box = font.getbbox(ch)
    canvas = Image.new('L', (size * 3, size * 3), 0)
    ImageDraw.Draw(canvas).text((0, 0), ch, font=font, fill=255)
    ink = canvas.crop(box)
    w, h = ink.size
    cell = Image.new('L', (size, size), 0)
    cell.paste(ink, ((size - w) // 2, (size - h) // 2))
    px = cell.load()
    rows = []
    for y in range(size):
        bits = 0
        for x in range(size):
            if px[x, y] >= threshold:
                bits |= 1 << (size - 1 - x)
        rows.append(bits)
    return b''.join(bits.to_bytes(2, 'big') for bits in rows)


def c_array(data):
    return ',\n'.join('{' + ','.join('0x%02x' % b for b in glyph) + '}' for glyph in data)


def main():
    if not os.path.exists(FONT):
        sys.exit('缺少字体 %s（apt install fonts-noto-cjk）' % FONT)
    codes = collect()
    if not codes:
        sys.exit('hw_overlay.c 里没有中文文案')
    font = ImageFont.truetype(FONT, SIZE, index=FONT_INDEX)
    data = [bitmap(chr(c), font) for c in codes]
    header = '\n'.join([
        '/* SPDX-License-Identifier: LGPL-2.1-or-later */',
        '/* 覆盖层简中点阵字：Noto Sans CJK SC Bold 16x16 子集（SIL OFL 1.1）。',
        ' * 只覆盖 hw_overlay.c 字符串里实际出现的字；每行 16 位，最高位为最左像素。',
        ' * 由 tools/gen-hw-cjk.py 生成，勿手改（改文案后重跑）。 */',
        '#ifndef HW_TEXT_CJK_H',
        '#define HW_TEXT_CJK_H',
        '#include <stdint.h>',
        'enum {HW_CJK_GLYPHS=%d,HW_CJK_SIZE=16};' % len(codes),
        'static const uint16_t hw_cjk_codes[HW_CJK_GLYPHS]={',
        '    ' + ','.join('0x%04x' % c for c in codes),
        '};',
        'static const unsigned char hw_cjk16[HW_CJK_GLYPHS][32]={',
        c_array(data),
        '};',
        '/* 码点 -> 字形下标，二分；无字形时 -1 */',
        'static int hw_cjk_find(unsigned c)',
        '{',
        '    int lo=0,hi=HW_CJK_GLYPHS-1;',
        '    while(lo<=hi) {int mid=(lo+hi)/2;if(hw_cjk_codes[mid]==c) return mid;'
        'if(hw_cjk_codes[mid]<c) lo=mid+1;else hi=mid-1;}',
        '    return -1;',
        '}',
        '#endif',
        ''])
    open(OUT, 'w', encoding='utf-8').write(header)
    print('%s: %d 个字形，%d 字节' % (OUT, len(codes), len(header.encode())))


if __name__ == '__main__':
    main()
