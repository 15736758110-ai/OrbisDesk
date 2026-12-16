#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Issue 278: Steam Input layouts converted into pad maps (native/steam/steam_input_padmap.h), and the Windows-path
helper the pad and the overlay use to find a map or a layout beside a program (native/hw_winpath.h)."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]


def binding(text):
    return '{ "activators" { "Full_Press" { "bindings" { "binding" "%s" } } } }' % text


def inputs(**pairs):
    return '"inputs" {' + ' '.join('"%s" %s' % (name, binding(text)) for name, text in pairs.items()) + '}'


# A keyboard layout of the kind Steam's community shares for old PC games (Oblivion: WASD, E use, space jump, mouse
# look), with the parts a pad map can't hold: an inactive group, a mode shift, a gamepad binding, a key padmaps can't
# name, and a radial menu.
LAYOUT = r'''// a comment
"controller_mappings"
{
	"version"		"3"
	"title"		"Oblivion \"keyboard\" layout"
	"controller_type"		"controller_ps4"
	"group" { "id" "0" "mode" "four_buttons" %(face)s }
	"group" { "id" "1" "mode" "switches" %(switches)s }
	"group" { "id" "2" "mode" "trigger" %(ltrigger)s }
	"group" { "id" "3" "mode" "trigger" %(rtrigger)s }
	"group" { "id" "4" "mode" "dpad" %(dpad)s }
	"group" { "id" "5" "mode" "dpad" %(stick)s }
	"group" { "id" "6" "mode" "joystick_mouse" %(rclick)s }
	"group" { "id" "7" "mode" "four_buttons" %(unused)s }
	"group" { "id" "8" "mode" "dpad" %(shifted)s }
	"group" { "id" "9" "mode" "radial_menu" %(radial)s }
	"preset"
	{
		"id"		"1"
		"name"		"Other"
		"group_source_bindings" { "7" "button_diamond active" }
	}
	"preset"
	{
		"id"		"0"
		"name"		"Default"
		"group_source_bindings"
		{
			"0"		"button_diamond active"
			"1"		"switch active"
			"2"		"left_trigger active"
			"3"		"right_trigger active"
			"4"		"dpad active"
			"5"		"joystick active"
			"6"		"right_joystick active"
			"7"		"button_diamond inactive"
			"8"		"dpad active modeshift"
			"9"		"right_trackpad active"
		}
	}
}
''' % {
    'face': inputs(button_a='key_press E, Use, ', button_b='key_press TAB', button_x='key_press R',
                   button_y='key_press SPACE'),
    'switches': inputs(left_bumper='key_press F', right_bumper='xinput_button RIGHT_SHOULDER',
                       button_escape='key_press ESCAPE', button_menu='key_press PERIOD'),
    'ltrigger': inputs(click='mouse_button RIGHT'),
    'rtrigger': inputs(click='mouse_button LEFT', edge='key_press Q'),
    'dpad': inputs(dpad_north='key_press 1', dpad_south='key_press F5', dpad_west='mouse_wheel SCROLL_UP',
                   dpad_east='key_press RIGHT_ARROW'),
    'stick': '"inputs" {' + ' '.join('"%s" %s' % (n, binding(t)) for n, t in (
        ('dpad_north', 'key_press W'), ('dpad_south', 'key_press S'), ('dpad_west', 'key_press A'),
        ('dpad_east', 'key_press D'), ('click', 'key_press LEFT_SHIFT'))) + '}',
    'rclick': inputs(click='key_press LEFT_CONTROL'),
    'unused': inputs(button_a='key_press Z'),
    'shifted': inputs(dpad_north='key_press 9'),
    'radial': inputs(touch_menu_button_0='key_press 3'),
}

EXPECTED = '''; Steam Input layout "Oblivion "keyboard" layout" (issue 278)
cross = e
circle = tab
square = r
triangle = space
l1 = f
options = escape
touchpad = period
l2 = mouse_right
r2 = mouse_left
up = 1
down = f5
left = wheel_up
right = right
stick_up = w
stick_down = s
stick_left = a
stick_right = d
l3 = lshift
rstick = mouse
r3 = lctrl
'''

GAMEPAD_ONLY = '''"controller_mappings" { "title" "Gamepad" "group" { "id" "0" "mode" "four_buttons" %s }
"preset" { "id" "0" "group_source_bindings" { "0" "button_diamond active" } } }''' % inputs(
    button_a='xinput_button A', button_b='xinput_button B')

