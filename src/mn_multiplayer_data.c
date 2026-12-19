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

#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "mn_container.h"
#include "mn_defs.h"
#include "mn_multiplayer.h"
#include "nw_defs.h"

#define MN_ACTION(lbl, act, desc) \
    {.label = (lbl),              \
     .type = ItemType_Action,     \
     .action = (act),             \
     .description = (desc)}

#define MN_NUM(lbl, key, sfx, desc)   \
    {.label = (lbl),                  \
     .cfg = (key),                    \
     .type = ItemType_Number,         \
     .suffix = (sfx),                 \
     .description = (desc)}

static const char *onoff_strings[] = {"On", "Off"};

#define MN_TOGGLE_INV(lbl, key, desc)      \
    {.label = (lbl),                       \
     .cfg = (key),                         \
     .type = ItemType_Choice,              \
     .choices = onoff_strings,             \
     .num_choices = arrlen(onoff_strings), \
     .choice_size = MN_CHOICE_SIZE,        \
     .flags = MN_ITEM_INVERTED,            \
     .description = (desc)}

#define MN_TOGGLE_INV_ACT(lbl, key, act, desc) \
    {.label = (lbl),                           \
     .cfg = (key),                             \
     .type = ItemType_Choice,                  \
     .choices = onoff_strings,                 \
     .num_choices = arrlen(onoff_strings),     \
     .choice_size = MN_CHOICE_SIZE,            \
     .flags = MN_ITEM_INVERTED,                \
     .action = (act),                          \
     .description = (desc)}

// The skill names follow the current IWAD, as the setup tool does.

static const char *doom_skills[] = {
    "I'm too young to die.", "Hey, not too rough.", "Hurt me plenty.",
    "Ultra-Violence.", "NIGHTMARE!",
};

static const char *chex_skills[] = {
    "Easy does it", "Not so sticky", "Gobs of goo", "Extreme ooze",
    "SUPER SLIMEY!",
};

static const char *hacx_skills[] = {
    "Please don't shoot!", "Aggrh, I need health!", "Let's rip them apart!",
    "I am immortal", "INSANITY!",
};

static const char *rekkr_skills[] = {
    "Scrapper", "Brawler", "Fighter", "Wrecker", "BERSERKER",
};

static const char *freedoom_skills[] = {
    "Please don't kill me!", "Will this hurt?", "Bring on the pain.",
    "Extreme carnage.", "MAYHEM!",
};

static void MP_GetSkillStrings(mn_item_t *item)
{
    const char **skills = doom_skills;

    switch (gamemission)
    {
        case pack_chex:
        case pack_chex3v:
            skills = chex_skills;
            break;

        case pack_hacx:
            skills = hacx_skills;
            break;

        case pack_rekkr:
            skills = rekkr_skills;
            break;

        case pack_freedoom:
            skills = freedoom_skills;
            break;

        default:
            break;
    }

    item->choices = skills;
    item->num_choices = 5;
}

static const char *game_type_strings[] = {
    "Co-operative", "Deathmatch", "Deathmatch 2.0", "Deathmatch 3.0",
};

static mn_item_t create_items[] = {
    {.label = "Game Type",
     .cfg = "deathmatch",
     .type = ItemType_Choice,
     .choices = game_type_strings,
     .num_choices = arrlen(game_type_strings),
     .choice_size = MN_CHOICE_SIZE + 6,
     .offset = 6 * 8,
     .description =
          "Game Type\n\nCo-operative: Play the level together.\n\n"
          "Deathmatch: Fight other players.\n\n"
          "Deathmatch 2.0: Weapons stay, items respawn.\n\n"
          "Deathmatch 3.0: Weapons stay, items respawn, no ammo pickups."},
    {.label = "Skill",
     .cfg = "skill",
     .type = ItemType_Choice,
     .get_choices = MP_GetSkillStrings,
     .choice_size = MN_CHOICE_SIZE + 6,
     .offset = 6 * 8,
     .description = "Skill level for the new game."                       },
    {.label = "Level Select",
     .type = ItemType_WideButton,
     .get_selection = MN_MultiplayerGetLevelLabel,
     .action = MN_MultiplayerSelectLevel,
     .description = "Level to start on."},
    MN_TITLE("Rules"),
    MN_NUM(
        "Time Limit", "timelimit", "min",
        "Levels will end after this many minutes (0 = No limit)."),
    MN_TOGGLE_INV_ACT(
        "Monsters Enabled", "nomonsters", MN_MultiplayerUpdateMonsters,
        "Monsters Enabled\n\nSpawn monsters in the level."),
    MN_TOGGLE(
        "  Fast", "fastparm",
        "Fast Monsters\n\nMonsters move and attack faster."),
    MN_TOGGLE(
        "  Respawning", "respawnparm",
        "Respawning Monsters\n\nKilled monsters come back to life."),
    MN_TITLE("Server"),
    MN_TEXT(
        "Server Name", "servername", MAXPLAYERNAME - 1,
        "Server Name\n\nName shown in server lists."),
    MN_TOGGLE_INV(
        "Register", "privateserver",
        "Register with Master Server\n\n"
        "Make the server publicly visible on the Internet."),
    MN_ACTION(
        "Start Game", MP_CreateGame,
        "Start a server with the currently loaded WADs."),
};

static mn_item_t join_items[] = {
    MN_ACTION("Find Server on Internet", MP_FindInternetServers,
              "Search the master server for compatible servers."),
    MN_ACTION("Find Server on Local Network", MP_FindLANServers,
              "Search the local network for compatible servers."),
};

static mn_page_t multiplayer_pages[] = {
    MN_TAB("Create Game", create_items),
    MN_TAB("Join Game", join_items),
};

mn_menu_t multiplayer_menu = {
    .title_text = "Multiplayer",
    .background = "FLOOR4_6",
    .flags = MN_MENU_HINTS | MN_MENU_CENTER_W | MN_MENU_BREAD_CRUMB_TITLE,
    .layout = MN_LAYOUT,
    .pages = multiplayer_pages,
    .num_pages = arrlen(multiplayer_pages),
};
