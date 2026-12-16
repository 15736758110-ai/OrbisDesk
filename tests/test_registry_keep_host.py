#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Registry across updates host check (docs/REGISTRY_ACROSS_UPDATES.md): builds tests/registry_keep_host_check.c
with native/hw_install.h against temporary folders standing in for /app0/runtime and /data, and runs it.
Host model only: no console or Wine.

    python3 tests/test_registry_keep_host.py
"""
import os, pathlib, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def main():
    compiler = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
    if not compiler:
        print('SKIP: no host C compiler')
        return 0
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        binary = work / 'registry_keep_host_check'
        defines = ['-DHW_INSTALL_ROOT="%s"' % (work / 'app0'), '-DHW_INSTALL_DATA="%s"' % (work / 'data')]
        subprocess.run([compiler, '-O1', '-g', '-fsanitize=address,undefined', '-Wall', '-Wextra', '-Wno-unused-function',
                        '-Wno-sign-compare', '-Wno-format-truncation', *defines, '-I' + str(ROOT / 'native'),
                        str(ROOT / 'tests/registry_keep_host_check.c'), '-o', str(binary), '-lpthread'], check=True)
        return subprocess.run([str(binary)]).returncode


if __name__ == '__main__':
    sys.exit(main())
