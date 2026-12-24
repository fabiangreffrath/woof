//
//  Copyright (C) 2026 Roman Fomin
//
//  This program is free software; you can redistribute it and/or
//  modify it under the terms of the GNU General Public License
//  as published by the Free Software Foundation; either version 2
//  of the License, or (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.

#ifndef MN_DEFS_H
#define MN_DEFS_H

#include "doomtype.h"

typedef enum
{
    null_mode,
    mouse_mode,
    pad_mode,
    key_mode
} menu_input_mode_t;

extern menu_input_mode_t help_input, old_help_input; // pad_mode or key_mode.
extern menu_input_mode_t menu_input, old_menu_input;

extern int maxscreenblocks;

extern short whichSkull; // which skull to draw (he blinks)

extern const char *gamma_strings[];

enum
{
    MN_PAD = 2,
    MN_SPC = 9,
    MN_SPC_ITEM = (MN_SPC + 4),

    MN_CHOICE_SIZE = 10,
    MN_SLIDER_SIZE = 8,
};

extern int mn_fnt_h;
extern byte mn_gray;
extern byte mn_white;
extern byte mn_light_gray;
extern byte mn_dark_gray;
extern byte mn_darker_gray;

enum
{
    MN_LAYOUT_ITEMS_WIDTH = 260,
    MN_LAYOUT_TOP = 28,
    MN_LAYOUT_BOTTOM = 18,
};

#define MN_LAYOUT                                        \
    {.top = MN_LAYOUT_TOP,                               \
     .bottom = MN_LAYOUT_BOTTOM,                         \
     .max_width = MN_PX(380),                            \
     .items_min_width = MN_PX(MN_LAYOUT_ITEMS_WIDTH),    \
     .items_max_width = MN_PX(MN_LAYOUT_ITEMS_WIDTH),    \
     .value_column = MN_PX(118),                         \
     .margin_left = MN_PX(10),                           \
     .margin_right = MN_PX(10),                          \
     .item_spacing = 1}

#define MN_TITLE(txt) {.label = (txt), .type = ItemType_Title}

#define MN_TAB(tab_, items_) \
    {.tab = (tab_), .items = (items_), .num_items = arrlen(items_)}

#define MN_OFFON_STRINGS (const char *[]){"Off", "On"}

#define MN_TOGGLE(lbl, key, desc)             \
    {.label = (lbl),                          \
     .cfg = (key),                            \
     .type = ItemType_Choice,                 \
     .choices = MN_OFFON_STRINGS,             \
     .num_choices = arrlen(MN_OFFON_STRINGS), \
     .choice_size = MN_CHOICE_SIZE,           \
     .description = (desc)}

#define MN_TEXT(lbl, key, size, desc) \
    {.label = (lbl),                  \
     .cfg = (key),                    \
     .type = ItemType_Text,           \
     .choice_size = (size),           \
     .description = (desc)}

#define MN_CHOICE(lbl, key, strs, desc) \
    {.label = (lbl),                    \
     .cfg = (key),                      \
     .type = ItemType_Choice,           \
     .choices = (strs),                 \
     .num_choices = arrlen(strs),       \
     .choice_size = MN_CHOICE_SIZE,     \
     .description = (desc)}

#define MN_CHOICE_ACT(lbl, key, strs, act, desc) \
    {.label = (lbl),                             \
     .cfg = (key),                               \
     .type = ItemType_Choice,                    \
     .choices = (strs),                          \
     .num_choices = arrlen(strs),                \
     .choice_size = MN_CHOICE_SIZE,              \
     .action = (act),                            \
     .description = (desc)}

#define MN_MENU(lbl, menu)        \
    {.label = (lbl),              \
     .type = ItemType_SubMenu,    \
     .height = 15,                \
     .submenu = (menu),           \
     .flags = MN_ITEM_SKULL | MN_ITEM_HIDE_VALUE | MN_ITEM_BIG_FONT}

void M_ChooseSkill(int choice, int episode, int map);

#endif
