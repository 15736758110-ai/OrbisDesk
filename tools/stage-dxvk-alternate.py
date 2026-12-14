#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Stage the opt-in upstream DXVK 3.1.1 DLLs alongside the default runtime."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import tarfile


ROOT = Path(__file__).resolve().parents[1]
VERSION = '3.1.1'
MODULES = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def stage(archive_path, out, digest):
    payload = archive_path.read_bytes()
    if sha(payload) != digest:
        raise ValueError('Alternate DXVK archive differs from product-assets.lock.json')
    files = {}
    with tarfile.open(archive_path, 'r:gz') as archive:
        for arch, machine in (('x32', 0x14c), ('x64', 0x8664)):
            for name in MODULES:
                key = f'{arch}/{name}'
                member = archive.getmember(f'dxvk-{VERSION}/{key}')
                if not member.isfile():
                    raise ValueError(f'Expected a regular file: {member.name}')
                with archive.extractfile(member) as stream:
                    data = stream.read()
                if len(data) < 64 or data[:2] != b'MZ':
                    raise ValueError(f'Expected a PE DLL: {key}')
                offset, = struct.unpack_from('<I', data, 60)
                if (offset + 24 > len(data) or data[offset:offset + 4] != b'PE\0\0'
                        or struct.unpack_from('<H', data, offset + 4)[0] != machine
                        or not struct.unpack_from('<H', data, offset + 22)[0] & 0x2000):
                    raise ValueError(f'Wrong PE machine or type: {key}')
                files[key] = (data, sha(data))
    manifest = {'version': VERSION, 'archive_sha256': digest,
                'builder_sha256': sha(Path(__file__).read_bytes()),
                'files': {key: {'sha256': value[1]} for key, value in files.items()}}
    for key, (data, _) in files.items():
        path = out / key
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    (out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')


if __name__ == '__main__':
    pin = json.loads((ROOT / 'product-assets.lock.json').read_text())['downloads']['dxvk-alternate']
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, default=ROOT / pin['path'])
    parser.add_argument('--out', type=Path, default=ROOT / 'out/dxvk-alternate')
    options = parser.parse_args()
    stage(options.archive, options.out, pin['sha256'])
