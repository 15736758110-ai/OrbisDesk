#version 450
// W142: the sink's output pixel, as platform/ps4/pw_wine_sink_ps4.c show() computes it on the
// CPU: the desktop scaled by nearest neighbour into a centred rectangle, black around it,
// alpha forced to opaque, and the 11x17 arrow pointer on top. Pixels are read as 32-bit
// words (B,G,R,X in memory) and written to an R8G8B8A8 attachment byte for byte, so the
// VideoOut buffer gets the same B,G,R,A bytes the CPU copy writes.
// W144: the desktop is a stack of layers (wallpaper, windows; bottom first) in one pool, as
// ps5drv.c compose_rect stacks them on the CPU: a desktop pixel comes from the top layer that
// covers it, black where none does.
// W145: a window pixel no flush wrote yet (PS5_UNPAINTED in ps5drv.c) shows the layer below,
// as compose_rect leaves the screen under parts of a window that never paint.
// W149: no early return or continue around the fetch. With them, the pixels outside a window in
// an 8x8 block (one wave) that also holds pixels inside it came out black on the PS4 (W144-W148:
// a black margin from every window edge out to the next multiple of 8). The loop now runs the
// same for every pixel (count is uniform), always fetches, and keeps the result by selection.
// W152: a layer may also be a Vulkan program's presented image, read where Mesa's headless WSI
// left it (its GPU address, outside the pool) and scaled to the window's client area. Every
// layer does both reads (the pool at an index, the image at a valid address) and selects one,
// with no branch, as W149 requires.
// W153: in W152 the first frame hung the GPU. On GFX7 Mesa's ACO reads a 64-bit address held per
// pixel with FLAT instructions, which go through the shared/private apertures the PS4 never sets
// up. The address is now a uniform base plus a 32-bit per-pixel offset (u2u64), which ACO reads
// with MUBUF (ac_nir_lower_global_access). hw_sink_gpu.c checks the compiled code for FLAT before
// using it; built with POOL_ONLY (no image layers) this is the shader it falls back to.
#ifndef POOL_ONLY
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Image { uint pixel; };
#endif
const uint UNPAINTED = 0x01ff00ffu;
const int EXTERNAL = 1;               // the layer is an image at source.xy, not pool pixels
const int RGBA = 2;                   // its words are R,G,B,A in memory: swap red and blue
layout(set = 0, binding = 0) uniform usamplerBuffer pool;
struct Layer {
  ivec4 rect;                         // left, top, right, bottom in desktop pixels
  ivec4 at;                           // x: first pixel in the pool, y: stride in pixels, z: flags
  uvec4 source;                       // xy: GPU address of an image (valid for every layer), zw: its size
};
layout(set = 0, binding = 1, std140) uniform Layers { Layer layer[65]; } l;
layout(push_constant) uniform Push {
  int width, height, count;           // desktop, layers
  int left, top, scale_w, scale_h;    // where it goes in the output
  int cursor_x, cursor_y;             // output pixels; far outside when there is no pointer
#ifdef FILTERS
  int scaler;                         // ESCALADO: FILTER_*, the 10th push constant (hw_sink_gpu.c)
#endif
} p;
#if defined(FILTERS) && !defined(POOL_ONLY)
// ESCALADO (overlay, per program; docs/SCALING.md): how an image layer is scaled. NEAREST is the build without
// FILTERS. easu_set, easu_tap, the EASU part of filtered() and rcas() port the algorithms of AMD FidelityFX
// Super Resolution 1.0 (ffx_fsr1.h, https://github.com/GPUOpen-Effects/FidelityFX-FSR), used under its licence:
//   Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions
//   of the Software.
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
//   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
//   IN THE SOFTWARE.
// Differences from ffx_fsr1.h: single pass inside the compositor, 32-bit float only; RCAS (FSR+) sharpens the four
// source pixels EASU weighs most, before EASU, instead of EASU's output in a second pass; no RCAS denoise; on a
// pixel centre the pixel itself is kept.
const int FILTER_NEAREST = 0, FILTER_BILINEAR = 1, FILTER_FSR = 2, FILTER_FSR_SHARP = 3;

