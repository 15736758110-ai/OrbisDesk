# W072 (H3): Mesa's headless WSI on the PS4. There is no window system: the swapchain images
# become CPU images (a GPU blit into a host-visible linear buffer per image, which Mesa does
# for software drivers' windows), and each present waits for that blit and hands the pixels
# to pw_wsi_headless_presented, set by Wine's ELF (native/wine_vk_runtime.c), which shows
# them in the swapchain's window. Without the hook a present only finishes the image, as
# before.
# W074: the CPU buffers are host-cached memory, as for software drivers (W073: 35 FPS at
# 632x453 and 12 at 1280x701 with the CPU reading uncached memory), and the hook also gets
# the time the present waited for the blit.
#   patch-mesa-wsi.py <mesa source>   (build-mesa.sh first restores the three files from the
#   tarball, so the patch always applies to the original text)
import sys as _brand_sys
from pathlib import Path as _BrandPath
_brand_sys.path.insert(0,str(_BrandPath(__file__).resolve().parents[1]))
from project_brand import normalize_marker

import pathlib, sys
root = pathlib.Path(sys.argv[1])

def patch(path, changes):
    target = root / path
    text = normalize_marker(target.read_text())
    for old, new in changes:
        if text.count(old) != 1:
            raise SystemExit('unexpected ' + path + ': ' + old[:60])
        text = text.replace(old, new)
    target.write_text(text)
    print('patched ' + path)

# W073: RADV offers VK_KHR_surface, VK_EXT_headless_surface and VK_KHR_swapchain only with a
# window system platform (X11, Wayland, display); the PS4 build has none, and
# vkCreateInstance with VK_KHR_win32_surface failed with VK_ERROR_EXTENSION_NOT_PRESENT.
# Headless is the PS4's platform.
patch('src/amd/vulkan/radv_wsi.h', [
    ('defined(VK_USE_PLATFORM_XLIB_KHR) ||   \\\n   defined(VK_USE_PLATFORM_DISPLAY_KHR)',
     'defined(VK_USE_PLATFORM_XLIB_KHR) ||   \\\n   defined(VK_USE_PLATFORM_DISPLAY_KHR) || defined(__PS4__)')])

patch('src/vulkan/wsi/wsi_common.c', [
    ('''   if (wsi->sw)
      req_props |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
''', '''#ifdef __PS4__
   /* the CPU reads these buffers (tools/vk-h0/patch-mesa-wsi.py) */
   if (true)
#else
   if (wsi->sw)
#endif
      req_props |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
''')])

patch('src/vulkan/wsi/wsi_common_headless.c', [
    ('#include "vk_physical_device.h"\n', '''#include "vk_physical_device.h"

#ifdef __PS4__
#include "util/os_time.h"
/* OrbisDesk (tools/vk-h0/patch-mesa-wsi.py): called with each presented image's pixels. */
void (*pw_wsi_headless_presented)(const void *swapchain, const void *pixels, uint32_t row_pitch,
                                  uint32_t width, uint32_t height, VkFormat format,
                                  uint64_t blit_wait_ns);
#endif
'''),
    ('''   chain->images[image_index].busy_on_host = false;

   return VK_SUCCESS;''', '''#ifdef __PS4__
   {
      struct wsi_image *image = &chain->images[image_index].base;
      /* the image's blit into its CPU buffer signals this fence (wsi_common_queue_present) */
      const uint64_t wait_start = os_time_get_nano();
      chain->base.wsi->WaitForFences(chain->base.device, 1, &chain->base.fences[image_index],
                                     true, UINT64_MAX);
      if (pw_wsi_headless_presented && image->cpu_map)
         pw_wsi_headless_presented(chain, image->cpu_map, image->row_pitches[0],
                                   chain->base.image_info.create.extent.width,
                                   chain->base.image_info.create.extent.height,
                                   chain->base.image_info.create.format,
                                   os_time_get_nano() - wait_start);
   }
#endif
   chain->images[image_index].busy_on_host = false;

   return VK_SUCCESS;'''),
    ('''   if (wsi_device->sw) {
      cpu_params = (struct wsi_cpu_image_params) {''', '''#ifdef __PS4__
   /* no DRM and no window system: images the CPU can read */
   if (true) {
#else
   if (wsi_device->sw) {
#endif
      cpu_params = (struct wsi_cpu_image_params) {''')])