MALFORMED = {
    'empty': '',
    'not_a_layout': '"something_else" { "a" "b" }',
    'unterminated': '"controller_mappings" { "group" { "id" "0" ',
    'stray_close': '} "controller_mappings" { }',
    'block_without_key': '"controller_mappings" { { } }',
    'deep': '"controller_mappings" ' + '{ "a" ' * 60 + '}' * 61,
    'unterminated_string': '"controller_mappings" { "title" "oops',
    'bare_words_on_braces': 'controller_mappings{title{x}}',
}

CHECK = r'''
#include <assert.h>
#include "steam/steam_input_padmap.h"
#include "hw_winpath.h"

static char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    char *data = malloc(SIP_MAX_BYTES + 1);
    *size = fread(data, 1, SIP_MAX_BYTES + 1, f);
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    char text[4096];
    struct sip_result result;
    size_t size;
    char *data = slurp(argv[1], &size);
    int mapped = sip_convert(data, size, text, sizeof(text), &result);
    printf("mapped=%d skipped=%d\n", mapped, result.skipped);
    FILE *out = fopen(argv[2], "w");
    fputs(text, out);
    fclose(out);
    free(data);

    data = slurp(argv[3], &size);
    assert(sip_convert(data, size, text, sizeof(text), &result) == 0 && !text[0]);
    free(data);
    for (int i = 4; i < argc; i++) {
        data = slurp(argv[i], &size);
        assert(sip_convert(data, size, text, sizeof(text), &result) == 0);
        free(data);
    }
    /* a buffer too small for the header: nothing, no overflow */
    data = slurp(argv[1], &size);
    char tiny[8];
    assert(sip_convert(data, size, tiny, sizeof(tiny), &result) == 0);
    free(data);

    char folder[400], stem[96], path[64];
    assert(hw_windows_program_folder("Z:\\orbisdesk\\import\\Oblivion\\Oblivion.exe", folder, sizeof(folder), stem,
                                     sizeof(stem)));
    assert(!strcmp(folder, "/data/orbisdesk/import/Oblivion") && !strcmp(stem, "Oblivion"));
    assert(hw_windows_program_folder("D:\\Games\\MDK\\MDKD3D.EXE", folder, sizeof(folder), stem, sizeof(stem)));
    assert(!strcmp(folder, "/mnt/usb0/Games/MDK") && !strcmp(stem, "MDKD3D"));
    assert(hw_windows_program_folder("C:\\orbis\\a.b.exe", folder, sizeof(folder), stem, sizeof(stem)));
    assert(!strcmp(folder, "/data/wine-prefix/drive_c/orbis") && !strcmp(stem, "a.b"));
    assert(!hw_windows_program_folder("-", folder, sizeof(folder), stem, sizeof(stem)));
    assert(!hw_windows_program_folder("Q:\\x.exe", folder, sizeof(folder), stem, sizeof(stem)));
    assert(!hw_windows_program_folder("Z:\\folder\\", folder, sizeof(folder), stem, sizeof(stem)));
    assert(!hw_windows_unix_path("Z:\\a-path-longer-than-the-buffer-allows-for-sure", path, 16));
    puts("checks ok");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    (d / 'layout.vdf').write_text(LAYOUT)
    (d / 'gamepad.vdf').write_text(GAMEPAD_ONLY)
    for name, text in MALFORMED.items():
        (d / (name + '.vdf')).write_text(text)
    (d / 'check.c').write_text(CHECK)
    subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I' + str(root / 'native'), str(d / 'check.c'), '-o', str(d / 'check')],
                   check=True)
    run = subprocess.run([str(d / 'check'), str(d / 'layout.vdf'), str(d / 'padmap.ini'), str(d / 'gamepad.vdf'),
                          *[str(d / (name + '.vdf')) for name in MALFORMED]], check=True, capture_output=True, text=True)
    assert run.stdout.splitlines() == ['mapped=20 skipped=2', 'checks ok'], run.stdout
    got = (d / 'padmap.ini').read_text()
    assert got == EXPECTED, got
print('PASS Steam Input layouts to pad maps: the plain bindings, skipped parts, gamepad-only and malformed layouts, paths')
