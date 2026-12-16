#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The launcher's installer (native/hw_install.h) with the package's runtime.pack (tools/build-wine-hardware.py):
tests/runtime_pack_host_check.c against temporary folders standing in for /app0/runtime and /data."""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def main():
    compiler = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        print('SKIP: no host C compiler')
        return 0
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        binary = work / 'runtime_pack_host_check'
        defines = ['-DHW_INSTALL_ROOT="%s"' % (work / 'app0'), '-DHW_INSTALL_DATA="%s"' % (work / 'data')]
        subprocess.run([compiler, '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-sign-compare',
                        '-Wno-format-truncation', '-fsanitize=address,undefined', *defines, '-I' + str(ROOT / 'native'),
                        str(ROOT / 'tests/runtime_pack_host_check.c'), '-o', str(binary), '-lpthread'], check=True)
        return subprocess.run([str(binary)]).returncode


if __name__ == '__main__':
    sys.exit(main())