# sRGB surface formats. Mesa's headless surface offers only B8G8R8A8_UNORM and R8G8B8A8_UNORM;
# the window-system surfaces also offer their _SRGB variants. A Unity game in linear colour space
# (PEAK, -force-vulkan) found no sRGB format, created its swapchain with VK_FORMAT_UNDEFINED
# ("Vulkan: Blending not supported for format 0") and every present was dropped by the
# presenter (PWPIXELS rejected format=0). Each UNORM format is also offered as its _SRGB
# variant, after Mesa's own list so programs that take the first entry (DXVK picks by its own
# format) see the same first choice as before. The bytes are the same, so the CPU copy and the
# presenter (platform/ps4/pw_present_pixels.h: formats 43 and 50) need nothing else.
# The originals are renamed and wrapped by name, not by quoting their bodies, so the patch does
# not depend on Mesa's exact text; it fails if the definitions are not found exactly once.
def wrap_headless_formats(path):
    import re
    target = root / path
    text = target.read_text()
    for name in ('wsi_headless_surface_get_formats', 'wsi_headless_surface_get_formats2'):
        pattern = re.compile(r'^' + name + r'\(', re.M)
        if len(pattern.findall(text)) != 1:
            raise SystemExit('unexpected ' + path + ': definition of ' + name)
        text = pattern.sub(name + '_mesa(', text)
        if text.count(name + ';') < 1:
            raise SystemExit('unexpected ' + path + ': ' + name + ' is not assigned to the interface')
    if text.count('\nwsi_headless_init_wsi(') != 1:
        raise SystemExit('unexpected ' + path + ': wsi_headless_init_wsi')
    init = text.index('\nwsi_headless_init_wsi(')
    insert = text.rindex('\n\n', 0, init) + 1
    wrappers = '''#ifdef __PS4__
/* OrbisDesk (tools/vk-h0/patch-mesa-wsi.py): Mesa's formats, then the _SRGB variant of each UNORM one. */
static VkFormat
pw_headless_srgb(VkFormat format)
{
   switch (format) {
   case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
   case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
   default: return VK_FORMAT_UNDEFINED;
   }
}

#define PW_HEADLESS_FORMATS 16

/* Returns Mesa's own result when it is not VK_SUCCESS (an error, or VK_INCOMPLETE if Mesa ever
 * lists more formats than base[] holds); the callers then return Mesa's answer unchanged. */
static VkResult
pw_headless_formats(VkIcdSurfaceBase *icd_surface, struct wsi_device *wsi_device,
                    VkSurfaceFormatKHR *all, uint32_t *total)
{
   VkSurfaceFormatKHR base[PW_HEADLESS_FORMATS / 2];
   uint32_t count = PW_HEADLESS_FORMATS / 2, i, j;
   VkResult result = wsi_headless_surface_get_formats_mesa(icd_surface, wsi_device, &count, base);

   *total = 0;
   if (result != VK_SUCCESS)
      return result;
   for (i = 0; i < count; i++)
      all[(*total)++] = base[i];
   for (i = 0; i < count; i++) {
      VkFormat srgb = pw_headless_srgb(base[i].format);
      bool listed = srgb == VK_FORMAT_UNDEFINED;
      for (j = 0; j < *total && !listed; j++)
         listed = all[j].format == srgb;
      if (!listed) {
         all[*total] = base[i];
         all[(*total)++].format = srgb;
      }
   }
   return VK_SUCCESS;
}

static VkResult
wsi_headless_surface_get_formats(VkIcdSurfaceBase *icd_surface,
                                 struct wsi_device *wsi_device,
                                 uint32_t *pSurfaceFormatCount,
                                 VkSurfaceFormatKHR *pSurfaceFormats)
{
   VkSurfaceFormatKHR all[PW_HEADLESS_FORMATS];
   uint32_t total, i;
   VkResult result = pw_headless_formats(icd_surface, wsi_device, all, &total);
   VK_OUTARRAY_MAKE_TYPED(VkSurfaceFormatKHR, out, pSurfaceFormats, pSurfaceFormatCount);

   if (result < 0)
      return result;
   if (result != VK_SUCCESS)
      return wsi_headless_surface_get_formats_mesa(icd_surface, wsi_device, pSurfaceFormatCount, pSurfaceFormats);

   for (i = 0; i < total; i++) {
      vk_outarray_append_typed(VkSurfaceFormatKHR, &out, f)
         *f = all[i];
   }
   return vk_outarray_status(&out);
}

static VkResult
wsi_headless_surface_get_formats2(VkIcdSurfaceBase *icd_surface,
                                  struct wsi_device *wsi_device,
                                  const void *info_next,
                                  uint32_t *pSurfaceFormatCount,
                                  VkSurfaceFormat2KHR *pSurfaceFormats)
{
   VkSurfaceFormatKHR all[PW_HEADLESS_FORMATS];
   uint32_t total, i;
   VkResult result = pw_headless_formats(icd_surface, wsi_device, all, &total);
   VK_OUTARRAY_MAKE_TYPED(VkSurfaceFormat2KHR, out, pSurfaceFormats, pSurfaceFormatCount);

   if (result < 0)
      return result;
   if (result != VK_SUCCESS)
      return wsi_headless_surface_get_formats2_mesa(icd_surface, wsi_device, info_next,
                                                    pSurfaceFormatCount, pSurfaceFormats);

   for (i = 0; i < total; i++) {
      vk_outarray_append_typed(VkSurfaceFormat2KHR, &out, f) {
         assert(f->sType == VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR);
         f->surfaceFormat = all[i];
      }
   }
   return vk_outarray_status(&out);
}
#else
static VkResult
wsi_headless_surface_get_formats(VkIcdSurfaceBase *icd_surface, struct wsi_device *wsi_device,
                                 uint32_t *pSurfaceFormatCount, VkSurfaceFormatKHR *pSurfaceFormats)
{
   return wsi_headless_surface_get_formats_mesa(icd_surface, wsi_device, pSurfaceFormatCount, pSurfaceFormats);
}

static VkResult
wsi_headless_surface_get_formats2(VkIcdSurfaceBase *icd_surface, struct wsi_device *wsi_device,
                                  const void *info_next, uint32_t *pSurfaceFormatCount,
                                  VkSurfaceFormat2KHR *pSurfaceFormats)
{
   return wsi_headless_surface_get_formats2_mesa(icd_surface, wsi_device, info_next,
                                                 pSurfaceFormatCount, pSurfaceFormats);
}
#endif

'''
    text = text[:insert] + wrappers + text[insert:]
    target.write_text(text)
    print('patched ' + path + ' (sRGB surface formats)')

wrap_headless_formats('src/vulkan/wsi/wsi_common_headless.c')
