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

#include "mn_midiplayer.h"

#include "d_englsh.h"
#include "doomstat.h"
#include "m_array.h"
#include "i_sound.h"
#include "m_misc.h"
#include "mn_container.h"
#include "mn_defs.h"
#include "mn_menu.h"
#include "mn_options.h"
#include "s_sound.h"
#include "sounds.h"

static mn_item_t *items;

typedef struct
{
    const char *module_name;
    int device;
} mn_midiplayer_t;

static mn_midiplayer_t *midiplayers;

static mn_page_t page;

static mn_menu_t midiplayers_menu = {
    .title_text = "MIDI Player Select",
    .background = "FLOOR4_6",
    .flags = MN_MENU_CENTER_W | MN_MENU_CENTER_H,
    .layout = MN_LAYOUT,
};

static void SelectMidiPlayer(void)
{
    const mn_midiplayer_t *mp =
        &midiplayers[MN_ContainerHighlightedIndex(&midiplayers_menu)];
    S_StopMusic();
    boolean result = I_SetMidiPlayer(mp->module_name, mp->device);
    S_SetMusicVolume(snd_MusicVolume);
    S_RestartMusic();

    if (!result)
    {
        MN_ContainerConfirm("Failed to set MIDI Player", NULL);
    }
    else
    {
        MN_ContainerPopMenu();
        M_StartSound(sfx_mnuact);
    }
}

void MN_MidiPlayerReset(mn_item_t *item)
{
    S_StopMusic();
    I_SetMidiPlayer(NULL, 0);
    S_SetMusicVolume(snd_MusicVolume);
    S_RestartMusic();
    MN_GetMidiPlayerLabel(item);
}

void MN_MidiPlayerInit(void)
{
    mn_midi_module_t *modules = I_ModuleList();

    array_foreach_type(module, modules, mn_midi_module_t)
    {
        mn_item_t item = (mn_item_t)MN_TITLE(module->module_name);
        array_push(items, item);

        mn_midiplayer_t mp = {module->module_name, -1};
        array_push(midiplayers, mp);

        for (int i = 0; i < array_size(module->devices); ++i)
        {
            char buf[256];
            M_snprintf(buf, sizeof(buf), "%s", module->devices[i]);
            MN_TruncateText(buf, 250);
            const char *label = M_StringDuplicate(buf);

            item = (mn_item_t){
                .label = label,
                .type = ItemType_Action,
                .flags = MN_ITEM_HIDE_VALUE,
                .action = SelectMidiPlayer
            };
            array_push(items, item);

            mn_midiplayer_t mp = {module->module_name, i};
            array_push(midiplayers, mp);
        }
    }

    page.items = items;
    page.num_items = array_size(items);

    midiplayers_menu.pages = &page;
    midiplayers_menu.num_pages = 1;

    MN_BindMenu(&midiplayers_menu);
}

void MN_MidiPlayerOpen(void)
{
    MN_ContainerPushMenu(&midiplayers_menu);
    M_StartSound(sfx_mnuact);
}
