/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_HW_PAD_REMAP_H
#define PW_HW_PAD_REMAP_H
/* Apply once, after native menus consume the physical pad and before pad_last is
 * published. XInput, HID/DualSense and keyboard/mouse profiles share this state. */
/* PW_PAD_RSTICK_MOUSE (05.22, the overlay's RIGHT STICK MOUSE): not a remap; hw_pad.c reads the right stick, after
 * the swap, as mouse motion, in game mode too, and centres it in the state games read. */
enum {PW_PAD_SWAP_STICKS=1,PW_PAD_SWAP_BUTTONS=2,PW_PAD_RSTICK_MOUSE=4};
static inline uint32_t pw_pad_swap_pair(uint32_t buttons,uint32_t a,uint32_t b)
{
    return (buttons&~(a|b)) | (buttons&a?b:0) | (buttons&b?a:0);
}
static inline void pw_pad_remap(OrbisPadData *data,unsigned options)
{
    if(options&PW_PAD_SWAP_STICKS) {
        uint8_t x=data->leftStick.x,y=data->leftStick.y;
        data->leftStick.x=data->rightStick.x;data->leftStick.y=data->rightStick.y;
        data->rightStick.x=x;data->rightStick.y=y;
        data->buttons=pw_pad_swap_pair(data->buttons,ORBIS_PAD_BUTTON_L3,ORBIS_PAD_BUTTON_R3);
    }
    if(options&PW_PAD_SWAP_BUTTONS) {
        data->buttons=pw_pad_swap_pair(data->buttons,ORBIS_PAD_BUTTON_CROSS,ORBIS_PAD_BUTTON_CIRCLE);
        data->buttons=pw_pad_swap_pair(data->buttons,ORBIS_PAD_BUTTON_SQUARE,ORBIS_PAD_BUTTON_TRIANGLE);
    }
}
/* 05.22: the state XInput, DirectInput and DualSense read, from the remapped one: with RIGHT STICK MOUSE that
 * stick (after a swap, the physical left one) is the mouse, so games see it centred. R3 stays a button. */
static inline void pw_pad_game_view(OrbisPadData *data,unsigned options)
{
    if(options&PW_PAD_RSTICK_MOUSE) data->rightStick.x=data->rightStick.y=128;
}
/* 05.23: buttons a key profile maps (remapped bits) send their key instead, so games read them released; L2/R2 also
 * as triggers */
static inline void pw_pad_hide_buttons(OrbisPadData *data,uint32_t mapped)
{
    data->buttons&=~mapped;
    if(mapped&ORBIS_PAD_BUTTON_L2) data->analogButtons.l2=0;
    if(mapped&ORBIS_PAD_BUTTON_R2) data->analogButtons.r2=0;
}
/* issue 278: sticks a key profile drives (its directions send keys, or mouse look) read centred by the game */
static inline void pw_pad_hide_sticks(OrbisPadData *data,int left,int right)
{
    if(left) data->leftStick.x=data->leftStick.y=128;
    if(right) data->rightStick.x=data->rightStick.y=128;
}
#endif
