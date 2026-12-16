/* The programs MangoHud is never shown for, by EXE file name (lower case, compared case-insensitively). The only list:
 * native/wine_hardware.c gives a program on it, started on its own, DISABLE_MANGOHUD=1, and tools/build-guest-hw.py
 * reads the quoted names below to generate kernelbase's ps4_guest_no_hud list, which answers DISABLE_MANGOHUD for a
 * guest. Why each one is here is told in tools/build-guest-hw.py, above ps4_guest_no_hud. Add a program here only. */
#ifndef HW_MANGOHUD_EXCLUDE_H
#define HW_MANGOHUD_EXCLUDE_H

#define HW_MANGOHUD_EXCLUDED \
    "seamonkey.exe", /* 04.26: the user's decision; a still page presents nothing, so MangoHud could not be hidden */ \
    "mdkd3d.exe",    /* 05.71: MDK faulted at libMangoHud.dll+0x9352 in the 32-bit layer */ \
    "tq.exe"         /* 05.22: Titan Quest's DXVK did not return from MangoHud's vkCreateInstance hook */

#endif
