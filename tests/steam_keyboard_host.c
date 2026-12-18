/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "steam_ui.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
  struct steam_ui_keyboard_event key;

  /* Text mode translates USB virtual keys with Shift and Caps Lock and preserves editing keys. */
  steam_ui_keyboard_begin();
  assert(steam_ui_keyboard_input('A', 0, 1));
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.vk == 'A' && key.character == 'a');
  assert(steam_ui_keyboard_input('A', 1u << 1, 1));
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.character == 'A');
  assert(steam_ui_keyboard_input(0xbb, 0, 1)); /* VK_OEM_PLUS, the key needed in launch options */
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.character == '=');
  assert(steam_ui_keyboard_input(0xbb, 1u << 1, 1));
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.character == '+');
  assert(steam_ui_keyboard_input(0x14, 0, 1)); /* Caps Lock */
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.vk == 0x14 && !key.character);
  assert(steam_ui_keyboard_input('A', 0, 1));
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.character == 'A');
  assert(steam_ui_keyboard_input(0x08, 0, 1)); /* Backspace */
  assert(steam_ui_wait_keyboard(STEAM_UI_CROSS, &key) == 0 && key.vk == 0x08);
  steam_ui_keyboard_end();

  /* Outside text entry, the physical keyboard navigates and activates the same Big Picture controls. */
  assert(steam_ui_keyboard_input(0x26, 0, 1)); /* Up */
  assert(steam_ui_take() == STEAM_UI_UP);
  assert(steam_ui_keyboard_input(0x0d, 0, 1)); /* Enter */
  assert(steam_ui_take() == STEAM_UI_CROSS);
  assert(steam_ui_keyboard_input(0x1b, 0, 1)); /* Escape */
  assert(steam_ui_take() == STEAM_UI_CIRCLE);
  assert(steam_ui_keyboard_input(0x09, 0, 1)); /* Tab */
  assert(steam_ui_take() == STEAM_UI_R1);
  assert(steam_ui_keyboard_input(0x09, 1u << 1, 1)); /* Shift+Tab */
  assert(steam_ui_take() == STEAM_UI_L1);
  puts("PASS Big Picture physical keyboard mapping and text input");
  return 0;
}
