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

#include "doomtype.h"
#include "g_skillinfo.h"
#include "m_config.h"
#include "m_misc.h"
#include "mn_container.h"
#include "mn_defs.h"
#include "mn_leveltable.h"
#include "mn_options.h"
#include "mn_csmenu.h"

boolean csmenu_skill;

csmenu_t csmenu;

static int csmenu_map, csmenu_episode;

void MN_CSMenuOpen(void)
{
    MN_BindMenu(&csmenu_menu);
    MN_ContainerOpen(&csmenu_menu);
}

void MN_CSMenuInit(void)
{
    csmenu_skill = sk_medium;
    csmenu_map = 1;
    csmenu_episode = 1;
}

void MN_CSmenuSelectSkillLevel(void)
{
    switch (csmenu_skill)
    {
        case sk_baby:
            csmenu.halfplayerdamage = true;
            csmenu.doubleammo = true;
            break;
        case sk_nightmare:
            csmenu.doubleammo = true;
            csmenu.aggromonsters = true;
            csmenu.fastparm = true;
            csmenu.respawnparm = true;
            break;
        default:
            break;
    }

    MN_DisableItem(csmenu_skill == sk_baby, "csmenu.halfplayerdamage");
    MN_DisableItem(csmenu_skill == sk_baby || csmenu_skill == sk_nightmare,
                   "csmenu.doubleammo");
    MN_DisableItem(csmenu_skill == sk_nightmare, "csmenu.aggromonsters",
                   "csmenu.fastparm", "csmenu.respawnparm");
}

void MN_CSMenuStartGame(void)
{
    G_UpdateCustomSkill(num_og_skills);
    M_ChooseSkill(num_og_skills, csmenu_episode, csmenu_map);
}

static void CSMenuCallback(int episode, int map)
{
    csmenu_episode = episode;
    csmenu_map = map;
}

void MN_CSMenuSelectLevel(void)
{
    MN_LevelTableSetCallback(CSMenuCallback);
    MN_LevelTableOpen();
}

void MN_CSmenuResetLevel(mn_item_t *item)
{
    csmenu_episode = csmenu_map = 1;
    MN_CSMenuGetLevelLabel(item);
}

void MN_CSMenuGetLevelLabel(mn_item_t *item)
{
    MN_LevelTableSetCallback(CSMenuCallback);
    static char level_label[128];
    M_snprintf(level_label, sizeof(level_label), "%s",
               MN_LevelTableLevelTitle(csmenu_episode, csmenu_map));
    item->text = level_label;
}

void MN_BindCSMenuVariables(void)
{
    BIND_NUM_MENU(csmenu_skill, sk_medium, sk_baby, sk_nightmare);
    BIND_BOOL_MENU(csmenu.nomonsters, false);
    BIND_BOOL_MENU(csmenu.fastparm, false);
    BIND_BOOL_MENU(csmenu.respawnparm, false);
    BIND_BOOL_MENU(csmenu.pistolstart, false);
    BIND_BOOL_MENU(csmenu.coopspawns, false);
    BIND_BOOL_MENU(csmenu.doubleammo, false);
    BIND_BOOL_MENU(csmenu.halfplayerdamage, false);
    BIND_BOOL_MENU(csmenu.aggromonsters, false);
}
