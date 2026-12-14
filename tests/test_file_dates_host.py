#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The file dates programs see (tools/prepare-wine-boot.py's pw_file_date in Wine's get_file_times): a date before
1980 becomes 1980-01-02 plus its own seconds, in order and a year no C runtime refuses in any time zone; later
dates are kept. docs/FILE_DATES.md"""
import pathlib, subprocess, tempfile
root = pathlib.Path(__file__).resolve().parents[1]
text = (root/'tools/prepare-wine-boot.py').read_text()
start = text.index('static inline time_t pw_file_date( time_t when )')
end = text.index('\n}\n', start) + 3
code = r'''
#include <stdio.h>
#include <time.h>
''' + text[start:end] + r'''
static int failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); failed = 1; } } while (0)
int main(void)
{
    /* 05.26: Oblivion.exe at 00:22:06 UTC on 1970-01-01, 1969 in the console's UTC-8 */
    const time_t old[] = { -86400, 0, 1326, 1305, 1121, 3967, 315532799 };
    time_t last = 0;
    for (unsigned i = 0; i < sizeof(old) / sizeof(old[0]); ++i)
    {
        const time_t seen = pw_file_date(old[i]);
        for (long zone = -12 * 3600; zone <= 14 * 3600; zone += 1800)
        {
            const time_t local = seen + zone;
            struct tm tm;
            gmtime_r(&local, &tm);
            CHECK(tm.tm_year + 1900 >= 1980);
        }
        if (old[i] > 0 && i > 0 && old[i] > old[i - 1]) CHECK(seen > last);
        last = seen;
    }
    CHECK(pw_file_date(1305) < pw_file_date(1326));  /* the plugins' order by date is kept */
    CHECK(pw_file_date(0) == 315619200);              /* 1980-01-02 00:00 UTC */
    CHECK(pw_file_date(315532800) == 315532800);      /* 1980 and later: as they are */
    CHECK(pw_file_date(1796605522) == 1796605522);
    puts(failed ? "file dates: FAILED" : "file dates: ok");
    return failed;
}
'''
with tempfile.TemporaryDirectory(prefix='orbisdesk-file-dates-') as temp:
    work = pathlib.Path(temp)
    (work/'test.c').write_text(code)
    subprocess.run(['cc', '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-Wall', '-Wextra', '-Werror', str(work/'test.c'), '-o', str(work/'test')], check=True)
    subprocess.run([str(work/'test')], check=True)