// One pixel of the image at base, clamped to its size; the address is the uniform base plus a 32-bit offset (W153).
vec4 tap(uint64_t base, int stride, ivec2 size, ivec2 q) {
  q = clamp(q, ivec2(0), size - 1);
  return unpackUnorm4x8(Image(base + uint64_t(uint(q.y * stride + q.x) * 4u)).pixel);
}
// FSR1's luma estimate (ffx_fsr1.h): B/2 + R/2 + G. Symmetric in red and blue, so the byte order does not matter.
float luma(vec4 c) { return c.x * 0.5 + (c.z * 0.5 + c.y); }

// RCAS (ffx_fsr1.h FsrRcasF, without its denoise) of centre e from its cross b (up), d (left), f (right), h (down).
// Applied here at the source's resolution, to the four pixels EASU weighs most: each one's cross is among EASU's
// twelve taps, so it reads nothing more.
vec4 rcas(vec4 b, vec4 d, vec4 e, vec4 f, vec4 h, float sharpness) {
  vec3 mn4 = min(min(b.rgb, d.rgb), min(f.rgb, h.rgb));
  vec3 mx4 = max(max(b.rgb, d.rgb), max(f.rgb, h.rgb));
  vec3 hit_min = min(mn4, e.rgb) / max(4.0 * mx4, vec3(1.0 / 256.0));
  vec3 hit_max = (1.0 - max(mx4, e.rgb)) / min(4.0 * mn4 - 4.0, vec3(-1.0 / 256.0));
  vec3 lobe3 = max(-hit_min, hit_max);
  float lobe = max(-(0.25 - 1.0 / 16.0), min(max(lobe3.r, max(lobe3.g, lobe3.b)), 0.0)) * sharpness;
  return vec4((lobe * (b.rgb + d.rgb + f.rgb + h.rgb) + e.rgb) / (4.0 * lobe + 1.0), 1.0);
}

// EASU (ffx_fsr1.h FsrEasuSetF): direction and length of the edge in one of the four bilinear quadrants,
// from its luma cross: a up, b left, c centre, d right, e down; w is the quadrant's bilinear weight.
void easu_set(inout vec2 dir, inout float len, float w, float a, float b, float c, float d, float e) {
  float dc = d - c, cb = c - b;
  float len_x = max(abs(dc), abs(cb));
  len_x = len_x > 0.0 ? 1.0 / len_x : 0.0;
  float dir_x = d - b;
  dir.x += dir_x * w;
  len_x = clamp(abs(dir_x) * len_x, 0.0, 1.0);
  len += len_x * len_x * w;
  float ec = e - c, ca = c - a;
  float len_y = max(abs(ec), abs(ca));
  len_y = len_y > 0.0 ? 1.0 / len_y : 0.0;
  float dir_y = e - a;
  dir.y += dir_y * w;
  len_y = clamp(abs(dir_y) * len_y, 0.0, 1.0);
  len += len_y * len_y * w;
}
// EASU (ffx_fsr1.h FsrEasuTapF): one tap's weight, a windowed Lanczos-2 approximation along the edge.
void easu_tap(inout vec3 sum, inout float weight, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 c) {
  vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len2;
  float d2 = min(v.x * v.x + v.y * v.y, clp);
  float wb = 2.0 / 5.0 * d2 - 1.0, wa = lob * d2 - 1.0;
  wb *= wb; wa *= wa;
  wb = 25.0 / 16.0 * wb - (25.0 / 16.0 - 1.0);
  float w = wb * wa;
  sum += c * w; weight += w;
}

