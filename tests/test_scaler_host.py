#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""ESCALADO host check (docs/SCALING.md).

Compiles native/hw_sink_gpu/screen.vert and screen.frag (plain, and with FILTERS, as tools/build-wine-hardware.py
does) with glslang (the pinned ~/vk-h0/host-tools one when present, else glslang/glslangValidator from PATH) and
tests/scaler_host_check.c with the host C compiler, then runs it on Mesa's lavapipe. Needs the Vulkan loader
headers/library (libvulkan-dev) and lavapipe (mesa-vulkan-drivers). Host reference behaviour only; it does not
exercise the PS4 GPU.

    python3 tests/test_scaler_host.py
"""
import os, pathlib, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SHADERS = ROOT / 'native/hw_sink_gpu'


def glslang():
    pinned = pathlib.Path.home() / 'vk-h0/host-tools/bin/glslang'
    if pinned.exists():
        return str(pinned)
    for name in ('glslang', 'glslangValidator'):
        if shutil.which(name):
            return name
    raise SystemExit('SKIP: no glslang')


def lavapipe():
    for folder in ('/usr/share/vulkan/icd.d', '/etc/vulkan/icd.d'):
        for name in ('lvp_icd.x86_64.json', 'lvp_icd.json'):
            if pathlib.Path(folder, name).exists():
                return str(pathlib.Path(folder, name))
    raise SystemExit('SKIP: no lavapipe ICD')


def main():
    icd = lavapipe()
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        for name, source, defines in (('screen_vert', 'screen.vert', []), ('screen_frag', 'screen.frag', []),
                                      ('screen_frag_filter', 'screen.frag', ['-DFILTERS'])):
            subprocess.run([glslang(), '-V', '--target-env', 'vulkan1.1', *defines, '--vn', name,
                            '-o', str(work / f'{name}.h'), str(SHADERS / source)], check=True, stdout=subprocess.DEVNULL)
        binary = work / 'scaler_host_check'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O1', '-Wall', '-Wextra', '-I', str(work),
                        str(ROOT / 'tests/scaler_host_check.c'), '-o', str(binary), '-lvulkan', '-lm'], check=True)
        env = dict(os.environ, VK_ICD_FILENAMES=icd, VK_DRIVER_FILES=icd)
        return subprocess.run([str(binary)], env=env).returncode


if __name__ == '__main__':
    sys.exit(main())
