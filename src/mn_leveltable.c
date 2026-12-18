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

static mn_page_t page;

typedef struct
{
    const char *name;
    boolean is_episode;
    int episode;
    int map;
} mn_level_t;

static mn_level_t *levels;

static mn_menu_t levels_menu = {
    .title_text = "Levels",
    .background = "FLOOR4_6",
    .flags = MN_MENU_CENTER_W | MN_MENU_CENTER_H,
    .layout = MN_LAYOUT,
};

static mn_leveltable_callback_t callback;

static void SelectLevel(void)
{
    const int i = MN_ContainerHighlightedIndex(&levels_menu);

    if (callback)
    {
        callback(levels[i].map, levels[i].episode);
        MN_ContainerPopMenu();
        M_StartSound(sfx_mnuopn);
    }
    else
    {
        G_DeferedInitNew(gameskill, levels[i].episode, levels[i].map);
        MN_CloseMenu();
    }
}

static int LevelCompare(const void *a, const void *b)
{
    const mn_level_t *lvl1 = (const mn_level_t *)a;
    const mn_level_t *lvl2 = (const mn_level_t *)b;

    return (lvl1->episode == lvl2->episode)
               ? (lvl1->map == lvl2->map)
                     ? lvl2->is_episode - lvl1->is_episode
                     : lvl1->map - lvl2->map
               : lvl1->episode - lvl2->episode;
}

static void BuildLevelTable(void)
{
    boolean any_pwad = false;

    for (int i = numlumps - 1; i > 0; --i)
    {
        if (lumpinfo[i].size)
        {
            continue;
        }

        int map, episode;
        char mapname[9] = {0};
        M_CopyLumpName(mapname, lumpinfo[i].name);
        if (!G_ValidateMapName(mapname, &episode, &map))
        {
            continue;
        }

        if (!any_pwad && lumpinfo[i].wad_file != wadfiles[0])
        {
            any_pwad = true;
        }

        if (any_pwad && lumpinfo[i].wad_file == wadfiles[0])
        {
            break;
        }

        const mapentry_t *mapinfo = G_LookupMapinfo(episode, map);

        if (mapinfo && mapinfo->episodename)
        {
            mn_level_t level = {
                .name = mapinfo->episodename,
                .is_episode = true,
                .episode = episode,
                .map = map,
            };
            array_push(levels, level);
        }

        const char *title =
            M_StringDuplicate(G_GetLevelTitle(mapinfo, episode, map));

        mn_level_t level = {
            .name = title,
            .episode = episode,
            .map = map,
        };
        array_push(levels, level);
    }

    qsort(levels, array_size(levels), sizeof(mn_level_t), LevelCompare);
}

void MN_LevelTableInit(void)
{
    BuildLevelTable();

    array_foreach_type(level, levels, mn_level_t)
    {
        mn_item_t item = {0};

        char buf[256];
        M_StringCopy(buf, level->name, sizeof(buf));
        MN_TruncateText(buf, 300);
        const char *label = M_StringDuplicate(buf);

        if (level->is_episode)
        {
            item = (mn_item_t)MN_TITLE(label);
            array_push(items, item);
        }
        else
        {
            item = (mn_item_t){
                .label = label,
                .type = ItemType_Action,
                .flags = MN_ITEM_HIDE_VALUE,
                .action = SelectLevel
            };
        }

        array_push(items, item);
    }

    page.items = items;
    page.num_items = array_size(items);

    levels_menu.pages = &page;
    levels_menu.num_pages = 1;

    MN_BindMenu(&levels_menu);
}

void MN_LevelTableSetCallback(mn_leveltable_callback_t leveltable_callback)
{
    callback = leveltable_callback;
}

void MN_LevelTableOpen(void)
{
    MN_ContainerPushMenu(&levels_menu);
    M_StartSound(sfx_mnuact);
}

const char *MN_LevelTableLevelTitle(int episode, int map)
{
    if (!episode)
    {
        episode = 1;
    }
    if (!map)
    {
        map = 1;
    }

    array_foreach_type(level, levels, mn_level_t)
    {
        if (!level->is_episode && level->episode == episode
            && level->map == map)
        {
            return level->name;
        }
    }

    return MapName(episode, map);
}