// The image's colour at source position sp (pixel centres at whole numbers), as a B,G,R,X word like the taps.
uint filtered(uint64_t base, int stride, ivec2 size, vec2 sp, int mode) {
  vec2 fp = floor(sp), pp = sp - fp;
  ivec2 o = ivec2(fp);
  //        b c
  //      e f g h      f is at o; pp is the position inside the f g / j k square
  //      i j k l
  //        n o
  vec4 b = tap(base, stride, size, o + ivec2(0, -1)), c = tap(base, stride, size, o + ivec2(1, -1));
  vec4 e = tap(base, stride, size, o + ivec2(-1, 0)), f = tap(base, stride, size, o);
  vec4 g = tap(base, stride, size, o + ivec2(1, 0)), h = tap(base, stride, size, o + ivec2(2, 0));
  vec4 i = tap(base, stride, size, o + ivec2(-1, 1)), j = tap(base, stride, size, o + ivec2(0, 1));
  vec4 k = tap(base, stride, size, o + ivec2(1, 1)), l = tap(base, stride, size, o + ivec2(2, 1));
  vec4 n = tap(base, stride, size, o + ivec2(0, 2)), q = tap(base, stride, size, o + ivec2(1, 2));
  vec4 bilinear = mix(mix(f, g, pp.x), mix(j, k, pp.x), pp.y);
  if (mode == FILTER_FSR_SHARP) {     // uniform
    const float sharpness = 0.5;      // exp2(-1 stop): milder than at output size, since the result is upscaled
    vec4 fs = rcas(b, e, f, g, j, sharpness), gs = rcas(c, f, g, h, k, sharpness);
    vec4 js = rcas(f, i, j, k, n, sharpness), ks = rcas(g, j, k, l, q, sharpness);
    f = fs; g = gs; j = js; k = ks;
  }
  float bL = luma(b), cL = luma(c), eL = luma(e), fL = luma(f), gL = luma(g), hL = luma(h);
  float iL = luma(i), jL = luma(j), kL = luma(k), lL = luma(l), nL = luma(n), oL = luma(q);
  vec2 dir = vec2(0.0);
  float len = 0.0;
  easu_set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
  easu_set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
  easu_set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
  easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
  vec2 dir2 = dir * dir;
  float dir_r = dir2.x + dir2.y;
  bool zero = dir_r < 1.0 / 32768.0;
  dir_r = zero ? 1.0 : inversesqrt(dir_r);
  dir.x = zero ? 1.0 : dir.x;
  dir *= dir_r;
  len = len * 0.5;
  len *= len;
  float stretch = (dir.x * dir.x + dir.y * dir.y) / max(abs(dir.x), abs(dir.y));
  vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
  float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
  float clp = 1.0 / lob;
  vec3 sum = vec3(0.0);
  float weight = 0.0;
  easu_tap(sum, weight, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, b.rgb);
  easu_tap(sum, weight, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, c.rgb);
  easu_tap(sum, weight, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, i.rgb);
  easu_tap(sum, weight, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, j.rgb);
  easu_tap(sum, weight, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, f.rgb);
  easu_tap(sum, weight, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e.rgb);
  easu_tap(sum, weight, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, k.rgb);
  easu_tap(sum, weight, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, l.rgb);
  easu_tap(sum, weight, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, h.rgb);
  easu_tap(sum, weight, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, g.rgb);
  easu_tap(sum, weight, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, q.rgb);
  easu_tap(sum, weight, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, n.rgb);
  // EASU's deringing: no darker or brighter than the four nearest pixels
  vec3 low = min(min(f.rgb, g.rgb), min(j.rgb, k.rgb)), high = max(max(f.rgb, g.rgb), max(j.rgb, k.rgb));
  vec3 easu = clamp(sum / (weight != 0.0 ? weight : 1.0), low, high);
  // On a pixel centre (a picture shown 1:1, or every other column at 2x) EASU's stretched kernel still mixes in
  // the neighbours; there the pixel itself is the answer (sharpened by RCAS in FSR+, so FSR+ at 1:1 only sharpens).
  vec2 near = step(vec2(0.5), pp);
  vec3 nearest = mix(mix(f.rgb, g.rgb, near.x), mix(j.rgb, k.rgb, near.x), near.y);
  easu = all(lessThan(abs(pp - near), vec2(1.0 / 256.0))) ? nearest : easu;
  vec3 result = mode == FILTER_BILINEAR ? bilinear.rgb : easu;
  return packUnorm4x8(vec4(result, 1.0));
}
#endif
layout(location = 0) out vec4 color;

