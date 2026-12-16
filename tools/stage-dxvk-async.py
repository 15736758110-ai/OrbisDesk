#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Stage dxvk-gplasync 2.7.1-1 and 3.1.1-1 (Ph42oN, zlib) as opt-in per-game DXVK choices (W303 06.36).

dxvk-gplasync is DXVK with an asynchronous pipeline compiler: with DXVK_ASYNC=1 (set by
platform/ps4/pw_dxvk_root.inc.c for these choices) a pipeline not compiled yet is skipped for that draw instead of
stalling the frame. The archives are pinned in product-assets.lock.json (dxvk-async-2.7.1, dxvk-async-3.1.1).
As for 3.1.1 (tools/stage-dxvk-alternate.py): dxgi.dll goes in as dxvk_dxgi.dll, and the loader names are patched
so DXVK reaches MangoHud's layer. Output: out/dxvk-async/<version>-async/{x32,x64}/ and manifest.json.
"""
import hashlib, json, struct, tarfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
VERSIONS = ('2.7.1', '3.1.1')
MODULES = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')
sha = lambda data: hashlib.sha256(data).hexdigest()
pins = json.loads((ROOT / 'product-assets.lock.json').read_text())['downloads']
out = ROOT / 'out/dxvk-async'
manifest = {'builder_sha256': sha(Path(__file__).read_bytes()), 'versions': {}}
for version in VERSIONS:
    pin = pins['dxvk-async-' + version]
    path = ROOT / pin['path']
    if sha(path.read_bytes()) != pin['sha256']: raise SystemExit('dxvk-gplasync archive differs from its pin: ' + version)
    name = f'dxvk-gplasync-v{version}-1'
    files = {}
    with tarfile.open(path, 'r:gz') as archive:
        for arch, machine in (('x32', 0x14c), ('x64', 0x8664)):
            for module in MODULES:
                member = archive.getmember(f'{name}/{arch}/{module}')
                if not member.isfile(): raise SystemExit('not a file: ' + member.name)
                data = archive.extractfile(member).read()
                offset, = struct.unpack_from('<I', data, 60)
                if data[:2] != b'MZ' or data[offset:offset + 4] != b'PE\0\0' or struct.unpack_from('<H', data, offset + 4)[0] != machine:
                    raise SystemExit('wrong PE: ' + member.name)
                # its dxgi is dxvk_dxgi.dll, as the default runtime's: a module named dxgi.dll is Wine's, already loaded
                key = f'{arch}/' + ('dxvk_dxgi.dll' if module == 'dxgi.dll' else module)
                # W303 06.37 (run-0389/0391: MangoHud said FPS, not FG): as tools/stage-dxvk.py W197, both loader names
                # become vulkan-1.dll (same length, NUL padded, no pointer moves), so DXVK goes through the
                # Khronos loader and MangoHud's layer instead of straight to winevulkan
                loader = (b'winevulkan.dll\x00vulkan-1.dll\x00', b'vulkan-1.dll\x00\x00\x00vulkan-1.dll\x00')
                if module in ('d3d9.dll', 'd3d11.dll', 'dxgi.dll'):
                    if data.count(loader[0]) != 1: raise SystemExit('DXVK loader names not found once: ' + key)
                    data = data.replace(*loader)
                target = out / (version + '-async') / key
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                files[key] = {'sha256': sha(data)}
    manifest['versions'][version + '-async'] = {'archive_sha256': pin['sha256'], 'files': files}
(out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
print(json.dumps({v: len(e['files']) for v, e in manifest['versions'].items()}))
