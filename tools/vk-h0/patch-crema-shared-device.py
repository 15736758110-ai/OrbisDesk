#!/usr/bin/env python3
"""06.64 (Black Mesa, run 0430): one Crema device for the whole process, shared by every RADV winsys.

Crema (ac_ps4_drm.c) made a new device for every ac_drm_device_initialize, that is for every VkInstance that
enumerates the GPU. Each one reserves two GPU address windows: 16 GiB and twice 4 GiB for the 32-bit window. Its end
(ac_drm_device_deinitialize, patch-crema-release.py) gives its buffers back, but the structure and its windows stay
(W103's GPU time records keep the pointer). wined3d makes an instance for every Direct3DCreate9, and DXVK makes one for
every DXGI factory. Black Mesa's engine and its Qt/ANGLE launcher made about 35 of them. After about 15 the kernel had
no room for another 24 GiB, so radv/ps4 printed "reserving 0x400000000 bytes failed" and vkCreateInstance returned
VK_ERROR_INITIALIZATION_FAILED. DXVK's dxgi then faulted (c0000005), and the next launch in the same OrbisDesk
process failed on its first device.

Now the first device is kept and every later ac_drm_device_initialize returns it, with a count of its users. Mesa's
amdgpu path works the same way (one amdgpu_device per GPU, counted). RADV keys its winsys on
ac_drm_device_get_cookie, so instances that live at the same time share one winsys, as on Linux. The release work of
patch-crema-release.py runs when the last user ends; the next user gets the same device back. A side effect is that
address32_hi is the same for every device of the process, so the disk cache keyed by it (patch-mesa-cache-va32.py)
gets hits across programs again.

Run by tools/vk-h0/build-mesa.sh (VARIANT=wine) after patch-crema-release.py, on a fresh copy of ac_ps4_drm.c.
"""
import argparse, pathlib
parser = argparse.ArgumentParser(); parser.add_argument('source', type=pathlib.Path)
path = parser.parse_args().source
text = path.read_text()
marker = '/* OrbisDesk 06.64: one shared device */'
if marker not in text:
    edits = [
        ('''int
ac_drm_device_initialize(int fd, bool is_virtio, uint32_t *major_version, uint32_t *minor_version,
                         ac_drm_device **out)
{''', '''static int
ps4_device_create(int fd, bool is_virtio, uint32_t *major_version, uint32_t *minor_version,
                  ac_drm_device **out)
{'''),
        ('''void
ac_drm_device_deinitialize(ac_drm_device *dev)
{''', '''static void
ps4_device_end(ac_drm_device *dev)
{'''),
        ('''int
ac_drm_device_get_fd(ac_drm_device *dev)
{''', '''/* OrbisDesk 06.64: one shared device */
static ac_drm_device *ps4_shared_device;
static unsigned ps4_shared_users;
static simple_mtx_t ps4_shared_lock = SIMPLE_MTX_INITIALIZER;

int
ac_drm_device_initialize(int fd, bool is_virtio, uint32_t *major_version, uint32_t *minor_version,
                         ac_drm_device **out)
{
   /* Black Mesa (run 0430): a device per instance reserved 24 GiB of address windows that never went back. The
    * first device serves every instance of the process; RADV shares its winsys between instances that live at
    * the same time (ac_drm_device_get_cookie). */
   int r = 0;
   simple_mtx_lock(&ps4_shared_lock);
   if (!ps4_shared_device)
      r = ps4_device_create(fd, is_virtio, major_version, minor_version, &ps4_shared_device);
   if (!r) {
      *major_version = 3;
      *minor_version = 61;
      *out = ps4_shared_device;
      if (++ps4_shared_users > 1 || ps4_traced())
         ps4_log("radv/ps4: device %p shared, users %u\\n", (void *)ps4_shared_device, ps4_shared_users);
   }
   simple_mtx_unlock(&ps4_shared_lock);
   return r;
}

void
ac_drm_device_deinitialize(ac_drm_device *dev)
{
   /* The release work (patch-crema-release.py) runs when the last user ends; the device and its windows stay for
    * the next one. */
   simple_mtx_lock(&ps4_shared_lock);
   /* under the lock, so a new user can't take the device while its release work runs */
   if (dev && dev == ps4_shared_device && ps4_shared_users && !--ps4_shared_users)
      ps4_device_end(dev);
   simple_mtx_unlock(&ps4_shared_lock);
}

int
ac_drm_device_get_fd(ac_drm_device *dev)
{'''),
    ]
    for old, new in edits:
        if text.count(old) != 1:
            raise SystemExit('Crema context changed: %r' % old[:60])
        text = text.replace(old, new, 1)
    path.write_text(text)
