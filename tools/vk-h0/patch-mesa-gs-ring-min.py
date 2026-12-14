#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The legacy GS rings (GFX7 ESGS and GSVS) at least 8 MiB on the PS4 (Crema's tree, VARIANT=wine only,
__PS4__ only). Ported from upstream/Crema/patches/mesa-ps4-gs-ring-probe.patch, patch 3/3. The two probes
before it (register read-back) are diagnostics and are not taken.

On the PS4 the VGT wraps the GS rings at the system's size, not at the size RADV programs (VGT_*_RING_SIZE;
the kernel owns those registers, sceGnmSetGsRingSizes). The GS therefore writes past the programmed GS->VS
ring. radv_queue.c already allocates 4 times the size so those writes do not fault (Donkey Kong Country:
Tropical Freeze). But the copy shader reads the ring through a descriptor bounded by RADV's size: what lies
past it reads as zeros, and those primitives vanish, a different set every frame (Crema: Super Mario Maker's
tiles).

Crysis Warhead in DX10 draws its particles with a geometry shader (Shaders/Cache/D3D10/CGGShaders:
Particles@ParticleGS, ParticlesNoMat@ParticleGS). Whole smoke columns come and go every few seconds, and the
DX9 path, which has no GS, draws the same smoke correctly.

Here both ring sizes (the descriptors' bounds and the registers) are at least PS4_GS_RING_MIN once a GS needs
them, so everything the VGT writes lies inside the descriptor. The allocation margin goes from 4x to 2x, as in
Crema: 2 x 8 MiB per ring, allocated only by a queue that runs a legacy GS.
patch-mesa-gs-ring-min.py <mesa source>"""
import sys as _brand_sys
from pathlib import Path as _BrandPath
_brand_sys.path.insert(0,str(_BrandPath(__file__).resolve().parents[1]))
from project_brand import normalize_marker

import pathlib,sys
mesa=pathlib.Path(sys.argv[1])
MARK='OrbisDesk gs ring min'
path='src/amd/vulkan/radv_queue.c'
target=mesa/path;text=normalize_marker(target.read_text())
if MARK in text:
    print(path,'already patched');raise SystemExit(0)
edits=[
('''#define PS4_RING_ALLOC(size) MAX2((size) * 4, 4u << 20)
#else''','''#define PS4_RING_ALLOC(size) MAX2((size) * 2, 4u << 20)
/* '''+MARK+''': the VGT wraps the GS rings at the system's size, larger than RADV's; what the GS
 * wrote past RADV's size the copy shader read outside its descriptor's bounds, as zeros, and those
 * primitives vanished (Crema: Super Mario Maker's tiles; Crysis Warhead DX10: whole smoke columns,
 * drawn by its particle GS). Both rings are at least this large once a GS needs them. */
#define PS4_GS_RING_MIN (8u << 20)
#else'''),
('''      *has_follower |= !!cmd_buffer->gang.cs;
   }

   /* Sanitize scratch size information. */''','''      *has_follower |= !!cmd_buffer->gang.cs;
   }

#ifdef __PS4__ /* '''+MARK+''' */
   if (needs.esgs_ring_size)
      needs.esgs_ring_size = MAX2(needs.esgs_ring_size, PS4_GS_RING_MIN);
   if (needs.gsvs_ring_size)
      needs.gsvs_ring_size = MAX2(needs.gsvs_ring_size, PS4_GS_RING_MIN);
#endif

   /* Sanitize scratch size information. */'''),
]
for old,new in edits:
    if text.count(old)!=1:
        sys.exit('%s: expected one match of %r, found %d'%(path,old[:60],text.count(old)))
    text=text.replace(old,new)
target.write_text(text)
print(path,'patched')
