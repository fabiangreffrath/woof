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

#include "mn_leveltable.h"
#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "g_game.h"
#include "g_umapinfo.h"
#include "m_array.h"
#include "m_misc.h"
#include "mn_container.h"
#include "mn_defs.h"
#include "mn_options.h"
#include "sounds.h"
#include "w_wad.h"

static mn_item_t *items;
static level_t *levels;
static const char **level_titles;

static mn_page_t page;

static mn_menu_t levels_menu = {
    .title_text = "Levels",
    .background = "FLOOR4_6",
    .flags = MN_MENU_CENTER_W | MN_MENU_CENTER_H,
    .layout = MN_LAYOUT,
};

static mn_leveltable_callback_t callback;

static void LoadLevel(void)
{
    int i = MN_ContainerHighlightedIndex(&levels_menu);
    G_DeferedInitNew(gameskill, levels[i].episode, levels[i].map);
    MN_CloseMenu();
}

static void SelectLevel(void)
{
    int i = MN_ContainerHighlightedIndex(&levels_menu);
    callback(levels[i].map, levels[i].episode);
    MN_ContainerPopMenu();
    M_StartSound(sfx_mnuopn);
}

static void Init(void)
{
    const int curgamemap = gamemap;
    const int curgameepisode = gameepisode;
    const gamestate_t curgamestate = gamestate;
    mapentry_t *curgamemapinfo = gamemapinfo;

    gamemap = 1;
    gameepisode = 1;
    gamestate = GS_LEVEL;

    for (;;)
    {
        gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);
        const char *name = MapName(gameepisode, gamemap);

        if (gamemap == -1 || W_CheckNumForName(name) == -1)
        {
            gamemap = curgamemap;
            gameepisode = curgameepisode;
            gamestate = curgamestate;
            gamemapinfo = curgamemapinfo;
            break;
        }

        gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);

        if (gamemapinfo && gamemapinfo->episodename)
        {
            const mn_item_t item = MN_TITLE(gamemapinfo->episodename);
            array_push(items, item);
            level_t level = {0};
            array_push(levels, level);
            const char *title = NULL;
            array_push(level_titles, title);
        }

        const char *title = M_StringDuplicate(G_GetLevelTitle());

        const mn_item_t item = {
            .label = title,
            .type = ItemType_Action,
            .flags = MN_ITEM_HIDE_VALUE,
            .action = callback ? SelectLevel : LoadLevel,
        };
        array_push(items, item);

        level_t level = {gameepisode, gamemap};
        array_push(levels, level);
        array_push(level_titles, title);

        G_GotoNextLevel(&gameepisode, &gamemap);
    }

    page.items = items;
    page.num_items = array_size(items);

    levels_menu.pages = &page;
    levels_menu.num_pages = 1;
}

void MN_LevelTableSetCallback(mn_leveltable_callback_t leveltable_callback)
{
    callback = leveltable_callback;
}

static void EnsureInit(void)
{
    static boolean init;
    if (!init)
    {
        Init();
        MN_BindMenu(&levels_menu);
        init = true;
    }
}

const char *MN_LevelTableLevelTitle(int episode, int map)
{
    EnsureInit();

    if (!episode)
    {
        episode = 1;
    }
    if (!map)
    {
        map = 1;
    }

    for (int i = 0; i < array_size(levels); ++i)
    {
        if (levels[i].episode == episode && levels[i].map == map
            && level_titles[i])
        {
            return level_titles[i];
        }
    }

    return MapName(episode, map);
}

void MN_LevelTableOpen(void)
{
    EnsureInit();
    MN_ContainerPushMenu(&levels_menu);
    M_StartSound(sfx_mnuact);
}
