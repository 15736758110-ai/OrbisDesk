#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Compile Wine's win32u Unix side for Orbis with an in-process user driver.

The driver is prospero-win's PS5 user driver (patches 0400 and 0410), adapted: it is
enabled for __ORBIS__ and its presentation and input sink is linked into the boot ELF
instead of being found with dlsym. Each object uses its exact recipe from the Orbis
Wine Makefile; the patched sources live in their own overlay, with every hash recorded.
"""
import hashlib,json,pathlib,re,shlex,shutil,subprocess
ROOT=pathlib.Path(__file__).resolve().parents[1]
# Keep the checkout and $HOME out of __FILE__ strings and debug info.
PREFIX_MAP='-ffile-prefix-map=%s=. -ffile-prefix-map=%s=vk-h0'%(ROOT,pathlib.Path.home()/'vk-h0')
SOURCE=ROOT/'.deps/wine/source';UNIX=ROOT/'.deps/wine/ps4-unix'
overlay=ROOT/'.deps/wine/ps4-win32u-overlay';work=ROOT/'build/win32u-ps4'
PATCHES=['0400-win32u-ps5-user-driver.patch','0410-win32u-ps5-fontless-metrics-and-server-desktop.patch']
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
commit=subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()
if commit!=json.loads((ROOT/'sources.lock.json').read_text())['sources']['wine']['commit']:
    raise SystemExit('Wine source is not the pinned revision')
if overlay.exists():shutil.rmtree(overlay)
shutil.copytree(SOURCE/'dlls/win32u',overlay/'dlls/win32u')
work.mkdir(parents=True,exist_ok=True)
manifest={'schema_version':1,'wine_commit':commit,'prospero_patches':[],'revisions':[],'objects':{}}
for filename in PATCHES:
    original=ROOT/'upstream/prospero-win/wine/patches'/filename
    adapted=original.read_text().replace('defined(__PROSPERO__) && !defined(WINE_PS5_USER_DRIVER)',
                                         '(defined(__PROSPERO__) || defined(__ORBIS__)) && !defined(WINE_PS5_USER_DRIVER)')
    target=work/filename;target.write_text(adapted)
    run=subprocess.run(['patch','--batch','--fuzz=0','-p1','-d',str(overlay),'-i',str(target)],capture_output=True,text=True)
    if run.returncode:raise SystemExit(run.stdout+run.stderr)
    manifest['prospero_patches'].append({'path':str(original.relative_to(ROOT)),'original_sha256':sha(original),
                                         'adapted_sha256':sha(target)})
def revise(path,old,new,why):
    target=overlay/path;text=target.read_text()
    if text.count(old)!=1:raise SystemExit('Unexpected context in '+path+': '+old[:60])
    target.write_text(text.replace(old,new))
    manifest['revisions'].append({'path':path,'why':why})
# The boot ELF is one static image: the sink is linked, not looked up.
# W179: a solid window frame in the border colour when a visual style sets one apart from the
# button face (Luna, Noir; tools/build-msstyles-hw.py), as XP draws its windows.
revise('dlls/win32u/defwnd.c','''    NtGdiSelectPen( hdc, get_sys_color_pen( COLOR_WINDOWFRAME ));

    if (has_static_outer_frame( ex_style ))
        draw_rect_edge( hdc, &rect, BDR_SUNKENOUTER, BF_RECT | BF_ADJUST, 1 );
    else if (has_big_frame( style, ex_style ))
        draw_rect_edge( hdc, &rect, EDGE_RAISED, BF_RECT | BF_ADJUST, 1 );

    draw_nc_frame( hdc, &rect, active, style, ex_style );
''','''    NtGdiSelectPen( hdc, get_sys_color_pen( COLOR_WINDOWFRAME ));

    /* OrbisDesk W179: a visual style whose border colour is not the button face (Luna's XP blue,
     * Noir's orange, tools/build-msstyles-hw.py) gets a solid frame in that colour, its 3D edges
     * included, as XP draws its windows; otherwise the classic frame */
    {
        int border = active ? COLOR_ACTIVEBORDER : COLOR_INACTIVEBORDER;

        if (has_big_frame( style, ex_style ) && !has_static_outer_frame( ex_style ) &&
            get_sys_color( border ) != get_sys_color( COLOR_3DFACE ))
        {
            int width = get_system_metrics( (style & WS_THICKFRAME) ? SM_CXFRAME : SM_CXDLGFRAME );
            int height = get_system_metrics( (style & WS_THICKFRAME) ? SM_CYFRAME : SM_CYDLGFRAME );

            NtGdiSelectBrush( hdc, get_sys_color_brush( border ));
            NtGdiPatBlt( hdc, rect.left, rect.top, rect.right - rect.left, height, PATCOPY );
            NtGdiPatBlt( hdc, rect.left, rect.top, width, rect.bottom - rect.top, PATCOPY );
            NtGdiPatBlt( hdc, rect.left, rect.bottom - 1, rect.right - rect.left, -height, PATCOPY );
            NtGdiPatBlt( hdc, rect.right - 1, rect.top, -width, rect.bottom - rect.top, PATCOPY );
            InflateRect( &rect, -width, -height );
        }
        else
        {
            if (has_static_outer_frame( ex_style ))
                draw_rect_edge( hdc, &rect, BDR_SUNKENOUTER, BF_RECT | BF_ADJUST, 1 );
            else if (has_big_frame( style, ex_style ))
                draw_rect_edge( hdc, &rect, EDGE_RAISED, BF_RECT | BF_ADJUST, 1 );

            draw_nc_frame( hdc, &rect, active, style, ex_style );
        }
    }
''',
       'Solid frame in the border colour of a visual style (W179).')
revise('dlls/win32u/ps5drv.c','''    present_frame = dlsym( RTLD_DEFAULT, "pw_wine_present" );
    next_input = dlsym( RTLD_DEFAULT, "pw_wine_next_input" );
    input_fd = dlsym( RTLD_DEFAULT, "pw_wine_input_fd" );''','''#ifdef __ORBIS__
    {
        extern int pw_wine_present( const void *bgra, unsigned int width, unsigned int height, unsigned int stride );
        extern int pw_wine_next_input( struct ps5_input *event );
        extern int pw_wine_input_fd( void );
        present_frame = pw_wine_present;
        next_input = pw_wine_next_input;
        input_fd = pw_wine_input_fd;
    }
#else
    present_frame = dlsym( RTLD_DEFAULT, "pw_wine_present" );
    next_input = dlsym( RTLD_DEFAULT, "pw_wine_next_input" );
    input_fd = dlsym( RTLD_DEFAULT, "pw_wine_input_fd" );
#endif''','The boot ELF links the sink statically; there is no dlsym of the title.')
# W033 on hardware: input was queued but ProcessEvents never ran; report each step of
# registering the wake descriptor with the server.
revise('dlls/win32u/ps5drv.c','''    if (wine_server_fd_to_handle( fd, GENERIC_READ | SYNCHRONIZE, 0, &handle )) return;
    SERVER_START_REQ( set_queue_fd )
    {
        req->handle = wine_server_obj_handle( handle );
        wine_server_call( req );
    }
    SERVER_END_REQ;''','''#ifdef __ORBIS__
    {
        NTSTATUS to_handle = wine_server_fd_to_handle( fd, GENERIC_READ | SYNCHRONIZE, 0, &handle ), queued;
        fprintf( stderr, "PWBOOT input_fd_register tid=%04x fd=%d to_handle=%08x\\n", (UINT)tid, fd, (UINT)to_handle );
        if (to_handle) return;
        SERVER_START_REQ( set_queue_fd )
        {
            req->handle = wine_server_obj_handle( handle );
            queued = wine_server_call( req );
        }
        SERVER_END_REQ;
        fprintf( stderr, "PWBOOT input_fd_set_queue tid=%04x status=%08x\\n", (UINT)tid, (UINT)queued );
    }
#else
    if (wine_server_fd_to_handle( fd, GENERIC_READ | SYNCHRONIZE, 0, &handle )) return;
    SERVER_START_REQ( set_queue_fd )
    {
        req->handle = wine_server_obj_handle( handle );
        wine_server_call( req );
    }
    SERVER_END_REQ;
#endif''','Hardware diagnosis: report the input wake descriptor registration.')
# W038: a wheel event (type 4, signed delta in y, WHEEL_DELTA units) for the right stick
# and USB mouse wheels of the hardware launcher.
revise('dlls/win32u/ps5drv.c','''        case 3:
            if (event.code < 3) send_mouse( hwnd, button_flags[event.code][event.down != 0], 0, 0 );
            break;
        }''','''        case 3:
            if (event.code < 3) send_mouse( hwnd, button_flags[event.code][event.down != 0], 0, 0 );
            break;
        case 4:
        {
            INPUT wheel = {.type = INPUT_MOUSE};
            wheel.mi.dwFlags = MOUSEEVENTF_WHEEL;
            wheel.mi.mouseData = (DWORD)event.y;
            NtUserSendHardwareInput( hwnd, 0, &wheel, 0 );
            break;
        }
        }''','Wheel input from the title (type 4).')
# W043: compose by z-order. The original driver copied each flush straight onto the
# screen and cleared a moved window's old rect to black: an older window flushing drew
# over newer ones, and what a moved window uncovered stayed black until something
# repainted it. Each window now keeps its last flushed content; the screen is rebuilt
# bottom to top from those copies, so moves, hides and restacks need no repaint.
revise('dlls/win32u/ps5drv.c','''    RECT visible;           /* screen coordinates */
    BOOL shown;
};''','''    RECT visible;           /* screen coordinates */
    BOOL shown;
    BOOL topmost;
    UINT32 *pixels;         /* last flushed content, visible-rect sized */
    INT pixels_width, pixels_height;
    /* W152: the last image a Vulkan swapchain of the window presented, drawn by the GPU over
     * its client area (screen coordinates); NULL when there is none */
    const UINT32 *vk_pixels;
    UINT vk_stride, vk_width, vk_height, vk_flags;
    RECT vk_rect;
    UINT64 vk_swapchain;
    RECT client;            /* W156: client area, screen coordinates like visible */
};''','Per-window content copy for the compositor.')
revise('dlls/win32u/ps5drv.c','''/* screen_lock held */
static void clear_screen_rect( const RECT *rect )
{
    RECT clip = {0, 0, screen_width, screen_height};
    INT y;

    if (!intersect_rect( &clip, &clip, rect )) return;
    for (y = clip.top; y < clip.bottom; y++)
        memset( screen + y * screen_width + clip.left, 0, (clip.right - clip.left) * 4 );
}''','''/* screen_lock held: rebuild a screen rect from the windows' content, bottom to top
 * (windows[0] is the bottom of the stack).
 * W075: each row is built in a scratch row and copied to the screen once. The sink's
 * presenter thread reads the screen while this runs (PW_SINK_ASYNC); when the wallpaper was
 * written first and the windows over it, a frame shown in between had the wallpaper where a
 * window is, which looked like the window turning transparent (W074, a Vulkan window
 * redrawn 130 times a second). A torn read now mixes only finished rows. */
static void compose_rect( const RECT *rect )
{
    static UINT32 *row;
    static UINT row_width;
    RECT clip = {0, 0, screen_width, screen_height}, content, parts[PS5_MAX_WINDOWS];
    UINT i, count = 0, order[PS5_MAX_WINDOWS];
    INT y, width;

    if (!intersect_rect( &clip, &clip, rect )) return;
    width = clip.right - clip.left;
    if (row_width < screen_width)
    {
        free( row );
        if (!(row = malloc( screen_width * sizeof(*row) ))) { row_width = 0; return; }
        row_width = screen_width;
    }
    for (i = 0; i < window_count; i++)
    {
        const struct ps5_window *window = &windows[i];

        if (!window->shown || !window->pixels) continue;
        SetRect( &content, window->visible.left, window->visible.top,
                 window->visible.left + window->pixels_width, window->visible.top + window->pixels_height );
        if (!intersect_rect( &parts[count], &clip, &content ) || !intersect_rect( &parts[count], &parts[count], &window->visible ))
            continue;
        order[count++] = i;
    }
    for (y = clip.top; y < clip.bottom; y++)
    {
        if (background) memcpy( row, background + y * screen_width + clip.left, width * 4 );
        else memset( row, 0, width * 4 );
        for (i = 0; i < count; i++)
        {
            const struct ps5_window *window = &windows[order[i]];
            const RECT *part = &parts[i];

            if (y < part->top || y >= part->bottom) continue;
            memcpy( row + (part->left - clip.left),
                    window->pixels + (y - window->visible.top) * window->pixels_width + (part->left - window->visible.left),
                    (part->right - part->left) * 4 );
        }
        memcpy( screen + y * screen_width + clip.left, row, width * 4 );
    }
}

/* screen_lock held: a resized window keeps what still fits until it repaints */
static void resize_pixels( struct ps5_window *window, INT width, INT height )
{
    UINT32 *pixels = calloc( (size_t)width * height, sizeof(*pixels) );
    INT y, keep_width = min( width, window->pixels_width ), keep_height = min( height, window->pixels_height );

    if (!pixels) return;
    for (y = 0; window->pixels && y < keep_height; y++)
        memcpy( pixels + y * width, window->pixels + y * window->pixels_width, keep_width * 4 );
    free( window->pixels );
    window->pixels = pixels;
    window->pixels_width = width;
    window->pixels_height = height;
}

/* screen_lock held: move windows[from] to stack position to, keeping topmost windows
 * above the others */
static void restack( UINT from, UINT to )
{
    struct ps5_window moved = windows[from];
    UINT first_topmost;

    memmove( &windows[from], &windows[from + 1], (window_count - from - 1) * sizeof(*windows) );
    window_count--;
    for (first_topmost = 0; first_topmost < window_count; first_topmost++)
        if (windows[first_topmost].topmost) break;
    if (moved.topmost) to = max( to, first_topmost );
    else to = min( to, first_topmost );
    to = min( to, window_count );
    memmove( &windows[to + 1], &windows[to], (window_count - to) * sizeof(*windows) );
    windows[to] = moved;
    window_count++;
}''','Compositor: rebuild screen rects by z-order from per-window content.')
# W045: the desktop window never gets a surface (get_win_ptr gives WND_DESKTOP), so what
# explorer paints there, the wallpaper included, never reaches the screen. The driver
# loads the wallpaper named by WINE_PS5_WALLPAPER (a host path to an uncompressed 24- or
# 32-bit BMP) itself and composes it under every window instead of black.
revise('dlls/win32u/ps5drv.c','#include <unistd.h>\n','#include <unistd.h>\n#include <fcntl.h>\n'
       'extern int pw_trace_enabled( void );  /* alpha 2: platform/ps4/pw_trace.h */\n','open() for the wallpaper; the trace switch.')
# alpha 2: the trace switch where vulkan.c and window.c gate their 04.29-04.32 lines
revise('dlls/win32u/vulkan.c','WINE_DEFAULT_DEBUG_CHANNEL(vulkan);\n','WINE_DEFAULT_DEBUG_CHANNEL(vulkan);\n'
       'extern int pw_trace_enabled( void );  /* alpha 2: platform/ps4/pw_trace.h */\n','The trace switch (alpha 2).')
revise('dlls/win32u/window.c','WINE_DEFAULT_DEBUG_CHANNEL(win);\n','WINE_DEFAULT_DEBUG_CHANNEL(win);\n'
       'extern int pw_trace_enabled( void );  /* alpha 2: platform/ps4/pw_trace.h */\n','The trace switch (alpha 2).')
revise('dlls/win32u/ps5drv.c','''static struct ps5_window windows[PS5_MAX_WINDOWS];''','''static struct ps5_window windows[PS5_MAX_WINDOWS];
static UINT32 *background;  /* screen-sized wallpaper, or NULL for black */''','Wallpaper layer.')
revise('dlls/win32u/ps5drv.c','''/***********************************************************************
 *           ps5_install_user_driver''','''/* Scale an uncompressed 24/32-bit BMP to the screen (nearest), or leave black. */
static void load_background( const char *path )
{
    BYTE *data = NULL;
    INT fd, width, height, bpp, x, y;
    UINT offset, stride;
    off_t size;

    if (!path || !*path) return;
    if ((fd = open( path, O_RDONLY )) == -1 || (size = lseek( fd, 0, SEEK_END )) < 54 ||
        lseek( fd, 0, SEEK_SET ) || !(data = malloc( size )) || read( fd, data, size ) != size)
    {
        ERR( "wallpaper %s: cannot read\\n", debugstr_a(path) );
        fprintf( stderr, "PWBOOT wallpaper_failed read path=%s\\n", path );
        if (fd != -1) close( fd );
        free( data );
        return;
    }
    close( fd );
    offset = *(const UINT *)(data + 10);
    width = *(const INT *)(data + 18);
    height = *(const INT *)(data + 22);
    bpp = *(const WORD *)(data + 28);
    stride = ((width * bpp / 8) + 3) & ~3;
    if (data[0] != 'B' || data[1] != 'M' || width <= 0 || !height || (bpp != 24 && bpp != 32) ||
        *(const UINT *)(data + 30) || offset + stride * (UINT)abs( height ) > (UINT)size ||
        !(background = malloc( (size_t)screen_width * screen_height * 4 )))
    {
        fprintf( stderr, "PWBOOT wallpaper_failed format path=%s\\n", path );
        free( data );
        return;
    }
    for (y = 0; y < (INT)screen_height; y++)
    {
        INT sy = y * abs( height ) / (INT)screen_height;
        const BYTE *row = data + offset + (size_t)(height > 0 ? abs( height ) - 1 - sy : sy) * stride;
        for (x = 0; x < (INT)screen_width; x++)
        {
            const BYTE *pixel = row + (size_t)(x * width / (INT)screen_width) * (bpp / 8);
            background[y * screen_width + x] = 0xff000000 | (pixel[2] << 16) | (pixel[1] << 8) | pixel[0];
        }
    }
    free( data );
    memcpy( screen, background, (size_t)screen_width * screen_height * 4 );
    fprintf( stderr, "PWBOOT wallpaper_loaded %dx%d bpp=%d\\n", width, abs( height ), bpp );
}

/***********************************************************************
 *           ps5_install_user_driver''','Load the wallpaper for the background layer.')
revise('dlls/win32u/ps5drv.c','''        ERR( "no memory for a %ux%u desktop\\n", screen_width, screen_height );
        return;
    }''','''        ERR( "no memory for a %ux%u desktop\\n", screen_width, screen_height );
        return;
    }
    load_background( getenv( "WINE_PS5_WALLPAPER" ));''','Wallpaper at driver install.')
revise('dlls/win32u/ps5drv.c','''    struct ps5_window *window;
    UINT stride = color_info->bmiHeader.biWidth * 4;
    RECT target, clip = {0, 0, screen_width, screen_height};
    INT y;

    pthread_mutex_lock( &screen_lock );
    if ((window = find_window( surface->hwnd )) && window->shown)
    {
        /* dirty is relative to the surface, whose origin is the visible rect's */
        target = *dirty;
        OffsetRect( &target, window->visible.left, window->visible.top );
        if (intersect_rect( &target, &target, &clip ) && intersect_rect( &target, &target, &window->visible ))
        {
            for (y = target.top; y < target.bottom; y++)
            {
                const BYTE *src = (const BYTE *)color_bits + (y - window->visible.top) * stride +
                                  (target.left - window->visible.left) * 4;
                memcpy( screen + y * screen_width + target.left, src, (target.right - target.left) * 4 );
            }
            present_screen();
        }
    }''','''    struct ps5_window *window;
    UINT stride = color_info->bmiHeader.biWidth * 4;
    RECT target, area;
    INT y, width, height;

    pthread_mutex_lock( &screen_lock );
    if ((window = find_window( surface->hwnd )) && window->shown)
    {
        width = window->visible.right - window->visible.left;
        height = window->visible.bottom - window->visible.top;
        if (width > 0 && height > 0 &&
            (!window->pixels || window->pixels_width != width || window->pixels_height != height))
            resize_pixels( window, width, height );
        /* dirty is relative to the surface; rect places the surface in the visible rect */
        target = *dirty;
        OffsetRect( &target, rect->left, rect->top );
        SetRect( &area, 0, 0, window->pixels_width, window->pixels_height );
        if (window->pixels && intersect_rect( &target, &target, &area ))
        {
            for (y = target.top; y < target.bottom; y++)
                memcpy( window->pixels + y * window->pixels_width + target.left,
                        (const BYTE *)color_bits + (y - rect->top) * stride + (target.left - rect->left) * 4,
                        (target.right - target.left) * 4 );
            OffsetRect( &target, window->visible.left, window->visible.top );
            compose_rect( &target );
            present_screen();
        }
    }''','Flush into the window copy, then recompose that screen rect.')
revise('dlls/win32u/ps5drv.c','''    struct ps5_window *window;
    BOOL shown = (NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_VISIBLE) &&
                 NtUserGetAncestor( hwnd, GA_PARENT ) == get_desktop_window();
    BOOL repaint = FALSE;

    pthread_mutex_lock( &screen_lock );
    if (!(window = find_window( hwnd )) && shown && window_count < PS5_MAX_WINDOWS)
    {
        window = &windows[window_count++];
        window->hwnd = hwnd;
        window->shown = FALSE;
    }
    if (window)
    {
        if (window->shown && (!shown || !EqualRect( &window->visible, &new_rects->visible )))
        {
            clear_screen_rect( &window->visible );
            present_screen();
        }
        /* a window just shown may have painted before it had this surface */
        repaint = shown && !window->shown;
        window->visible = new_rects->visible;
        window->shown = shown;
    }
    pthread_mutex_unlock( &screen_lock );''','''    struct ps5_window *window;
    BOOL shown = (NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_VISIBLE) &&
                 NtUserGetAncestor( hwnd, GA_PARENT ) == get_desktop_window();
    BOOL topmost = (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOPMOST) != 0;
    BOOL repaint = FALSE, restacked = FALSE;
    RECT old_visible;
    UINT i, index;

    pthread_mutex_lock( &screen_lock );
    if (!(window = find_window( hwnd )) && shown && window_count < PS5_MAX_WINDOWS)
    {
        /* a new window starts on top */
        window = &windows[window_count++];
        memset( window, 0, sizeof(*window) );
        window->hwnd = hwnd;
        window->topmost = topmost;
        restack( window_count - 1, window_count - 1 );
        window = find_window( hwnd );
    }
    if (window)
    {
        BOOL was_shown = window->shown, topmost_changed = window->topmost != topmost;

        index = window - windows;
        window->topmost = topmost;
        if (!(swp_flags & SWP_NOZORDER) || topmost_changed)
        {
            /* insert_after is the window just above this one, or HWND_TOP/HWND_BOTTOM */
            UINT to = window_count - 1;
            if (insert_after == HWND_BOTTOM) to = 0;
            else if (insert_after != HWND_TOP && insert_after != HWND_TOPMOST && insert_after != HWND_NOTOPMOST)
                for (i = 0; i < window_count; i++)
                    if (windows[i].hwnd == insert_after) { to = i > index ? i - 1 : i; break; }
            if (to != index) { restack( index, to ); restacked = TRUE; }
            window = find_window( hwnd );
        }
        old_visible = window->visible;
        /* a window just shown may have painted before it had this surface */
        repaint = shown && !was_shown;
        window->visible = new_rects->visible;
        window->shown = shown;
        if (was_shown && (!shown || !EqualRect( &old_visible, &window->visible ))) compose_rect( &old_visible );
        if (shown && (restacked || !was_shown || !EqualRect( &old_visible, &window->visible ))) compose_rect( &window->visible );
        if (was_shown || shown) present_screen();
    }
    pthread_mutex_unlock( &screen_lock );''','Restack and recompose instead of clearing to black.')
revise('dlls/win32u/ps5drv.c','''    if ((window = find_window( hwnd )))
    {
        if (window->shown)
        {
            clear_screen_rect( &window->visible );
            present_screen();
        }
        *window = windows[--window_count];
    }''','''    if ((window = find_window( hwnd )))
    {
        RECT old_visible = window->visible;
        BOOL was_shown = window->shown;
        UINT index = window - windows;

        free( window->pixels );
        memmove( &windows[index], &windows[index + 1], (window_count - index - 1) * sizeof(*windows) );
        window_count--;
        if (was_shown)
        {
            compose_rect( &old_visible );
            present_screen();
        }
    }''','Destroy keeps the stacking order and recomposes what was under the window.')
# W054/W055: mouse input went to the foreground window: given a visible window, the
# server delivers there whatever the pointer position. With a guest program in front
# (W053), clicks on the taskbar's Start button reached the guest. Without a window
# (W054) the server takes the desktop of the visible window station, which this title
# does not have, and drops the event. Mouse events carry the top-level window under the
# pointer, from the compositor's stack (the desktop window where there is none), as
# winex11 passes the X window under the pointer; win32u then finds the child. Keys keep
# the foreground window.
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_ProcessEvents( DWORD mask )''','''/* PoP D.3: the separate process's window under a screen point, or 0. The title defines it
 * (native/pop_loader_spawn.h); this weak default answers 0 in links without it (the diagnostic boot ELF),
 * where an undefined weak reference would leave create-fself without a library for the symbol. Default
 * visibility: win32u builds hidden, and a local copy would shadow the title's. */
unsigned long long pw_hw_separate_window( int x, int y ) __attribute__((weak, visibility("default")));
unsigned long long pw_hw_separate_window( int x, int y ) { (void)x; (void)y; return 0; }

/* the top-level window under a screen point, top of the stack first */
static HWND window_at( INT x, INT y )
{
    GUITHREADINFO info = {.cbSize = sizeof(info)};
    HWND hwnd = 0, foreground = NtUserGetForegroundWindow();
    DWORD tid = foreground ? get_window_thread( foreground, NULL ) : 0;
    UINT i;

    /* W060: a capture (window drag, open menu, pressed button) in the foreground thread
     * takes the pointer wherever it is: given a window, the server looks for a capture
     * only in that window's thread, so a drag lost its moves whenever the pointer got
     * ahead of the window (W057-W059: bursts with 1-5 s gaps) */
    if (tid && NtUserGetGUIThreadInfo( tid, &info ) && info.hwndCapture) return info.hwndCapture;
    /* PoP D.3: a separate process's window is drawn above this process's windows (native/pop_loader_spawn.h),
     * which this table does not hold. A point over it goes to that window, named by the handle its process
     * sends with each frame: the server delivers to a given visible window in whatever thread or process owns
     * it. (Hardware 2026-11-12: given this process's window underneath, the launcher's console and the file
     * manager took the clicks; given the desktop window, the server's z-order still chose them.) */
    {
        HWND separate = (HWND)(ULONG_PTR)pw_hw_separate_window( x, y );
        if (separate) return separate;
    }

    pthread_mutex_lock( &screen_lock );
    for (i = window_count; i > 0 && !hwnd; i--)
    {
        const RECT *rect = &windows[i - 1].visible;
        if (windows[i - 1].shown && x >= rect->left && x < rect->right && y >= rect->top && y < rect->bottom)
            hwnd = windows[i - 1].hwnd;
    }
    pthread_mutex_unlock( &screen_lock );
    return hwnd ? hwnd : get_desktop_window();
}

static BOOL ps5_ProcessEvents( DWORD mask )''','Window under the pointer.')
revise('dlls/win32u/ps5drv.c','''            send_mouse( hwnd, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, cursor.x, cursor.y );''',
       '''            send_mouse( window_at( cursor.x, cursor.y ), MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, cursor.x, cursor.y );''',
       'Mouse moves go to the window under the pointer.')
revise('dlls/win32u/ps5drv.c','''            if (event.code < 3) send_mouse( hwnd, button_flags[event.code][event.down != 0], 0, 0 );''',
       '''            if (event.code < 3) send_mouse( window_at( cursor.x, cursor.y ), button_flags[event.code][event.down != 0], 0, 0 );''',
       'Mouse buttons go to the window under the pointer.')
revise('dlls/win32u/ps5drv.c','''            NtUserSendHardwareInput( hwnd, 0, &wheel, 0 );''',
       '''            NtUserSendHardwareInput( window_at( cursor.x, cursor.y ), 0, &wheel, 0 );''','The wheel goes to the window under the pointer.')
# W248: relative motion from the title (native/hw_pad.c: a key profile's right stick as mouse look). Raw
# input and DirectInput get its delta as it is; an absolute move gives "position - cursor", nothing at the
# edge of the screen.
revise('dlls/win32u/ps5drv.c','''            NtUserSendHardwareInput( window_at( cursor.x, cursor.y ), 0, &wheel, 0 );
            break;
        }
''','''            NtUserSendHardwareInput( window_at( cursor.x, cursor.y ), 0, &wheel, 0 );
            break;
        }
        case 5:  /* W248: relative motion, x and y the delta */
        {
            /* W249: not coalesced, as the absolute moves above: win32u's accum_mouse_motion keeps a plain move
             * until another input comes for the window, and W248's deltas never reached raw input */
            static UINT relative_logged;
            INPUT motion = {.type = INPUT_MOUSE};
            HWND target = window_at( cursor.x, cursor.y );
            NTSTATUS status;

            motion.mi.dx = event.x;
            motion.mi.dy = event.y;
            motion.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE;
            status = NtUserSendHardwareInput( target, 0, &motion, 0 );
            if (relative_logged < 8)
            {
                relative_logged++;
                fprintf( stderr, "PWINPUT relative dx=%d dy=%d hwnd=%p status=%#x (raw input)\\n", (int)event.x,
                         (int)event.y, target, (UINT)status );
            }
            cursor.x = min( max( cursor.x + event.x, 0 ), (INT)screen_width - 1 );
            cursor.y = min( max( cursor.y + event.y, 0 ), (INT)screen_height - 1 );
            break;
        }
''','Relative motion from the title (type 5).')
# W056 diagnosis: a dragged window moves only when the button is released. Count the
# pointer moves Wine receives and the window moves the compositor sees.
revise('dlls/win32u/ps5drv.c','''            send_mouse( window_at( cursor.x, cursor.y ), MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, cursor.x, cursor.y );''',
       '''            send_mouse( window_at( cursor.x, cursor.y ), MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, cursor.x, cursor.y );
            {
                static UINT pointer_moves;
                extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */
                if (++pointer_moves % 50 == 1 && pw_trace_enabled())
                    fprintf( stderr, "PWBOOT pointer_move n=%u tid=%04x at=%d,%d\\n", pointer_moves,
                             (UINT)GetCurrentThreadId(), (int)cursor.x, (int)cursor.y );
            }''','Pointer move count.')
revise('dlls/win32u/ps5drv.c','''        if (shown && (restacked || !was_shown || !EqualRect( &old_visible, &window->visible ))) compose_rect( &window->visible );''',
       '''        if (shown && (restacked || !was_shown || !EqualRect( &old_visible, &window->visible ))) compose_rect( &window->visible );
        if (was_shown && shown && !EqualRect( &old_visible, &window->visible ))
        {
            /* W057: each of the first moves with its time, to see the drag rate */
            static UINT window_moves;
            if (++window_moves <= 120)
                fprintf( stderr, "PWBOOT window_move n=%u tid=%04x hwnd=%p to=%d,%d t_us=%llu\\n", window_moves,
                         (UINT)GetCurrentThreadId(), hwnd, (int)window->visible.left, (int)window->visible.top,
                         (unsigned long long)ps5_now_us() );
        }''','Window move count.')
# W063: a guest ended from another thread (TerminateThread: a console program when its
# console window closes, conhost when its last program exits) has its windows destroyed
# by the server, but no thread of its own runs the driver's DestroyWindow, so the
# compositor kept drawing them (W062: the console window stayed after "exit"). Input
# pulls check, at most every 200 ms, that each window still exists, and drop the others.
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_ProcessEvents( DWORD mask )''','''static void purge_dead_windows(void)
{
    static unsigned long long last;
    unsigned long long now = ps5_now_us();
    RECT gone[PS5_MAX_WINDOWS];
    UINT i, count = 0;

    if (now - last < 200000) return;
    last = now;
    pthread_mutex_lock( &screen_lock );
    for (i = 0; i < window_count; i++)
    {
        if (is_window( windows[i].hwnd )) continue;
        fprintf( stderr, "PWBOOT window_gone hwnd=%p\\n", windows[i].hwnd );
        if (windows[i].shown) gone[count++] = windows[i].visible;
        free( windows[i].pixels );
        memmove( &windows[i], &windows[i + 1], (window_count - i - 1) * sizeof(*windows) );
        window_count--;
        i--;
    }
    for (i = 0; i < count; i++) compose_rect( &gone[i] );
    if (count) present_screen();
    pthread_mutex_unlock( &screen_lock );
}

static BOOL ps5_ProcessEvents( DWORD mask )''','Drop windows destroyed without a DestroyWindow call.')
revise('dlls/win32u/ps5drv.c','''    if (!next_input) return FALSE;
    if (!hwnd && (hwnd = last_shown_window()))''','''    if (!next_input) return FALSE;
    purge_dead_windows();
    if (!hwnd && (hwnd = last_shown_window()))''','Check for dead windows on input pulls.')
# W062 diagnosis: in W061 input reaches Wine every 17 ms, but a dragged window moves once
# a second. Time the move loop itself: every message it gets, and each SetWindowPos.
revise('dlls/win32u/defwnd.c','''        if (!NtUserGetMessage( &msg, 0, 0, 0 )) break;''','''        if (!NtUserGetMessage( &msg, 0, 0, 0 )) break;
#ifdef __ORBIS__
        {
            static UINT loop_messages;
            struct timespec ts;
            clock_gettime( CLOCK_MONOTONIC_RAW, &ts );
            if (++loop_messages <= 200)
                fprintf( stderr, "PWBOOT move_loop n=%u msg=%04x pt=%d,%d t_us=%llu\\n", loop_messages, msg.message,
                         (int)msg.pt.x, (int)msg.pt.y, (unsigned long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000 );
        }
#endif''','Move loop message trace.')
revise('dlls/win32u/defwnd.c','''                    NtUserSetWindowPos( hwnd, 0, rect.left, rect.top,
                                        rect.right - rect.left, rect.bottom - rect.top,
                                        hittest == HTCAPTION ? SWP_NOSIZE : 0 );''','''#ifdef __ORBIS__
                    struct timespec before, after;
                    static UINT moves;
                    clock_gettime( CLOCK_MONOTONIC_RAW, &before );
#endif
                    NtUserSetWindowPos( hwnd, 0, rect.left, rect.top,
                                        rect.right - rect.left, rect.bottom - rect.top,
                                        hittest == HTCAPTION ? SWP_NOSIZE : 0 );
#ifdef __ORBIS__
                    clock_gettime( CLOCK_MONOTONIC_RAW, &after );
                    if (++moves <= 100)
                        fprintf( stderr, "PWBOOT move_loop_setpos n=%u took_us=%lld\\n", moves,
                                 (long long)(after.tv_sec - before.tv_sec) * 1000000 + (after.tv_nsec - before.tv_nsec) / 1000 );
#endif''','SetWindowPos timing in the move loop.')
# (W061's input_pull log was removed in W151: it fell on the first Start menu opening.)
# W057 diagnosis: the drag moves the window about twice a second. Time each flush (copy
# into the window's content, compose, present) and report every 100.
revise('dlls/win32u/ps5drv.c','''/* screen_lock held: a resized window keeps what still fits until it repaints */''','''static unsigned long long ps5_now_us(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC_RAW, &ts );
    return ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
}

/* screen_lock held: a resized window keeps what still fits until it repaints */''','Monotonic microseconds.')
revise('dlls/win32u/ps5drv.c','''        if (window->pixels && intersect_rect( &target, &target, &area ))
        {''','''        if (window->pixels && intersect_rect( &target, &target, &area ))
        {
            static unsigned long long flush_us, flush_max, flush_pixels, flush_start;
            static UINT flushes;
            unsigned long long start = ps5_now_us(), spent;''','Flush timing start.')
revise('dlls/win32u/ps5drv.c','''            OffsetRect( &target, window->visible.left, window->visible.top );
            compose_rect( &target );
            present_screen();''','''            OffsetRect( &target, window->visible.left, window->visible.top );
            compose_rect( &target );
            present_screen();
            spent = ps5_now_us() - start;
            if (!flushes) flush_start = start;
            flushes++;
            flush_us += spent;
            if (spent > flush_max) flush_max = spent;
            flush_pixels += (unsigned long long)(target.right - target.left) * (target.bottom - target.top);
            if (!(flushes % 100))
            {
                extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */
                if (pw_trace_enabled()) fprintf( stderr, "PWBOOT flush_stats n=%u avg_us=%llu max_us=%llu avg_px=%llu over_ms=%llu\\n", flushes,
                         flush_us / 100, flush_max, flush_pixels / 100, (start - flush_start) / 1000 );
                flush_us = flush_max = flush_pixels = 0;
                flush_start = start;
            }''','Flush timing report.')
# W065: win32u accumulates mouse motion per thread (accum_mouse_motion) and sends it
# only when the target window changes or a button or wheel input arrives. In a drag
# the window under the pointer stays the same, so W064 showed every held move kept
# back and the move loop got the first WM_MOUSEMOVE only with the release. Pointer
# moves are sent at once, one per mouse sample.
revise('dlls/win32u/ps5drv.c','''            send_mouse( window_at( cursor.x, cursor.y ), MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, cursor.x, cursor.y );
            {
                static UINT pointer_moves;''','''            send_mouse( window_at( cursor.x, cursor.y ),
                        MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE_NOCOALESCE, cursor.x, cursor.y );
            {
                static UINT pointer_moves;''','Pointer moves are not accumulated.')
# W071 (H2): Mesa's RADV on GNM is linked into the same ELF (W070); win32u takes its
# entry points from there instead of dlopen("libvulkan.so.1"). The handle win32u keeps
# only says that Vulkan is present. pw_vk_get_instance_proc_addr (native/wine_vk_runtime.c)
# also answers vkGetDeviceProcAddr, which RADV's ICD lookup does not.
revise('dlls/win32u/vulkan.c','''#ifdef SONAME_LIBVULKAN
    vulkan_handle = dlopen( SONAME_LIBVULKAN, RTLD_NOW );
    if (!vulkan_handle) ERR( "Failed to load %s\\n", SONAME_LIBVULKAN );
#else
    ERR( "Wine was built without Vulkan support.\\n" );
#endif
    if (!vulkan_handle) return;

#define LOAD_FUNCPTR( f )                                                                          \\
    if (!(p_##f = dlsym( vulkan_handle, #f )))                                                     \\
    {                                                                                              \\
        ERR( "Failed to find " #f "\\n" );                                                          \\
        dlclose( vulkan_handle );                                                                  \\
        vulkan_handle = NULL;                                                                      \\
        return;                                                                                    \\
    }

    LOAD_FUNCPTR( vkGetDeviceProcAddr );
    LOAD_FUNCPTR( vkGetInstanceProcAddr );
#undef LOAD_FUNCPTR
''','''#ifdef __ORBIS__
    {
        /* set by the hardware launcher (native/wine_hardware.c); the Wine-only links
         * (tools/link-wine-boot.py) have no RADV and leave it NULL: no Vulkan */
        extern PFN_vkGetInstanceProcAddr pw_vk_instance_proc_addr;
        static char linked_radv;
        if (!pw_vk_instance_proc_addr)
        {
            ERR( "PWVK no RADV linked into this ELF\\n" );
            return;
        }
        p_vkGetInstanceProcAddr = pw_vk_instance_proc_addr;
        p_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)pw_vk_instance_proc_addr( NULL, "vkGetDeviceProcAddr" );
        vulkan_handle = &linked_radv;
        ERR( "PWVK win32u uses the linked RADV: vkGetDeviceProcAddr %p\\n", p_vkGetDeviceProcAddr );
    }
#else
#ifdef SONAME_LIBVULKAN
    vulkan_handle = dlopen( SONAME_LIBVULKAN, RTLD_NOW );
    if (!vulkan_handle) ERR( "Failed to load %s\\n", SONAME_LIBVULKAN );
#else
    ERR( "Wine was built without Vulkan support.\\n" );
#endif
    if (!vulkan_handle) return;

#define LOAD_FUNCPTR( f )                                                                          \\
    if (!(p_##f = dlsym( vulkan_handle, #f )))                                                     \\
    {                                                                                              \\
        ERR( "Failed to find " #f "\\n" );                                                          \\
        dlclose( vulkan_handle );                                                                  \\
        vulkan_handle = NULL;                                                                      \\
        return;                                                                                    \\
    }

    LOAD_FUNCPTR( vkGetDeviceProcAddr );
    LOAD_FUNCPTR( vkGetInstanceProcAddr );
#undef LOAD_FUNCPTR
#endif
''','Vulkan comes from the RADV linked into the ELF.')
# W072 (H3): swapchains are Mesa's headless ones (the user driver has no VulkanInit, so
# win32u's null driver makes VK_EXT_headless_surface surfaces). On the PS4 Mesa leaves each
# presented image in a buffer the CPU reads (tools/vk-h0/patch-mesa-wsi.py) and records it
# (native/wine_vk_runtime.c); after the host present, the image is drawn into the
# swapchain's window with GDI, scaled to its client area, and the compositor shows it.
revise('dlls/win32u/vulkan.c','''static VkResult win32u_vkQueuePresentKHR( VkQueue client_queue, const VkPresentInfoKHR *client_present_info )
{''','''#ifdef __ORBIS__
/* platform/ps4/pw_wine_unixlibs.c; set when RADV is linked */
extern int (*pw_vk_last_frame)( const void *swapchain, const void **pixels, UINT *pitch, UINT *width,
                                UINT *height, int *format );
/* ps5drv.c (W152) */
extern BOOL ps5_vulkan_frame( HWND hwnd, UINT64 swapchain, const void *pixels, UINT pitch, UINT width, UINT height,
                              BOOL rgba, const RECT *client );
/* W242: platform/ps4/pw_wine_sink_ps4.c; the overlay counts MangoHud only for the window in front */
extern void pw_wine_vk_window_presented( unsigned long long hwnd );

static void pw_vk_show_frame( HWND hwnd, VkSwapchainKHR host_swapchain )
{
    static UINT shown;
    static LONGLONG draw_ticks, draw_count;  /* W074: time of the GDI copy */
    LARGE_INTEGER start, end, frequency;
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER)}};
    UINT pitch, width, height, i;
    const void *pixels;
    void *converted = NULL;
    int format, drawn = 0;
    RECT rect;
    HDC hdc;

    if (!pw_vk_last_frame || !pw_vk_last_frame( (const void *)(UINT_PTR)host_swapchain, &pixels, &pitch, &width,
                                                &height, &format ))
        return;
    pw_wine_vk_window_presented( (unsigned long long)(UINT_PTR)hwnd );  /* W242 */
    NtQueryPerformanceCounter( &start, &frequency );
    /* W152: while the GPU stacks the windows the image is a layer over the client area, read where
     * the WSI left it: no conversion, no GDI copy, no CPU composition */
    if (get_client_rect( hwnd, &rect, get_dpi_for_window( hwnd ) ))
    {
        RECT client = rect;
        map_window_points( hwnd, 0, (POINT *)&client, 2, get_dpi_for_window( hwnd ) );
        if (ps5_vulkan_frame( hwnd, (UINT64)(UINT_PTR)host_swapchain, pixels, pitch, width, height,
                              format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB, &client ))
        {
            NtQueryPerformanceCounter( &end, NULL );
            draw_ticks += end.QuadPart - start.QuadPart;
            draw_count++;
            if (++shown <= 5 || !(shown % 60))
            {
                extern int pw_trace_enabled( void );  /* alpha-1: the first 5 always, then every 60th with traces */
                if (shown <= 5 || pw_trace_enabled())
                ERR( "PWVK show_frame n=%u hwnd=%p %ux%u pitch=%u format=%d client=%s path=gpu_layer us=%lld\\n", shown, hwnd,
                     width, height, pitch, format, wine_dbgstr_rect( &client ),
                     frequency.QuadPart ? draw_ticks * 1000000 / frequency.QuadPart / draw_count : -1 );
                draw_ticks = draw_count = 0;
            }
            return;
        }
    }
    if (format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB)
    {
        /* GDI takes BGRA */
        const UINT *src = pixels;
        UINT *dst;
        if (!(converted = malloc( (size_t)pitch * height ))) return;
        dst = converted;
        for (i = 0; i < pitch / 4 * height; i++)
            dst[i] = (src[i] & 0xff00ff00) | ((src[i] & 0xff) << 16) | ((src[i] >> 16) & 0xff);
        pixels = converted;
    }
    info.bmiHeader.biWidth = pitch / 4;
    info.bmiHeader.biHeight = -(int)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (get_client_rect( hwnd, &rect, get_dpi_for_window( hwnd ) ) &&
        (hdc = NtUserGetDCEx( hwnd, 0, DCX_CACHE | DCX_USESTYLE )))
    {
        drawn = NtGdiStretchDIBitsInternal( hdc, 0, 0, rect.right - rect.left, rect.bottom - rect.top, 0, 0, width, height,
                                            pixels, &info, DIB_RGB_COLORS, SRCCOPY, sizeof(info), pitch * height, NULL );
        NtUserReleaseDC( hwnd, hdc );
    }
    NtQueryPerformanceCounter( &end, NULL );
    draw_ticks += end.QuadPart - start.QuadPart;
    draw_count++;
    if (++shown <= 5 || !(shown % 60))
    {
        extern int pw_trace_enabled( void );  /* alpha-1: the first 5 always, then every 60th with traces */
        if (shown <= 5 || pw_trace_enabled())
        ERR( "PWVK show_frame n=%u hwnd=%p %ux%u pitch=%u format=%d client=%s drawn=%d gdi_us=%lld\\n", shown, hwnd,
             width, height, pitch, format, wine_dbgstr_rect( &rect ), drawn,
             frequency.QuadPart ? draw_ticks * 1000000 / frequency.QuadPart / draw_count : -1 );
        draw_ticks = draw_count = 0;
    }
    free( converted );
}
#endif

static VkResult win32u_vkQueuePresentKHR( VkQueue client_queue, const VkPresentInfoKHR *client_present_info )
{''','Show presented Vulkan images in their windows.')
revise('dlls/win32u/vulkan.c','''        RECT client_rect;

        client_surface_present( surface->client );
''','''        RECT client_rect;

#ifdef __ORBIS__
        if (swapchain_res >= VK_SUCCESS) pw_vk_show_frame( surface->hwnd, swapchains[i] );
#endif
        client_surface_present( surface->client );
''','Each present shows its image.')
# W152: a swapchain's last image may be a GPU layer (ps5drv.c ps5_vulkan_frame); it stops being one
# before the host swapchain, and with it the image's memory, goes away.
revise('dlls/win32u/vulkan.c','''    device->p_vkDestroySwapchainKHR( device->host.device, swapchain->obj.host.swapchain, NULL );''','''#ifdef __ORBIS__
    extern void ps5_vulkan_forget( HWND hwnd, UINT64 swapchain );  /* ps5drv.c */
    ps5_vulkan_forget( swapchain->surface->hwnd, (UINT64)(UINT_PTR)swapchain->obj.host.swapchain );
#endif
    device->p_vkDestroySwapchainKHR( device->host.device, swapchain->obj.host.swapchain, NULL );''',
       'The swapchain image stops being a GPU layer before it is freed.')
# W223: the present-scaling struct of a swapchain whose size differs from its window goes in front
# of the client's pNext chain instead of replacing it. DXVK's d3d8/d3d9 chain
# VkImageFormatListCreateInfo with VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR; without the list RADV
# read address 0 in wsi_configure_image (W221, GTA Vice City's 640x480 swapchain).
revise('dlls/win32u/vulkan.c','''        create_info_host.pNext = &scaling;''','''        scaling.pNext = create_info_host.pNext;
        create_info_host.pNext = &scaling;''',
       'Present scaling extends the client pNext chain.')
# The format, colour space and flags each program creates its swapchain with. A native-Vulkan Unity
# game (PEAK, -force-vulkan) that found no sRGB surface format asked for VK_FORMAT_UNDEFINED and the
# presenter dropped every image (PWPIXELS rejected format=0); tools/vk-h0/patch-mesa-wsi.py now offers
# the _SRGB formats. One line per swapchain, so it is logged without traces.
revise('dlls/win32u/vulkan.c','''    if (surface) create_info_host.surface = surface->obj.host.surface;''','''#ifdef __ORBIS__
    ERR( "PWVK create_swapchain hwnd=%p %ux%u format=%d colorspace=%d flags=%#x images=%u\\n", surface ? surface->hwnd : NULL,
         create_info->imageExtent.width, create_info->imageExtent.height, create_info->imageFormat,
         create_info->imageColorSpace, create_info->flags, create_info->minImageCount );
#endif
    if (surface) create_info_host.surface = surface->obj.host.surface;''',
       'Log the format each swapchain is created with.')
# W154: while a window is dragged its program presents nothing new (the move loop runs in its
# thread), and in W153 its last Vulkan image stayed where it was presented while the frame moved
# and showed the window's white client. The image follows the client area (new_rects->client,
# screen coordinates like visible) on every move or resize, scaled until the next present.
revise('dlls/win32u/ps5drv.c','''        window->visible = new_rects->visible;
        window->shown = shown;
        if (was_shown && (!shown''','''        window->visible = new_rects->visible;
        window->shown = shown;
        window->client = new_rects->client;
        if (window->vk_pixels) window->vk_rect = fit_image( &window->client, window->vk_width, window->vk_height );
        if (was_shown && (!shown''','The Vulkan image moves with its window.')
# FreeType belongs to the same Orbis ELF; use real linked functions, not dlopen.
ft=json.loads((ROOT/'build/freetype-ps4/manifest.json').read_text())
if sha(ROOT/ft['library'])!=ft['sha256']:raise SystemExit('FreeType library changed')
manifest['freetype']=ft
# W118: win32u's own Vulkan instance is a 1.0 instance (only the KHR entry points of
# VK_KHR_get_physical_device_properties2 resolve). The WoW64-only placed-map branch called
# the core vkGetPhysicalDeviceProperties2 through the instance, a NULL pointer there: the
# first PE32 GUI program (W116/W117) jumped to address 0 right after Vulkan initialised.
revise('dlls/win32u/vulkan.c','''            instance->p_vkGetPhysicalDeviceProperties2( host_physical_device, &props );''',
       '''            instance->p_vkGetPhysicalDeviceProperties2KHR( host_physical_device, &props );''',
       'WoW64 placed-map query through the KHR entry point the 1.0 instance resolves.')
# W169: freeing a placed mapping (32-bit programs). RADV's placed map is a second, CPU-only mapping
# of the buffer's direct memory at Wine's reserved address (tools/vk-h0/patch-mesa-placed.py), and
# its unmap leaves that alias for Wine to release. Wine's MEM_RELEASE then maps its reservation
# over it again; if that does not replace the direct-memory alias, or the release of the direct
# memory left a hole there, Wine's view of the range is wrong. W167/W168: at the end of a
# SuperMarioKart race (when the game frees its resources) the 32-bit heap committed a large block
# there (heap_allocate_large) and faulted writing its header. The alias is unmapped here first, so
# Wine releases a range that holds nothing.
revise('dlls/win32u/vulkan.c','''    if (memory->vm_map)
    {
        SIZE_T alloc_size = 0;
        NtFreeVirtualMemory( GetCurrentProcess(), &memory->vm_map, &alloc_size, MEM_RELEASE );
    }''','''    if (memory->vm_map)
    {
        SIZE_T alloc_size = 0;
#ifdef __ORBIS__
        if (physical_device->map_placed_align)
        {
            extern int munmap( void *addr, size_t length );
            extern int *__error( void );  /* errno, which this file's includes do not declare */
            size_t length = (memory->size + 0x3fff) & ~(size_t)0x3fff;  /* the PS4's 16 KiB map unit */
            if (munmap( memory->vm_map, length ))
                ERR( "PWVK placed unmap of %p (%#zx bytes) failed, errno %d\\n", memory->vm_map, length, *__error() );
        }
#endif
        NtFreeVirtualMemory( GetCurrentProcess(), &memory->vm_map, &alloc_size, MEM_RELEASE );
    }''','Unmap the placed alias before Wine releases its reservation.')
# W125: RADV advertises VK_KHR_present_id/present_wait (and their 2 versions), but the headless
# WSI that the console's presentation uses (tools/vk-h0/patch-mesa-wsi.py) implements no wait:
# DXVK's presenter called vkWaitForPresentKHR and jumped to address 0 (W124, status 3 after its
# first frame). They are not offered to Windows programs; DXVK then paces without them.
revise('dlls/win32u/vulkan.c','''    extensions.has_VK_KHR_win32_keyed_mutex = extensions.has_VK_KHR_timeline_semaphore &&''',
       '''    extensions.has_VK_KHR_present_id = extensions.has_VK_KHR_present_id2 = 0;
    extensions.has_VK_KHR_present_wait = extensions.has_VK_KHR_present_wait2 = 0;
    extensions.has_VK_KHR_win32_keyed_mutex = extensions.has_VK_KHR_timeline_semaphore &&''',
       'Hide present id/wait: the headless WSI has no wait for present.')
# W189: Win32 sharing of Vulkan memory and semaphores. win32u implements an exported allocation
# through the driver's OPAQUE_FD export (vkGetMemoryFdKHR), and the console's RADV winsys has no
# dma-buf export (ac_ps4_drm.c ac_drm_bo_export returns -ENOSYS). Every shared allocation then
# failed as VK_ERROR_OUT_OF_HOST_MEMORY: W183, DXVK D3D11 in a 64-bit title, "DxvkMemoryAllocator:
# Memory allocation failed Size 4096" with empty heaps. 32-bit titles run wined3d, which does not
# use these. Without them, DXVK refuses shared resources with an error code instead of failing a
# plain allocation.
revise('dlls/win32u/vulkan.c','''    /* filter out unsupported client device extensions */''',
       '''#ifdef __ORBIS__
    extensions.has_VK_KHR_external_memory_win32 = 0;
    extensions.has_VK_KHR_external_semaphore_win32 = 0;
    extensions.has_VK_KHR_win32_keyed_mutex = 0;
#endif
    /* filter out unsupported client device extensions */''',
       'No Win32 memory/semaphore sharing: the PS4 winsys cannot export an fd.')
revise('dlls/win32u/freetype.c','#include "config.h"',
       '#include "config.h"\n#ifdef __ORBIS__\n#define HAVE_FT2BUILD_H 1\n#define SONAME_LIBFREETYPE "static-orbis-freetype"\n#endif',
       'Enable the real FreeType backend only in the Orbis overlay.')
revise('dlls/win32u/freetype.c','    ft_handle = dlopen(SONAME_LIBFREETYPE, RTLD_NOW);',
       '    ft_handle = &library;', 'Static library lifetime equals runtime lifetime.')
revise('dlls/win32u/freetype.c',
       '#define LOAD_FUNCPTR(f) if((p##f = dlsym(ft_handle, #f)) == NULL){WARN("Can\'t find symbol %s\\n", #f); goto sym_not_found;}',
       '#define LOAD_FUNCPTR(f) do { p##f = f; if (!p##f) goto sym_not_found; } while (0);',
       'Resolve every required function at link time; keep initialization failures real.')
revise('dlls/win32u/ps5drv.c','''            input.ki.wScan = NtUserMapVirtualKeyEx( event.code, MAPVK_VK_TO_VSC, NtUserGetKeyboardLayout( 0 ));
            input.ki.dwFlags = event.down ? 0 : KEYEVENTF_KEYUP;
''','''            input.ki.wScan = NtUserMapVirtualKeyEx( event.code, MAPVK_VK_TO_VSC, NtUserGetKeyboardLayout( 0 ));
            input.ki.dwFlags = event.down ? 0 : KEYEVENTF_KEYUP;
            switch (event.code)
            {
            case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN: case VK_INSERT: case VK_DELETE:
            case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: case VK_RCONTROL: case VK_RMENU:
            case VK_DIVIDE: case VK_LWIN: case VK_RWIN: case VK_APPS:
                input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
                break;
            }
''','''Keys that a PC keyboard sends with an E0 prefix go as extended keys: DirectInput tells
DIK_RIGHT from DIK_NUMPAD6 by that flag. They are listed by virtual key because the layout
maps VK_RIGHT back to the numpad scan code 0x4d first, without E0, also with
MAPVK_VK_TO_VSC_EX (W141).''')
revise('dlls/win32u/ps5drv.c','''    if (!(screen = calloc( (size_t)screen_width * screen_height, sizeof(*screen) )))
''','''#ifdef __ORBIS__
    {
        extern void *pw_wine_screen_memory( unsigned int width, unsigned int height );
        screen = pw_wine_screen_memory( screen_width, screen_height );
    }
#endif
    if (!screen && !(screen = calloc( (size_t)screen_width * screen_height, sizeof(*screen) )))
''','''The desktop comes from the sink when it has GPU-readable memory for it (W142: the GPU
reads it to draw the output), else from calloc.''')
# W144 (phase 6, step 2): the GPU stacks the windows.
revise('dlls/win32u/ps5drv.c','''static UINT32 *background;  /* screen-sized wallpaper, or NULL for black */
''','''static UINT32 *background;  /* screen-sized wallpaper, or NULL for black */
/* W144: while the sink draws through the GPU, window contents and the wallpaper live in memory
 * the GPU reads and every present hands it the stack (bottom first); compose_rect and the
 * screen buffer are then left alone, and come back when the GPU path fails. The layout of
 * struct pw_wine_layer in platform/ps4/pw_wine_sink_ps4.c. */
struct ps5_layer
{
    const UINT32 *pixels;
    INT left, top, right, bottom;   /* screen coordinates */
    UINT stride;                    /* in pixels */
    UINT flags;                     /* W152: PS5_LAYER_IMAGE, PS5_LAYER_RGBA */
    UINT source_width, source_height;   /* scaled to the rect */
};
#define PS5_LAYER_IMAGE 1   /* a Vulkan image outside the pool, by address */
#define PS5_LAYER_RGBA 2    /* its words are R,G,B,A */
static BOOL gpu_layers;
static BOOL gpu_images;     /* W152: Vulkan frames are GPU layers */
extern int pw_wine_layers( void );
extern int pw_wine_layer_images( void );
extern void *pw_wine_layer_alloc( size_t bytes );
extern int pw_wine_layer_free( void *pixels );
extern int pw_wine_present_layers( const struct ps5_layer *layers, unsigned int count,
                                   unsigned int width, unsigned int height );
''','''Declarations for the GPU window stacking (W144).''')
revise('dlls/win32u/ps5drv.c','''    if (!intersect_rect( &clip, &clip, rect )) return;
    width = clip.right - clip.left;
''','''    if (gpu_layers) return;  /* the GPU stacks the windows at present (W144) */
    if (!intersect_rect( &clip, &clip, rect )) return;
    width = clip.right - clip.left;
''','''With the GPU stacking the windows the CPU screen is not composed (W144).''')
revise('dlls/win32u/ps5drv.c','''/* screen_lock held: a resized window keeps what still fits until it repaints */
static void resize_pixels( struct ps5_window *window, INT width, INT height )
{
    UINT32 *pixels = calloc( (size_t)width * height, sizeof(*pixels) );
''','''/* W145: a pixel no flush wrote yet. compose_rect only redraws flushed rects, so a part of a
 * window that never paints (W144: a 3-5 pixel margin around windows and menus) kept what was
 * under it; the GPU draws whole layers and showed those zeroed pixels as a black frame. Window
 * pixels start as this value and the shader (native/hw_sink_gpu/screen.frag) looks through it.
 * GDI writes 32-bit DIB pixels with alpha 0, so painted pixels do not take this value. */
#define PS5_UNPAINTED 0x01ff00ffu

/* screen_lock held: back to composing on the CPU, from a whole screen (W144) */
static void leave_layers( const char *why )
{
    RECT all = {0, 0, screen_width, screen_height};
    UINT i;
    size_t p, count;

    if (!gpu_layers) return;
    gpu_layers = gpu_images = FALSE;
    fprintf( stderr, "PWBOOT gpu_layers_off %s: CPU composition\\n", why );
    /* Vulkan frames go back to GDI from the next present (ps5_vulkan_frame) */
    for (i = 0; i < window_count; i++) windows[i].vk_pixels = NULL;
    for (i = 0; i < window_count; i++)
        for (p = 0, count = (size_t)windows[i].pixels_width * windows[i].pixels_height; windows[i].pixels && p < count; p++)
            if (windows[i].pixels[p] == PS5_UNPAINTED) windows[i].pixels[p] = 0;
    compose_rect( &all );
}

/* screen_lock held: pixels for a window or the wallpaper; GPU-readable and unpainted while the
 * GPU stacks the windows, else zeroed */
static UINT32 *alloc_pixels( size_t count )
{
    UINT32 *pixels;
    size_t i;

    if (gpu_layers)
    {
        if ((pixels = pw_wine_layer_alloc( count * sizeof(*pixels) )))
        {
            for (i = 0; i < count; i++) pixels[i] = PS5_UNPAINTED;
            return pixels;
        }
        leave_layers( "alloc" );
    }
    return calloc( count, sizeof(*pixels) );
}

static void free_pixels( UINT32 *pixels )
{
    if (pixels && !pw_wine_layer_free( pixels )) free( pixels );
}

/* screen_lock held: a resized window keeps what still fits until it repaints */
static void resize_pixels( struct ps5_window *window, INT width, INT height )
{
    UINT32 *pixels = alloc_pixels( (size_t)width * height );
''','''Window pixels come from the GPU pool while the GPU stacks the windows (W144).''')
revise('dlls/win32u/ps5drv.c','''    free( window->pixels );
    window->pixels = pixels;
''','''    free_pixels( window->pixels );
    window->pixels = pixels;
''','''Pool pixels go back to the pool (W144).''')
revise('dlls/win32u/ps5drv.c','''        free( window->pixels );
        memmove( &windows[index]''','''        free_pixels( window->pixels );
        memmove( &windows[index]''','''Pool pixels go back to the pool (W144).''')
revise('dlls/win32u/ps5drv.c','''        free( windows[i].pixels );''','''        free_pixels( windows[i].pixels );''',
       '''Pool pixels go back to the pool (W144).''')
revise('dlls/win32u/ps5drv.c','''/* screen_lock held */
static void present_screen(void)
{
''','''/* screen_lock held */
static void present_screen(void)
{
    if (gpu_layers)
    {
        /* the stack compose_rect draws: each window's content clipped to its visible rect */
        struct ps5_layer layers[2 * PS5_MAX_WINDOWS + 1];
        UINT i, count = 0, view_width = screen_width, view_height = screen_height;
        static int fit = -1;
        static UINT area_width, area_height;

        /* W155: a 32-bit title (WINE_PS5_FIT, native/wine_hardware.c) shows only the area its windows
         * cover, when it starts at the desktop's corner: SuperMarioKart's 800x600 window at 0,0 was
         * drawn 1:1 with a black column to its right, and now fills the screen (the sink keeps the
         * aspect). The pointer stays inside that area. */
        if (fit < 0) fit = getenv( "WINE_PS5_FIT" ) != NULL;
        if (fit)
        {
            RECT area = {0, 0, 0, 0};
            for (i = 0; i < window_count; i++)
                if (windows[i].shown) union_rect( &area, &area, &windows[i].visible );
            /* W156: not for small windows (W155: a 116x27 one at 0,0 filled the screen for a moment) */
            if (!area.left && !area.top && area.right >= 320 && area.bottom >= 200)
            {
                view_width = min( (UINT)area.right, screen_width );
                view_height = min( (UINT)area.bottom, screen_height );
            }
            if (view_width != area_width || view_height != area_height)
            {
                extern int pw_wine_pointer_area( unsigned int width, unsigned int height );  /* the sink */
                int bounded;
                area_width = view_width;
                area_height = view_height;
                bounded = pw_wine_pointer_area( view_width, view_height );
                fprintf( stderr, "PWBOOT fit_view %ux%u pointer=%d\\n", view_width, view_height, bounded );
            }
        }
        if (background)
            layers[count++] = (struct ps5_layer){background, 0, 0, screen_width, screen_height, screen_width,
                                                 0, screen_width, screen_height};
        for (i = 0; i < window_count; i++)
        {
            const struct ps5_window *window = &windows[i];
            INT right = min( window->visible.right, window->visible.left + window->pixels_width );
            INT bottom = min( window->visible.bottom, window->visible.top + window->pixels_height );

            if (!window->shown) continue;
            if (window->pixels)
                layers[count++] = (struct ps5_layer){window->pixels, window->visible.left, window->visible.top,
                    right, bottom, window->pixels_width, 0, right - window->visible.left, bottom - window->visible.top};
            /* W152: its Vulkan frame over the client area, right above the window */
            if (window->vk_pixels)
                layers[count++] = (struct ps5_layer){window->vk_pixels, window->vk_rect.left, window->vk_rect.top,
                    window->vk_rect.right, window->vk_rect.bottom, window->vk_stride, PS5_LAYER_IMAGE | window->vk_flags,
                    window->vk_width, window->vk_height};
        }
        /* the sink takes 65 layers (pw_wine_sink_ps4.c MAX_LAYERS) */
        if (count <= 65 && !pw_wine_present_layers( layers, count, view_width, view_height )) return;
        leave_layers( "present" );
    }
''','''Present the window stack to the GPU when it draws it (W144).''')
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_surface_flush( struct window_surface *surface, const RECT *rect, const RECT *dirty,
''','''/* W152: a Vulkan swapchain of hwnd presented the image at pixels (left by Mesa's headless WSI
 * where the GPU reads it, vulkan.c pw_vk_show_frame); client is the window's client area in
 * screen coordinates. While the GPU stacks the windows the image becomes a layer over that area
 * and the frame is presented; FALSE when it is not taken, and vulkan.c draws it with GDI. */
/* W156: where a width x height image goes in a client area: as large as fits, keeping its
 * proportions, centred. A game that sets an emulated 800x600 mode has a client area covering
 * the screen and an 800x600 image (W155: drawn in the corner, as the program's coordinates
 * say); a window's own image fills its client area. */
static RECT fit_image( const RECT *client, UINT width, UINT height )
{
    RECT rect = *client;
    INT w = client->right - client->left, h = client->bottom - client->top;

    if (w <= 0 || h <= 0 || !width || !height) return rect;
    if ((LONGLONG)w * height > (LONGLONG)h * width)
    {
        INT fitted = (INT)((LONGLONG)h * width / height);
        rect.left += (w - fitted) / 2;
        rect.right = rect.left + fitted;
    }
    else
    {
        INT fitted = (INT)((LONGLONG)w * height / width);
        rect.top += (h - fitted) / 2;
        rect.bottom = rect.top + fitted;
    }
    return rect;
}

BOOL ps5_vulkan_frame( HWND hwnd, UINT64 swapchain, const void *pixels, UINT pitch, UINT width, UINT height,
                       BOOL rgba, const RECT *client )
{
    struct ps5_window *window;
    BOOL taken = FALSE, child = FALSE;

    if (!pixels || pitch % 4 || !width || !height) return FALSE;
    pthread_mutex_lock( &screen_lock );
    /* W229: the image of a child window (quartz's video window in its game window, W227) is a
     * layer of its top-level window, over the child's area */
    if (gpu_images && !(window = find_window( hwnd )) &&
        (window = find_window( NtUserGetAncestor( hwnd, GA_ROOT ) )))
        child = TRUE;
    if (gpu_images && window)
    {
        window->vk_pixels = pixels;
        window->vk_stride = pitch / 4;
        window->vk_width = width;
        window->vk_height = height;
        window->vk_flags = rgba ? PS5_LAYER_RGBA : 0;
        /* W156: the client area ps5drv knows is in screen coordinates; the one vulkan.c passes is in
         * the program's, which differ under an emulated display mode */
        window->vk_rect = fit_image( child || IsRectEmpty( &window->client ) ? client : &window->client, width, height );
        window->vk_swapchain = swapchain;
        present_screen();
        taken = gpu_images;   /* present_screen leaves the GPU path when the sink fails */
    }
    pthread_mutex_unlock( &screen_lock );
    return taken;
}

/* W152: the swapchain is about to be destroyed (and Mesa to free its images): its last image
 * stops being a layer before that */
void ps5_vulkan_forget( HWND hwnd, UINT64 swapchain )
{
    struct ps5_window *window;

    pthread_mutex_lock( &screen_lock );
    /* W229: a child's image is on its top-level window (ps5_vulkan_frame) */
    if (!(window = find_window( hwnd ))) window = find_window( NtUserGetAncestor( hwnd, GA_ROOT ) );
    if (window && window->vk_pixels && window->vk_swapchain == swapchain)
    {
        window->vk_pixels = NULL;
        present_screen();
    }
    pthread_mutex_unlock( &screen_lock );
}

/* screen_lock held. W146: the window's shape (its region, colour key or alpha, as Wine passes
 * it to every flush: 1 bit per surface pixel, set where the window shows) as transparency:
 * pixels outside it show the layer below, as on Windows. Only while the GPU stacks the
 * windows; compose_rect has always ignored the shape. */
static void apply_shape( struct ps5_window *window, const RECT *rect, const RECT *target,
                         const BITMAPINFO *shape_info, const void *shape_bits )
{
    INT width = shape_info->bmiHeader.biWidth, height = abs( shape_info->bmiHeader.biHeight ), x, y, sx, sy;
    UINT stride = height ? shape_info->bmiHeader.biSizeImage / height : 0;
    const BYTE *bits;

    for (y = target->top; y < target->bottom; y++)
    {
        if ((sy = y - rect->top) < 0 || sy >= height) continue;
        bits = (const BYTE *)shape_bits + (size_t)(shape_info->bmiHeader.biHeight > 0 ? height - 1 - sy : sy) * stride;
        for (x = target->left; x < target->right; x++)
        {
            if ((sx = x - rect->left) < 0 || sx >= width) continue;
            if (!(bits[sx / 8] & (0x80 >> (sx & 7)))) window->pixels[y * window->pixels_width + x] = PS5_UNPAINTED;
        }
    }
}

static BOOL ps5_surface_flush( struct window_surface *surface, const RECT *rect, const RECT *dirty,
''','''Window shapes become transparency on the GPU path (W146).''')
revise('dlls/win32u/ps5drv.c','''                        (target.right - target.left) * 4 );
            OffsetRect( &target, window->visible.left, window->visible.top );''','''                        (target.right - target.left) * 4 );
            if (shape_bits && gpu_layers) apply_shape( window, rect, &target, shape_info, shape_bits );
            OffsetRect( &target, window->visible.left, window->visible.top );''','''Shape applied per flush (W146).''')
revise('dlls/win32u/ps5drv.c','''        !(background = malloc( (size_t)screen_width * screen_height * 4 )))''',
       '''        !(background = alloc_pixels( (size_t)screen_width * screen_height )))''',
       '''The wallpaper is a GPU layer too (W144).''')
revise('dlls/win32u/ps5drv.c','''    load_background( getenv( "WINE_PS5_WALLPAPER" ));
''','''    gpu_layers = pw_wine_layers() != 0;
    gpu_images = gpu_layers && pw_wine_layer_images() != 0;
    fprintf( stderr, "PWBOOT gpu_layers=%d gpu_images=%d\\n", gpu_layers, gpu_images );
    load_background( getenv( "WINE_PS5_WALLPAPER" ));
''','''The GPU stacks the windows when the sink draws through it (W144).''')
# Wnnn (W192, W195: Pale Moon as a guest, then the desktop stopped): who holds win32u's USER lock
# or ps5drv's screen lock when another thread waits for it more than 5 s. The wait goes on as before.
revise('dlls/win32u/sysparams.c','''#include <pthread.h>
#include <assert.h>''','''#include <pthread.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>  /* #215: overlay.ini (SPI_GETSNAPTODEFBUTTON) */
#include <time.h>''','Lock wait reports (Wnnn); stdio for Snap To (#215).')
revise('dlls/win32u/sysparams.c','''void user_lock(void)
{
    pthread_mutex_lock( &user_mutex );''','''/* OrbisDesk Wnnn: a wait longer than 5 s is reported with the owner's thread id (0 when it
 * records none), and again when it ends; the wait itself has no time limit */
void pw_lock_wait( pthread_mutex_t *mutex, const char *name, const volatile unsigned int *owner )
{
    static int unsupported;
    struct timespec deadline;
    unsigned int waited = 0;
    int rc;

    if (!pthread_mutex_trylock( mutex )) return;
    if (unsupported)
    {
        pthread_mutex_lock( mutex );
        return;
    }
    clock_gettime( CLOCK_REALTIME, &deadline );
    for (;;)
    {
        deadline.tv_sec += 5;
        if ((rc = pthread_mutex_timedlock( mutex, &deadline )) != ETIMEDOUT) break;
        waited += 5;
        if (waited <= 20 || !(waited % 30))
            ERR( "PWLOCK wait lock=%s tid=%04x owner=%04x waited_s=%u\\n", name,
                 (unsigned int)GetCurrentThreadId(), *owner, waited );
    }
    if (rc)
    {
        unsupported = 1;
        ERR( "PWLOCK timedlock lock=%s rc=%d: lock waits are no longer reported\\n", name, rc );
        pthread_mutex_lock( mutex );
    }
    else if (waited)
        ERR( "PWLOCK got lock=%s tid=%04x after_s=%u\\n", name, (unsigned int)GetCurrentThreadId(), waited );
}

void user_lock(void)
{
    pw_lock_wait( &user_mutex, "user", &user_lock_thread );''','USER lock waits are reported (Wnnn).')
target=overlay/'dlls/win32u/ps5drv.c';text=target.read_text()
LOCK,UNLOCK='pthread_mutex_lock( &screen_lock );','pthread_mutex_unlock( &screen_lock );'
if not text.count(LOCK) or not text.count(UNLOCK):raise SystemExit('ps5drv.c: screen_lock calls not found')
target.write_text(text.replace(LOCK,'screen_lock_enter();').replace(UNLOCK,'screen_lock_leave();'))
manifest['revisions'].append({'path':'dlls/win32u/ps5drv.c','why':'Every screen_lock call records its owner (Wnnn).'})
revise('dlls/win32u/ps5drv.c','''static pthread_mutex_t screen_lock = PTHREAD_MUTEX_INITIALIZER;
''','''static pthread_mutex_t screen_lock = PTHREAD_MUTEX_INITIALIZER;
/* OrbisDesk Wnnn: the screen lock records its owner; a wait longer than 5 s is reported
 * (pw_lock_wait, sysparams.c) */
static volatile unsigned int screen_lock_thread;
extern void pw_lock_wait( pthread_mutex_t *mutex, const char *name, const volatile unsigned int *owner );

static void screen_lock_enter(void)
{
    pw_lock_wait( &screen_lock, "ps5_screen", &screen_lock_thread );
    screen_lock_thread = GetCurrentThreadId();
}

static void screen_lock_leave(void)
{
    screen_lock_thread = 0;
    pthread_mutex_unlock( &screen_lock );
}
''','Screen lock owner (Wnnn).')
# W248 (W246 run-0003.log:100920, VLC playing a DVD: the desktop froze). Thread 0184 (VLC's Direct3D 9
# output, DXVK, its swapchain destroyed through MangoHud: "PWHUD destroy_swapchain downstream begin" at
# 100091 with no end) held ps5_screen in ps5_vulkan_forget and waited for the user lock in
# NtUserGetAncestor (VLC's video is a child window, so find_window( hwnd ) found nothing); thread 013c
# held the user lock and waited for ps5_screen ("PWLOCK wait lock=user tid=0184 owner=013c" and
# "lock=ps5_screen tid=013c owner=0184" every 5 s). Win32u calls the driver without the user lock, but
# a caller may hold it (it is recursive); ps5drv itself took it under screen_lock in three places:
# NtUserGetAncestor in ps5_vulkan_frame and ps5_vulkan_forget, is_window in purge_dead_windows. Now the
# root window is looked up before screen_lock, and is_window is asked outside it: screen_lock is never
# held while the user lock is taken, so the order is always user, then screen.
revise('dlls/win32u/ps5drv.c','''    BOOL taken = FALSE, child = FALSE;

    if (!pixels || pitch % 4 || !width || !height) return FALSE;
    screen_lock_enter();
    /* W229: the image of a child window (quartz's video window in its game window, W227) is a
     * layer of its top-level window, over the child's area */
    if (gpu_images && !(window = find_window( hwnd )) &&
        (window = find_window( NtUserGetAncestor( hwnd, GA_ROOT ) )))
        child = TRUE;''','''    BOOL taken = FALSE, child = FALSE;
    HWND root;

    if (!pixels || pitch % 4 || !width || !height) return FALSE;
    screen_lock_enter();
    /* W229: the image of a child window (quartz's video window in its game window, W227) is a
     * layer of its top-level window, over the child's area. W248: NtUserGetAncestor takes the
     * user lock, so screen_lock is left around it and the window looked for again */
    if (gpu_images && !(window = find_window( hwnd )))
    {
        screen_lock_leave();
        root = NtUserGetAncestor( hwnd, GA_ROOT );
        screen_lock_enter();
        if (gpu_images && !(window = find_window( hwnd )) && root && (window = find_window( root )))
            child = TRUE;
    }''','The root window is looked up outside screen_lock (W248).')
revise('dlls/win32u/ps5drv.c','''    struct ps5_window *window;

    screen_lock_enter();
    /* W229: a child's image is on its top-level window (ps5_vulkan_frame) */
    if (!(window = find_window( hwnd ))) window = find_window( NtUserGetAncestor( hwnd, GA_ROOT ) );''','''    struct ps5_window *window;
    HWND root;

    screen_lock_enter();
    /* W229: a child's image is on its top-level window (ps5_vulkan_frame). W248: NtUserGetAncestor
     * takes the user lock, so screen_lock is left around it and the window looked for again */
    if (!(window = find_window( hwnd )))
    {
        screen_lock_leave();
        root = NtUserGetAncestor( hwnd, GA_ROOT );
        screen_lock_enter();
        if (!(window = find_window( hwnd )) && root) window = find_window( root );
    }''','The root window is looked up outside screen_lock (W248).')
revise('dlls/win32u/ps5drv.c','''    RECT gone[PS5_MAX_WINDOWS];
    UINT i, count = 0;

    if (now - last < 200000) return;
    last = now;
    screen_lock_enter();
    for (i = 0; i < window_count; i++)
    {
        if (is_window( windows[i].hwnd )) continue;''','''    RECT gone[PS5_MAX_WINDOWS];
    HWND listed[PS5_MAX_WINDOWS], dead[PS5_MAX_WINDOWS];
    UINT i, j, count = 0, listed_count, dead_count = 0;

    if (now - last < 200000) return;
    last = now;
    /* W248: is_window takes the user lock: the windows are asked about outside screen_lock */
    screen_lock_enter();
    listed_count = window_count;
    for (i = 0; i < listed_count; i++) listed[i] = windows[i].hwnd;
    screen_lock_leave();
    for (i = 0; i < listed_count; i++) if (!is_window( listed[i] )) dead[dead_count++] = listed[i];
    if (!dead_count) return;
    screen_lock_enter();
    for (i = 0; i < window_count; i++)
    {
        for (j = 0; j < dead_count; j++) if (windows[i].hwnd == dead[j]) break;
        if (j == dead_count) continue;''','is_window is asked outside screen_lock (W248).')
# W236 (pe32-en-explorer-plan.md, W235: explorer's 32-bit guests): what each world needs in one process.
# The 32-bit user32 of explorer's 32-bit world set win32u's builtin window procs to its own; a 64-bit
# thread then called one (W235 run-0003.log: explorer's MessageBox got WM_NCCREATE at a 32-bit address).
# Each world keeps its procs, and a thread gets its own world's.
revise('dlls/win32u/class.c','''static UINT winproc_used = NTUSER_NB_PROCS;
''','''static UINT winproc_used = NTUSER_NB_PROCS;

/* W236: the builtin procs of the 32-bit user32 in a 64-bit process with a 32-bit world (explorer's PE32
 * guests); its WoW64 threads get these, the others the 64-bit ones in winproc_array */
static WINDOWPROC builtin_procs32[NTUSER_NB_PROCS];
static HINSTANCE user32_module32;
static BOOL have_procs64;
BOOL have_procs32;  /* W240: also imm.c */

/* 06.97 (run-0570): the reverse of W239. The 32-bit imm32 (The Witcher's installers and the game) registered
 * the process-wide "Wine IME" class first, and Skyrim SE's 64-bit thread then created its IME window from it and
 * ran 32-bit imm32's ime_ui_window_proc (rip 0x7b57e2b9, the stack cut to 32 bits). A proc below 4 GiB that lies in
 * an i386 image is never called on a 64-bit thread (also message.c). Asked only for such procs, which a 64-bit
 * thread rarely has (64-bit guests and system DLLs load above 4 GiB). */
BOOL pw_proc_in_i386_image( const void *proc )
{
    MEMORY_IMAGE_INFORMATION info;
    const IMAGE_DOS_HEADER *dos;
    const IMAGE_NT_HEADERS32 *nt;

    if (!proc || ((ULONG_PTR)proc >> 32) || (((ULONG_PTR)proc & ~0xffff) == 0xffff0000)) return FALSE;
    if (NtQueryVirtualMemory( GetCurrentProcess(), proc, MemoryImageInformation, &info, sizeof(info), NULL ) ||
        !info.ImageBase)
        return FALSE;
    dos = info.ImageBase;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || (SIZE_T)dos->e_lfanew >= info.SizeOfImage)
        return FALSE;
    nt = (const IMAGE_NT_HEADERS32 *)((const char *)dos + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386;
}

static inline WINDOWPROC *pw_builtin_for_thread( WINDOWPROC *proc )
{
    if (have_procs32 && proc >= winproc_array && proc < winproc_array + NTUSER_NB_PROCS && NtCurrentTeb()->WowTebOffset)
        return &builtin_procs32[proc - winproc_array];
    return proc;
}
''','Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''    WINDOWPROC *ptr = get_winproc_ptr( proc );

    if (!ptr || ptr == WINPROC_PROC16) return proc;
''','''    WINDOWPROC *ptr = get_winproc_ptr( proc );

    if (!ptr || ptr == WINPROC_PROC16) return proc;
    ptr = pw_builtin_for_thread( ptr );  /* W236 */
    /* W239: a 32-bit thread cannot reach a proc above 4 GiB (a class of explorer's 64-bit side): it gets
     * the handle, and CallWindowProc goes through dispatch_win_proc_params */
    if (NtCurrentTeb()->WowTebOffset && (((ULONG_PTR)ptr->procA | (ULONG_PTR)ptr->procW) >> 32)) return proc;
''','Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''        params->procA = proc->procA;
        params->procW = proc->procW;
''','''        proc = pw_builtin_for_thread( proc );  /* W236 */
        params->procA = proc->procA;
        params->procW = proc->procW;
''','Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''    return (DLGPROC)(ansi ? proc->procA : proc->procW);''','''    proc = pw_builtin_for_thread( proc );  /* W236 */
    return (DLGPROC)(ansi ? proc->procA : proc->procW);''','Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''    UINT i;

    for (i = 0; i < NTUSER_NB_PROCS; i++)
    {
        winproc_array[i].procA = client_procsA[i][0];''','''    UINT i;

    /* W236: the 32-bit user32 of a 64-bit process's 32-bit world keeps its own builtin procs */
    if (have_procs64 && NtCurrentTeb()->WowTebOffset)
    {
        for (i = 0; i < NTUSER_NB_PROCS; i++)
        {
            builtin_procs32[i].procA = client_procsA[i][0];
            builtin_procs32[i].procW = client_procsW[i][0];
        }
        user32_module32 = user_module;
        have_procs32 = TRUE;
        ERR( "PWWOW win32u: the 32-bit user32 %p keeps its own builtin window procs\\n", user_module );
        return STATUS_SUCCESS;
    }
    if (!NtCurrentTeb()->WowTebOffset) have_procs64 = TRUE;
    for (i = 0; i < NTUSER_NB_PROCS; i++)
    {
        winproc_array[i].procA = client_procsA[i][0];''','Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''        (!fnid && wc->hInstance == user32_module))  /* we can't register a class for user32 */''',
'''        (!fnid && (wc->hInstance == user32_module ||  /* we can't register a class for user32 */
                   (user32_module32 && wc->hInstance == user32_module32))))  /* W236: either one */''',
'Builtin window procs per world (W236).')
revise('dlls/win32u/class.c','''            wc->hInstance     = (instance == user32_module) ? 0 : instance;''',
'''            wc->hInstance     = (instance == user32_module || (user32_module32 && instance == user32_module32)) ? 0 : instance;''',
'Builtin window procs per world (W236).')
# alpha-1 (run-0221, 04.20: PES 2014's settings.exe, WinForms on Wine Mono, "Error creating window handle" in
# TextBoxBase.CreateHandle after PWFAULT at FF665060): a TextBox is a superclass of "Edit", and its WndProc
# passes what it does not handle to the proc GetClassInfo gave for "Edit" (CallWindowProc). With visual styles
# "Edit" is comctl32 v6's global class "6.0.2600.2982!Edit", which explorer's 64-bit side had registered first,
# with 64-bit comctl32's proc. The 32-bit comctl32 v6 registers it again (RegisterClassNameW) and the server
# refuses: one class per name and process. W239 gave the 32-bit thread the proc's handle; CallWindowProc then
# fetched the procs (NtUserCallWindowProc), wow64win cut the 64-bit one to 32 bits (win_proc_params_64to32),
# and user32 called 0x7FF665060 as FF665060. WM_NCCREATE failed, and so did CreateWindowEx.
# (1) The 32-bit proc of such a class is kept beside the 64-bit one, and the world's threads get it, as W236
#     does for user32's builtin classes. The 32-bit registration still fails, as before.
revise('dlls/win32u/class.c','''        return &builtin_procs32[proc - winproc_array];
    return proc;
}
''','''        return &builtin_procs32[proc - winproc_array];
    /* alpha-1 (run-0221): a global class both worlds registered, the 64-bit side first */
    if (have_procs32 && proc >= winproc_array + NTUSER_NB_PROCS && proc < winproc_array + MAX_WINPROCS &&
        NtCurrentTeb()->WowTebOffset &&
        (class_procs32[proc - winproc_array].procA || class_procs32[proc - winproc_array].procW))
        return &class_procs32[proc - winproc_array];
    return proc;
}
''','A global class both worlds register runs its own proc in each (run-0221).')
# GTA IV launcher (04.65, run-0030 of 20261124T135505Z): the Rockstar Games Launcher installer runs vc_redist.x86
# (WiX Burn, 32-bit world) after the 64-bit installer thread had loaded the 64-bit riched20/Msftedit, which
# registered RichEdit20W & co. as global classes of the process. The 32-bit riched20's DllMain registers them
# again, the server refuses (one class per name and process), DllMain returns FALSE ("Initialization of
# Riched20.dll failed") and Burn exits 1114. A global class the 64-bit side registered and whose 32-bit proc the
# world now keeps (run-0221) is therefore a successful registration for the 32-bit DLL: it gets the class atom.
# Its 32-bit unregistration (the DLL's detach) only drops that shadow; before, it destroyed the 64-bit side's
# class (W068).
revise('dlls/win32u/class.c','''static WINDOWPROC builtin_procs32[NTUSER_NB_PROCS];
''','''static WINDOWPROC builtin_procs32[NTUSER_NB_PROCS];
/* alpha-1 (run-0221): the 32-bit procs of global classes the 64-bit side registered first, by winproc index */
static WINDOWPROC class_procs32[MAX_WINPROCS];
/* 04.65 (run-0030): the 32-bit registration of that class succeeded as a shadow of the 64-bit side's class */
static UINT class_shadow32[MAX_WINPROCS];  /* 04.68: a count per winproc index */
''','A global class both worlds register runs its own proc in each (run-0221).')
revise('dlls/win32u/class.c','''/***********************************************************************
 *	     NtUserRegisterClassExWOW   (win32u.@)
 */''','''/* alpha-1 (run-0221): a 32-bit thread registered a global class that the 64-bit side had registered with a
 * 64-bit proc (comctl32 v6's Edit, Button, Static... of explorer, wfm or another 64-bit guest). The server
 * refused it (ERROR_CLASS_ALREADY_EXISTS); the 32-bit world's threads get the proc of their own DLL instead.
 * 04.65 (run-0030): the registration then succeeds with the existing class's atom, as riched20's DllMain
 * requires; any other refusal keeps the registration's own error */
/* 04.66 (run-0045 of 20261124T190700Z: vc_redist.x86's riched20 still failed, and no line above was logged):
 * why a 32-bit global class registration that failed got no shadow */
static void pw_world_class_skip( UNICODE_STRING *name, const char *why, DWORD error, ULONG_PTR a, ULONG_PTR b )
{
    static unsigned int logged;

    if (logged++ >= 64) return;
    /* 04.82 (W303 run-0145/0147): %#lx, not %#Ix. The Unix side's musl printf stops at %I, so the line kept no
     * newline; the lines piled up in the thread's debug buffer until it overflowed, and Wine aborts the title then
     * (ntdll/unix/debug.c, append_output) */
    ERR( "PWWOW win32u: global class %s no shadow: %s (error %u, %#lx/%#lx)\\n", debugstr_us(name), why,
         (unsigned int)error, (unsigned long)a, (unsigned long)b );
}

/* 04.67 (run-0049 of 20261124T204552Z: "RichEdit20W no shadow: existing proc below 4 GiB"): the 64-bit riched20
 * is mapped below 4 GiB, so an address under 4 GiB says nothing about a proc's world. A proc is the 64-bit
 * side's when it lies above 4 GiB or in an x86-64 image */
static BOOL pw_proc_is_64bit( const void *proc )
{
    MEMORY_BASIC_INFORMATION info;
    const IMAGE_DOS_HEADER *dos;
    const IMAGE_NT_HEADERS *nt;

    if (!proc) return FALSE;
    if ((ULONG_PTR)proc >> 32) return TRUE;
    if (NtQueryVirtualMemory( NtCurrentProcess(), proc, MemoryBasicInformation, &info, sizeof(info), NULL ) ||
        info.Type != MEM_IMAGE || !info.AllocationBase)
        return FALSE;
    dos = info.AllocationBase;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return FALSE;
    nt = (const IMAGE_NT_HEADERS *)((const char *)dos + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64;
}

static ATOM pw_world_class_proc32( HINSTANCE instance, UNICODE_STRING *name, WNDPROC wndproc, UINT style )
{
    DWORD error = RtlGetLastWin32Error();
    struct object_lock lock = OBJECT_LOCK_INIT;
    const class_shm_t *class_shm;
    WINDOWPROC *ours, *theirs;
    ULONG_PTR existing = 0;
    NTSTATUS status;
    CLASS *class;
    ATOM atom = 0;
    UINT index;

    if (!have_procs32 || !NtCurrentTeb()->WowTebOffset || !(style & CS_GLOBALCLASS)) return 0;
    if (error != ERROR_CLASS_ALREADY_EXISTS)
    {
        pw_world_class_skip( name, "other error", error, (ULONG_PTR)instance, 0 );
        RtlSetLastWin32Error( error );
        return 0;
    }
    if (!(ours = get_winproc_ptr( wndproc )) || ours == WINPROC_PROC16)
    {
        pw_world_class_skip( name, "no proc of ours", error, (ULONG_PTR)wndproc, (ULONG_PTR)ours );
        goto done;
    }
    if (((ULONG_PTR)ours->procA | (ULONG_PTR)ours->procW) >> 32)
    {
        pw_world_class_skip( name, "our proc is above 4 GiB", error, (ULONG_PTR)ours->procA, (ULONG_PTR)ours->procW );
        goto done;
    }
    if (!(class = find_class( instance, name )))
    {
        pw_world_class_skip( name, "existing class not found", error, (ULONG_PTR)instance, 0 );
        goto done;
    }
    while ((status = get_shared_class( class, &lock, &class_shm )) == STATUS_PENDING)
    {
        existing = class_shm->info.wndproc;
        atom = class_shm->info.atom;
    }
    release_class_ptr( class );
    if (status || !(theirs = get_winproc_ptr( (WNDPROC)existing )) || theirs == WINPROC_PROC16)
    {
        pw_world_class_skip( name, "existing proc unreadable", status, existing, 0 );
        goto done;
    }
    index = theirs - winproc_array;
    if (index < NTUSER_NB_PROCS || theirs == ours)  /* user32's builtin classes: W236 */
    {
        pw_world_class_skip( name, "builtin or same proc", index, (ULONG_PTR)theirs->procA, (ULONG_PTR)theirs->procW );
        goto done;
    }
    if (!pw_proc_is_64bit( theirs->procA ) && !pw_proc_is_64bit( theirs->procW ))  /* not a 64-bit proc (04.67) */
    {
        pw_world_class_skip( name, "existing proc not 64-bit", index, (ULONG_PTR)theirs->procA, (ULONG_PTR)theirs->procW );
        goto done;
    }
    pthread_mutex_lock( &winproc_lock );
    class_procs32[index] = *ours;
    if (atom) class_shadow32[index]++;
    pthread_mutex_unlock( &winproc_lock );
    ERR( "PWWOW win32u: global class %s is the 64-bit side's (proc %p/%p); 32-bit threads get %p/%p, atom %04x\\n",
         debugstr_us(name), theirs->procA, theirs->procW, ours->procA, ours->procW, atom );
    if (!atom)
    {
        pw_world_class_skip( name, "existing class has no atom", error, existing, 0 );
        goto done;
    }
    RtlSetLastWin32Error( 0 );
    return atom;
done:
    RtlSetLastWin32Error( ERROR_CLASS_ALREADY_EXISTS );  /* the registration's own error, unchanged */
    return 0;
}

/* 04.65 (run-0030): a 32-bit thread unregisters a global class whose registration was a shadow of the 64-bit
 * side's class (the 32-bit riched20's detach). Only the shadow goes; the 64-bit side keeps its class */
static BOOL pw_world_class_unshadow32( HINSTANCE instance, UNICODE_STRING *name )
{
    struct object_lock lock = OBJECT_LOCK_INIT;
    const class_shm_t *class_shm;
    WINDOWPROC *theirs;
    ULONG_PTR existing = 0;
    NTSTATUS status;
    CLASS *class;
    BOOL shadowed;
    UINT index;

    if (!have_procs32 || !NtCurrentTeb()->WowTebOffset) return FALSE;
    if (!(class = find_class( instance, name ))) return FALSE;
    if (is_local_class( class ))
    {
        release_class_ptr( class );
        return FALSE;
    }
    while ((status = get_shared_class( class, &lock, &class_shm )) == STATUS_PENDING)
        existing = class_shm->info.wndproc;
    release_class_ptr( class );
    if (status || !(theirs = get_winproc_ptr( (WNDPROC)existing )) || theirs == WINPROC_PROC16) return FALSE;
    index = theirs - winproc_array;
    if (index < NTUSER_NB_PROCS) return FALSE;
    pthread_mutex_lock( &winproc_lock );
    /* 04.68 (run-0052 of 20261124T214208Z): RichEdit20W and RichEdit50W share one proc, so one winproc index; a
     * count per index keeps the second class's shadow (and its 32-bit proc) after the first goes */
    if ((shadowed = class_shadow32[index] != 0) && !--class_shadow32[index])
        memset( &class_procs32[index], 0, sizeof(class_procs32[index]) );
    pthread_mutex_unlock( &winproc_lock );
    if (shadowed)
        ERR( "PWWOW win32u: global class %s: the 32-bit side's shadow is unregistered; the 64-bit class stays\\n",
             debugstr_us(name) );
    return shadowed;
}

/***********************************************************************
 *	     NtUserRegisterClassExWOW   (win32u.@)
 */''','A global class both worlds register runs its own proc in each (run-0221); its 32-bit registration succeeds as a shadow (04.65, run-0030).')
revise('dlls/win32u/class.c','''failed:
    user_unlock();
    NtUserDestroyCursor( icon_internal, 0 );
    free( class );
    return 0;
''','''failed:
    user_unlock();
    atom = pw_world_class_proc32( instance, name, wndproc, wc->style );  /* run-0221, 04.65 */
    NtUserDestroyCursor( icon_internal, 0 );
    free( class );
    return atom;
''','A global class both worlds register runs its own proc in each (run-0221); its 32-bit registration succeeds as a shadow (04.65, run-0030).')
revise('dlls/win32u/class.c','''    get_desktop_window();

    user_lock();

    SERVER_START_REQ( destroy_class )''','''    get_desktop_window();

    /* 04.65 (run-0030): the 32-bit side's shadow of a 64-bit global class goes without destroying the class */
    if (pw_world_class_unshadow32( instance, name ))
    {
        *menu_name = NULL;
        return TRUE;
    }

    user_lock();

    SERVER_START_REQ( destroy_class )''','A 32-bit shadow of a 64-bit global class is unregistered without destroying the class (04.65, run-0030).')
# 04.68 (run-0052 of 20261124T214208Z): vc_redist.x86's Burn failed with 0x80070583 "Failed to load theme controls",
# user32's WIN_CreateWindowEx answer when GetClassInfoEx finds no class; which class a 32-bit thread asked for
revise('dlls/win32u/class.c','''    if (!(class = find_class( instance, name ))) return 0;
''','''    if (!(class = find_class( instance, name )))
    {
        static unsigned int logged;
        extern int pw_trace_enabled( void );  /* routine misses: traces only (platform/ps4/pw_trace.h) */

        if (NtCurrentTeb()->WowTebOffset && pw_trace_enabled() && logged++ < 32)
            ERR( "PWWOW win32u: 32-bit thread %04x: no class %s for instance %p\\n",
                 (int)HandleToULong( NtCurrentTeb()->ClientId.UniqueThread ), debugstr_us(name), instance );
        return 0;
    }
''','A 32-bit thread that finds no window class logs its name (04.68, run-0052).')
# (2) Whatever proc is still 64-bit (a 64-bit-only global class, W239's "Wine IME") never reaches 32-bit code
#     through CallWindowProc or DispatchMessage either: the thread gets its own DefWindowProc, the behaviour
#     W239 gives the callback path. Before, wow64win cut it to 32 bits and user32 jumped there.
revise('dlls/win32u/class.c','''    if (!params->procA) params->procA = params->func;
    if (!params->procW) params->procW = params->func;
}
''','''    if (!params->procA) params->procA = params->func;
    if (!params->procW) params->procW = params->func;
    /* alpha-1 (run-0221): a 32-bit thread never gets a proc above 4 GiB to call */
    if (have_procs32 && NtCurrentTeb()->WowTebOffset && params->procW != WINPROC_PROC16 &&
        (((ULONG_PTR)params->procA | (ULONG_PTR)params->procW) >> 32))
    {
        static DWORD logged_thread;
        DWORD tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );

        if (logged_thread != tid)
        {
            logged_thread = tid;
            ERR( "PWWOW win32u: 32-bit thread %04x window %p msg %#x: proc %p/%p is 64-bit; its DefWindowProc instead\\n",
                 (int)tid, params->hwnd, params->msg, params->procA, params->procW );
        }
        params->procA = builtin_procs32[NTUSER_WNDPROC_DEFWND].procA;
        params->procW = builtin_procs32[NTUSER_WNDPROC_DEFWND].procW;
    }
    /* 06.97 (run-0570): nor a 64-bit thread one in a 32-bit image (pw_proc_in_i386_image) */
    else if (have_procs32 && !NtCurrentTeb()->WowTebOffset && have_procs64 && params->procW != WINPROC_PROC16 &&
             (pw_proc_in_i386_image( params->procW ) || pw_proc_in_i386_image( params->procA )))
    {
        static DWORD logged_thread;
        DWORD tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );

        if (logged_thread != tid)
        {
            logged_thread = tid;
            ERR( "PWWOW win32u: 64-bit thread %04x window %p msg %#x: proc %p/%p is 32-bit; its DefWindowProc instead\\n",
                 (int)tid, params->hwnd, params->msg, params->procA, params->procW );
        }
        params->procA = winproc_array[NTUSER_WNDPROC_DEFWND].procA;
        params->procW = winproc_array[NTUSER_WNDPROC_DEFWND].procW;
    }
}
''','A 32-bit thread never gets a 64-bit proc to call (run-0221).')
# The 32-bit gdi32 reads the GDI handle table and DC attributes through 32-bit pointers (get_gdi_shared:
# TEB32->GdiBatchCount -> PEB64), and the world's threads use what win32u allocates for them: W235's
# gui-window32 faulted in gdi32 on a truncated pointer to explorer's table (read of 0x2070F86).
revise('dlls/win32u/win32u_private.h','''extern ULONG_PTR zero_bits;
''','''extern ULONG_PTR zero_bits;
/* W236: in a 64-bit process with a 32-bit world (explorer's PE32 guests) a WoW64 thread gets memory its
 * 32-bit code can address, as in a WoW64 process; explorer's own threads keep theirs */
static inline ULONG_PTR pw_thread_zero_bits(void)
{
    if (!zero_bits && NtCurrentTeb()->WowTebOffset) return 0xffffffff;
    return zero_bits;
}
/* and what both worlds read (the GDI handle table, DC attributes) is below 4 GiB */
static inline ULONG_PTR pw_shared_zero_bits(void)
{
    return zero_bits ? zero_bits : 0xffffffff;
}
#define zero_bits pw_thread_zero_bits()
''','zero_bits per thread; shared GDI memory below 4 GiB (W236).')
revise('dlls/win32u/syscall.c','''ULONG_PTR zero_bits = 0;''','''#undef zero_bits  /* W236: the variable itself (win32u_private.h) */
ULONG_PTR zero_bits = 0;''','zero_bits per thread; shared GDI memory below 4 GiB (W236).')
revise('dlls/win32u/gdiobj.c','''    if (NtAllocateVirtualMemory( GetCurrentProcess(), (void **)&gdi_shared, zero_bits,''',
'''    if (NtAllocateVirtualMemory( GetCurrentProcess(), (void **)&gdi_shared, pw_shared_zero_bits(),  /* W236 */''',
'zero_bits per thread; shared GDI memory below 4 GiB (W236).')
revise('dlls/win32u/dc.c','''        if (!NtAllocateVirtualMemory( GetCurrentProcess(), (void **)&bucket->entries, zero_bits,''',
'''        if (!NtAllocateVirtualMemory( GetCurrentProcess(), (void **)&bucket->entries, pw_shared_zero_bits(),  /* W236 */''',
'zero_bits per thread; shared GDI memory below 4 GiB (W236).')
# W239 (W238: gui-window32, d3d9test32 and ddraw7test32 executed at FE9ED9E0, 64-bit imm32's
# ime_ui_window_proc cut to 32 bits): the "Wine IME" class 64-bit imm32 registers globally, and any other
# class explorer's 64-bit side registers, reached a 32-bit thread. Such a proc is never called there.
revise('dlls/win32u/message.c','''    if (thread_info->msg_call_depth > MAX_WINPROC_RECURSION) return 0;
    thread_info->msg_call_depth++;
    status = KeUserModeCallback( NtUserCallWinProc, params, size, &ret_ptr, &ret_len );''','''    if (thread_info->msg_call_depth > MAX_WINPROC_RECURSION) return 0;
    /* W239: a 32-bit thread of explorer's 32-bit world cannot run a 64-bit proc (a class of the 64-bit
     * side, W238: 64-bit imm32's "Wine IME" UI window); the window gets the default behaviour */
    if (NtCurrentTeb()->WowTebOffset && (((ULONG_PTR)params->procA | (ULONG_PTR)params->procW) >> 32))
    {
        static DWORD logged_thread;
        DWORD tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );

        if (logged_thread != tid)
        {
            logged_thread = tid;
            ERR( "PWWOW win32u: 32-bit thread %04x window %p msg %#x: proc %p/%p is 64-bit; default_window_proc instead\\n",
                 (int)tid, params->hwnd, params->msg, params->procA, params->procW );
        }
        if (client_ret)
        {
            *client_ret = NULL;
            *client_ret_size = 0;
        }
        return default_window_proc( params->hwnd, params->msg, params->wparam, params->lparam, params->ansi );
    }
    /* 06.97 (run-0570): nor a 64-bit thread a proc in a 32-bit image (class.c pw_proc_in_i386_image) */
    if (!NtCurrentTeb()->WowTebOffset)
    {
        extern BOOL have_procs32;
        extern BOOL pw_proc_in_i386_image( const void *proc );

        if (have_procs32 && (pw_proc_in_i386_image( params->procW ) || pw_proc_in_i386_image( params->procA )))
        {
            static DWORD logged_thread;
            DWORD tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );

            if (logged_thread != tid)
            {
                logged_thread = tid;
                ERR( "PWWOW win32u: 64-bit thread %04x window %p msg %#x: proc %p/%p is 32-bit; default_window_proc instead\\n",
                     (int)tid, params->hwnd, params->msg, params->procA, params->procW );
            }
            if (client_ret)
            {
                *client_ret = NULL;
                *client_ret_size = 0;
            }
            return default_window_proc( params->hwnd, params->msg, params->wparam, params->lparam, params->ansi );
        }
    }
    thread_info->msg_call_depth++;
    status = KeUserModeCallback( NtUserCallWinProc, params, size, &ret_ptr, &ret_len );''',
'A 32-bit thread never calls a 64-bit window proc (W239).')
# W240 (W239: WM_IME_SETCONTEXT still reached 64-bit imm32's ime_ui_window_proc on a 32-bit thread): a 32-bit
# thread of explorer's 32-bit world has no default IME window, so its imm32 never makes an IME UI window.
revise('dlls/win32u/imm.c','''BOOL register_imm_window( HWND hwnd )
{
    struct imm_thread_data *thread_data;

    TRACE( "(%p)\\n", hwnd );

    if (disable_ime || !needs_ime_window( hwnd ))
        return FALSE;''','''BOOL register_imm_window( HWND hwnd )
{
    extern BOOL have_procs32;  /* class.c, W236 */
    struct imm_thread_data *thread_data;

    TRACE( "(%p)\\n", hwnd );

    if (disable_ime || !needs_ime_window( hwnd ))
        return FALSE;
    /* W240: the "Wine IME" class is 64-bit imm32's in explorer's process; a 32-bit thread there gets no
     * IME window (explorer has no IME composition) */
    if (have_procs32 && NtCurrentTeb()->WowTebOffset)
        return FALSE;''','No IME window for a 32-bit thread of explorer (W240).')
# W248 (W246: Vice City skipped its intro movies, which it does when its window is deactivated during
# startup): every foreground change, the first 400.
revise('dlls/win32u/input.c','''    TRACE( "hwnd %p, mouse %u, internal %u -> ret %u, previous %p\\n", hwnd, mouse, internal, ret, previous );
''','''    TRACE( "hwnd %p, mouse %u, internal %u -> ret %u, previous %p\\n", hwnd, mouse, internal, ret, previous );
    {
        static LONG logged;  /* W248 */

        if (ret && previous != hwnd && InterlockedIncrement( &logged ) <= 400)
            ERR( "PWFOCUS foreground %p (thread %04x) -> %p (thread %04x) by %04x mouse=%u\\n", previous,
                 (int)get_window_thread( previous, NULL ), hwnd, (int)new_thread_id,
                 (int)HandleToULong( NtCurrentTeb()->ClientId.UniqueThread ), mouse );
    }
''','Foreground changes are logged (W248).')
revise('dlls/win32u/window.c','''BOOL WINAPI NtUserShowWindow( HWND hwnd, INT cmd )
{
    HWND full_handle;

    if (is_broadcast(hwnd))
    {
        RtlSetLastWin32Error( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if ((full_handle = is_current_thread_window( hwnd )))
        return show_window( full_handle, cmd );
''','''/* W248 (the user: Vice City's window stayed behind the desktop until a pad press, which also skipped its
 * movies): the first top-level window a 32-bit thread of explorer's 32-bit world shows becomes the foreground,
 * as a starting process's window does on Windows */
static void pw_world_first_window( HWND hwnd, INT cmd )
{
    extern BOOL have_procs32;  /* class.c, W236 */
    static DWORD done[64];
    static unsigned int done_count;
    DWORD tid = HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );
    HWND previous;
    unsigned int i;
    BOOL set;

    if (!have_procs32 || !NtCurrentTeb()->WowTebOffset) return;
    if (cmd == SW_HIDE || cmd == SW_MINIMIZE || cmd == SW_SHOWMINIMIZED || cmd == SW_SHOWMINNOACTIVE ||
        cmd == SW_SHOWNA || cmd == SW_SHOWNOACTIVATE || cmd == SW_FORCEMINIMIZE) return;
    if ((get_window_long( hwnd, GWL_STYLE ) & (WS_CHILD | WS_VISIBLE)) != WS_VISIBLE) return;
    if (NtUserGetAncestor( hwnd, GA_PARENT ) != get_desktop_window()) return;
    for (i = 0; i < done_count; i++) if (done[i] == tid) return;
    if (done_count < ARRAY_SIZE(done)) done[done_count++] = tid;
    previous = NtUserGetForegroundWindow();
    set = previous == hwnd || set_foreground_window( hwnd, FALSE, FALSE );
    ERR( "PWWOW guest32 first window %p of thread %04x: foreground %p -> %p set=%u tick=%u\\n", hwnd, (int)tid,
         previous, NtUserGetForegroundWindow(), set, (unsigned int)NtGetTickCount() );
}

BOOL WINAPI NtUserShowWindow( HWND hwnd, INT cmd )
{
    HWND full_handle;

    if (is_broadcast(hwnd))
    {
        RtlSetLastWin32Error( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if ((full_handle = is_current_thread_window( hwnd )))
    {
        BOOL ret = show_window( full_handle, cmd );
        pw_world_first_window( full_handle, cmd );  /* W248 */
        return ret;
    }
''','The first window of a 32-bit guest comes to the front (W248).')
# W248 (W246: SuperMarioKart in explorer's 32-bit world set an 800x600 mode and was drawn 1:1 in the corner,
# over the desktop): a window covering the display mode a game set is shown full screen, scaled by the sink.
revise('dlls/win32u/ps5drv.c','''static POINT cursor;
''','''static POINT cursor;
static RECT monitor_rect;   /* W248: the primary monitor, the display mode a game set (WindowPosChanged) */
/* PoP D.6: the last display mode a game set (sysparams.c apply_display_settings) */
UINT pw_mode_set_width, pw_mode_set_height;
''','The monitor rect for full screen windows (W248).')
revise('dlls/win32u/ps5drv.c','''    RECT old_visible;
    UINT i, index;

    screen_lock_enter();
    if (!(window = find_window( hwnd )) && shown''','''    RECT old_visible;
    UINT i, index;
    /* W248: the mode a game set (win32u applies it: this driver offers one mode). Taken here, outside the
     * screen lock; the taskbar's move after a mode change brings it */
    RECT monitor = get_primary_monitor_rect( (struct ratio){0} );

    screen_lock_enter();
    if (memcmp( &monitor, &monitor_rect, sizeof(monitor) ) && pw_trace_enabled())  /* PoP D.6: the mode a game set */
        fprintf( stderr, "PWSINK monitor %d,%d-%d,%d (was %d,%d-%d,%d) tid=%04x dpi_ctx=%#x\\n", (int)monitor.left,
                 (int)monitor.top, (int)monitor.right, (int)monitor.bottom, (int)monitor_rect.left, (int)monitor_rect.top,
                 (int)monitor_rect.right, (int)monitor_rect.bottom, (int)GetCurrentThreadId(),
                 (unsigned int)get_thread_dpi_awareness_context() );
    monitor_rect = monitor;
    if (!(window = find_window( hwnd )) && shown''','Keep the monitor rect (W248).')
revise('dlls/win32u/ps5drv.c','''        static UINT area_width, area_height;
''','''        static UINT area_width, area_height;
        INT full = -1;  /* W248: the window shown full screen */
        BOOL mode_full = FALSE;  /* PoP D.6: found at the mode a game set */
''','The full screen window (W248).')
revise('dlls/win32u/ps5drv.c','''        if (background)
            layers[count++] = (struct ps5_layer){background, 0, 0, screen_width, screen_height, screen_width,
                                                 0, screen_width, screen_height};
        for (i = 0; i < window_count; i++)
        {''','''        /* W248: the highest shown window covering the monitor (at 0,0), with only topmost windows above it
         * (the taskbar), is shown full screen: the monitor's area alone, which the sink scales to the output
         * keeping the aspect, black around; only that window, no wallpaper or taskbar, as Windows hides the
         * taskbar for it. The pointer stays inside. A relaunched title keeps W155. */
        if (!fit && monitor_rect.right > 0 && monitor_rect.bottom > 0 && !monitor_rect.left && !monitor_rect.top)
            for (i = window_count; i-- > 0;)
            {
                const struct ps5_window *window = &windows[i];

                if (!window->shown) continue;
                if (window->visible.left <= 0 && window->visible.top <= 0 && window->visible.right >= monitor_rect.right &&
                    window->visible.bottom >= monitor_rect.bottom)
                {
                    full = i;
                    break;
                }
                if (!window->topmost) break;
            }
        /* PoP D.6: the highest shown window exactly at the mode a game set below the desktop size (0,0 to that
         * size) is full screen too, at that mode: the monitor rect kept the desktop's size, and other windows
         * (a launcher's, a dialog) above it are left out as the taskbar is */
        {
            extern UINT pw_mode_set_width, pw_mode_set_height;

            if (!fit && full < 0 && pw_mode_set_width && pw_mode_set_height &&
                (pw_mode_set_width < screen_width || pw_mode_set_height < screen_height))
                for (i = window_count; i-- > 0;)
                {
                    const struct ps5_window *window = &windows[i];

                    /* topmost ones too (d23 on hardware: Prince of Persia's window under DXVK is topmost) */
                    if (!window->shown) continue;
                    /* covering the mode, with at most a frame's worth more (d21 on hardware: an exact match missed) */
                    if (window->visible.left <= 0 && window->visible.top <= 0 &&
                        window->visible.right >= (INT)pw_mode_set_width && window->visible.bottom >= (INT)pw_mode_set_height &&
                        window->visible.right <= (INT)pw_mode_set_width + 64 &&
                        window->visible.bottom <= (INT)pw_mode_set_height + 64)
                    {
                        full = i;
                        mode_full = TRUE;
                        break;
                    }
                }
        }
        if (full >= 0)
        {
            view_width = min( (UINT)monitor_rect.right, screen_width );
            view_height = min( (UINT)monitor_rect.bottom, screen_height );
        }
        if (mode_full)  /* PoP D.6 */
        {
            extern UINT pw_mode_set_width, pw_mode_set_height;

            view_width = pw_mode_set_width;
            view_height = pw_mode_set_height;
        }
        if (!fit)
        {
            static HWND shown_full;
            static UINT shown_width, shown_height;
            HWND now = full >= 0 ? windows[full].hwnd : NULL;

            if (now != shown_full || (now && (view_width != shown_width || view_height != shown_height)))
            {
                extern int pw_wine_pointer_area( unsigned int width, unsigned int height );  /* the sink */
                int bounded = pw_wine_pointer_area( view_width, view_height );

                if (now) fprintf( stderr, "PWSINK fullscreen on hwnd=%p %ux%u of %ux%u pointer=%d\\n", now, view_width,
                                  view_height, screen_width, screen_height, bounded );
                else
                {
                    if (pw_trace_enabled()) fprintf( stderr, "PWSINK fullscreen off hwnd=%p pointer=%d\\n", shown_full, bounded );
                    UINT traced = 0;

                    for (i = window_count; i-- > 0 && traced < 4;)  /* PoP D.6: traces, why the window does not cover the monitor */
                    {
                        if (!windows[i].shown || windows[i].topmost) continue;
                        traced++;
                        if (pw_trace_enabled()) fprintf( stderr, "PWSINK fullscreen not: hwnd=%p visible %d,%d-%d,%d monitor %d,%d-%d,%d\\n",
                                 windows[i].hwnd, (int)windows[i].visible.left, (int)windows[i].visible.top,
                                 (int)windows[i].visible.right, (int)windows[i].visible.bottom, (int)monitor_rect.left,
                                 (int)monitor_rect.top, (int)monitor_rect.right, (int)monitor_rect.bottom );
                    }
                }
                shown_full = now;
                shown_width = view_width;
                shown_height = view_height;
            }
        }
        if (background && full < 0)
            layers[count++] = (struct ps5_layer){background, 0, 0, screen_width, screen_height, screen_width,
                                                 0, screen_width, screen_height};
        for (i = full >= 0 ? (UINT)full : 0; i < (full >= 0 ? (UINT)full + 1 : window_count); i++)
        {''','Show a window covering the monitor full screen (W248).')
# W305 (run-0143: Half-Life set 640x480 and its window 0x5006c was full screen; when a game started, focus went to
# another of its windows and the full screen window was lost, PoP D.6 finding no shown window at 0,0 covering the
# mode, while the game kept presenting 640x480 frames into 0x5006c: the desktop showed, as if there were no viewport):
# the window last full screen at a mode a game set stays full screen while that mode holds and its Vulkan image is
# at the mode's size, drawn over the whole view whatever its stacking, rect or visibility became.
revise('dlls/win32u/ps5drv.c','''        for (i = full >= 0 ? (UINT)full : 0; i < (full >= 0 ? (UINT)full + 1 : window_count); i++)
        {''','''        /* W305: the kept window and the windows above it */
        for (i = full >= 0 ? (UINT)full : 0; i < (kept >= 0 ? window_count : full >= 0 ? (UINT)full + 1 : window_count); i++)
        {''','Draw the windows above the kept window (W305).')
revise('dlls/win32u/ps5drv.c','''        BOOL mode_full = FALSE;  /* PoP D.6: found at the mode a game set */
''','''        BOOL mode_full = FALSE;  /* PoP D.6: found at the mode a game set */
        INT kept = -1;  /* W305: the window kept full screen */
''','The window kept full screen (W305).')
revise('dlls/win32u/ps5drv.c','''        if (full >= 0)
        {
            view_width = min( (UINT)monitor_rect.right, screen_width );''','''        {
            extern UINT pw_mode_set_width, pw_mode_set_height;
            static HWND last_full;  /* W305: the window last full screen at a mode a game set */
            static HWND traced;

            if (!fit && full < 0 && last_full && pw_mode_set_width && pw_mode_set_height &&
                (pw_mode_set_width < screen_width || pw_mode_set_height < screen_height))
                for (i = 0; i < window_count; i++)
                {
                    const struct ps5_window *window = &windows[i];

                    if (window->hwnd != last_full) continue;
                    if (window->vk_pixels && window->vk_width == pw_mode_set_width &&
                        window->vk_height == pw_mode_set_height)
                    {
                        full = kept = i;
                        mode_full = TRUE;
                    }
                    /* why D.6 lost it: once per window */
                    if (traced != window->hwnd)
                    {
                        traced = window->hwnd;
                        fprintf( stderr, "PWSINK W305 kept=%d hwnd=%p shown=%d topmost=%d index=%u/%u visible %d,%d-%d,%d "
                                 "client %d,%d-%d,%d vk=%ux%u mode %ux%u monitor %d,%d-%d,%d\\n", kept >= 0, window->hwnd,
                                 (int)window->shown, (int)window->topmost, i, window_count, (int)window->visible.left,
                                 (int)window->visible.top, (int)window->visible.right, (int)window->visible.bottom,
                                 (int)window->client.left, (int)window->client.top, (int)window->client.right,
                                 (int)window->client.bottom, window->vk_pixels ? window->vk_width : 0,
                                 window->vk_pixels ? window->vk_height : 0, pw_mode_set_width, pw_mode_set_height,
                                 (int)monitor_rect.left, (int)monitor_rect.top, (int)monitor_rect.right,
                                 (int)monitor_rect.bottom );
                    }
                    break;
                }
            if (!fit && full >= 0 && kept < 0)
            {
                if (pw_mode_set_width && (pw_mode_set_width < screen_width || pw_mode_set_height < screen_height))
                    last_full = windows[full].hwnd;
                else last_full = NULL;
                traced = NULL;
            }
        }
        if (full >= 0)
        {
            view_width = min( (UINT)monitor_rect.right, screen_width );''','Keep the full screen window while its game presents at the mode (W305).')
revise('dlls/win32u/ps5drv.c','''            if (!window->shown) continue;
            if (window->pixels)
                layers[count++] = (struct ps5_layer){window->pixels, window->visible.left, window->visible.top,
                    right, bottom, window->pixels_width, 0, right - window->visible.left, bottom - window->visible.top};
            /* W152: its Vulkan frame over the client area, right above the window */
            if (window->vk_pixels)''','''            if ((INT)i == kept)
            {
                /* W305: its image over the whole view, as the game set the mode */
                layers[count++] = (struct ps5_layer){window->vk_pixels, 0, 0, view_width, view_height, window->vk_stride,
                    PS5_LAYER_IMAGE | window->vk_flags, window->vk_width, window->vk_height};
                continue;
            }
            /* W305: over it, the game's other windows above it (run-0161: Half-Life's Esc menu stayed invisible);
             * not the topmost ones, the taskbar left out as for W248 */
            if (kept >= 0 && window->topmost) continue;
            if (!window->shown) continue;
            if (window->pixels)
                layers[count++] = (struct ps5_layer){window->pixels, window->visible.left, window->visible.top,
                    right, bottom, window->pixels_width, 0, right - window->visible.left, bottom - window->visible.top};
            /* W152: its Vulkan frame over the client area, right above the window */
            if (window->vk_pixels)''','Draw the kept window over the view (W305).')
# W307 (run-0165: Half-Life's Esc menu showed its last game frame full screen instead of the menu): one window holds
# both its OpenGL (Vulkan through Zink) frames and its GDI menu. Its last Vulkan image stayed a layer over the client
# area after the game stopped presenting, hiding what GDI painted there. On Windows GDI painting into the window replaces
# the stopped frame. A GDI flush into a window whose Vulkan frames stopped 250 ms ago or more drops the image layer;
# the next frame brings it back.
revise('dlls/win32u/ps5drv.c','''    UINT64 vk_swapchain;
''','''    UINT64 vk_swapchain;
    DWORD vk_time;          /* W307: NtGetTickCount of its last Vulkan frame */
''','When the window last presented a Vulkan frame (W307).')
revise('dlls/win32u/ps5drv.c','''        window->vk_swapchain = swapchain;
        present_screen();''','''        window->vk_swapchain = swapchain;
        window->vk_time = NtGetTickCount();  /* W307 */
        present_screen();''','When the window last presented a Vulkan frame (W307).')
revise('dlls/win32u/ps5drv.c','''            if (shape_bits && gpu_layers) apply_shape( window, rect, &target, shape_info, shape_bits );
''','''            if (shape_bits && gpu_layers) apply_shape( window, rect, &target, shape_info, shape_bits );
            /* W307: GDI paints over a Vulkan image the program no longer presents */
            if (window->vk_pixels && NtGetTickCount() - window->vk_time >= 250)
            {
                if (pw_trace_enabled())
                    fprintf( stderr, "PWSINK W307 stale image dropped hwnd=%p %ux%u idle_ms=%u\\n", window->hwnd,
                             window->vk_width, window->vk_height, (UINT)(NtGetTickCount() - window->vk_time) );
                window->vk_pixels = NULL;
            }
''','A GDI paint replaces a stopped Vulkan image (W307).')
# W308 (run-0167: Half-Life went black once a game started): it renders its OpenGL in its menu window and shows the
# engine's own window, a popup it never paints (no background brush), over it. On Windows a window that never paints
# leaves the screen as it was, so the game shows through it; here W248 chose the popup as the full screen window and
# drew it alone: black. A window that never had a GDI paint or a Vulkan image is see-through for the full screen choice.
revise('dlls/win32u/ps5drv.c','''    DWORD vk_time;          /* W307: NtGetTickCount of its last Vulkan frame */
''','''    DWORD vk_time;          /* W307: NtGetTickCount of its last Vulkan frame */
    BOOL painted;           /* W308: a GDI flush reached it */
''','Whether a window ever painted (W308).')
revise('dlls/win32u/ps5drv.c','''            if (shape_bits && gpu_layers) apply_shape( window, rect, &target, shape_info, shape_bits );
            /* W307: GDI paints over a Vulkan image the program no longer presents */''','''            window->painted = TRUE;  /* W308 */
            if (shape_bits && gpu_layers) apply_shape( window, rect, &target, shape_info, shape_bits );
            /* W307: GDI paints over a Vulkan image the program no longer presents */''','Whether a window ever painted (W308).')
revise('dlls/win32u/ps5drv.c','''                if (!window->shown) continue;
                if (window->visible.left <= 0 && window->visible.top <= 0 && window->visible.right >= monitor_rect.right &&''','''                if (!window->shown) continue;
                if (!window->painted && !window->vk_pixels) continue;  /* W308: never painted, see-through */
                if (window->visible.left <= 0 && window->visible.top <= 0 && window->visible.right >= monitor_rect.right &&''',
       'A window that never painted is not the full screen window (W308).')
revise('dlls/win32u/ps5drv.c','''                    /* topmost ones too (d23 on hardware: Prince of Persia's window under DXVK is topmost) */
                    if (!window->shown) continue;''','''                    /* topmost ones too (d23 on hardware: Prince of Persia's window under DXVK is topmost) */
                    if (!window->shown) continue;
                    if (!window->painted && !window->vk_pixels) continue;  /* W308 */''',
       'A window that never painted is not the full screen window (W308).')
# W248: every display mode change, with its thread (the guests share explorer's process; kernelbase's PWGUEST
# lines name their threads and it restores the mode when the guest ends).
revise('dlls/win32u/sysparams.c','''    if (is_virtual_desktop() || emulate_modeset) ret = DISP_CHANGE_SUCCESSFUL;
    else ret = user_driver->pChangeDisplaySettings( displays, primary_name, hwnd, flags, lparam );
''','''    if (is_virtual_desktop() || emulate_modeset) ret = DISP_CHANGE_SUCCESSFUL;
    else ret = user_driver->pChangeDisplaySettings( displays, primary_name, hwnd, flags, lparam );
    ERR( "PWSINK mode set %ux%u flags=%#x tid=%04x result=%d\\n", (UINT)displays->dmPelsWidth,
         (UINT)displays->dmPelsHeight, (UINT)flags, (UINT)GetCurrentThreadId(), (int)ret );  /* W248 */
    if (ret == DISP_CHANGE_SUCCESSFUL)
    {
        /* PoP D.6 (Prince of Persia's 800x600 stayed in the corner: the monitor rect the driver reads kept the
         * desktop's 1280x720, and its launcher's window, another process's, lay above the game): the mode
         * itself, for ps5drv's full screen window */
        extern UINT pw_mode_set_width, pw_mode_set_height;

        pw_mode_set_width = displays->dmPelsWidth;
        pw_mode_set_height = displays->dmPelsHeight;
    }
''','Log display mode changes (W248).')
# W310 (Half-Life's Esc menu, W303 run-0172: cut to 512x384 at 640x480): wined3d pins a full-screen window's visible rect
# to the mode it set (D3DKMT_ESCAPE_SET_PRESENT_RECT_WINE). Half-Life grew its window to 640x480 while 400x300 held,
# then set 640x480 with ChangeDisplaySettings; the rect kept 400x300 and the surface stayed 512x384. Each mode a
# thread sets moves its windows' pinned rects to the new mode and gives them their surfaces again.
revise('dlls/win32u/sysparams.c','''        pw_mode_set_width = displays->dmPelsWidth;
        pw_mode_set_height = displays->dmPelsHeight;
    }
''','''        pw_mode_set_width = displays->dmPelsWidth;
        pw_mode_set_height = displays->dmPelsHeight;
    }
    if (ret == DISP_CHANGE_SUCCESSFUL)
    {
        RECT mode_rect = {0, 0, (INT)displays->dmPelsWidth, (INT)displays->dmPelsHeight};
        DWORD tid = GetCurrentThreadId();
        HWND *list = list_window_children( NtUserGetDesktopWindow() );
        UINT n;

        for (n = 0; list && list[n]; n++)
        {
            WND *win;
            BOOL pinned = FALSE;
            RECT was = {0};

            if (get_window_thread( list[n], NULL ) != tid) continue;
            if (!(win = get_win_ptr( list[n] )) || win == WND_OTHER_PROCESS || win == WND_DESKTOP) continue;
            if (!IsRectEmpty( &win->present_rect ) && !EqualRect( &win->present_rect, &mode_rect ))
            {
                was = win->present_rect;
                win->present_rect = mode_rect;
                pinned = TRUE;
            }
            release_win_ptr( win );
            if (!pinned) continue;
            ERR( "PWSINK W310 present rect hwnd=%p %s -> %s\\n", list[n], wine_dbgstr_rect( &was ),
                 wine_dbgstr_rect( &mode_rect ) );
            list[framed++] = list[n];
        }
        if (list) list[framed] = 0;
        w310_frames = list;
    }
''',"A mode change moves the pinned full-screen rects of a thread's windows (W310).")
# W314 (Half-Life froze opening its pause menu, W303 run-0201): W310's SetWindowPos ran with the display devices
# locked; its WM_NCCALCSIZE reached the game's window procedure, which asked for display information and waited on
# that lock in the same thread. The frames change once the lock is released and the new mode is announced.
revise('dlls/win32u/sysparams.c','''    if (ret == DISP_CHANGE_SUCCESSFUL)
    {
        RECT mode_rect = {0, 0, (INT)displays->dmPelsWidth, (INT)displays->dmPelsHeight};
        DWORD tid = GetCurrentThreadId();
        HWND *list = list_window_children( NtUserGetDesktopWindow() );
        UINT n;
''','''    HWND *w310_frames = NULL;  /* W314: given their frames after unlock_display_devices */
    if (ret == DISP_CHANGE_SUCCESSFUL)
    {
        RECT mode_rect = {0, 0, (INT)displays->dmPelsWidth, (INT)displays->dmPelsHeight};
        DWORD tid = GetCurrentThreadId();
        HWND *list = list_window_children( NtUserGetDesktopWindow() );
        UINT n, framed = 0;
''',"W310's window list is kept for after the display lock (W314).")
revise('dlls/win32u/sysparams.c','''    display_mode_changed( TRUE );
    return ret;
}
''','''    display_mode_changed( TRUE );
    if (w310_frames)  /* W314 */
    {
        UINT n;

        for (n = 0; w310_frames[n]; n++)
            NtUserSetWindowPos( w310_frames[n], 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                                SWP_NOACTIVATE | SWP_FRAMECHANGED );
        free( w310_frames );
    }
    return ret;
}
''',"Windows whose pinned rects moved get their frames after the display lock is released (W314).")
# W315 (Half-Life's menu buttons black, W303 run-0201): with the display at 16 bits, CreateCompatibleBitmap makes
# 16-bit device bitmaps; GetDIBits refused every one (ret=0) as upstream only expects 1 and 32-bit ones, so the
# button blend read nothing. A 16 or 24-bit device bitmap is stored as plain BI_RGB, which converts like any DIB.
revise('dlls/win32u/dib.c','''    if (!is_bitmapobj_dib( bmp ) && (src_info->bmiHeader.biBitCount != 1 && src_info->bmiHeader.biBitCount != 32))''','''    if (!is_bitmapobj_dib( bmp ) && (src_info->bmiHeader.biBitCount != 1 && src_info->bmiHeader.biBitCount != 16 &&
                                     src_info->bmiHeader.biBitCount != 24 && src_info->bmiHeader.biBitCount != 32))''',"GetDIBits reads 16 and 24-bit device bitmaps (W315).")
# W251 (W249: SuperMarioKart's 64 MiB placed map found no flexible memory next to explorer): the placed range is
# a reservation until RADV maps its alias there; then it is read/write.
revise('dlls/win32u/vulkan.c','''        if (NtAllocateVirtualMemory( GetCurrentProcess(), &placed_info.pPlacedAddress, zero_bits,
                                     &alloc_size, MEM_COMMIT, PAGE_READWRITE ))''','''#ifdef __ORBIS__
        /* W251: committed without access, a reservation on Orbis: RADV's alias replaces it (W169) */
        if (NtAllocateVirtualMemory( GetCurrentProcess(), &placed_info.pPlacedAddress, zero_bits,
                                     &alloc_size, MEM_COMMIT, PAGE_NOACCESS ))
#else
        if (NtAllocateVirtualMemory( GetCurrentProcess(), &placed_info.pPlacedAddress, zero_bits,
                                     &alloc_size, MEM_COMMIT, PAGE_READWRITE ))
#endif''','A placed Vulkan map takes no memory for its placeholder (W251).')
revise('dlls/win32u/vulkan.c','''        memory->vm_map = placed_info.pPlacedAddress;
''','''        memory->vm_map = placed_info.pPlacedAddress;
#ifdef __ORBIS__
        {
            /* W251: Wine's view of the range, now RADV's direct-memory alias, is read/write */
            void *addr = placed_info.pPlacedAddress;
            SIZE_T size = memory->size;
            ULONG old;
            NTSTATUS status = NtProtectVirtualMemory( GetCurrentProcess(), &addr, &size, PAGE_READWRITE, &old );

            if (status) ERR( "PWVK placed map %p protection status %#x\\n", placed_info.pPlacedAddress, (int)status );
        }
#endif
''','A placed Vulkan map takes no memory for its placeholder (W251).')
# W254 (W252: Vice City vanished during its device re-creation after the movies, the i386 MangoHud off): the Vulkan
# lifecycle calls of the threads of explorer's 32-bit world log a begin and an end.
revise('dlls/win32u/vulkan.c','''static struct vulkan_funcs vulkan_funcs =
{''','''/* W254: begin/end lines for the threads of explorer's 32-bit world (have_procs32, class.c W236) */
static inline BOOL pw32_traced(void)
{
    extern BOOL have_procs32;
    return have_procs32 && NtCurrentTeb()->WowTebOffset;
}

/* alpha-1: begin and end lines only with OrbisDesk's trace switch (platform/ps4/pw_trace.h); a failed call logs */
extern int pw_trace_enabled( void );

static VkResult pw32_vkCreateInstance( const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator,
                                       VkInstance *instance )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();
    VkResult res;

    if (traced) ERR( "PWVK32 begin vkCreateInstance\\n" );
    res = win32u_vkCreateInstance( info, allocator, instance );
    if (traced || (world && res)) ERR( "PWVK32 end vkCreateInstance res=%d\\n", res );
    return res;
}

static void pw32_vkDestroyInstance( VkInstance instance, const VkAllocationCallbacks *allocator )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();

    if (traced) ERR( "PWVK32 begin vkDestroyInstance %p\\n", instance );
    win32u_vkDestroyInstance( instance, allocator );
    if (traced) ERR( "PWVK32 end vkDestroyInstance\\n" );
}

static VkResult pw32_vkCreateDevice( VkPhysicalDevice physical_device, const VkDeviceCreateInfo *info,
                                     const VkAllocationCallbacks *allocator, VkDevice *device )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();
    VkResult res;

    if (traced) ERR( "PWVK32 begin vkCreateDevice queues=%u extensions=%u\\n", info->queueCreateInfoCount,
                     info->enabledExtensionCount );
    res = win32u_vkCreateDevice( physical_device, info, allocator, device );
    if (traced || (world && res)) ERR( "PWVK32 end vkCreateDevice res=%d device=%p\\n", res, res ? NULL : *device );
    return res;
}

static void pw32_vkDestroyDevice( VkDevice device, const VkAllocationCallbacks *allocator )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();

    if (traced) ERR( "PWVK32 begin vkDestroyDevice %p\\n", device );
    win32u_vkDestroyDevice( device, allocator );
    if (traced) ERR( "PWVK32 end vkDestroyDevice\\n" );
}

static VkResult pw32_vkCreateWin32SurfaceKHR( VkInstance instance, const VkWin32SurfaceCreateInfoKHR *info,
                                              const VkAllocationCallbacks *allocator, VkSurfaceKHR *surface )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();
    VkResult res;

    if (traced) ERR( "PWVK32 begin vkCreateWin32SurfaceKHR hwnd=%p\\n", info->hwnd );
    res = win32u_vkCreateWin32SurfaceKHR( instance, info, allocator, surface );
    if (traced || (world && res)) ERR( "PWVK32 end vkCreateWin32SurfaceKHR res=%d\\n", res );
    return res;
}

static void pw32_vkDestroySurfaceKHR( VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();

    if (traced) ERR( "PWVK32 begin vkDestroySurfaceKHR\\n" );
    win32u_vkDestroySurfaceKHR( instance, surface, allocator );
    if (traced) ERR( "PWVK32 end vkDestroySurfaceKHR\\n" );
}

static VkResult pw32_vkCreateSwapchainKHR( VkDevice device, const VkSwapchainCreateInfoKHR *info,
                                           const VkAllocationCallbacks *allocator, VkSwapchainKHR *swapchain )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();
    VkResult res;

    if (traced) ERR( "PWVK32 begin vkCreateSwapchainKHR %ux%u images=%u old=%s\\n", info->imageExtent.width,
                     info->imageExtent.height, info->minImageCount, info->oldSwapchain ? "yes" : "no" );
    res = win32u_vkCreateSwapchainKHR( device, info, allocator, swapchain );
    if (traced || (world && res)) ERR( "PWVK32 end vkCreateSwapchainKHR res=%d\\n", res );
    return res;
}

static void pw32_vkDestroySwapchainKHR( VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *allocator )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled();

    if (traced) ERR( "PWVK32 begin vkDestroySwapchainKHR\\n" );
    win32u_vkDestroySwapchainKHR( device, swapchain, allocator );
    if (traced) ERR( "PWVK32 end vkDestroySwapchainKHR\\n" );
}

static VkResult pw32_vkAllocateMemory( VkDevice device, const VkMemoryAllocateInfo *info,
                                       const VkAllocationCallbacks *allocator, VkDeviceMemory *memory )
{
    BOOL world = pw32_traced(), traced = world && pw_trace_enabled() && info->allocationSize >= 0x1000000;
    VkResult res;

    if (traced) ERR( "PWVK32 begin vkAllocateMemory %#llx type=%u\\n", (unsigned long long)info->allocationSize,
                     info->memoryTypeIndex );
    res = win32u_vkAllocateMemory( device, info, allocator, memory );
    if (traced || (res && world))
        ERR( "PWVK32 end vkAllocateMemory %#llx res=%d\\n", (unsigned long long)info->allocationSize, res );
    return res;
}

static struct vulkan_funcs vulkan_funcs =
{''','Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkAllocateMemory = win32u_vkAllocateMemory,''','''    .p_vkAllocateMemory = pw32_vkAllocateMemory,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkCreateDevice = win32u_vkCreateDevice,''','''    .p_vkCreateDevice = pw32_vkCreateDevice,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkCreateInstance = win32u_vkCreateInstance,''','''    .p_vkCreateInstance = pw32_vkCreateInstance,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkCreateSwapchainKHR = win32u_vkCreateSwapchainKHR,''','''    .p_vkCreateSwapchainKHR = pw32_vkCreateSwapchainKHR,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkCreateWin32SurfaceKHR = win32u_vkCreateWin32SurfaceKHR,''','''    .p_vkCreateWin32SurfaceKHR = pw32_vkCreateWin32SurfaceKHR,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkDestroyDevice = win32u_vkDestroyDevice,''','''    .p_vkDestroyDevice = pw32_vkDestroyDevice,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkDestroyInstance = win32u_vkDestroyInstance,''','''    .p_vkDestroyInstance = pw32_vkDestroyInstance,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkDestroySurfaceKHR = win32u_vkDestroySurfaceKHR,''','''    .p_vkDestroySurfaceKHR = pw32_vkDestroySurfaceKHR,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
revise('dlls/win32u/vulkan.c','''    .p_vkDestroySwapchainKHR = win32u_vkDestroySwapchainKHR,''','''    .p_vkDestroySwapchainKHR = pw32_vkDestroySwapchainKHR,  /* W254 */''',
       'Vulkan lifecycle calls of 32-bit programs are traced (W254).')
# W266 (W264: Call of Duty's "zink: could not create swapchain" after a surface for hwnd 0): the surface capabilities
# of explorer's 32-bit world, on a failure (a surface whose hwnd is no window gets VK_ERROR_SURFACE_LOST_KHR at once)
# and when the extents change.
revise('dlls/win32u/vulkan.c','''static struct vulkan_funcs vulkan_funcs =
{''','''/* W266: a 32-bit program's surface capabilities, on a failure and when the extents change */
static void pw32_trace_surface_caps( VkSurfaceKHR client_surface, VkResult res, const VkSurfaceCapabilitiesKHR *caps )
{
    static UINT last[6];
    struct surface *surface = client_surface ? surface_from_handle( client_surface ) : NULL;
    HWND hwnd = surface ? surface->hwnd : 0;
    UINT now[6];

    if (res)
    {
        ERR( "PWVK32 surface caps hwnd=%p window=%d res=%d\\n", hwnd, hwnd && NtUserIsWindow( hwnd ) ? 1 : 0, res );
        return;
    }
    now[0] = caps->currentExtent.width;
    now[1] = caps->currentExtent.height;
    now[2] = caps->minImageExtent.width;
    now[3] = caps->minImageExtent.height;
    now[4] = caps->maxImageExtent.width;
    now[5] = caps->maxImageExtent.height;
    if (!memcmp( last, now, sizeof(now) )) return;
    memcpy( last, now, sizeof(now) );
    ERR( "PWVK32 surface caps hwnd=%p window=%d current=%ux%u min=%ux%u max=%ux%u images=%u-%u\\n", hwnd,
         hwnd && NtUserIsWindow( hwnd ) ? 1 : 0, now[0], now[1], now[2], now[3], now[4], now[5],
         caps->minImageCount, caps->maxImageCount );
}

static VkResult pw32_vkGetPhysicalDeviceSurfaceCapabilitiesKHR( VkPhysicalDevice physical_device, VkSurfaceKHR surface,
                                                                VkSurfaceCapabilitiesKHR *capabilities )
{
    VkResult res = win32u_vkGetPhysicalDeviceSurfaceCapabilitiesKHR( physical_device, surface, capabilities );

    if (pw32_traced()) pw32_trace_surface_caps( surface, res, capabilities );
    return res;
}

static VkResult pw32_vkGetPhysicalDeviceSurfaceCapabilities2KHR( VkPhysicalDevice physical_device,
                                                                 const VkPhysicalDeviceSurfaceInfo2KHR *surface_info,
                                                                 VkSurfaceCapabilities2KHR *capabilities )
{
    VkResult res = win32u_vkGetPhysicalDeviceSurfaceCapabilities2KHR( physical_device, surface_info, capabilities );

    if (pw32_traced()) pw32_trace_surface_caps( surface_info->surface, res, &capabilities->surfaceCapabilities );
    return res;
}

static struct vulkan_funcs vulkan_funcs =
{''','The surface capabilities of 32-bit programs are traced (W266).')
revise('dlls/win32u/vulkan.c','''    .p_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = win32u_vkGetPhysicalDeviceSurfaceCapabilitiesKHR,''',
       '''    .p_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = pw32_vkGetPhysicalDeviceSurfaceCapabilitiesKHR,  /* W266 */''',
       'The surface capabilities of 32-bit programs are traced (W266).')
revise('dlls/win32u/vulkan.c','''    .p_vkGetPhysicalDeviceSurfaceCapabilities2KHR = win32u_vkGetPhysicalDeviceSurfaceCapabilities2KHR,''',
       '''    .p_vkGetPhysicalDeviceSurfaceCapabilities2KHR = pw32_vkGetPhysicalDeviceSurfaceCapabilities2KHR,  /* W266 */''',
       'The surface capabilities of 32-bit programs are traced (W266).')
# W255 (W253: Vice City ended silently as its movie's video threads ended): a swapchain's image stays a GPU layer of a
# window whose lookup failed (VMR7's video child destroyed before its swapchain); every window still showing it
# drops it before Mesa frees the image, which the sink's GPU would otherwise read.
revise('dlls/win32u/ps5drv.c','''    if (window && window->vk_pixels && window->vk_swapchain == swapchain)
    {
        window->vk_pixels = NULL;
        present_screen();
    }
    screen_lock_leave();
}''','''    {
        UINT i, cleared = 0;

        if (window && window->vk_pixels && window->vk_swapchain == swapchain)
        {
            window->vk_pixels = NULL;
            cleared++;
        }
        else  /* W255: the window is gone or shows another swapchain: any window still showing this one */
        {
            for (i = 0; i < window_count; i++)
                if (windows[i].vk_pixels && windows[i].vk_swapchain == swapchain)
                {
                    windows[i].vk_pixels = NULL;
                    cleared++;
                }
        }
        fprintf( stderr, "PWVK forget swapchain=%#llx hwnd=%p window=%p cleared=%u\\n", (unsigned long long)swapchain,
                 hwnd, window ? window->hwnd : NULL, cleared );
        if (cleared) present_screen();
    }
    screen_lock_leave();
}''','A destroyed swapchain leaves no GPU layer behind (W255).')
# W256 (Vice City showed the desktop's arrow over the game): in a full-screen window (W248) the sink draws the
# pointer only while the window under it is that window's and its cursor is the program's own (created, from a
# file, or from its modules); user32's cursors and no cursor (ShowCursor(FALSE)) hide it. ps5drv had no SetCursor.
revise('dlls/win32u/cursoricon.c','''BOOL process_wine_setcursor( HWND hwnd, HWND window, HCURSOR handle )
{''','''/* OrbisDesk W256 (ps5drv.c ps5_SetCursor): 1 when the cursor is the program's own (created by it or loaded from
 * a file: no module; or from one of its modules), 0 for user32's (LoadCursor(NULL, ...), the classes' arrow),
 * -1 for none */
int pw_cursor_kind( HCURSOR handle )
{
    static const WCHAR user32W[] = {'u','s','e','r','3','2','.','d','l','l'};
    struct cursoricon_object *obj;
    UINT length, n = ARRAY_SIZE(user32W);
    int kind = 1;

    if (!handle || !(obj = get_icon_ptr( handle ))) return -1;
    length = obj->module.Length / sizeof(WCHAR);
    if (length >= n && !wcsnicmp( obj->module.Buffer + length - n, user32W, n ) &&
        (length == n || obj->module.Buffer[length - n - 1] == '\\\\'))
        kind = 0;
    release_user_handle_ptr( obj );
    return kind;
}

BOOL process_wine_setcursor( HWND hwnd, HWND window, HCURSOR handle )
{''',"The driver can tell the program's cursors from user32's (W256).")
revise('dlls/win32u/ps5drv.c','''/* screen_lock held */
static void present_screen(void)
''','''/* W256: in a full-screen window the sink draws the pointer only with a cursor over it (W261: any; W256 wanted the
 * program's own) */
extern int pw_cursor_kind( HCURSOR handle );        /* cursoricon.c: 1 the program's, 0 user32's, -1 none */
extern void pw_wine_pointer_hidden( int hidden );   /* the sink */
static pthread_mutex_t pointer_lock = PTHREAD_MUTEX_INITIALIZER;  /* after screen_lock, before the sink's */
static HWND pointer_full, pointer_window;
static HCURSOR pointer_cursor;
static int pointer_kind = -1, pointer_hidden = -1;

/* pointer_lock held */
static void update_pointer(void)
{
    /* W261 (Portal's menus set user32's arrow): only no cursor hides it; the overlay's cursor mode can show or
     * hide it anyway (pw_wine_sink_ps4.c pointer_off) */
    int hidden = pointer_full && pointer_kind < 0;

    if (hidden == pointer_hidden) return;
    pointer_hidden = hidden;
    pw_wine_pointer_hidden( hidden );
    fprintf( stderr, "PWSINK cursor hidden=%d full=%p window=%p cursor=%p kind=%d\\n", hidden, pointer_full,
             pointer_window, pointer_cursor, pointer_kind );
}

/* screen_lock held: the window shown full screen, or NULL */
static void set_pointer_full( HWND hwnd )
{
    pthread_mutex_lock( &pointer_lock );
    pointer_full = hwnd;
    update_pointer();
    pthread_mutex_unlock( &pointer_lock );
}

/* screen_lock held */
static void present_screen(void)
''','The pointer state of a full-screen window (W256).')
revise('dlls/win32u/ps5drv.c','''                shown_full = now;
''','''                shown_full = now;
                set_pointer_full( now );  /* W256 */
''','A full-screen window changes the pointer rule (W256).')
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_SetCursorPos( INT x, INT y )
''','''/* W256: the cursor of the window under the pointer (WM_WINE_SETCURSOR, on that window's thread); NULL while
 * its display count is below 0. The user lock is taken here, before pointer_lock, never under it. */
static void ps5_SetCursor( HWND hwnd, HCURSOR cursor )
{
    int kind = pw_cursor_kind( cursor );
    HWND top = hwnd ? NtUserGetAncestor( hwnd, GA_ROOT ) : NULL;

    pthread_mutex_lock( &pointer_lock );
    pointer_window = top;
    pointer_cursor = cursor;
    pointer_kind = kind;
    update_pointer();
    pthread_mutex_unlock( &pointer_lock );
}

static BOOL ps5_SetCursorPos( INT x, INT y )
''','ps5drv has SetCursor (W256).')
revise('dlls/win32u/ps5drv.c','''    .pSetCursorPos = ps5_SetCursorPos,
''','''    .pSetCursorPos = ps5_SetCursorPos,
    .pSetCursor = ps5_SetCursor,  /* W256 */
''','ps5drv has SetCursor (W256).')
# W256 (W255: the screen froze after Salir on Vice City; the terminated guest never destroyed its swapchain): the
# forget that window destruction does is logged with its reason, and the next stacks handed to the sink are listed.
revise('dlls/win32u/ps5drv.c','''static RECT monitor_rect;   /* W248: the primary monitor, the display mode a game set (WindowPosChanged) */
''','''static RECT monitor_rect;   /* W248: the primary monitor, the display mode a game set (WindowPosChanged) */
static UINT pw_stack_log;   /* W256: stacks to list after a window with a Vulkan image went */
''','The stacks after a window with a Vulkan image went are listed (W256).')
revise('dlls/win32u/ps5drv.c','''        /* the sink takes 65 layers (pw_wine_sink_ps4.c MAX_LAYERS) */
        if (count <= 65 && !pw_wine_present_layers( layers, count, view_width, view_height )) return;''','''        if (pw_stack_log)  /* W256: flags 0x1 is a Vulkan image read by address */
        {
            pw_stack_log--;
            for (i = 0; i < count; i++)
                fprintf( stderr, "PWSINK stack %u/%u pixels=%p rect=(%d,%d)-(%d,%d) flags=%#x source=%ux%u\\n", i, count,
                         layers[i].pixels, layers[i].left, layers[i].top, layers[i].right, layers[i].bottom,
                         layers[i].flags, layers[i].source_width, layers[i].source_height );
        }
        /* the sink takes 65 layers (pw_wine_sink_ps4.c MAX_LAYERS) */
        if (count <= 65 && !pw_wine_present_layers( layers, count, view_width, view_height )) return;''',
       'The stacks after a window with a Vulkan image went are listed (W256).')
revise('dlls/win32u/ps5drv.c','''        fprintf( stderr, "PWBOOT window_gone hwnd=%p\\n", windows[i].hwnd );
''','''        fprintf( stderr, "PWBOOT window_gone hwnd=%p\\n", windows[i].hwnd );
        if (windows[i].vk_pixels)  /* W256: its Vulkan image goes with the window */
        {
            fprintf( stderr, "PWVK forget swapchain=%#llx hwnd=%p reason=window_gone\\n",
                     (unsigned long long)windows[i].vk_swapchain, windows[i].hwnd );
            pw_stack_log = 3;
        }
''','A dead window takes its Vulkan image along, logged (W256).')
revise('dlls/win32u/ps5drv.c','''        UINT index = window - windows;

        free_pixels( window->pixels );''','''        UINT index = window - windows;

        if (window->vk_pixels)  /* W256: its Vulkan image goes with the window */
        {
            fprintf( stderr, "PWVK forget swapchain=%#llx hwnd=%p reason=destroy_window\\n",
                     (unsigned long long)window->vk_swapchain, hwnd );
            pw_stack_log = 3;
        }
        free_pixels( window->pixels );''','A destroyed window takes its Vulkan image along, logged (W256).')
# W265 (W263: Age of Empires II offered nothing above 800x600): display modes up to 1920x1080 above the 1280x720
# desktop, from a fixed list; ps5drv shows the full-screen window of a larger mode whole (GPU layers) and the
# pointer reaches it.
revise('dlls/win32u/sysparams.c','''    static SIZE default_sizes[] =
    {
        /* 4:3 */
        { 640,  480},
        { 800,  600},
        {1024,  768},
        {1152,  864},
        {1280,  960},
        {1600, 1200},
        /* 16:9 */
        { 960,  540},
        {1280,  720},
        {1600,  900},
        {1920, 1080},
        {2560, 1440},
        {2880, 1620},
        {3200, 1800},
        /* 16:10 */
        {1440,  900},
        {1680, 1050},
        {1920, 1200},
        {2560, 1600},
        /* 3:2 */
        {1440,  960},
        {1920, 1280},
        /* 21:9 ultra-wide */
        {2560, 1080},
        /* 12:5 */
        {1920,  800},
        {3840, 1600},
        /* 5:4 */
        {1280, 1024},
        /* 5:3 */
        {1280,  768},
    };''','''    /* OrbisDesk W265: the sizes a game may choose; ps5drv shows the one set full screen, scaled (W248).
     * W306 (run-0161: Half-Life's saved 400x300 was refused, DISP_CHANGE_BADMODE, and it drew 400x300 in the corner of
     * the 640x480 it had set before): the small 4:3 modes Windows drivers offer too */
    static SIZE default_sizes[] =
    {
        { 320,  240}, { 400,  300}, { 512,  384}, { 640,  480}, { 800,  600}, {1024,  768}, {1152,  864}, {1280,  720},
        {1280,  960}, {1280, 1024}, {1366,  768}, {1600,  900}, {1920, 1080},
    };''','The display mode sizes offered (W265).')
# RESOLUCION (overlay; 06.39 run-0045: 960x540 refused, DISP_CHANGE_BADMODE): 960x540 is accepted, set as the
# 1280x720 mode at that size, without being offered. 06.40 offered it, and the list is sorted by size: every larger
# mode moved one place, and GTA IV, which keeps its mode by place, started at 1152x864 instead of 1280x720 (06.42
# run-0054). The list stays W265's.
revise('dlls/win32u/sysparams.c','''    if ((source_mode = find_display_mode( source->modes, full_mode )) && source_mode != full_mode)
    {
        POINTL position = full_mode->dmPosition;
        *full_mode = *source_mode;
        full_mode->dmFields |= DM_POSITION;
        full_mode->dmPosition = position;
    }

    return source_mode != NULL;
}''','''    source_mode = find_display_mode( source->modes, full_mode );
#ifdef __ORBIS__
    if (!source_mode && full_mode->dmPelsWidth == 960 && full_mode->dmPelsHeight == 540)
    {
        /* OrbisDesk RESOLUCION: 960x540, not in the list (games that keep a mode by its place keep their mode) */
        DEVMODEW wide = *full_mode;
        const DEVMODEW *base;

        wide.dmPelsWidth = 1280;
        wide.dmPelsHeight = 720;
        if ((base = find_display_mode( source->modes, &wide )))
        {
            POINTL position = full_mode->dmPosition;
            *full_mode = *base;
            full_mode->dmPelsWidth = 960;
            full_mode->dmPelsHeight = 540;
            full_mode->dmFields |= DM_POSITION;
            full_mode->dmPosition = position;
            return TRUE;
        }
    }
#endif
    if (source_mode && source_mode != full_mode)
    {
        POINTL position = full_mode->dmPosition;
        *full_mode = *source_mode;
        full_mode->dmFields |= DM_POSITION;
        full_mode->dmPosition = position;
    }

    return source_mode != NULL;
}''','RESOLUCION sets 960x540 without offering it in the mode list.')
revise('dlls/win32u/sysparams.c','''static DEVMODEW *get_virtual_modes( const DEVMODEW *initial, const DEVMODEW *maximum,
                                    const DEVMODEW *host_modes, UINT host_modes_count, UINT32 *modes_count )
{
    UINT depths[] = {8, 16, initial->dmBitsPerPel}, freqs[] = {60, -1}, sizes_count, i, j, f, count = 0;''','''static DEVMODEW *get_virtual_modes( const DEVMODEW *initial, const DEVMODEW *physical_maximum,
                                    const DEVMODEW *host_modes, UINT host_modes_count, UINT32 *modes_count )
{
    /* OrbisDesk W265: modes up to 1920x1080 above a smaller desktop (1280x720); the physical mode stays the
     * desktop's, ps5drv shows a full-screen window of the mode set scaled to the output (W248) */
    DEVMODEW pw_maximum = *physical_maximum;
    const DEVMODEW *maximum = &pw_maximum;
    UINT depths[] = {8, 16, initial->dmBitsPerPel}, freqs[] = {60, -1}, sizes_count, i, j, f, count = 0;''',
       'Display modes above the desktop size (W265).')
revise('dlls/win32u/sysparams.c','''    vertical = initial->dmPelsHeight > initial->dmPelsWidth;
''','''    vertical = initial->dmPelsHeight > initial->dmPelsWidth;
    if (!vertical)
    {
        pw_maximum.dmPelsWidth = max( pw_maximum.dmPelsWidth, 1920 );
        pw_maximum.dmPelsHeight = max( pw_maximum.dmPelsHeight, 1080 );
    }
''','Display modes above the desktop size (W265).')
revise('dlls/win32u/ps5drv.c','''            view_width = min( (UINT)monitor_rect.right, screen_width );
            view_height = min( (UINT)monitor_rect.bottom, screen_height );''','''            /* W265: a mode larger than the desktop too: the windows' layers are in its coordinates */
            view_width = min( (UINT)monitor_rect.right, 3840 );
            view_height = min( (UINT)monitor_rect.bottom, 2160 );''','A full screen mode larger than the desktop is shown whole (W265).')
revise('dlls/win32u/ps5drv.c','''static RECT monitor_rect;   /* W248: the primary monitor, the display mode a game set (WindowPosChanged) */
''','''static RECT monitor_rect;   /* W248: the primary monitor, the display mode a game set (WindowPosChanged) */
/* W265: the pointer's bounds: the desktop, or a larger display mode a game set */
static UINT input_width(void) { return max( screen_width, (UINT)max( monitor_rect.right, 0 ) ); }
static UINT input_height(void) { return max( screen_height, (UINT)max( monitor_rect.bottom, 0 ) ); }
''','The pointer reaches a mode larger than the desktop (W265).')
revise('dlls/win32u/ps5drv.c','''            cursor.x = min( max( event.x, 0 ), (INT)screen_width - 1 );
            cursor.y = min( max( event.y, 0 ), (INT)screen_height - 1 );''','''            cursor.x = min( max( event.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( event.y, 0 ), (INT)input_height() - 1 );''','The pointer reaches a mode larger than the desktop (W265).')
revise('dlls/win32u/ps5drv.c','''            cursor.x = min( max( cursor.x + event.x, 0 ), (INT)screen_width - 1 );
            cursor.y = min( max( cursor.y + event.y, 0 ), (INT)screen_height - 1 );''','''            cursor.x = min( max( cursor.x + event.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( cursor.y + event.y, 0 ), (INT)input_height() - 1 );''','The pointer reaches a mode larger than the desktop (W265).')
# W269 (W267: Call of Duty ended with status 3 with nothing on screen): the window texts that 32-bit threads set
# (static controls, dialogs, message boxes, titles). Read only.
revise('dlls/win32u/defwnd.c','''    TRACE( "%p, %s\\n", hwnd, debugstr_w(str) );
''','''    TRACE( "%p, %s\\n", hwnd, debugstr_w(str) );
#ifdef __ORBIS__
    if (str && NtCurrentTeb()->WowTebOffset)  /* W269: a 32-bit thread's window text */
    {
        static LONG pw_texts;

        if (InterlockedIncrement( &pw_texts ) <= 300) ERR( "PWTEXT hwnd=%p text=%s\\n", hwnd, debugstr_w(str) );
    }
#endif
''','The window texts 32-bit threads set are traced (W269).')
# W272 (W270: NFS U2 and Quake 3 move only while input arrives; the server wakes on time): a 32-bit thread's
# message wait, acquire or present that takes over 100 ms, and what ended the wait. Traces only.
revise('dlls/win32u/message.c','''/* wait for message or signaled handle */
static DWORD wait_message(''','''#ifdef __ORBIS__
/* W272 (W270: NFS U2 and Quake 3 move only while input arrives): a 32-bit thread's message wait over 100 ms,
 * the timeout it asked for ("late": under 100 ms asked, over 100 ms past it) and what ended it: its queue, one of
 * its handles, the timeout or an APC. At most 150 lines a thread, 3000 in all. */
static LONG pw_msgwait_lines, pw_msgwait_tids[128], pw_msgwait_counts[128];

static void pw_msgwait_note( DWORD count, DWORD timeout, DWORD wake_mask, DWORD changed_mask, DWORD flags,
                             DWORD ret, LONGLONG took )
{
    LONG tid = GetCurrentThreadId();
    LONGLONG ms = took / 10000;
    const char *woke = ret == WAIT_TIMEOUT ? "timeout" : ret == count - 1 ? "queue" : ret < count - 1 ? "handle" :
                       ret == STATUS_USER_APC ? "apc" : "other";
    unsigned int i;
    extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */

    if (!pw_trace_enabled() || InterlockedIncrement( &pw_msgwait_lines ) > 3000) return;
    for (i = 0; i < ARRAY_SIZE(pw_msgwait_tids); i++)
    {
        LONG owner = InterlockedCompareExchange( &pw_msgwait_tids[i], tid, 0 );

        if (owner && owner != tid) continue;
        if (InterlockedIncrement( &pw_msgwait_counts[i] ) > 150) return;
        ERR( "PWWAIT msg thread=%04x took_ms=%d asked_ms=%d%s woke=%s ret=%#x handles=%d wake_mask=%#x "
             "changed_mask=%#x flags=%#x\\n", (int)tid, (int)ms, timeout == INFINITE ? -1 : (int)timeout,
             timeout < 100 && ms > timeout + 100 ? " late" : "", woke, (int)ret, (int)count - 1, (int)wake_mask,
             (int)changed_mask, (int)flags );
        return;
    }
}
#endif

/* wait for message or signaled handle */
static DWORD wait_message(''','A 32-bit thread message wait over 100 ms is traced (W272).')
revise('dlls/win32u/message.c','''    LARGE_INTEGER time, now, *abs;
    void *ret_ptr;
    ULONG ret_len;
    HANDLE event;
    DWORD ret;
''','''    LARGE_INTEGER time, now, *abs;
    void *ret_ptr;
    ULONG ret_len;
    HANDLE event;
    DWORD ret;
#ifdef __ORBIS__
    LARGE_INTEGER pw_start, pw_end;  /* W272 */
#endif
''','The message wait is timed (W272).')
revise('dlls/win32u/message.c','''    do ret = NtWaitForMultipleObjects( count, handles, type, !!(flags & MWMO_ALERTABLE), abs );
    while (ret == count - 1 && !process_driver_events( QS_ALLINPUT, wake_mask, changed_mask ));
''','''#ifdef __ORBIS__
    NtQueryPerformanceCounter( &pw_start, NULL );  /* W272 */
#endif
    do ret = NtWaitForMultipleObjects( count, handles, type, !!(flags & MWMO_ALERTABLE), abs );
    while (ret == count - 1 && !process_driver_events( QS_ALLINPUT, wake_mask, changed_mask ));
#ifdef __ORBIS__
    if (NtCurrentTeb()->WowTebOffset)
    {
        NtQueryPerformanceCounter( &pw_end, NULL );
        if (pw_end.QuadPart - pw_start.QuadPart > 1000000)
            pw_msgwait_note( count, timeout, wake_mask, changed_mask, flags, ret, pw_end.QuadPart - pw_start.QuadPart );
    }
#endif
''','The message wait is timed (W272).')
# W273 (W272: Quake 3's dinput polls with MsgWaitForMultipleObjectsEx(0, NULL, 0, QS_ALLINPUT, 0) every frame; idle,
# each call took ~966 ms and ended on the queue: the loop waited again while the server signaled the queue and
# process_driver_events found nothing for the mask). A zero timeout waits once: when the queue wakes it with
# nothing for the mask, the result is WAIT_TIMEOUT, as the next wait (deadline passed) would return. The first
# wait and the loop count of a slow call are traced, to find the stale signal.
revise('dlls/win32u/message.c','''    do ret = NtWaitForMultipleObjects( count, handles, type, !!(flags & MWMO_ALERTABLE), abs );
    while (ret == count - 1 && !process_driver_events( QS_ALLINPUT, wake_mask, changed_mask ));
#ifdef __ORBIS__
    if (NtCurrentTeb()->WowTebOffset)''','''#ifdef __ORBIS__
    {
        LARGE_INTEGER pw_first = {{0}};
        unsigned int pw_loops = 0;

        for (;;)
        {
            ret = NtWaitForMultipleObjects( count, handles, type, !!(flags & MWMO_ALERTABLE), abs );
            if (!pw_loops++) NtQueryPerformanceCounter( &pw_first, NULL );
            if (ret != count - 1 || process_driver_events( QS_ALLINPUT, wake_mask, changed_mask )) break;
            if (!timeout)
            {
                ret = WAIT_TIMEOUT;
                break;
            }
        }
        if (NtCurrentTeb()->WowTebOffset && pw_loops > 1)
        {
            static LONG lines;
            extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */
            NtQueryPerformanceCounter( &pw_end, NULL );
            if (pw_end.QuadPart - pw_start.QuadPart > 1000000 && pw_trace_enabled() && InterlockedIncrement( &lines ) <= 300)
                ERR( "PWWAIT msgloop thread=%04x asked_ms=%d loops=%u first_ms=%d took_ms=%d ret=%#x\\n",
                     (int)GetCurrentThreadId(), timeout == INFINITE ? -1 : (int)timeout, pw_loops,
                     (int)((pw_first.QuadPart - pw_start.QuadPart) / 10000),
                     (int)((pw_end.QuadPart - pw_start.QuadPart) / 10000), (int)ret );
        }
    }
#else
    do ret = NtWaitForMultipleObjects( count, handles, type, !!(flags & MWMO_ALERTABLE), abs );
    while (ret == count - 1 && !process_driver_events( QS_ALLINPUT, wake_mask, changed_mask ));
#endif
#ifdef __ORBIS__
    if (NtCurrentTeb()->WowTebOffset)''','A zero-timeout message wait waits once (W273).')
revise('dlls/win32u/vulkan.c','''static struct vulkan_funcs vulkan_funcs =
{''','''/* W272 (W270: NFS U2 and Quake 3 move only while input arrives): a 32-bit thread's acquire or present that
 * takes over 100 ms (a stall in the swapchain rather than in a wait), the first 600 */
static void pw32_vk_slow( const char *what, const LARGE_INTEGER *start, VkResult res, uint64_t timeout )
{
    static LONG lines;
    LARGE_INTEGER end;
    LONGLONG ms;
    extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */

    NtQueryPerformanceCounter( &end, NULL );
    ms = (end.QuadPart - start->QuadPart) / 10000;
    if (ms < 100 || !pw_trace_enabled() || InterlockedIncrement( &lines ) > 600) return;
    ERR( "PWWAIT vk thread=%04x %s took_ms=%d timeout_ms=%d res=%d\\n", (int)GetCurrentThreadId(), what, (int)ms,
         timeout == UINT64_MAX ? -1 : (int)min( timeout / 1000000, 0x7fffffff ), res );
}

static VkResult pw32_vkAcquireNextImageKHR( VkDevice client_device, VkSwapchainKHR client_swapchain, uint64_t timeout,
                                            VkSemaphore client_semaphore, VkFence client_fence, uint32_t *image_index )
{
    LARGE_INTEGER start;
    VkResult res;

    if (!NtCurrentTeb()->WowTebOffset)
        return win32u_vkAcquireNextImageKHR( client_device, client_swapchain, timeout, client_semaphore, client_fence,
                                             image_index );
    NtQueryPerformanceCounter( &start, NULL );
    res = win32u_vkAcquireNextImageKHR( client_device, client_swapchain, timeout, client_semaphore, client_fence,
                                        image_index );
    pw32_vk_slow( "vkAcquireNextImageKHR", &start, res, timeout );
    return res;
}

static VkResult pw32_vkAcquireNextImage2KHR( VkDevice client_device, const VkAcquireNextImageInfoKHR *acquire_info,
                                             uint32_t *image_index )
{
    LARGE_INTEGER start;
    VkResult res;

    if (!NtCurrentTeb()->WowTebOffset) return win32u_vkAcquireNextImage2KHR( client_device, acquire_info, image_index );
    NtQueryPerformanceCounter( &start, NULL );
    res = win32u_vkAcquireNextImage2KHR( client_device, acquire_info, image_index );
    pw32_vk_slow( "vkAcquireNextImage2KHR", &start, res, acquire_info->timeout );
    return res;
}

static VkResult pw32_vkQueuePresentKHR( VkQueue client_queue, const VkPresentInfoKHR *client_present_info )
{
    LARGE_INTEGER start;
    VkResult res;

    if (!NtCurrentTeb()->WowTebOffset) return win32u_vkQueuePresentKHR( client_queue, client_present_info );
    NtQueryPerformanceCounter( &start, NULL );
    res = win32u_vkQueuePresentKHR( client_queue, client_present_info );
    pw32_vk_slow( "vkQueuePresentKHR", &start, res, UINT64_MAX );
    return res;
}

static struct vulkan_funcs vulkan_funcs =
{''','A 32-bit thread acquire or present over 100 ms is traced (W272).')
revise('dlls/win32u/vulkan.c','''    .p_vkAcquireNextImage2KHR = win32u_vkAcquireNextImage2KHR,
    .p_vkAcquireNextImageKHR = win32u_vkAcquireNextImageKHR,''','''    .p_vkAcquireNextImage2KHR = pw32_vkAcquireNextImage2KHR,  /* W272 */
    .p_vkAcquireNextImageKHR = pw32_vkAcquireNextImageKHR,  /* W272 */''','Acquire goes through the W272 timer.')
revise('dlls/win32u/vulkan.c','''    .p_vkQueuePresentKHR = win32u_vkQueuePresentKHR,''','''    .p_vkQueuePresentKHR = pw32_vkQueuePresentKHR,  /* W272 */''',
       'Present goes through the W272 timer.')
# W290 (user: after changing the visual style the text looks smaller until OrbisDesk restarts):
# uxtheme applies the style's INI fonts ("MenuFont = Tahoma, 8") with lfHeight = the point size,
# positive and not converted, to the volatile key only (no SPIF_UPDATEINIFILE). set_font_entry kept a
# positive height, which reads back as an 8-pixel cell; load_entry, reading the same stored value at
# the next start, takes a positive height as points. set_font_entry now converts it the same way.
revise('dlls/win32u/sysparams.c','''    if (font.lfHeight < 0) font.lfHeight = map_from_system_dpi( font.lfHeight );

    if (!save_entry( &entry->hdr, &font, sizeof(font), REG_BINARY, flags )) return FALSE;''','''    /* OrbisDesk W290: a positive height is points, as load_entry reads it from the registry; uxtheme
     * applies a visual style's fonts that way, and they were an 8-pixel cell until the next start */
    if (font.lfHeight > 0) font.lfHeight = -muldiv( font.lfHeight, USER_DEFAULT_SCREEN_DPI, 72 );
    else if (font.lfHeight < 0) font.lfHeight = map_from_system_dpi( font.lfHeight );

    if (!save_entry( &entry->hdr, &font, sizeof(font), REG_BINARY, flags )) return FALSE;''','A positive system font height set at run time is points, as when loaded (W290).')
# W292 (user: change the desktop wallpaper): ps5drv loaded its wallpaper layer once, from
# WINE_PS5_WALLPAPER. update_desktop_wallpaper (every SPI_SETDESKWALLPAPER, and explorer's at start)
# now hands the registry's Wallpaper to ps5drv, which swaps the layer while running.
revise('dlls/win32u/ps5drv.c','''    fprintf( stderr, "PWBOOT wallpaper_loaded %dx%d bpp=%d\\n", width, abs( height ), bpp );
}
''','''    fprintf( stderr, "PWBOOT wallpaper_loaded %dx%d bpp=%d\\n", width, abs( height ), bpp );
}

/* OrbisDesk W292: the wallpaper chosen while running (sysparams.c update_desktop_wallpaper: every
 * SPI_SETDESKWALLPAPER, and explorer's at start with the registry's value); a DOS path, empty for
 * none. A file that does not load keeps the current wallpaper. */
static char wallpaper_path[4096];

void ps5_set_wallpaper( const WCHAR *dos_path )
{
    char *unix_path = NULL;
    UINT32 *old;
    RECT all;

    if (!screen) return;  /* not the PS4 display driver */
    if (dos_path && *dos_path && (ntdll_get_unix_file_name( dos_path, &unix_path, FILE_OPEN ) || !unix_path))
    {
        fprintf( stderr, "PWBOOT wallpaper_failed path %s\\n", debugstr_w(dos_path) );
        free( unix_path );
        return;
    }
    pthread_mutex_lock( &screen_lock );
    if (!strcmp( wallpaper_path, unix_path ? unix_path : "" ))
    {
        pthread_mutex_unlock( &screen_lock );
        free( unix_path );
        return;
    }
    old = background;
    background = NULL;
    if (unix_path) load_background( unix_path );
    if (unix_path && !background)
    {
        background = old;  /* load_background logged why */
        old = NULL;
    }
    else snprintf( wallpaper_path, sizeof(wallpaper_path), "%s", unix_path ? unix_path : "" );
    free_pixels( old );
    SetRect( &all, 0, 0, screen_width, screen_height );
    compose_rect( &all );   /* CPU composition; returns at once while the GPU stacks the layers */
    present_screen();
    pthread_mutex_unlock( &screen_lock );
    fprintf( stderr, "PWBOOT wallpaper_set %s unix=%s\\n", debugstr_w(dos_path), wallpaper_path[0] ? wallpaper_path : "(none)" );
    free( unix_path );
}
''','Wallpaper layer replaced while running (W292).')
revise('dlls/win32u/ps5drv.c','''    load_background( getenv( "WINE_PS5_WALLPAPER" ));
#ifdef __ORBIS__''','''    load_background( getenv( "WINE_PS5_WALLPAPER" ));
    if (background) snprintf( wallpaper_path, sizeof(wallpaper_path), "%s", getenv( "WINE_PS5_WALLPAPER" ));  /* W292 */
#ifdef __ORBIS__''','The boot wallpaper is the current one (W292).')
revise('dlls/win32u/sysparams.c','''static BOOL update_desktop_wallpaper(void)
{
    /* FIXME: move implementation from user32 */
    entry_DESKWALLPAPER.hdr.loaded = entry_DESKPATTERN.hdr.loaded = FALSE;
    return TRUE;
}''','''extern void ps5_set_wallpaper( const WCHAR *dos_path );  /* ps5drv.c (W292) */

static BOOL update_desktop_wallpaper(void)
{
    WCHAR path[MAX_PATH];

    /* FIXME: move implementation from user32 */
    entry_DESKWALLPAPER.hdr.loaded = entry_DESKPATTERN.hdr.loaded = FALSE;
    /* OrbisDesk W292: ps5drv draws the wallpaper itself, as a layer under every window */
    if (get_entry( &entry_DESKWALLPAPER, ARRAY_SIZE(path), path )) ps5_set_wallpaper( path );
    return TRUE;
}''','SPI_SETDESKWALLPAPER reaches ps5drv\'s wallpaper layer (W292).')
# W293 (W292: no feedback between a click on a program and its window, seconds for a 32-bit game): a top-level window
# shown for the first time ends the overlay's "app starting" pointer (native/hw_overlay.c, through the sink), unless it
# is a menu, the desktop, a tooltip, the taskbar or a tool window.
revise('dlls/win32u/ps5drv.c','''static void ps5_WindowPosChanged( HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,''','''/* W293: a top-level window just shown ends the "app starting" pointer (the sink, native/hw_overlay.c); not a menu,
 * the desktop, a tooltip, the taskbar or a tool window. Called outside the screen lock. */
extern void pw_wine_window_shown( HWND hwnd, const char *class_name );
static void report_shown( HWND hwnd )
{
    static const char *const skip[] = {"#32768", "#32769", "tooltips_class32", "Shell_TrayWnd", "Progman", "WorkerW"};
    WCHAR buffer[64];
    UNICODE_STRING name = {0, sizeof(buffer), buffer};
    char class_name[64];
    INT i, len;

    if (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOOLWINDOW) return;
    if ((len = NtUserGetClassName( hwnd, FALSE, &name )) <= 0) return;
    for (i = 0; i < len && i < (INT)sizeof(class_name) - 1; i++) class_name[i] = buffer[i] < 0x80 ? buffer[i] : '?';
    class_name[i] = 0;
    for (i = 0; i < ARRAY_SIZE(skip); i++) if (!strcmp( class_name, skip[i] )) return;
    pw_wine_window_shown( hwnd, class_name );
}

static void ps5_WindowPosChanged( HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,''',
       'A window shown ends the app starting pointer (W293).')
revise('dlls/win32u/ps5drv.c','''    if (repaint) NtUserRedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN );
}''','''    if (repaint) NtUserRedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN );
    if (repaint) report_shown( hwnd );  /* W293 */
}''','A window shown ends the app starting pointer (W293).')
# alpha-1 (run-0165, 2026-11-16: Alan Wake's American Nightmare, a 32-bit guest on DXVK, started seven times in one
# session; free memory at each start 4.92, 4.17, 3.46, 3.33, 2.70, 2.04 GB, 0.63-0.75 GB lost at each overlay close
# after a device loss, then "PWVM commit_backing ... direct memory failed; no memory"). The guests share this process,
# and RADV's buffers on the console are direct memory (Crema's ac_ps4_drm.c) that only vkFreeMemory gives back: a guest
# whose threads were terminated never frees its device memory. Each VkDevice records the guest of the thread that
# created it and each VkDeviceMemory its device; kernelbase frees what a guest's devices still hold once the guest has
# unloaded (pw_guest_unix_call_funcs, "pwguest" in platform/ps4/pw_wine_unixlibs.c; tools/build-guest-hw.py).
revise('dlls/win32u/vulkan.c','''struct instance
{
    struct vulkan_instance obj;
    BOOL enable_win32_surface;''','''struct instance
{
    struct vulkan_instance obj;
    BOOL enable_win32_surface;
    BOOL pw_shared;  /* OrbisDesk alpha-1 (run-0165): Zink's, process-wide (libgallium_wgl stays loaded) */''',
       'A Zink instance is marked process-wide (alpha-1, run-0165).')
revise('dlls/win32u/vulkan.c','''static void win32u_vkFreeMemory( VkDevice client_device, VkDeviceMemory client_memory, const VkAllocationCallbacks *allocator )
{
    struct vulkan_device *device = vulkan_device_from_handle( client_device );''','''static void pw_vk_free_memory( struct vulkan_device *device, VkDeviceMemory client_memory );

static void win32u_vkFreeMemory( VkDevice client_device, VkDeviceMemory client_memory, const VkAllocationCallbacks *allocator )
{
    pw_vk_free_memory( vulkan_device_from_handle( client_device ), client_memory );
}

/* OrbisDesk alpha-1 (run-0165): from the device's own record too, when the program that allocated it has ended */
static void pw_vk_free_memory( struct vulkan_device *device, VkDeviceMemory client_memory )
{''',"Device memory can be freed without the program's device handle (alpha-1, run-0165).")
revise('dlls/win32u/vulkan.c','''/* W254: begin/end lines for the threads of explorer's 32-bit world (have_procs32, class.c W236) */''','''/* OrbisDesk alpha-1 (run-0165: Alan Wake's American Nightmare closed from the overlay after device losses lost
 * 0.63-0.75 GB each time, until a level load found no memory): the guests share this process, and RADV's buffers
 * are direct memory that only vkFreeMemory gives back. Each device records the guest of the thread that created it
 * (TEB.UserReserved[0], of the 32-bit TEB for a WoW64 thread; tools/build-guest-hw.py), each device memory its device.
 * When a guest has unloaded, kernelbase frees the memory its devices still hold (pw_guest_unix_call_funcs). The
 * devices are kept: destroying one waits for its queues, which a terminated thread may have left busy. A Zink
 * device is kept with its memory: libgallium_wgl and its screen stay loaded for every guest. Memory that is not
 * recorded here was freed already, with its guest or its device, and is not freed twice. */
struct pw_vk_device
{
    struct list entry;
    struct vulkan_device *device;
    UINT64 owner;  /* the guest whose thread created it; 0 for none, or once its memory was released */
    BOOL wow;      /* a 32-bit guest */
    BOOL shared;   /* Zink's */
    BOOL abandoned;  /* Zink's, after Mesa's WGL let go of its screen once: its memory was freed */
};

struct pw_vk_memory
{
    struct rb_entry entry;
    struct list released;  /* while its guest's release frees it */
    struct vulkan_device *device;
    VkDeviceMemory memory;
    UINT64 handle;
    VkDeviceSize size;
};

static int pw_vk_memory_compare( const void *key, const struct rb_entry *entry )
{
    UINT64 a = *(const UINT64 *)key, b = RB_ENTRY_VALUE( entry, const struct pw_vk_memory, entry )->handle;

    return a < b ? -1 : a > b;
}

static pthread_mutex_t pw_vk_lock = PTHREAD_MUTEX_INITIALIZER;
static struct list pw_vk_devices = LIST_INIT( pw_vk_devices );
static struct rb_tree pw_vk_memories = { pw_vk_memory_compare };

static UINT64 pw_vk_owner( BOOL *wow )
{
    TEB *teb = NtCurrentTeb();

    *wow = teb->WowTebOffset != 0;
    if (*wow) return ((TEB32 *)((char *)teb + teb->WowTebOffset))->UserReserved[0];
    return *(ULONG_PTR *)teb->UserReserved;
}

/* the device memory records of a device, out of the tree into a list (pw_vk_lock held) */
static void pw_vk_take_memory( struct vulkan_device *device, struct list *out )
{
    struct pw_vk_memory *memory;
    struct list taken = LIST_INIT( taken );

    RB_FOR_EACH_ENTRY( memory, &pw_vk_memories, struct pw_vk_memory, entry )
        if (memory->device == device) list_add_tail( &taken, &memory->released );
    LIST_FOR_EACH_ENTRY( memory, &taken, struct pw_vk_memory, released ) rb_remove( &pw_vk_memories, &memory->entry );
    list_move_tail( out, &taken );
}

static VkResult pw_vk_create_instance( const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator,
                                       VkInstance *instance )
{
    static const char zink[] = "mesa zink";  /* zink_instance.py's engine name */
    const char *engine = info->pApplicationInfo ? info->pApplicationInfo->pEngineName : NULL;
    VkResult res = win32u_vkCreateInstance( info, allocator, instance );
    unsigned int i;

    if (res || !engine) return res;
    for (i = 0; i < sizeof(zink) && engine[i] == zink[i]; i++) {}
    if (i == sizeof(zink)) instance_from_handle( *instance )->pw_shared = TRUE;
    return res;
}

static VkResult pw_vk_create_device( VkPhysicalDevice physical_device, const VkDeviceCreateInfo *info,
                                     const VkAllocationCallbacks *allocator, VkDevice *device )
{
    struct pw_vk_device *record = calloc( 1, sizeof(*record) );
    struct instance *instance;
    VkResult res;

    if (!record) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if ((res = win32u_vkCreateDevice( physical_device, info, allocator, device )))
    {
        free( record );
        return res;
    }
    record->device = vulkan_device_from_handle( *device );
    record->owner = pw_vk_owner( &record->wow );
    instance = CONTAINING_RECORD( record->device->physical_device->instance, struct instance, obj );
    record->shared = instance->pw_shared;
    pthread_mutex_lock( &pw_vk_lock );
    list_add_tail( &pw_vk_devices, &record->entry );
    pthread_mutex_unlock( &pw_vk_lock );
    return VK_SUCCESS;
}

/* the program's vkDestroyDevice: device memory it left is freed first (RADV's device does not free it) */
static void pw_vk_destroy_device( VkDevice client_device, const VkAllocationCallbacks *allocator )
{
    struct vulkan_device *device = client_device ? vulkan_device_from_handle( client_device ) : NULL;
    struct pw_vk_device *record, *found = NULL;
    struct pw_vk_memory *memory, *next;
    struct list left = LIST_INIT( left );

    if (!device) return;
    pthread_mutex_lock( &pw_vk_lock );
    LIST_FOR_EACH_ENTRY( record, &pw_vk_devices, struct pw_vk_device, entry )
        if (record->device == device)
        {
            found = record;
            list_remove( &record->entry );
            break;
        }
    pw_vk_take_memory( device, &left );
    pthread_mutex_unlock( &pw_vk_lock );
    LIST_FOR_EACH_ENTRY_SAFE( memory, next, &left, struct pw_vk_memory, released )
    {
        pw_vk_free_memory( device, memory->memory );
        free( memory );
    }
    free( found );
    win32u_vkDestroyDevice( client_device, allocator );
}

static VkResult pw_vk_allocate_memory( VkDevice device, const VkMemoryAllocateInfo *info,
                                       const VkAllocationCallbacks *allocator, VkDeviceMemory *memory )
{
    struct pw_vk_memory *record = malloc( sizeof(*record) );
    struct rb_entry *stale;
    VkResult res;

    if (!record) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if ((res = win32u_vkAllocateMemory( device, info, allocator, memory )))
    {
        free( record );
        return res;
    }
    record->device = vulkan_device_from_handle( device );
    record->memory = *memory;
    record->handle = (UINT64)(UINT_PTR)*memory;
    record->size = info->allocationSize;
    pthread_mutex_lock( &pw_vk_lock );
    if ((stale = rb_get( &pw_vk_memories, &record->handle )))
    {
        rb_remove( &pw_vk_memories, stale );
        free( RB_ENTRY_VALUE( stale, struct pw_vk_memory, entry ) );
    }
    rb_put( &pw_vk_memories, &record->handle, &record->entry );
    pthread_mutex_unlock( &pw_vk_lock );
    return VK_SUCCESS;
}

static void pw_vkFreeMemory( VkDevice client_device, VkDeviceMemory client_memory, const VkAllocationCallbacks *allocator )
{
    UINT64 handle = (UINT64)(UINT_PTR)client_memory;
    struct rb_entry *entry;

    if (!client_memory) return;
    pthread_mutex_lock( &pw_vk_lock );
    if ((entry = rb_get( &pw_vk_memories, &handle ))) rb_remove( &pw_vk_memories, entry );
    pthread_mutex_unlock( &pw_vk_lock );
    if (!entry) return;  /* freed already, with its guest or its device */
    free( RB_ENTRY_VALUE( entry, struct pw_vk_memory, entry ) );
    win32u_vkFreeMemory( client_device, client_memory, allocator );
}

/* kernelbase's call when a guest has unloaded (tools/build-guest-hw.py); owner is its struct ps4_guest */
struct pw_release_guest_vulkan_params
{
    UINT64 owner;
    UINT64 bytes;     /* device memory freed */
    UINT32 devices;   /* the guest's devices, kept */
    UINT32 memories;  /* device memory objects freed */
    UINT32 shared;    /* the guest's Zink devices, kept with their memory */
    UINT32 others;    /* devices of the desktop or other guests */
    UINT32 flags;     /* in: PW_GUEST_RELEASE_GL */
    UINT32 gl_devices;   /* Zink devices of this world whose memory was freed */
    UINT64 gl_bytes;
    UINT32 gl_memories;
    UINT32 heaps;     /* in: the process heaps of the guest's world (run-0185, for the guest memory line) */
};

/* run-0178: Mesa's WGL in this world let go of its screen (pw_wgl_release_screen, tools/vk-h0/patch-mesa-wgl-guest.py,
 * with no guest running in the world): no one uses its Zink devices again */
#define PW_GUEST_RELEASE_GL 1

/* run-0185 (04.12: a terminated OpenGL guest, 524 MB of its Zink memory freed, and still 0.49 GB less free direct
 * memory and 0.22 GB less free flexible memory at the next start): direct memory has two users, RADV's buffers and,
 * since W175, Wine's commits of 1 MiB or more (pw_vm_direct_bytes, tools/build-audio-ps4.py). This line splits them,
 * at a guest's start and before and after its release. Crema frees device memory once the GPU is done with it, and
 * keeps the newest 96 MB of freed buffers per device until that device allocates or frees again. */
extern int pw_wine_memory_info( unsigned long long *total, unsigned long long *available );  /* pw_wine_memory.c */
/* A weak default: link-wine-boot.py links the proven virtual.o, without the counter, and an undefined weak symbol
 * would be a dynamic import create-fself refuses; the hardware link's WoW64-world virtual.o has the real one. */
__attribute__((weak,visibility("default"))) unsigned long long pw_vm_direct_bytes( unsigned int *runs )
{
    *runs = 0;
    return 0;
}
extern size_t sceKernelGetDirectMemorySize( void );

static void pw_vk_memory_line( UINT64 owner, BOOL wow, const char *why, UINT32 heaps )
{
    unsigned long long total = 0, available = 0, direct = sceKernelGetDirectMemorySize(), flexible, wine;
    unsigned int runs = 0;

    if (pw_wine_memory_info( &total, &available ) || total < direct || available + direct < total)
    {
        ERR( "PWVK guest_memory owner=%#llx wow=%d why=%s failed\\n", (unsigned long long)owner, wow, why );
        return;
    }
    flexible = total - direct;
    wine = pw_vm_direct_bytes( &runs );
    { extern int pw_trace_enabled( void );  /* alpha 2: traces only; a failed query above always logs */
    if (pw_trace_enabled())
    ERR( "PWVK guest_memory owner=%#llx wow=%d why=%s direct_free=%llu flexible=%llu wine_direct=%llu wine_runs=%u "
         "heaps=%u\\n", (unsigned long long)owner, wow, why, available - flexible, flexible, wine, runs, heaps ); }
}

/* kernelbase's call at a guest's start, and (run-0190) before an ended guest's heaps are destroyed
 * (tools/build-guest-hw.py) */
struct pw_guest_memory_params
{
    UINT64 owner;
    UINT32 heaps;  /* the process heaps of the guest's world */
    UINT32 why;    /* 0 start, 1 heaps_before */
};

static NTSTATUS pw_guest_memory( struct pw_guest_memory_params *params, BOOL wow )
{
    pw_vk_memory_line( params->owner, wow, params->why == 1 ? "heaps_before" : "start", params->heaps );
    return STATUS_SUCCESS;
}

static NTSTATUS pw_release_guest_vulkan( struct pw_release_guest_vulkan_params *params, BOOL wow )
{
    struct pw_vk_device *record;
    struct pw_vk_memory *memory, *next;
    struct list freed = LIST_INIT( freed ), gl = LIST_INIT( gl );

    params->bytes = params->gl_bytes = 0;
    params->devices = params->memories = params->shared = params->others = 0;
    params->gl_devices = params->gl_memories = 0;
    if (!params->owner) return STATUS_INVALID_PARAMETER;
    pw_vk_memory_line( params->owner, wow, "release_before", params->heaps );  /* run-0185 */
    pthread_mutex_lock( &pw_vk_lock );
    LIST_FOR_EACH_ENTRY( record, &pw_vk_devices, struct pw_vk_device, entry )
    {
        /* run-0178: whichever guest made it; the device itself is kept, as a guest's. run-0190 (04.13: the second
         * terminated OpenGL guest gave back nothing): and again each time Mesa's WGL lets go of its screen, since
         * Zink's next screen takes the same VkDevice (zink_screen.c keeps one per physical device, device_table) */
        if (record->shared && record->wow == wow && (params->flags & PW_GUEST_RELEASE_GL))
        {
            params->gl_devices++;
            record->abandoned = TRUE;
            record->owner = 0;
            pw_vk_take_memory( record->device, &gl );
        }
        else if (record->owner != params->owner || record->wow != wow) params->others++;
        else if (record->shared) params->shared++;
        else
        {
            params->devices++;
            record->owner = 0;  /* a later guest at the same address is another program */
            pw_vk_take_memory( record->device, &freed );
        }
    }
    pthread_mutex_unlock( &pw_vk_lock );
    LIST_FOR_EACH_ENTRY_SAFE( memory, next, &freed, struct pw_vk_memory, released )
    {
        params->memories++;
        params->bytes += memory->size;
        pw_vk_free_memory( memory->device, memory->memory );
        free( memory );
    }
    LIST_FOR_EACH_ENTRY_SAFE( memory, next, &gl, struct pw_vk_memory, released )
    {
        params->gl_memories++;
        params->gl_bytes += memory->size;
        pw_vk_free_memory( memory->device, memory->memory );
        free( memory );
    }
    if ((params->devices || params->shared || params->gl_devices) && pw_trace_enabled())
        ERR( "PWVK guest_release owner=%#llx wow=%d devices=%u memories=%u bytes=%llu shared=%u others=%u "
             "gl_devices=%u gl_memories=%u gl_bytes=%llu\\n",
                 (unsigned long long)params->owner, wow, params->devices, params->memories,
                 (unsigned long long)params->bytes, params->shared, params->others, params->gl_devices,
                 params->gl_memories, (unsigned long long)params->gl_bytes );
    pw_vk_memory_line( params->owner, wow, "release_after", params->heaps );  /* run-0185 */
    return STATUS_SUCCESS;
}

static NTSTATUS pw_guest_release_vulkan( void *args )
{
    return pw_release_guest_vulkan( args, FALSE );
}

static NTSTATUS pw_wow64_guest_release_vulkan( void *args )
{
    return pw_release_guest_vulkan( args, TRUE );
}

static NTSTATUS pw_guest_memory_native( void *args )
{
    return pw_guest_memory( args, FALSE );
}

static NTSTATUS pw_wow64_guest_memory( void *args )
{
    return pw_guest_memory( args, TRUE );
}

/* platform/ps4/pw_wine_unixlibs.c, "pwguest"; win32u's object keeps only default-visibility symbols global */
__attribute__((visibility("default"))) const unixlib_entry_t pw_guest_unix_call_funcs[] =
{
    pw_guest_release_vulkan,
    pw_guest_memory_native,  /* run-0185 */
};
__attribute__((visibility("default"))) const unixlib_entry_t pw_guest_unix_call_wow64_funcs[] =
{
    pw_wow64_guest_release_vulkan,
    pw_wow64_guest_memory,  /* run-0185 */
};

/* W254: begin/end lines for the threads of explorer's 32-bit world (have_procs32, class.c W236) */''',
       "Device memory records the guest that created its device; an ended guest's memory is freed (alpha-1, run-0165).")
for _old,_new in (('    res = win32u_vkCreateInstance( info, allocator, instance );',
                   '    res = pw_vk_create_instance( info, allocator, instance );  /* alpha-1 (run-0165) */'),
                  ('    res = win32u_vkCreateDevice( physical_device, info, allocator, device );',
                   '    res = pw_vk_create_device( physical_device, info, allocator, device );  /* alpha-1 (run-0165) */'),
                  ('    win32u_vkDestroyDevice( device, allocator );',
                   '    pw_vk_destroy_device( device, allocator );  /* alpha-1 (run-0165) */'),
                  ('    res = win32u_vkAllocateMemory( device, info, allocator, memory );',
                   '    res = pw_vk_allocate_memory( device, info, allocator, memory );  /* alpha-1 (run-0165) */'),
                  ('    .p_vkFreeMemory = win32u_vkFreeMemory,',
                   '    .p_vkFreeMemory = pw_vkFreeMemory,  /* alpha-1 (run-0165) */')):
    revise('dlls/win32u/vulkan.c',_old,_new,'Vulkan devices and their memory are recorded with their guest (alpha-1, run-0165).')
# alpha-1 (run-0215, 2026-11-17, 04.17: GTA San Andreas exited with status 0 twice without releasing its Direct3D
# device; its 19 device memory objects, 170 MB, were freed at its end, and still 0.47 and 0.39 GB of direct memory that
# is not Wine's own commits were lost). The device was kept, with what RADV allocates for itself and what the program's
# leaked objects hold (command, descriptor and query pools, shader arenas, rings, the images of a swapchain nobody
# destroyed). For a guest that ended through its own exit (not the overlay's or a crash's terminate), kernelbase now
# also asks for its devices to go (PW_GUEST_RELEASE_DEVICES): its swapchains stop being GPU layers on the calling
# thread, then a helper thread destroys the swapchains, waits for each device to be idle and destroys it. RADV's
# buffers go back to Crema, which gives them back once its device has no queue left
# (tools/vk-h0/patch-crema-release.py). The caller waits at most 3 s: a queue left busy, or a lock held, by one of the
# guest's threads that was terminated at its exit blocks only the helper, which then keeps what it has not destroyed.
# Swapchains are recorded for this (pw_swapchains); the program's own vkDestroySwapchainKHR drops them.
# run-0219 (04.19): the instances went too, and every later start of GTA San Andreas died in vkCreateDevice
# (c0000005 in the Unix call). Its real device is DXVK's: DXVK's d3d9.dll keeps one DxvkInstance for the whole process
# (Singleton<DxvkInstance> g_dxvkInstance, released with the last Direct3D 9 object, which the game never releases),
# and the 32-bit world keeps d3d9.dll loaded after the guest ("system_modules ... loaded=46 unloaded=1"). The next
# start took the same VkInstance and VkPhysicalDevice, whose win32u objects the teardown had freed. Instances are not
# destroyed any more: a module that stays loaded may hold them. Their VkDevices are each program's own.
revise('dlls/win32u/vulkan.c','''struct swapchain
{
    struct vulkan_swapchain obj;
    struct surface *surface;
    VkExtent2D extents;
};''','''struct swapchain
{
    struct vulkan_swapchain obj;
    struct surface *surface;
    VkExtent2D extents;
    struct list pw_entry;             /* OrbisDesk alpha-1 (run-0215): in pw_swapchains */
    struct vulkan_device *pw_device;
};

/* OrbisDesk alpha-1 (run-0215): every swapchain and its device, for an ended guest's teardown */
static pthread_mutex_t pw_swapchain_lock = PTHREAD_MUTEX_INITIALIZER;
static struct list pw_swapchains = LIST_INIT( pw_swapchains );''','Swapchains record their device (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''    instance->p_insert_object( instance, &swapchain->obj.obj );

    *ret = swapchain->obj.client.swapchain;''','''    instance->p_insert_object( instance, &swapchain->obj.obj );
    swapchain->pw_device = device;  /* alpha-1 (run-0215) */
    pthread_mutex_lock( &pw_swapchain_lock );
    list_add_tail( &pw_swapchains, &swapchain->pw_entry );
    pthread_mutex_unlock( &pw_swapchain_lock );

    *ret = swapchain->obj.client.swapchain;''','Swapchains record their device (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''    device->p_vkDestroySwapchainKHR( device->host.device, swapchain->obj.host.swapchain, NULL );
    instance->p_remove_object( instance, &swapchain->obj.obj );

    free( swapchain );''','''    device->p_vkDestroySwapchainKHR( device->host.device, swapchain->obj.host.swapchain, NULL );
    instance->p_remove_object( instance, &swapchain->obj.obj );
    pthread_mutex_lock( &pw_swapchain_lock );  /* alpha-1 (run-0215) */
    list_remove( &swapchain->pw_entry );
    pthread_mutex_unlock( &pw_swapchain_lock );

    free( swapchain );''','Swapchains record their device (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''    BOOL abandoned;  /* Zink's, after Mesa's WGL let go of its screen once: its memory was freed */''','''    BOOL abandoned;  /* Zink's, after Mesa's WGL let go of its screen once: its memory was freed */
    BOOL teardown;   /* run-0215: its guest ended by itself; the device goes after its memory */''',
       'The devices of a guest that ended by itself are destroyed (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''/* kernelbase's call when a guest has unloaded (tools/build-guest-hw.py); owner is its struct ps4_guest */''','''/* run-0215: the teardown of a guest that ended by itself, on a helper thread. It has no TEB: nothing here may call
 * into Wine's user or debug code, so its line goes to stderr. Each step only uses objects that were taken out of the
 * records first, so a helper that is stuck leaves nothing that anyone else would free again. run-0219: instances stay
 * (a module that stays loaded, such as DXVK's d3d9.dll with its process-wide DxvkInstance, may use them again). */
#define PW_GUEST_RELEASE_DEVICES 2
struct pw_vk_teardown
{
    struct list devices;    /* struct pw_vk_device, out of pw_vk_devices */
    struct list swapchains; /* struct swapchain, out of pw_swapchains, no longer GPU layers */
    UINT64 owner;
    BOOL wow;
    UINT32 swapchain_count, device_count;
    LONG done, refs;
};

static void pw_vk_teardown_release( struct pw_vk_teardown *teardown )
{
    if (!__atomic_sub_fetch( &teardown->refs, 1, __ATOMIC_ACQ_REL )) free( teardown );
}

static void *pw_vk_teardown_thread( void *arg )
{
    struct pw_vk_teardown *teardown = arg;
    struct pw_vk_device *record, *next_record;
    struct swapchain *swapchain, *next_swapchain;
    struct timespec start, end;
    unsigned int i;

    clock_gettime( CLOCK_MONOTONIC, &start );
    LIST_FOR_EACH_ENTRY_SAFE( swapchain, next_swapchain, &teardown->swapchains, struct swapchain, pw_entry )
    {
        struct vulkan_device *device = swapchain->pw_device;
        struct vulkan_instance *owner = device->physical_device->instance;

        device->p_vkDestroySwapchainKHR( device->host.device, swapchain->obj.host.swapchain, NULL );
        owner->p_remove_object( owner, &swapchain->obj.obj );
        list_remove( &swapchain->pw_entry );
        free( swapchain );
        teardown->swapchain_count++;
    }
    LIST_FOR_EACH_ENTRY_SAFE( record, next_record, &teardown->devices, struct pw_vk_device, entry )
    {
        struct vulkan_device *device = record->device;
        struct vulkan_instance *owner = device->physical_device->instance;

        device->p_vkDeviceWaitIdle( device->host.device );
        device->p_vkDestroyDevice( device->host.device, NULL );
        for (i = 0; i < device->queue_count; i++) owner->p_remove_object( owner, &device->queues[i].obj );
        owner->p_remove_object( owner, &device->obj );
        free( device );
        list_remove( &record->entry );
        free( record );
        teardown->device_count++;
    }
    clock_gettime( CLOCK_MONOTONIC, &end );
    if (pw_trace_enabled()) fprintf( stderr, "PWVK guest_teardown owner=%#llx wow=%d swapchains=%u devices=%u ms=%lld\\n",
             (unsigned long long)teardown->owner, teardown->wow, teardown->swapchain_count, teardown->device_count,
             (long long)((end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000) );
    __atomic_store_n( &teardown->done, 1, __ATOMIC_RELEASE );
    pw_vk_teardown_release( teardown );
    return NULL;
}

static void pw_vk_memory_line( UINT64 owner, BOOL wow, const char *why, UINT32 heaps );

/* on kernelbase's thread: the guest's swapchains stop being GPU layers here (ps5drv's screen and window code needs a
 * Wine thread), the rest goes on the helper; up to 3 s are waited for it */
static void pw_vk_teardown( struct list *devices, UINT64 owner, BOOL wow, UINT32 heaps )
{
    struct pw_vk_teardown *teardown;
    struct pw_vk_device *record, *next_record;
    struct swapchain *swapchain, *next_swapchain;
    pthread_attr_t attr;
    pthread_t thread;
    unsigned int waited;

    if (list_empty( devices )) return;
    if (!(teardown = calloc( 1, sizeof(*teardown) )))
    {
        ERR( "PWVK guest_teardown owner=%#llx kept: no memory\\n", (unsigned long long)owner );
        return;  /* its devices stay, out of the records, as before this change */
    }
    list_init( &teardown->devices );
    list_init( &teardown->swapchains );
    teardown->owner = owner;
    teardown->wow = wow;
    teardown->refs = 2;
    LIST_FOR_EACH_ENTRY_SAFE( record, next_record, devices, struct pw_vk_device, entry )
    {
        list_remove( &record->entry );
        list_add_tail( &teardown->devices, &record->entry );
        pthread_mutex_lock( &pw_swapchain_lock );
        LIST_FOR_EACH_ENTRY_SAFE( swapchain, next_swapchain, &pw_swapchains, struct swapchain, pw_entry )
        {
            if (swapchain->pw_device != record->device) continue;
            list_remove( &swapchain->pw_entry );
            list_add_tail( &teardown->swapchains, &swapchain->pw_entry );
        }
        pthread_mutex_unlock( &pw_swapchain_lock );
    }
#ifdef __ORBIS__
    LIST_FOR_EACH_ENTRY( swapchain, &teardown->swapchains, struct swapchain, pw_entry )
    {
        extern void ps5_vulkan_forget( HWND hwnd, UINT64 swapchain );  /* ps5drv.c */
        ps5_vulkan_forget( swapchain->surface->hwnd, (UINT64)(UINT_PTR)swapchain->obj.host.swapchain );
    }
#endif
    pthread_attr_init( &attr );
    pthread_attr_setdetachstate( &attr, PTHREAD_CREATE_DETACHED );
    if (pthread_create( &thread, &attr, pw_vk_teardown_thread, teardown ))
    {
        pthread_attr_destroy( &attr );
        ERR( "PWVK guest_teardown owner=%#llx kept: no thread\\n", (unsigned long long)owner );
        return;  /* its devices stay, out of the records, as before this change */
    }
    pthread_attr_destroy( &attr );
    for (waited = 0; waited < 3000 && !__atomic_load_n( &teardown->done, __ATOMIC_ACQUIRE ); waited += 10)
        usleep( 10000 );
    if (!__atomic_load_n( &teardown->done, __ATOMIC_ACQUIRE ))
        ERR( "PWVK guest_teardown owner=%#llx wow=%d still running after %u ms: what it has not destroyed is kept\\n",
             (unsigned long long)owner, wow, waited );
    pw_vk_teardown_release( teardown );
    pw_vk_memory_line( owner, wow, "teardown_after", heaps );
}

/* kernelbase's call when a guest has unloaded (tools/build-guest-hw.py); owner is its struct ps4_guest */''',
       'The devices of a guest that ended by itself are destroyed (alpha-1, run-0215; instances stay, run-0219).')
revise('dlls/win32u/vulkan.c','''    struct pw_vk_device *record;
    struct pw_vk_memory *memory, *next;
    struct list freed = LIST_INIT( freed ), gl = LIST_INIT( gl );''','''    struct pw_vk_device *record, *next_record;
    struct pw_vk_memory *memory, *next;
    struct list freed = LIST_INIT( freed ), gl = LIST_INIT( gl ), teardown = LIST_INIT( teardown );''',
       'The devices of a guest that ended by itself are destroyed (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''            pw_vk_take_memory( record->device, &freed );
        }
    }
    pthread_mutex_unlock( &pw_vk_lock );''','''            pw_vk_take_memory( record->device, &freed );
            if (params->flags & PW_GUEST_RELEASE_DEVICES) record->teardown = TRUE;  /* run-0215 */
        }
    }
    LIST_FOR_EACH_ENTRY_SAFE( record, next_record, &pw_vk_devices, struct pw_vk_device, entry )
    {
        if (!record->teardown) continue;
        list_remove( &record->entry );
        list_add_tail( &teardown, &record->entry );
    }
    pthread_mutex_unlock( &pw_vk_lock );''','The devices of a guest that ended by itself are destroyed (alpha-1, run-0215).')
revise('dlls/win32u/vulkan.c','''    pw_vk_memory_line( params->owner, wow, "release_after", params->heaps );  /* run-0185 */
    return STATUS_SUCCESS;''','''    pw_vk_memory_line( params->owner, wow, "release_after", params->heaps );  /* run-0185 */
    if (params->flags & PW_GUEST_RELEASE_DEVICES)  /* run-0215 */
        pw_vk_teardown( &teardown, params->owner, wow, params->heaps );
    return STATUS_SUCCESS;''','The devices of a guest that ended by itself are destroyed (alpha-1, run-0215).')
# ESTIRAR in an emulated mode (W303 run-0214: THAW's 800x600 Zink image fitted 4:3 inside its 1280x720 window, the
# bars inside the view): the full-screen window's image is the view when fit_image left bars around it; input and
# the pointer follow its origin.
revise('dlls/win32u/ps5drv.c','''static UINT input_width(void) { return max( screen_width, (UINT)max( monitor_rect.right, 0 ) ); }''','''/* the full-screen view's top-left in screen pixels: the image of a game in an emulated mode (present_screen) */
static POINT view_origin;
static UINT input_width(void) { return max( screen_width, (UINT)max( monitor_rect.right, 0 ) ); }''',
       'The full-screen view can start inside the screen (ESTIRAR in an emulated mode).')
revise('dlls/win32u/ps5drv.c','''        if (!fit)
        {
            static HWND shown_full;''','''        /* an emulated mode (Wine scales the program's 800x600 to the desktop): the window covers the screen and its
         * Vulkan image is fitted inside with bars (fit_image). The image is the view, so the sink keeps its aspect
         * or, with the overlay's ESTIRAR, fills the output; the pointer and input follow its origin. */
        {
            static RECT logged;
            RECT image = {0};

            if (full >= 0 && !mode_full && windows[full].vk_pixels && !windows[full].vk_child)
            {
                const struct ps5_window *window = &windows[full];

                image = window->vk_rect;
                if (image.left <= window->client.left && image.top <= window->client.top &&
                    image.right >= window->client.right && image.bottom >= window->client.bottom)
                    SetRectEmpty( &image );  /* it fills its window: no bars */
            }
            if (!IsRectEmpty( &image ) && image.left >= 0 && image.top >= 0)
            {
                view_origin.x = image.left;
                view_origin.y = image.top;
                view_width = image.right - image.left;
                view_height = image.bottom - image.top;
            }
            else
            {
                view_origin.x = view_origin.y = 0;
                SetRectEmpty( &image );
            }
            if (!EqualRect( &image, &logged ))
            {
                if (!pw_trace_enabled()) ;
                else if (!IsRectEmpty( &image ))
                    fprintf( stderr, "PWSINK fullscreen image hwnd=%p origin=%d,%d %ux%u client=%d,%d-%d,%d\\n",
                             windows[full].hwnd, (int)image.left, (int)image.top, view_width, view_height,
                             (int)windows[full].client.left, (int)windows[full].client.top,
                             (int)windows[full].client.right, (int)windows[full].client.bottom );
                else if (!IsRectEmpty( &logged )) fprintf( stderr, "PWSINK fullscreen image off\\n" );
                logged = image;
            }
        }
        if (!fit)
        {
            static HWND shown_full;''','The view of a game in an emulated mode is its image (ESTIRAR).')
revise('dlls/win32u/ps5drv.c','''        if (pw_stack_log)  /* W256: flags 0x1 is a Vulkan image read by address */''','''        if (view_origin.x || view_origin.y)  /* the view starts inside the screen (an emulated mode's image) */
            for (i = 0; i < count; i++)
            {
                layers[i].left -= view_origin.x;
                layers[i].right -= view_origin.x;
                layers[i].top -= view_origin.y;
                layers[i].bottom -= view_origin.y;
            }
        if (pw_stack_log)  /* W256: flags 0x1 is a Vulkan image read by address */''',
       'Layers in the view, which can start inside the screen (ESTIRAR).')
revise('dlls/win32u/ps5drv.c','''            cursor.x = min( max( event.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( event.y, 0 ), (INT)input_height() - 1 );''','''            /* the pointer is in the view; the view can start inside the screen (an emulated mode's image) */
            cursor.x = min( max( event.x + view_origin.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( event.y + view_origin.y, 0 ), (INT)input_height() - 1 );''',
       'Absolute pointer input in the view (ESTIRAR).')
revise('dlls/win32u/ps5drv.c','''    RECT vk_rect;
''','''    RECT vk_rect;
    BOOL vk_child;          /* the image is a child window's (W229), not the window's own */
''','Whose image a layer is (ESTIRAR).')
revise('dlls/win32u/ps5drv.c','''        window->vk_rect = fit_image( child || IsRectEmpty( &window->client ) ? client : &window->client, width, height );''',
       '''        window->vk_rect = fit_image( child || IsRectEmpty( &window->client ) ? client : &window->client, width, height );
        window->vk_child = child;''','Whose image a layer is (ESTIRAR).')
# Home tiles (05.28 run-0064, 05.29 run-0076/0078: NFSMW started from a PS4 Home tile, steam-open the title's program
# and no explorer, stayed 4:3 over the wallpaper and ESTIRAR did nothing). The game set 1280x960 and the monitor
# rect took it, but its window kept the desktop's 1280x720: its 1280x960 Vulkan image was fitted inside the client,
# (160,0)-(1120,720). No window covered the monitor and the mode is not below the desktop, so neither W248 nor
# PoP D.6 found it. From explorer (PLAY, the desktop) the same window grows to the mode. The highest shown window
# covering the desktop at 0,0 with its own Vulkan image, while a mode other than the desktop's is set, is full
# screen too: as an emulated mode, its image becomes the view (ESTIRAR above), so the aspect is kept or, with
# ESTIRAR, the output filled, no wallpaper or other window around it.
# 05.30 (run-0081/0083, from a tile): the rule found the window ("fullscreen desktop_window") but the view stayed
# 1280x720 with the image at (160,0)-(1120,720), still 4:3. Without explorer's desktop Wine emulates 1280x960 by
# scaling it into the 1280x720 screen, so the window's client (screen pixels) is already (160,0)-(1120,720): the
# image fills its client, and the ESTIRAR block took that as "no bars". A window found here has its image made the
# view even when it fills its client; the bars are Wine's, between the client and the screen.
revise('dlls/win32u/ps5drv.c','''        if (mode_full)  /* PoP D.6 */
''','''        BOOL desktop_full = FALSE;  /* found below: its image is the view even when it fills its client (05.30) */
        {
            extern UINT pw_mode_set_width, pw_mode_set_height;

            if (!fit && full < 0 && pw_mode_set_width && pw_mode_set_height &&
                (pw_mode_set_width != screen_width || pw_mode_set_height != screen_height))
                for (i = window_count; i-- > 0;)
                {
                    const struct ps5_window *window = &windows[i];

                    if (!window->shown) continue;
                    if (window->vk_pixels && !window->vk_child && window->visible.left <= 0 && window->visible.top <= 0 &&
                        window->visible.right >= (INT)screen_width && window->visible.bottom >= (INT)screen_height)
                    {
                        static HWND logged;

                        full = i;
                        desktop_full = TRUE;
                        if (logged != window->hwnd)
                        {
                            logged = window->hwnd;
                            fprintf( stderr, "PWSINK fullscreen desktop_window hwnd=%p mode=%ux%u image=%ux%u client=%d,%d-%d,%d "
                                     "at=%d,%d-%d,%d\\n", window->hwnd, pw_mode_set_width, pw_mode_set_height,
                                     window->vk_width, window->vk_height, (int)window->client.left,
                                     (int)window->client.top, (int)window->client.right, (int)window->client.bottom,
                                     (int)window->vk_rect.left, (int)window->vk_rect.top, (int)window->vk_rect.right,
                                     (int)window->vk_rect.bottom );
                        }
                        break;
                    }
                    if (!window->topmost) break;
                }
        }
        if (mode_full)  /* PoP D.6 */
''','A window kept at the desktop size under a larger mode is full screen (home tiles, 05.29).')
revise('dlls/win32u/ps5drv.c','''                if (image.left <= window->client.left && image.top <= window->client.top &&
                    image.right >= window->client.right && image.bottom >= window->client.bottom)
                    SetRectEmpty( &image );  /* it fills its window: no bars */''','''                if (!desktop_full &&  /* 05.30: Wine's scaled mode puts the bars outside the client */
                    image.left <= window->client.left && image.top <= window->client.top &&
                    image.right >= window->client.right && image.bottom >= window->client.bottom)
                    SetRectEmpty( &image );  /* it fills its window: no bars */''',
       'A window kept at the desktop size under a larger mode has its image as the view (home tiles, 05.30).')
# 06.28 (run-0314, NFSMW from its tile with its settings reset: FirstTime=1, g_RacingResolution=0): the game set
# 640x480, smaller than the desktop. Without explorer Wine emulates it as it does 1280x960 (05.30): the monitor rect
# takes the mode, the window covers the screen, and its client is already Wine's pillarbox, (160,0)-(1120,720). W248
# finds the window (it covers the 640x480 monitor rect) and makes the mode the view; the image fills its client, so
# the block above took it as "no bars" and drew the (160,0)-(1120,720) layer inside a 640x480 view, scaled twice:
# shifted right, cut at the right and bottom, and ESTIRAR could not help. From explorer (PLAY, Big Picture) the
# window is at the mode, D.6 takes it, and this block is skipped. A client that Wine centred inside the screen with
# bars around it (the same margin on both sides) while a mode other than the desktop's is set is that emulated mode,
# whichever rule found the window, smaller or larger: its image is the view, as for desktop_full. A window's own
# frame (a caption, a border) is not centred, so a framed window keeps its client as before.
revise('dlls/win32u/ps5drv.c','''                const struct ps5_window *window = &windows[full];

                image = window->vk_rect;
''','''                const struct ps5_window *window = &windows[full];
                extern UINT pw_mode_set_width, pw_mode_set_height;
                BOOL scaled_mode;

                image = window->vk_rect;
                /* 06.28: a client Wine centred inside the screen under a mode other than the desktop's */
                scaled_mode = pw_mode_set_width && pw_mode_set_height &&
                    (pw_mode_set_width != screen_width || pw_mode_set_height != screen_height) &&
                    window->client.left >= 0 && window->client.top >= 0 &&
                    window->client.left + window->client.right == (INT)screen_width &&
                    window->client.top + window->client.bottom == (INT)screen_height &&
                    (window->client.left > 0 || window->client.top > 0);
''','A client Wine centred inside the screen under another mode has its image as the view (home tiles, 06.28).')
revise('dlls/win32u/ps5drv.c','''                if (!desktop_full &&  /* 05.30: Wine's scaled mode puts the bars outside the client */
                    image.left <= window->client.left && image.top <= window->client.top &&''','''                if (scaled_mode)
                {
                    static HWND scaled_logged;

                    if (scaled_logged != window->hwnd)
                    {
                        scaled_logged = window->hwnd;
                        fprintf( stderr, "PWSINK fullscreen scaled_mode hwnd=%p mode=%ux%u image=%ux%u client=%d,%d-%d,%d "
                                 "at=%d,%d-%d,%d\\n", window->hwnd, pw_mode_set_width, pw_mode_set_height,
                                 window->vk_width, window->vk_height, (int)window->client.left,
                                 (int)window->client.top, (int)window->client.right, (int)window->client.bottom,
                                 (int)image.left, (int)image.top, (int)image.right, (int)image.bottom );
                    }
                }
                if (!desktop_full && !scaled_mode &&  /* 05.30: Wine's scaled mode puts the bars outside the client */
                    image.left <= window->client.left && image.top <= window->client.top &&''',
       'A client Wine centred inside the screen under another mode has its image as the view (home tiles, 06.28).')
# 04.19 (SeaMonkey on OpenGL through Zink: a blue area over its title bar, run-0219 has no line that places it): the
# first frame of each swapchain in a window logs where its image goes, and the next two stacks are listed.
revise('dlls/win32u/ps5drv.c','''        window->vk_rect = fit_image( child || IsRectEmpty( &window->client ) ? client : &window->client, width, height );
        window->vk_child = child;
''','''        window->vk_rect = fit_image( child || IsRectEmpty( &window->client ) ? client : &window->client, width, height );
        window->vk_child = child;
        if (window->vk_swapchain != swapchain)  /* 04.19: a new swapchain's first frame in this window */
        {
            if (pw_trace_enabled()) fprintf( stderr, "PWVK layer hwnd=%p window=%p child=%d image=%ux%u visible=(%d,%d)-(%d,%d) "
                     "client=(%d,%d)-(%d,%d) passed=(%d,%d)-(%d,%d) at=(%d,%d)-(%d,%d)\\n", hwnd, window->hwnd, child,
                     width, height, window->visible.left, window->visible.top, window->visible.right,
                     window->visible.bottom, window->client.left, window->client.top, window->client.right,
                     window->client.bottom, client->left, client->top, client->right, client->bottom,
                     window->vk_rect.left, window->vk_rect.top, window->vk_rect.right, window->vk_rect.bottom );
            pw_stack_log = 2;
        }
''','Where a new swapchain\'s image goes, and the stacks after it (04.19).')

# 04.26 (04.25 on the console, SeaMonkey with OpenGL on: its GPU image showed 34 pixels too high, the menu bar cut,
# a black band under the status bar, clicks acting higher than shown; 34 is the window's height minus its client
# height there, run-0224's visible=(90,46)-(976,720) client=(94,76)-(972,716)). The PWVK layer line comes only at a
# swapchain's first frame in a window; the swapchain SeaMonkey made after it, and any resize, were not logged. Here
# each window's image size, client size and window size are logged when any of them changes (the first 64 changes of
# the title): an image as tall as the window rather than the client, or a stale one after a resize, shows there.
# Read only.
revise('dlls/win32u/vulkan.c','''    pw_wine_vk_window_presented( (unsigned long long)(UINT_PTR)hwnd );  /* W242 */
''','''    pw_wine_vk_window_presented( (unsigned long long)(UINT_PTR)hwnd );  /* W242 */
    {
        /* 04.26: image, client and window sizes when one of them changes (tools/build-win32u-ps4.py). Read only. */
        static HWND last_hwnd;
        static UINT last[6];
        static LONG changes;
        struct ratio pw_dpi = get_dpi_for_window( hwnd );
        RECT pw_client, pw_window;
        UINT now[6];

        if (get_client_rect( hwnd, &pw_client, pw_dpi ) && get_window_rect( hwnd, &pw_window, pw_dpi ))
        {
            now[0] = width;
            now[1] = height;
            now[2] = pw_client.right - pw_client.left;
            now[3] = pw_client.bottom - pw_client.top;
            now[4] = pw_window.right - pw_window.left;
            now[5] = pw_window.bottom - pw_window.top;
            if ((hwnd != last_hwnd || memcmp( now, last, sizeof(now) )) && pw_trace_enabled() && InterlockedIncrement( &changes ) <= 64)
                ERR( "PWVK size hwnd=%p swapchain=%s image=%ux%u client=%ux%u window=%ux%u%s\\n", hwnd,
                     wine_dbgstr_longlong( (ULONGLONG)host_swapchain ), now[0], now[1], now[2], now[3], now[4], now[5],
                     now[0] != now[2] || now[1] != now[3] ? " differs" : "" );
            last_hwnd = hwnd;
            memcpy( last, now, sizeof(now) );
        }
    }
''','The size of each Vulkan image against its window, when one changes (04.26).')
# 04.30 (04.29 on the console, SeaMonkey with OpenGL on, run-0254 and run-0255): "PWVK size hwnd=0x1c00b4 image=1154x617
# client=1154x617 window=1162x651", and the image goes at the client area ("PWVK layer ... at=(74,50)-(1228,667)"). So
# the 34-pixel shift is inside the image: the program drew a frame as tall as its window into a drawable as tall as
# its client area (GL's rows go bottom-up). Gecko's compositor runs on its own thread and reads its widget's size
# there. 04.32 (04.30 on the console, run-0262): the 04.30 trace, armed at the first present of a framed window and
# kept to that window, logged nothing, although Mesa's WGL reads the client rect of its window at each swap, on the
# swapping thread. Now GetClientRect and GetWindowRect from a thread other than the window's own are logged for any window, once
# per window, thread, kind and returned size, the first 48: which window and which size each thread got, from the
# start. Cross-thread reads are rare in Windows programs, so this stays short. With
# tools/vk-h0/patch-mesa-gl-viewport-trace.py (the viewport Gecko sets and the drawable Mesa reads) one run tells
# which size was the window's. Read only.
revise('dlls/win32u/window.c','''/* see GetClientRect */
BOOL get_client_rect( HWND hwnd, RECT *rect, struct ratio dpi )
''','''/* 04.32 (tools/build-win32u-ps4.py): a window's rectangle read by a thread other than its own, once per window,
 * thread, kind and size, the first 48 */
static void pw_rect_trace( const char *what, HWND hwnd, UINT dpi, BOOL ret, const RECT *rect )
{
    static struct { HWND hwnd; DWORD thread; char what; LONG cx, cy; } seen[64];
    static LONG count;
    DWORD thread, owner;
    LONG cx, cy;
    unsigned int i;

    if (count >= 48) return;
    thread = GetCurrentThreadId();
    owner = get_window_thread( hwnd, NULL );
    if (!owner || owner == thread) return;
    cx = ret ? rect->right - rect->left : -1;
    cy = ret ? rect->bottom - rect->top : -1;
    for (i = 0; i < ARRAY_SIZE(seen) && seen[i].hwnd; i++)
        if (seen[i].hwnd == hwnd && seen[i].thread == thread && seen[i].what == what[0]) break;
    if (i < ARRAY_SIZE(seen))
    {
        if (seen[i].hwnd && seen[i].cx == cx && seen[i].cy == cy) return;
        seen[i].hwnd = hwnd;
        seen[i].thread = thread;
        seen[i].what = what[0];
        seen[i].cx = cx;
        seen[i].cy = cy;
    }
    if (!pw_trace_enabled() || InterlockedIncrement( &count ) > 48) return;
    ERR( "PWRECT %s hwnd=%p thread=%04x owner=%04x dpi=%u ret=%d rect=%s\\n", what, hwnd, (int)thread, (int)owner,
         dpi, ret, ret ? wine_dbgstr_rect( rect ) : "-" );
}

/* see GetClientRect */
BOOL get_client_rect( HWND hwnd, RECT *rect, struct ratio dpi )
''','Rectangle reads from other threads (04.32).')
revise('dlls/win32u/window.c','''    case NtUserCallHwndParam_GetWindowRect:
    {
        struct get_window_rects_params *params = (void *)param;
        struct ratio dpi = {params->dpi, 1};
        return get_window_rect( hwnd, params->rect, dpi );
    }
    case NtUserCallHwndParam_GetClientRect:
    {
        struct get_window_rects_params *params = (void *)param;
        struct ratio dpi = {params->dpi, 1};
        return get_client_rect( hwnd, params->rect, dpi );
    }
''','''    case NtUserCallHwndParam_GetWindowRect:
    {
        struct get_window_rects_params *params = (void *)param;
        struct ratio dpi = {params->dpi, 1};
        BOOL ret = get_window_rect( hwnd, params->rect, dpi );

        pw_rect_trace( "window", hwnd, params->dpi, ret, params->rect );
        return ret;
    }
    case NtUserCallHwndParam_GetClientRect:
    {
        struct get_window_rects_params *params = (void *)param;
        struct ratio dpi = {params->dpi, 1};
        BOOL ret = get_client_rect( hwnd, params->rect, dpi );

        pw_rect_trace( "client", hwnd, params->dpi, ret, params->rect );
        return ret;
    }
''','Rectangle reads from other threads (04.32).')

# 06.77: GetProp from a small cache. GOG's DirectDraw wrapper for Diablo (dx\ddraw.dll) calls GetPropA
# 8,000-15,000 times a second from the game thread while the menus show (run-0483: up to 75,000
# get_window_property requests in 5 s), and every call was a wine server round trip: Wine keeps window properties
# only in the server. The process now keeps its last sixteen answers for windows of this process
# (is_current_process_window reads the shared handle table, so a destroyed window is never answered). Any SetProp
# or RemoveProp in the process empties the cache (a process-wide generation), and an answer is kept 30 ms at most:
# a property another process sets on one of our windows is seen within that. 06.79 (run-0488): 70,000 requests in
# 5 s became 500, and the game thread's requests fell from 75,000 to 5,000. Diablo's menus still present only on
# input; that is a separate stall (the wrapper's present thread waits up to 30 s), not this. One cache for the
# process behind a mutex, not thread-local: 768 more bytes of TLS in pop-wine-child.prx (the same win32u, loaded
# with dlopen) stopped the separate-process child as its first thread started (06.78, run-0485/0486).
revise('dlls/win32u/window.c','''/***********************************************************************
 *           NtUserGetProp   (win32u.@)
 *
 * NOTE Native allows only ATOMs as the second argument. We allow strings
 *      to save extra server call in GetPropW.
 */
HANDLE WINAPI NtUserGetProp( HWND hwnd, const WCHAR *str )
{
    ULONG_PTR ret = 0;

    SERVER_START_REQ( get_window_property )
    {
        req->window = wine_server_user_handle( hwnd );
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        if (!wine_server_call_err( req )) ret = reply->data;
    }
    SERVER_END_REQ;
    return (HANDLE)ret;
}
''','''/* OrbisDesk 06.77: GetProp answers kept for the process (tools/build-win32u-ps4.py) */
#define PW_PROP_CACHE 16
#define PW_PROP_NAME 32
#define PW_PROP_KEEP_MS 30
static LONG pw_prop_generation;
struct pw_prop_entry
{
    HWND      hwnd;
    WORD      atom;
    WCHAR     name[PW_PROP_NAME];
    ULONG_PTR data;
    LONG      generation;
    DWORD     time;
};
static struct pw_prop_entry pw_prop_cache[PW_PROP_CACHE];
static unsigned int pw_prop_next;
static pthread_mutex_t pw_prop_lock = PTHREAD_MUTEX_INITIALIZER;

static void pw_prop_changed(void)
{
    InterlockedIncrement( &pw_prop_generation );
}

/* the kept answer for this window and property, under pw_prop_lock */
static BOOL pw_prop_find( HWND full, const WCHAR *str, LONG generation, DWORD now, ULONG_PTR *data )
{
    unsigned int i;

    for (i = 0; i < PW_PROP_CACHE; i++)
    {
        struct pw_prop_entry *entry = &pw_prop_cache[i];
        if (entry->hwnd != full || entry->generation != generation || now - entry->time > PW_PROP_KEEP_MS) continue;
        if (IS_INTRESOURCE(str) ? entry->atom == LOWORD(str) : !entry->atom && !wcsicmp( entry->name, str ))
        {
            *data = entry->data;
            return TRUE;
        }
    }
    return FALSE;
}

/* under pw_prop_lock */
static void pw_prop_keep( HWND full, const WCHAR *str, ULONG_PTR data, LONG generation, DWORD now )
{
    struct pw_prop_entry *entry = &pw_prop_cache[pw_prop_next++ % PW_PROP_CACHE];

    entry->hwnd = full;
    entry->atom = IS_INTRESOURCE(str) ? LOWORD(str) : 0;
    if (!entry->atom) lstrcpynW( entry->name, str, PW_PROP_NAME );
    entry->data = data;
    entry->generation = generation;
    entry->time = now;
}

/***********************************************************************
 *           NtUserGetProp   (win32u.@)
 *
 * NOTE Native allows only ATOMs as the second argument. We allow strings
 *      to save extra server call in GetPropW.
 */
HANDLE WINAPI NtUserGetProp( HWND hwnd, const WCHAR *str )
{
    ULONG_PTR ret = 0;
    BOOL ok;
    LONG generation = ReadNoFence( &pw_prop_generation );
    HWND full = is_current_process_window( hwnd );
    DWORD now = 0;
    BOOL kept = FALSE;

    if (full && !IS_INTRESOURCE(str) && lstrlenW( str ) >= PW_PROP_NAME) full = 0;
    if (full)
    {
        now = NtGetTickCount();
        pthread_mutex_lock( &pw_prop_lock );
        kept = pw_prop_find( full, str, generation, now, &ret );
        pthread_mutex_unlock( &pw_prop_lock );
        if (kept) return (HANDLE)ret;
    }

    SERVER_START_REQ( get_window_property )
    {
        req->window = wine_server_user_handle( hwnd );
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        if ((ok = !wine_server_call_err( req ))) ret = reply->data;
    }
    SERVER_END_REQ;
    if (ok && full)
    {
        pthread_mutex_lock( &pw_prop_lock );
        pw_prop_keep( full, str, ret, generation, now );
        pthread_mutex_unlock( &pw_prop_lock );
    }
    return (HANDLE)ret;
}
''','GetProp answers kept for the process for 30 ms, emptied by any SetProp or RemoveProp (06.77).')
revise('dlls/win32u/window.c','''        req->data   = (ULONG_PTR)handle;
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        ret = !wine_server_call_err( req );
    }
    SERVER_END_REQ;
    return ret;
''','''        req->data   = (ULONG_PTR)handle;
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        ret = !wine_server_call_err( req );
    }
    SERVER_END_REQ;
    pw_prop_changed();  /* OrbisDesk 06.77 */
    return ret;
''','SetProp empties the GetProp caches (06.77).')
revise('dlls/win32u/window.c','''    SERVER_START_REQ( remove_window_property )
    {
        req->window = wine_server_user_handle( hwnd );
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        if (!wine_server_call_err( req )) ret = reply->data;
    }
    SERVER_END_REQ;
''','''    SERVER_START_REQ( remove_window_property )
    {
        req->window = wine_server_user_handle( hwnd );
        if (IS_INTRESOURCE(str)) req->atom = LOWORD(str);
        else wine_server_add_data( req, str, lstrlenW(str) * sizeof(WCHAR) );
        if (!wine_server_call_err( req )) ret = reply->data;
    }
    SERVER_END_REQ;
    pw_prop_changed();  /* OrbisDesk 06.77 */
''','RemoveProp empties the GetProp caches (06.77).')
# 04.24, PES 2014 settings.exe (run-0224): WinForms draws the text of its own controls with a
# LOGFONT that keeps the Font's GdiCharSet. A form designed on Japanese Windows asks for charset
# 128 (Shift-JIS). No staged font covers it (Tahoma, Tahoma Bold, Marlett; no fontconfig), so
# find_matching_face drops the charset filter and find_any_face takes the first family in name
# order: Marlett, a symbol-only font. Every label, button and radio text came out as Marlett's
# window glyphs. Windows' mapper never gives a symbol font to a request that did not name it or
# ask for SYMBOL_CHARSET; skip symbol-only faces in that charset-less fallback, and take them only
# when nothing else exists.
revise('dlls/win32u/font.c','''    /* otherwise try only scalable */
    WINE_RB_FOR_EACH_ENTRY( family, &family_name_tree, struct gdi_font_family, name_entry )
    {
        if ((family->family_name[0] == '@') == !want_vertical) continue;
        if ((face = find_best_matching_face( family, lf, fs, FALSE ))) return face;
    }
    if (!can_use_bitmap) return NULL;
    /* then also bitmap fonts */
    WINE_RB_FOR_EACH_ENTRY( family, &family_name_tree, struct gdi_font_family, name_entry )
    {
        if ((family->family_name[0] == '@') == !want_vertical) continue;
        if ((face = find_best_matching_face( family, lf, fs, can_use_bitmap ))) return face;
    }
    return NULL;
}
''','''    /* otherwise try only scalable */
    WINE_RB_FOR_EACH_ENTRY( family, &family_name_tree, struct gdi_font_family, name_entry )
    {
        if ((family->family_name[0] == '@') == !want_vertical) continue;
        if ((face = find_best_matching_face( family, lf, fs, FALSE )) &&
            !pw_symbol_only_fallback( face, lf, fs )) return face;
    }
    if (!can_use_bitmap) return NULL;
    /* then also bitmap fonts */
    WINE_RB_FOR_EACH_ENTRY( family, &family_name_tree, struct gdi_font_family, name_entry )
    {
        if ((family->family_name[0] == '@') == !want_vertical) continue;
        if ((face = find_best_matching_face( family, lf, fs, can_use_bitmap )) &&
            !pw_symbol_only_fallback( face, lf, fs )) return face;
    }
    return NULL;
}
''','A symbol-only font is not a fallback for text (04.24, run-0224).')
revise('dlls/win32u/font.c','''static struct gdi_font_face *find_any_face( const LOGFONTW *lf, FONTSIGNATURE fs,
                                            BOOL can_use_bitmap, BOOL want_vertical )
{''','''/* OrbisDesk 04.24 (run-0224): with the charset filter off (no font has the requested charset),
 * a face that only has a symbol code page is no fallback for text unless symbols were asked for.
 * The runtime's fonts are Tahoma and Marlett, and Marlett comes first in name order. */
static BOOL pw_symbol_only_fallback( const struct gdi_font_face *face, const LOGFONTW *lf, FONTSIGNATURE fs )
{
    static int logged;

    if (fs.fsCsb[0] || lf->lfCharSet == SYMBOL_CHARSET) return FALSE;
    if (!(face->fs.fsCsb[0] & FS_SYMBOL) || (face->fs.fsCsb[0] & ~FS_SYMBOL)) return FALSE;
    if (logged < 8)
    {
        logged++;
        ERR( "PWFONT %s charset %u: no font has its charset; not the symbol font %s\\n",
             debugstr_w(lf->lfFaceName), lf->lfCharSet, debugstr_w(face->family->family_name) );
    }
    return TRUE;
}

static struct gdi_font_face *find_any_face( const LOGFONTW *lf, FONTSIGNATURE fs,
                                            BOOL can_use_bitmap, BOOL want_vertical )
{''','The symbol-only test and its log (04.24, run-0224).')
revise('dlls/win32u/font.c','''    if (want_vertical && (face = find_any_face( lf, csi->fs, can_use_bitmap, FALSE ))) return face;
    return NULL;
}''','''    if (want_vertical && (face = find_any_face( lf, csi->fs, can_use_bitmap, FALSE ))) return face;
    /* OrbisDesk 04.24: only symbol fonts are installed; they are still better than no font */
    {
        struct gdi_font_family *family;

        WINE_RB_FOR_EACH_ENTRY( family, &family_name_tree, struct gdi_font_family, name_entry )
        {
            if (family->family_name[0] == '@') continue;
            if ((face = find_best_matching_face( family, lf, csi->fs, can_use_bitmap ))) return face;
        }
    }
    return NULL;
}''','The last resort when only symbol fonts exist (04.24, run-0224).')

# 04.26 (W303 run-0238, mouse look in Alan Wake's American Nightmare): the title's pointer (native/hw_pad.c) follows
# the cursor after relative motion, which the USB mouse now is, and after a program's SetCursorPos.
revise('dlls/win32u/ps5drv.c','''unsigned long long pw_hw_separate_window( int x, int y ) { (void)x; (void)y; return 0; }
''','''unsigned long long pw_hw_separate_window( int x, int y ) { (void)x; (void)y; return 0; }
/* 04.26: the title's pointer (native/hw_pad.c) starts from where the cursor is, in view pixels: after relative motion
 * and after a program's SetCursorPos. This weak default does nothing in links without it. */
void pw_hw_pad_pointer_at( int x, int y ) __attribute__((weak, visibility("default")));
void pw_hw_pad_pointer_at( int x, int y ) { (void)x; (void)y; }
''','The title pointer follows the cursor (mouse look).')
revise('dlls/win32u/ps5drv.c','''            cursor.x = min( max( cursor.x + event.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( cursor.y + event.y, 0 ), (INT)input_height() - 1 );
            break;''','''            cursor.x = min( max( cursor.x + event.x, 0 ), (INT)input_width() - 1 );  /* W265 */
            cursor.y = min( max( cursor.y + event.y, 0 ), (INT)input_height() - 1 );
            pw_hw_pad_pointer_at( cursor.x - view_origin.x, cursor.y - view_origin.y );  /* 04.26 */
            break;''','The title pointer follows relative motion (mouse look).')
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_SetCursorPos( INT x, INT y )
{
    cursor.x = x;
    cursor.y = y;
    return TRUE;
}''','''static BOOL ps5_SetCursorPos( INT x, INT y )
{
    static UINT warps;

    cursor.x = x;
    cursor.y = y;
    /* 04.26: mouse look puts the cursor back in the middle (GetCursorPos and SetCursorPos, dinput's exclusive mouse):
     * the title's pointer starts from here, or its next move would carry the old position (W303 run-0238) */
    pw_hw_pad_pointer_at( x - view_origin.x, y - view_origin.y );
    if ((++warps <= 8 || !(warps % 1000)) && pw_trace_enabled())
        fprintf( stderr, "PWINPUT warp n=%u to %d,%d (SetCursorPos) tid=%04x\\n", warps, (int)x, (int)y,
                 (UINT)GetCurrentThreadId() );
    return TRUE;
}''','A program warp moves the title pointer (mouse look).')

# #215: Snap To (the cursor to a dialog's default button). Wine keeps SPI_GETSNAPTODEFBUTTON but nothing acts on it;
# the guest user32 (tools/build-guest-hw.py, dialog.c) does, and OrbisDesk's setting answers here: the overlay's
# SYSTEM > SNAP TO DIALOG BUTTON (native/hw_overlay.c), on unless C:\orbis\overlay.ini has "snaptobutton=off". Read
# when asked, so every process (desktop, separate, exclusive) sees a change at its next dialog. A global override: a
# program's own SPI_SETSNAPTODEFBUTTON still writes the registry, but the answer is always the overlay's. The path is
# hw_overlay.c's CONFIG_FILE, and the line matches as there: the whole line, CR/LF stripped.
revise('dlls/win32u/sysparams.c','''    case SPI_GETSNAPTODEFBUTTON:
        ret = get_entry( &entry_SNAPTODEFBUTTON, val, ptr );
        break;''','''    case SPI_GETSNAPTODEFBUTTON:
        ret = get_entry( &entry_SNAPTODEFBUTTON, val, ptr );
        /* OrbisDesk #215: the overlay's SNAP TO DIALOG BUTTON, on unless overlay.ini says off; it overrides the
         * registry value a program set (native/hw_overlay.c CONFIG_FILE, read_config's match) */
        if (ret && ptr)
        {
            FILE *ini = fopen( "/data/wine-prefix/drive_c/orbis/overlay.ini", "r" );
            char line[160];
            BOOL snap = TRUE;

            while (ini && fgets( line, sizeof(line), ini ))
            {
                line[strcspn( line, "\\r\\n" )] = 0;
                if (!strcmp( line, "snaptobutton=off" )) snap = FALSE;
            }
            if (ini) fclose( ini );
            *(BOOL *)ptr = snap;
        }
        break;''','Snap To follows the overlay setting, on by default (#215).')

from wine_present_pixels import patch_vulkan, patch_driver
for unit, transform in (('vulkan',patch_vulkan),('ps5drv',patch_driver)):
    target=overlay/'dlls/win32u'/(unit+'.c')
    target.write_text(transform(target.read_text()))
manifest['pixel_sources']={name:sha(ROOT/name) for name in
    ('tools/wine_present_pixels.py','platform/ps4/pw_present_pixels.h','tools/build-win32u-ps4.py')}
manifest['revisions'].append({'path':'dlls/win32u/vulkan.c + ps5drv.c',
    'why':'04.60: packed 16-bit images become persistent per-window BGRA layers; validated pitch and safe GDI fallback.'})
# 06.44 (NFS MW ended from Big Picture and the title went with it, no signal: 06.39 run-0045 to 06.43 run-0056; Prince
# of Persia the same in 04.63 run-0010). The game hid its window, whose last Vulkan image stayed a layer (W305 kept=1);
# DestroyWindow presented no new stack, as the window was not shown, and the swapchain's forget found no window
# (cleared=0) and presented none either. The sink's stack kept the freed image (the trace showed no frame after the exit) and
# drew it when Big Picture came back over the desktop: the GPU read freed memory. Both now present a new stack.
revise('dlls/win32u/ps5drv.c','''        RECT old_visible = window->visible;
        BOOL was_shown = window->shown;
        UINT index = window - windows;

        if (window->vk_pixels)  /* W256: its Vulkan image goes with the window */''','''        RECT old_visible = window->visible;
        BOOL was_shown = window->shown;
        UINT index = window - windows;
        BOOL had_image = window->vk_pixels || window->vk_converted.pixels;  /* 06.44: may still be a layer */

        if (window->vk_pixels)  /* W256: its Vulkan image goes with the window */''','A hidden window with a Vulkan image presents a new stack when destroyed (06.44).')
revise('dlls/win32u/ps5drv.c','''        window_count--;
        if (was_shown)
        {
            compose_rect( &old_visible );
            present_screen();
        }
    }
    screen_lock_leave();
}''','''        window_count--;
        if (was_shown)
        {
            compose_rect( &old_visible );
            present_screen();
        }
        else if (had_image) present_screen();  /* 06.44: its image leaves the sink's stack before it is freed */
    }
    screen_lock_leave();
}''','A hidden window with a Vulkan image presents a new stack when destroyed (06.44).')
# 06.45 (GTA IV in exclusive mode, 06.42 run-0054 at 1152x864 and 06.44 run-0058 at 800x600): a relaunched title
# (WINE_PS5_FIT, W155) never took W248's full screen: its view was the area its windows cover, the desktop's 1280x720,
# so the wallpaper showed around the game's centred 4:3 picture and the desktop's pointer stayed. While a game has a
# display mode other than the desktop's set, the title is composed as the desktop's guests are (W248, D.6, 05.30, 06.28:
# the game's image alone, black around, the pointer its own); at the desktop's mode W155 is as before.
revise('dlls/win32u/ps5drv.c','''        static int fit = -1;''','''        static int fit_title = -1;  /* W155: WINE_PS5_FIT */
        int fit;''','A relaunched title at a game mode is full screen as a guest is (06.45).')
revise('dlls/win32u/ps5drv.c','''        if (fit < 0) fit = getenv( "WINE_PS5_FIT" ) != NULL;''','''        if (fit_title < 0) fit_title = getenv( "WINE_PS5_FIT" ) != NULL;
        fit = fit_title && !(pw_mode_set_width && pw_mode_set_height &&
                             (pw_mode_set_width != screen_width || pw_mode_set_height != screen_height));  /* 06.45 */
        if (fit_title)
        {
            static int traced_fit = -1;

            if (fit != traced_fit)
            {
                traced_fit = fit;
                fprintf( stderr, "PWSINK fit=%d mode %ux%u of %ux%u\\n", fit, pw_mode_set_width, pw_mode_set_height,
                         screen_width, screen_height );
            }
        }''','A relaunched title at a game mode is full screen as a guest is (06.45).')
# 06.49 (06.48 run-0090/0091: Skyrim at 960x540 ended by the overlay's Salir and Prince of Persia's 800x600 were not set
# back; kernelbase's W248 restore read ENUM_CURRENT_SETTINGS as 1280x720): ps5drv reports one mode, the screen's, so a
# display cache refresh after a game's mode change makes win32u's current mode the screen's again while the game's mode
# holds. A private index, never a program's, answers the mode last set (PoP D.6's pw_mode_set_*), for kernelbase only.
revise('dlls/win32u/sysparams.c','''    if (index == ENUM_REGISTRY_SETTINGS) ret = source_get_registry_settings( source, devmode );''','''    if (index == 0x504d5354 /* "PMST", OrbisDesk 06.49: the mode last set, kernelbase's W248 restore */)
    {
        extern UINT pw_mode_set_width, pw_mode_set_height;

        source_release( source );
        if (!pw_mode_set_width || !pw_mode_set_height) return FALSE;
        devmode->dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        devmode->dmPelsWidth = pw_mode_set_width;
        devmode->dmPelsHeight = pw_mode_set_height;
        return TRUE;
    }
    if (index == ENUM_REGISTRY_SETTINGS) ret = source_get_registry_settings( source, devmode );''','The mode last set, on a private index for the W248 restore (06.49).')
revise('dlls/win32u/ps5drv.c','''        if (cleared) present_screen();
    }
    screen_lock_leave();
}''','''        present_screen();  /* 06.44: also with no window left (cleared=0): the stack shown may still hold the image */
    }
    screen_lock_leave();
}''','A forgotten swapchain always presents a new stack (06.44).')

target=overlay/'dlls/win32u/freetype.c'
target.write_text(target.read_text().replace('dlclose(ft_handle);','/* Static FreeType: no dynamic library handle to close. */'))
# 05.18 (GTA IV slowdown after the first touchpad move, 05.17 run-0169/0170): every thread with a window has its own
# wake socket (native/hw_pad.c wake_all writes them all) but the input queue is one. The thread that loses the race
# drains its socket and finds no event; returning FALSE then leaves QS_DRIVER set with the fd's POLLIN off
# (server/queue.c set_queue_mask clears and re-arms them only for a drained driver), so its waits return at once
# and it spins for good, 1 ms per round in the drain's receive timeout. A drained wake counts as drained.
revise('dlls/win32u/ps5drv.c','''    UINT processed = 0;
''','''    UINT processed = 0;
    BOOL woken = FALSE;
''','05.18: a drained wake socket re-arms the queue fd')
revise('dlls/win32u/ps5drv.c','''        if (fd != -1) while (read( fd, buffer, sizeof(buffer) ) > 0) {}
''','''        if (fd != -1) while (read( fd, buffer, sizeof(buffer) ) > 0) woken = TRUE;
''','05.18: a drained wake socket re-arms the queue fd')
revise('dlls/win32u/ps5drv.c','''    return processed != 0;
}

static BOOL ps5_GetCursorPos''','''    return processed != 0 || woken;
}

static BOOL ps5_GetCursorPos''','05.18: a drained wake socket re-arms the queue fd')
# 06.26 (Prince of Persia from Big Picture, runs 278-305: OrbisDesk ended on the first pad input during the logos). In
# Big Picture no Explorer window is ever active, so between the game's dialog and its main window's activation the
# foreground is empty. Each thread that pulls input then called NtUserSetForegroundWindow: Explorer's desktop thread
# and its tray thread, at once, for the 32-bit guest's window. Both deactivated their own thread
# (set_active_window( 0 ) under the driver's event pull) and queued an activation to the game's thread, which was still
# busy with its logos, so the foreground read empty again and the next input repeated it. Now one thread at a time
# makes the window foreground, and the same window again only after a second; meanwhile the input goes to the window
# as before. (The title itself died in the activation, not in its repetition: see 06.27 below.)
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_ProcessEvents( DWORD mask )''','''/* 06.26: one thread at a time gives the newest window the foreground, the same window again after a second */
static LONG auto_foreground_owner;
static HWND auto_foreground_hwnd;
static DWORD auto_foreground_tick;

static BOOL auto_foreground_claim( HWND hwnd )
{
    DWORD tid = GetCurrentThreadId(), now = NtGetTickCount();

    if (InterlockedCompareExchange( &auto_foreground_owner, (LONG)tid, 0 )) return FALSE;
    if (hwnd == auto_foreground_hwnd && now - auto_foreground_tick < 1000)
    {
        InterlockedExchange( &auto_foreground_owner, 0 );
        return FALSE;
    }
    auto_foreground_hwnd = hwnd;
    auto_foreground_tick = now;
    return TRUE;
}

static void auto_foreground_release(void)
{
    InterlockedCompareExchange( &auto_foreground_owner, 0, (LONG)GetCurrentThreadId() );
}

static BOOL ps5_ProcessEvents( DWORD mask )''','06.26: one input thread at a time sets the foreground.')
revise('dlls/win32u/ps5drv.c','''    if (!hwnd && (hwnd = last_shown_window()))
    {''','''    if (!hwnd && (hwnd = last_shown_window()) && auto_foreground_claim( hwnd ))
    {''','06.26: one input thread at a time sets the foreground.')
revise('dlls/win32u/ps5drv.c','''    if (input_fd)
    {
        /* drain the wake pipe first''','''    auto_foreground_release();  /* 06.26: no-op unless this thread claimed it above */
    if (input_fd)
    {
        /* drain the wake pipe first''','06.26: one input thread at a time sets the foreground.')
# 06.27 (Prince of Persia from Big Picture, run 307: with 06.26 a single activation by the desktop thread still ended
# OrbisDesk, so it was not the two threads at once). NtUserSetForegroundWindow for another thread's window first
# deactivates the calling thread (set_active_window( 0 ): the CBT hook, WM_NCACTIVATE, WM_ACTIVATE and WM_ACTIVATEAPP
# to its own windows, then its focus), and here that ran nested inside the driver's event pull, under the thread's own
# message wait; the desktop thread never came back from it. When the game's own thread takes the foreground, as on
# the desktop, that deactivation reaches Explorer later as a message, outside any pull. The pull now does the same:
# the server gives the other thread's window the foreground and that thread activates it from its own queue. The
# foreground is empty whenever this runs, so no window of this thread is foreground to deactivate.
revise('dlls/win32u/ps5drv.c','''static void auto_foreground_release(void)''','''/* 06.27: another thread's window takes the foreground without activating anything inside this event pull */
static void auto_foreground_set( HWND hwnd )
{
    BOOL ok, notify = FALSE;

    if (get_window_thread( hwnd, NULL ) == GetCurrentThreadId())
    {
        NtUserSetForegroundWindow( hwnd );
        return;
    }
    SERVER_START_REQ( set_foreground_window )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->internal = FALSE;
        if ((ok = !wine_server_call( req ))) notify = reply->send_msg_new;
    }
    SERVER_END_REQ;
    if (ok && notify)
        NtUserMessageCall( hwnd, WM_WINE_SETACTIVEWINDOW, (WPARAM)hwnd, 0, 0, NtUserSendNotifyMessage, FALSE );
}

static void auto_foreground_release(void)''','06.27: the input pull leaves activation to the window thread.')
revise('dlls/win32u/ps5drv.c','''        NtUserSetForegroundWindow( hwnd );
    }
    auto_foreground_release();''','''        auto_foreground_set( hwnd );
    }
    auto_foreground_release();''','06.27: the input pull leaves activation to the window thread.')
# 06.29 (hardware, 06.27 runs 0312-0313: Prince of Persia from its tile). The separate process's window was drawn over
# everything, always (native/pop_loader_spawn.h pw_hw_separate_draw), so its launcher's box sat over the running game,
# and took the pointer there, while the keys went to the game. With the separate process on the title's own desktop
# (native/pop_wine_child.c, 06.29), the box follows the foreground, as a window does on Windows:
# - a new window of the separate process comes to the front once, as a program started by the one in front does
#   (06.27's path: the server makes it foreground and its own thread, in its own process, activates it);
# - where another process's window that has since become the foreground covers it (a game that took the foreground
#   from it), it is not drawn and does not take the pointer; elsewhere it is. The foreground it replaced leaves it
#   whole, as before 06.29: if the separate process could not be activated, its box stays on top, as it always was.
# The check runs only when the foreground changes and while a separate window is shown; the title's own windows,
# and every launch without a separate process, see no change.
revise('dlls/win32u/ps5drv.c','''    auto_foreground_release();  /* 06.26: no-op unless this thread claimed it above */''',
'''    auto_foreground_release();  /* 06.26: no-op unless this thread claimed it above */
    separate_follow_foreground( hwnd );  /* 06.29 */''','06.29: the separate window follows the foreground.')
revise('dlls/win32u/ps5drv.c','''static BOOL ps5_ProcessEvents( DWORD mask )''','''/* 06.29: the separate process's shown window, or 0, and whether it is drawn in front (native/pop_loader_spawn.h);
 * weak defaults for links without the title (the separate process's own win32u, the diagnostic boot ELF) */
unsigned long long pw_hw_separate_handle( void ) __attribute__((weak, visibility("default")));
unsigned long long pw_hw_separate_handle( void ) { return 0; }
void pw_hw_separate_cover( int covered, int left, int top, int right, int bottom ) __attribute__((weak, visibility("default")));
void pw_hw_separate_cover( int covered, int left, int top, int right, int bottom )
{ (void)covered; (void)left; (void)top; (void)right; (void)bottom; }

static BOOL is_fronted( const HWND *fronted, HWND hwnd )
{
    UINT i;

    for (i = 0; i < 8; i++) if (fronted[i] == hwnd) return TRUE;
    return FALSE;
}

/* 06.29: the separate window comes to the front once, and is drawn in front except where another process's window
 * that has taken the foreground since covers it. One input thread at a time (06.26's owner). */
static void separate_follow_foreground( HWND foreground )
{
    static HWND seen, before, evaluated, fronted[8];  /* fronted: the windows already brought to the front once */
    static UINT fronted_next;
    HWND separate = (HWND)(ULONG_PTR)pw_hw_separate_handle();
    DWORD separate_pid = 0, foreground_pid = 0;
    RECT a, b, both = {0};
    BOOL covered = FALSE;

    if (!separate && !seen) return;
    if (InterlockedCompareExchange( &auto_foreground_owner, (LONG)GetCurrentThreadId(), 0 )) return;
    if (!separate) seen = 0;
    else if (separate != seen && !is_fronted( fronted, separate ))
    {
        /* a new window: to the front; the foreground it replaces leaves it whole */
        seen = separate;
        fronted[fronted_next++ % ARRAY_SIZE(fronted)] = separate;
        before = evaluated = foreground;
        pw_hw_separate_cover( 0, 0, 0, 0, 0 );
        if (foreground != separate) auto_foreground_set( separate );
        fprintf( stderr, "PWSEP front hwnd=%p foreground=%p tid=%04x\\n", separate, foreground, (UINT)GetCurrentThreadId() );
    }
    else if (separate != seen || foreground != evaluated)
    {
        /* the foreground changed, or a window of it shown before is its top window again: covered as it says */
        seen = separate;
        evaluated = foreground;
        if (foreground && foreground != separate && foreground != before && foreground != get_desktop_window())
        {
            get_window_thread( separate, &separate_pid );
            get_window_thread( foreground, &foreground_pid );
            if (foreground_pid != separate_pid && get_window_rect( separate, &a, get_thread_dpi() ) &&
                get_window_rect( foreground, &b, get_thread_dpi() ) && intersect_rect( &both, &a, &b ))
                covered = TRUE;
        }
        pw_hw_separate_cover( covered, both.left, both.top, both.right, both.bottom );
        fprintf( stderr, "PWSEP covered=%d hwnd=%p foreground=%p rect=%d,%d-%d,%d\\n", covered, separate, foreground,
                 (int)both.left, (int)both.top, (int)both.right, (int)both.bottom );
    }
    InterlockedCompareExchange( &auto_foreground_owner, 0, (LONG)GetCurrentThreadId() );
}

static BOOL ps5_ProcessEvents( DWORD mask )''','06.29: the separate window follows the foreground.')
makefile=(UNIX/'Makefile').read_text().splitlines()
def recipe(target):
    index=next((i for i,line in enumerate(makefile) if line.startswith(target+': ') and i+1<len(makefile)
                and makefile[i+1].startswith('\t$(CC)')),None)
    if index is None:return None
    parts=[];index+=1
    while True:
        line=makefile[index];parts.append(line.rstrip().removesuffix('\\'))
        if not line.rstrip().endswith('\\'):break
        index+=1
    return ' '.join(parts).replace('$(CC)',str(UNIX/'orbis-cc')).replace('$(CFLAGS)','-g -O2 '+PREFIX_MAP)
units=sorted({re.match(r'^(dlls/win32u/[a-z0-9_/]+)\.o: ',line).group(1) for line in makefile
              if re.match(r'^dlls/win32u/[a-z0-9_/]+\.o: ',line)})
units.append('dlls/win32u/ps5drv')
template=recipe('dlls/win32u/bitblt.o')
results=[]
for unit in units:
    command=recipe(unit+'.o')
    if command is None:command=template.replace('dlls/win32u/bitblt','dlls/win32u/ps5drv')
    output=work/(unit.removeprefix('dlls/win32u/').replace('/','_')+'.o')
    command=shlex.split(command.replace('$@',str(output)))
    original=str(SOURCE/(unit+'.c'))
    command=[str(overlay/(unit+'.c')) if arg==original or arg.endswith('/'+unit+'.c') else arg for arg in command]
    command+=['-D__ORBIS__','-I'+str(ROOT/'platform/ps4'),'-I'+str(overlay/'dlls/win32u'),'-ffunction-sections',
              '-fdata-sections','-include',str(ROOT/'platform/ps4/pw_wine_posix.h'),
              # IDL-generated headers are platform independent; config.h still comes from the Orbis tree.
              '-idirafter',str(ROOT/'.deps/wine/runtime/build/include')]
    command[1:1]=['-I'+str(ROOT/'build/freetype-ps4/include'),
                  '-I'+str(ROOT/'.deps/shadPS4-fork/externals/freetype/include')]
    log=work/(output.stem+'.log')
    with log.open('w') as handle:
        run=subprocess.run(command,cwd=UNIX,stdout=handle,stderr=subprocess.STDOUT)
    results.append({'unit':unit,'exit_code':run.returncode})
    if not run.returncode:manifest['objects'][str(output.relative_to(ROOT))]=sha(output)
manifest['results']=results
manifest['sources']={str(path.relative_to(ROOT)):sha(path) for path in sorted((overlay/'dlls/win32u').rglob('*.[ch]'))}
(work/'report.json').write_text(json.dumps(manifest,indent=2)+'\n')
failed=[item['unit'] for item in results if item['exit_code']]
print(json.dumps({'units':len(results),'failed':failed}))
if failed:raise SystemExit(1)