// the arrow of pw_wine_sink_ps4.c, one bit per column: outline (black) and fill (white)
const uint outline[17] = uint[](0x1u, 0x3u, 0x5u, 0x9u, 0x11u, 0x21u, 0x41u, 0x81u, 0x101u, 0x201u,
                                0x7c1u, 0x49u, 0x95u, 0x93u, 0x121u, 0x120u, 0xc0u);
const uint fill[17] = uint[](0x0u, 0x0u, 0x2u, 0x6u, 0xeu, 0x1eu, 0x3eu, 0x7eu, 0xfeu, 0x1feu,
                             0x3eu, 0x36u, 0x62u, 0x60u, 0xc0u, 0xc0u, 0x0u);

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  int x = at.x - p.left, y = at.y - p.top;
  bool desktop = x >= 0 && y >= 0 && x < p.scale_w && y < p.scale_h;
  ivec2 d = ivec2(max(x, 0) * p.width / p.scale_w, max(y, 0) * p.height / p.scale_h);
  uint pixel = 0xff000000u;           // black: outside the desktop, or no layer covers it
  for (int i = 0; i < p.count; ++i) { // bottom to top: a covering layer above replaces the pixel
    ivec4 r = l.layer[i].rect;
    ivec4 a = l.layer[i].at;
    uvec4 s = l.layer[i].source;
    bool inside = desktop && d.x >= r.x && d.y >= r.y && d.x < r.z && d.y < r.w;
    bool image_layer = (a.z & EXTERNAL) != 0;
    // the layer's pixel; pool layers have their own size as source size, so this is d - r.xy
    ivec2 sp = ivec2((d.x - r.x) * int(s.z) / max(r.z - r.x, 1), (d.y - r.y) * int(s.w) / max(r.w - r.y, 1));
    int index = inside ? sp.y * a.y + sp.x : 0;
    uint pooled = texelFetch(pool, image_layer ? 0 : a.x + index).r;
#ifdef POOL_ONLY
    uint texel = pooled;
#else
    uint64_t base = packUint2x32(s.xy);  // uniform: the same for every pixel
    uint image = Image(base + uint64_t(uint(image_layer ? index : 0) * 4u)).pixel;
    uint texel = image_layer ? image : pooled;
#ifdef FILTERS
    // ESCALADO: an image layer (a Vulkan program's picture) read through a filter instead of by nearest pixel.
    // The branch is uniform (push constant and the layer's flags), so it does not split a wave (W149); every tap
    // inside it is read for every pixel, at a clamped position, from the uniform base (W153).
    if (p.scaler != FILTER_NEAREST && image_layer) {
      vec2 dp = (vec2(max(x, 0), max(y, 0)) + 0.5) * vec2(p.width, p.height) / vec2(p.scale_w, p.scale_h);
      vec2 sp = (dp - vec2(r.xy)) * vec2(s.zw) / vec2(max(r.zw - r.xy, ivec2(1))) - 0.5;
      texel = filtered(base, a.y, ivec2(s.zw), sp, p.scaler);
    }
#endif
#endif
    texel = (a.z & RGBA) != 0 ? (texel & 0xff00ff00u) | ((texel & 0xffu) << 16) | ((texel >> 16) & 0xffu) : texel;
    pixel = inside && (image_layer || texel != UNPAINTED) ? texel | 0xff000000u : pixel;
  }
  int row = at.y - p.cursor_y, column = at.x - p.cursor_x;
  bool arrow = row >= 0 && row < 17 && column >= 0 && column < 16;
  uint bit = arrow ? 1u << uint(column) : 0u;
  uint outline_row = outline[clamp(row, 0, 16)], fill_row = fill[clamp(row, 0, 16)];
  pixel = (outline_row & bit) != 0u ? 0xff000000u : (fill_row & bit) != 0u ? 0xffffffffu : pixel;
  color = unpackUnorm4x8(pixel);
}
