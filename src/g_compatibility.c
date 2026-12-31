//
// Copyright (C) 1999 by
// id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
// Copyright(C) 2021 by Ryan Krafnick
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include <string.h>
#include <time.h>

#include "config.h"
#include "d_event.h"
#include "d_main.h"
#include "doomdata.h"
#include "doomstat.h"
#include "doomtype.h"
#include "g_compatibility.h"
#include "g_game.h"
#include "g_input.h"
#include "i_flickstick.h"
#include "i_printf.h"
#include "i_system.h"
#include "m_argv.h"
#include "m_array.h"
#include "m_config.h"
#include "m_misc.h"
#include "m_random.h"
#include "mn_container.h"
#include "p_map.h"
#include "p_maputl.h"
#include "p_mobj.h"
#include "p_overunder.h"
#include "r_data.h"
#include "w_wad.h"
#include "z_zone.h"

#include "m_json.h"
#include "md5.h"

complevel_t force_complevel, default_complevel;

static boolean strictmode;
static boolean critical;

compat_state_t compat;

void G_ApplyStrictCompatibilityConfig(void)
{
    if (M_ApplyStrictConfig(strictmode, critical))
    {
        MN_ContainerRefreshStrictItems();
        I_RefreshFlickStickSettings();
    }
}

void G_RefreshSkymapCompatibility(void)
{
    compat.comp_skymap =
        strictmode ? comp[comp_skymap] : default_comp[comp_skymap];
}

void G_UpdateCompatibility(void)
{
    const boolean criticalcond = critical || strictmode;

    G_ApplyStrictCompatibilityConfig();

    compat.strict = strictmode;
    compat.critical = critical;
    compat.allow_reverse = !strictmode;
    compat.allow_jump = !criticalcond;
    compat.allow_air_thrust = !criticalcond;
    compat.allow_pistol_start = !criticalcond;
    compat.allow_direct_vertical_aiming = !criticalcond;

    compat.comp_blazing =
        strictmode ? comp[comp_blazing] : default_comp[comp_blazing];
    compat.comp_doorlight =
        strictmode ? comp[comp_doorlight] : default_comp[comp_doorlight];
    G_RefreshSkymapCompatibility();
}

void G_LockLevelCompatibility(void)
{
    critical = (gameaction == ga_playdemo || demorecording || demoplayback
                || D_CheckNetConnect());
    G_UpdateCompatibility();
}

static const char *comp_names[] = {
    [comp_telefrag] = "comp_telefrag",
    [comp_dropoff] = "comp_dropoff",
    [comp_vile] = "comp_vile",
    [comp_pain] = "comp_pain",
    [comp_skull] = "comp_skull",
    [comp_blazing] = "comp_blazing",
    [comp_doorlight] = "comp_doorlight",
    [comp_model] = "comp_model",
    [comp_god] = "comp_god",
    [comp_falloff] = "comp_falloff",
    [comp_floors] = "comp_floors",
    [comp_skymap] = "comp_skymap",
    [comp_pursuit] = "comp_pursuit",
    [comp_doorstuck] = "comp_doorstuck",
    [comp_staylift] = "comp_staylift",
    [comp_zombie] = "comp_zombie",
    [comp_stairs] = "comp_stairs",
    [comp_infcheat] = "comp_infcheat",
    [comp_zerotags] = "comp_zerotags",
    // from PrBoom+/Eternity Engine (part of mbf21 spec)
    [comp_respawn] = "comp_respawn",
    [comp_soul] = "comp_soul",
    // mbf21
    [comp_ledgeblock] = "comp_ledgeblock",
    [comp_friendlyspawn] = "comp_friendlyspawn",
    [comp_voodooscroller] = "comp_voodooscroller",
    [comp_reservedlineflag] = "comp_reservedlineflag",
    [comp_thingsectorlight] = "comp_thingsectorlight",
};

typedef byte md5_digest_t[16];

typedef struct
{
    md5_digest_t digest;
    char string[33];
} md5_checksum_t;

typedef struct
{
    int comp;
    int value;
} option_t;

typedef struct
{
    md5_digest_t checksum;
    option_t *options;
    char *complevel;
} comp_record_t;

static comp_record_t *comp_database;

static int GetComp(const char *name)
{
    for (int i = 0; i < arrlen(comp_names); ++i)
    {
        if (!strcmp(comp_names[i], name))
        {
            return i;
        }
    }
    return -1;
}

void G_ParseCompDatabase(void)
{
    json_t *json = JS_Open("COMPDB", "compatibility", (version_t){1, 0, 0});
    if (json == NULL)
    {
        return;
    }

    json_t *data = JS_GetObject(json, "data");
    if (JS_IsNull(data) || !JS_IsObject(data))
    {
        I_Printf(VB_ERROR, "COMPDB: no data");
        JS_Close("COMPDB");
        return;
    }

    json_t *levels = JS_GetObject(data, "levels");
    json_t *level = NULL;
    JS_ArrayForEach(level, levels)
    {
        comp_record_t record = {0};

        const char *md5 = JS_GetStringValue(level, "md5");
        if (!md5)
        {
            continue;
        }
        if (!M_StringToDigest(md5, record.checksum, sizeof(md5_digest_t)))
        {
            I_Printf(VB_ERROR, "COMPDB: wrong key %s", md5);
            continue;
        }

        record.complevel = NULL;
        const char *complevel = JS_GetStringValue(level, "complevel");
        if (complevel)
        {
            record.complevel = M_StringDuplicate(complevel);
        }

        json_t *js_options = JS_GetObject(level, "options");
        json_t *js_option = NULL;
        JS_ArrayForEach(js_option, js_options)
        {
            option_t option = {0};
            const char *name = JS_GetStringValue(js_option, "name");
            if (!name)
            {
                continue;
            }
            int comp = GetComp(name);
            if (comp < 0)
            {
                continue;
            }
            option.comp = comp;
            option.value = JS_GetIntegerValue(js_option, "value");
            array_push(record.options, option);
        }
        array_push(comp_database, record);
    }

    JS_Close("COMPDB");
}

static void MD5UpdateLump(int lump, struct MD5Context *md5)
{
    MD5Update(md5, W_CacheLumpNum(lump, PU_CACHE), W_LumpLength(lump));
}

static void GetLevelCheckSum(map_t *map, md5_checksum_t *cksum)
{
    struct MD5Context md5;

    MD5Init(&md5);

    if (map->map_format == MAP_UDMF)
    {
        MD5UpdateLump(map->textmap, &md5);
    }
    else
    {
        MD5UpdateLump(map->label, &md5);
        MD5UpdateLump(map->things, &md5);
        MD5UpdateLump(map->linedefs, &md5);
        MD5UpdateLump(map->sidedefs, &md5);
        MD5UpdateLump(map->sectors, &md5);
    }

    if (W_LumpExistsWithName(map->behavior, "BEHAVIOR"))
    {
        MD5UpdateLump(map->behavior, &md5);
    }

    MD5Final(cksum->digest, &md5);

    M_DigestToString(cksum->digest, cksum->string, sizeof(cksum->digest));
}

// For casual players that aren't careful about setting complevels, this
// function will apply comp options to automatically fix some issues that
// appear when playing wads in mbf21 (since this is the default).

void G_ApplyLevelCompatibility(map_t *map)
{
    static demo_version_t old_demo_version;
    static boolean restore_comp;
    static int old_comp[MBF_COMP_TOTAL];

    if (restore_comp)
    {
        if (demo_version != old_demo_version)
        {
            demo_version = old_demo_version;
            G_ReloadDefaults(true);
        }
        memcpy(comp, old_comp, sizeof(*comp));
        restore_comp = false;
        G_UpdateCompatibility();
    }
    else if (demorecording || demoplayback || netgame || !mbf21)
    {
        return;
    }

    md5_checksum_t cksum;

    GetLevelCheckSum(map, &cksum);

    I_Printf(VB_DEBUG, "Level checksum: %s", cksum.string);

    comp_record_t *record;
    array_foreach(record, comp_database)
    {
        if (!memcmp(record->checksum, cksum.digest, sizeof(md5_digest_t)))
        {
            memcpy(old_comp, comp, sizeof(*comp));
            old_demo_version = demo_version;
            restore_comp = true;

            char *new_demover = record->complevel;
            if (new_demover)
            {
                demo_version = G_GetNamedComplevel(new_demover);
                G_ReloadDefaults(true);
                I_Printf(VB_INFO,
                         "Automatically setting compatibility level \"%s\"",
                         G_GetCurrentComplevelName());
            }

            if (!mbf21)
            {
                return;
            }

            option_t *option;
            array_foreach(option, record->options)
            {
                comp[option->comp] = option->value;

                I_Printf(VB_INFO,
                         "Automatically setting comp option \"%s = %d\"",
                         comp_names[option->comp], option->value);
            }

            G_UpdateCompatibility();
            return;
        }
    }
}

// killough 7/19/98: Marine's best friend :)
static int G_GetHelpers(void)
{
    int i = M_CheckParm("-dog");

    if (!i)
    {
        i = M_CheckParm("-dogs");
    }
    return i ? (i + 1 < myargc && myargv[i + 1][0] != '-') ? M_ParmArgToInt(i)
                                                           : 1
             : default_dogs;
}

// [FG] support named complevels on the command line, e.g. "-complevel boom"

static int named_complevel_id = -1;

demo_version_t G_GetNamedComplevel(const char *arg)
{
    const struct
    {
        const char *const name;
        demo_version_t demover;
        GameVersion_t exe;
    } named_complevel[] = {
        {"vanilla",  DV_VANILLA, exe_indetermined},
        {"doom2",    DV_VANILLA, exe_doom_1_9    },
        {"1.9",      DV_VANILLA, exe_doom_1_9    },
        {"2",        DV_VANILLA, exe_doom_1_9    },
        {"ultimate", DV_VANILLA, exe_ultimate    },
        {"3",        DV_VANILLA, exe_ultimate    },
        {"final",    DV_VANILLA, exe_final       },
        {"tnt",      DV_VANILLA, exe_final       },
        {"plutonia", DV_VANILLA, exe_final       },
        {"4",        DV_VANILLA, exe_final       },
        {"boom",     DV_BOOM,    exe_indetermined},
        {"9",        DV_BOOM,    exe_indetermined},
        {"mbf",      DV_MBF,     exe_indetermined},
        {"11",       DV_MBF,     exe_indetermined},
        {"mbf21",    DV_MBF21,   exe_indetermined},
        {"21",       DV_MBF21,   exe_indetermined},
        {"id24",     DV_ID24,    exe_indetermined},
        {"24",       DV_ID24,    exe_indetermined},
    };

    for (int i = 0; i < arrlen(named_complevel); i++)
    {
        if (!strcasecmp(arg, named_complevel[i].name))
        {
            if (named_complevel[i].exe != exe_indetermined)
            {
                gameversion = named_complevel[i].exe;
            }
            named_complevel_id = i;

            return named_complevel[i].demover;
        }
    }

    return DV_NONE;
}

static struct
{
    demo_version_t demover;
    complevel_t complevel;
} demover_complevel[] = {
    {DV_VANILLA, CL_VANILLA},
    {DV_BOOM,    CL_BOOM   },
    {DV_MBF,     CL_MBF    },
    {DV_MBF21,   CL_MBF21  },
    {DV_ID24,    CL_ID24   },
};

static complevel_t GetComplevel(demo_version_t demover)
{
    for (int i = 0; i < arrlen(demover_complevel); ++i)
    {
        if (demover == demover_complevel[i].demover)
        {
            return demover_complevel[i].complevel;
        }
    }

    return CL_NONE;
}

static demo_version_t GetDemover(complevel_t complevel)
{
    for (int i = 0; i < arrlen(demover_complevel); ++i)
    {
        if (complevel == demover_complevel[i].complevel)
        {
            return demover_complevel[i].demover;
        }
    }

    return DV_NONE;
}

const char *G_GetCurrentComplevelName(void)
{
    switch (demo_version)
    {
        case DV_VANILLA:
            return gameversions[gameversion].description;
        case DV_BOOM:
            return "Boom";
        case DV_MBF:
            return "MBF";
        case DV_MBF21:
            return "MBF21";
        case DV_ID24:
            return "ID24";
        default:
            return "Unknown";
    }
}

static GameVersion_t GetWadGameVersion(void)
{
    int lumpnum = W_CheckNumForName("GAMEVERS");

    if (lumpnum < 0)
    {
        return exe_indetermined;
    }

    int length = W_LumpLength(lumpnum);
    char *data = W_CacheLumpNum(lumpnum, PU_CACHE);

    if (length >= 5 && !strncasecmp("1.666", data, 5))
    {
        return exe_doom_1_9;
    }
    else if (length >= 3 && !strncasecmp("1.9", data, 3))
    {
        return exe_doom_1_9;
    }
    else if (length >= 8 && !strncasecmp("ultimate", data, 8))
    {
        return exe_ultimate;
    }
    else if (length >= 5 && !strncasecmp("final", data, 5))
    {
        return exe_final;
    }

    return exe_indetermined;
}

static demo_version_t GetWadDemver(void)
{
    int lumpnum = W_CheckNumForName("COMPLVL");

    if (lumpnum < 0)
    {
        return DV_NONE;
    }

    int length = W_LumpLength(lumpnum);
    char *data = W_CacheLumpNum(lumpnum, PU_CACHE);

    if (length == 7 && !strncasecmp("vanilla", data, 7))
    {
        return DV_VANILLA;
    }
    else if (length == 4 && !strncasecmp("boom", data, 4))
    {
        return DV_BOOM;
    }
    else if (length == 3 && !strncasecmp("mbf", data, 3))
    {
        return DV_MBF;
    }
    else if (length == 5 && !strncasecmp("mbf21", data, 5))
    {
        return DV_MBF21;
    }
    else if (length == 4 && !strncasecmp("id24", data, 4))
    {
        return DV_ID24;
    }

    return DV_NONE;
}

static void MBFDefaults(void)
{
    weapon_recoil = 0;
    monsters_remember = 1;
    monster_infighting = 1;
    monster_backing = 0;
    monster_avoid_hazards = 1;
    monkeys = 0;
    monster_friction = 1;
    help_friends = 0;
    dogs = 0;
    distfriend = 128;
    dog_jumping = 1;

    memset(comp, 0, sizeof comp);

    comp[comp_zombie] = 1;
    comp[comp_thingsectorlight] = 1;
}

static void MBF21Defaults(void)
{
    MBFDefaults();

    comp[comp_pursuit] = 1;

    comp[comp_respawn] = 0;
    comp[comp_soul] = 0;
    comp[comp_ledgeblock] = 1;
    comp[comp_friendlyspawn] = 1;
    comp[comp_voodooscroller] = 0;
    comp[comp_reservedlineflag] = 1;
    comp[comp_thingsectorlight] = 0;
}

void G_MBFComp(void)
{
    comp[comp_respawn] = 1;
    comp[comp_soul] = 1;
    comp[comp_ledgeblock] = 0;
    comp[comp_friendlyspawn] = 1;
    comp[comp_voodooscroller] = 1;
    comp[comp_reservedlineflag] = 0;
    comp[comp_thingsectorlight] = 1;
}

static void BoomComp(void)
{
    comp[comp_telefrag] = 1;
    comp[comp_dropoff] = 0;
    comp[comp_falloff] = 1;
    comp[comp_skymap] = 1;
    comp[comp_pursuit] = 1;
    comp[comp_staylift] = 1;
    comp[comp_zombie] = 1;
    comp[comp_infcheat] = 1;

    comp[comp_respawn] = 1;
    comp[comp_soul] = 1;
    comp[comp_ledgeblock] = 0;
    comp[comp_friendlyspawn] = 1;
    comp[comp_voodooscroller] = 0;
    comp[comp_reservedlineflag] = 0;
    comp[comp_thingsectorlight] = 0;
}

static void CheckDemoParams(boolean specified_complevel)
{
    const boolean use_recordfrom = (M_CheckParmWithArgs("-recordfrom", 2)
                                    || M_CheckParmWithArgs("-recordfromto", 2));

    if (use_recordfrom || M_CheckParmWithArgs("-record", 1))
    {
        strictmode = !M_ParmExists("-tas");

        if (!specified_complevel)
        {
            I_Error("You must specify a compatibility level when recording a "
                    "demo!\n"
                    "Example: %s -iwad DOOM.WAD -complevel ultimate -skill 4 "
                    "-record demo",
                    PROJECT_SHORTNAME);
        }

        if (!use_recordfrom && !M_ParmExists("-skill") && !M_ParmExists("-uv")
            && !M_ParmExists("-nm"))
        {
            I_Error("You must specify a skill level when recording a demo!\n"
                    "Example: %s -iwad DOOM.WAD -complevel ultimate -skill 4 "
                    "-record demo",
                    PROJECT_SHORTNAME);
        }

        if (M_ParmExists("-pistolstart"))
        {
            I_Error("The -pistolstart option is not allowed when recording a "
                    "demo!");
        }
    }
    else
    {
        strictmode = false;
    }
}

// killough 3/1/98: function to reload all the default parameter
// settings before a new game begins

void G_ReloadDefaults(boolean keep_demover)
{
    M_RestoreStrictConfig();

    // killough 3/1/98: Initialize options based on config file
    // (allows functions above to load different values for demos
    // and savegames without messing up defaults).

    weapon_recoil = default_weapon_recoil; // weapon recoil

    player_bobbing = default_player_bobbing; // whether player bobs or not

    variable_friction = allow_pushers = true;

    monsters_remember = default_monsters_remember; // remember former enemies

    monster_infighting = default_monster_infighting; // killough 7/19/98

    dogs = netgame ? 0 : G_GetHelpers(); // killough 7/19/98
    dog_jumping = default_dog_jumping;

    distfriend = default_distfriend; // killough 8/8/98

    monster_backing = default_monster_backing; // killough 9/8/98

    monster_avoid_hazards = default_monster_avoid_hazards; // killough 9/9/98

    monster_friction = default_monster_friction; // killough 10/98

    help_friends = default_help_friends; // killough 9/9/98

    monkeys = default_monkeys;

    classic_bfg = default_classic_bfg;       // killough 7/19/98
    beta_emulation = !!M_CheckParm("-beta"); // killough 7/24/98

    // jff 1/24/98 reset play mode to command line spec'd version
    // killough 3/1/98: moved to here
    respawnparm = clrespawnparm;
    fastparm = clfastparm;
    nomonsters = clnomonsters;
    pistolstart = clpistolstart;
    coopspawns = clcoopspawns;

    // jff 3/24/98 set startskill from defaultskill in config file, unless
    //  it has already been set by a -skill parameter
    if (startskill == sk_default)
    {
        startskill = (skill_t)(default_skill - 1);
    }

    demoplayback = false;
    singledemo = false; // killough 9/29/98: don't stop after 1 demo
    netdemo = false;

    // killough 2/21/98:
    memset(playeringame + 1, 0, sizeof(*playeringame) * (MAXPLAYERS - 1));

    consoleplayer = 0;

    compatibility = false; // killough 10/98: replaced by comp[] vector
    memcpy(comp, default_comp, sizeof comp);

    int p;
    if (!keep_demover)
    {
        demo_version_t demover = DV_NONE;

        p = M_CheckParmWithArgs("-complevel", 1);

        if (!p)
        {
            p = M_CheckParmWithArgs("-cl", 1);
        }

        if (p > 0)
        {
            demover = G_GetNamedComplevel(myargv[p + 1]);
            if (demover == DV_NONE)
            {
                I_Error("Invalid parameter '%s' for -complevel, "
                        "valid values are vanilla, boom, mbf, mbf21.",
                        myargv[p + 1]);
            }
        }

        CheckDemoParams(p > 0);

        if (demover == DV_NONE)
        {
            demover = GetWadDemver();
            if (demover == DV_VANILLA)
            {
                GameVersion_t gamever = GetWadGameVersion();
                if (gamever != exe_indetermined)
                {
                    gameversion = gamever;
                }
            }
        }

        if (demover == DV_NONE)
        {
            demo_version = GetDemover(default_complevel);
            force_complevel = CL_NONE;
        }
        else
        {
            demo_version = demover;
            force_complevel = GetComplevel(demo_version);
        }
    }

    G_UpdateCompatibility();

    G_UpdateSideMove();

    // Reset MBF compatibility options in strict mode
    if (strictmode)
    {
        if (demo_version == DV_MBF)
        {
            MBFDefaults();
        }
        else if (mbf21)
        {
            MBF21Defaults();
        }
    }

    D_SetMaxHealth();

    D_SetBloodColor();

    R_InvulMode();

    if (!mbf21)
    {
        // Set new compatibility options
        G_MBFComp();
    }

    // killough 3/31/98, 4/5/98: demo sync insurance
    demo_insurance = 0;

    // haleyjd
    rngseed = time(NULL);

    if (beta_emulation && demo_version != DV_MBF)
    {
        I_Error("Beta emulation requires complevel MBF.");
    }

    if ((M_CheckParm("-dog") || M_CheckParm("-dogs")) && demo_version < DV_MBF)
    {
        I_Error("Helper dogs require complevel MBF or MBF21.");
    }

    if (M_CheckParm("-skill") && startskill == sk_none && !demo_compatibility)
    {
        I_Error("'-skill 0' requires complevel Vanilla.");
    }

    if ((p = M_CheckParm("-gameversion")) && named_complevel_id != 0)
    {
        I_Error("'-gameversion %s' requires explicit '-complevel vanilla'.",
                myargv[p + 1]);
    }

    if (demorecording && demo_version == DV_ID24)
    {
        I_Error("Recording ID24 demos is currently not enabled. "
                "Demo-compability in Complevel ID24 is not yet stable.");
    }

    if (demo_version < DV_MBF)
    {
        monster_infighting = 1;
        monster_backing = 0;
        monster_avoid_hazards = 0;
        monster_friction = 0;
        help_friends = 0;

        dogs = 0;
        dog_jumping = 0;

        monkeys = 0;

        if (demo_version == DV_VANILLA)
        {
            compatibility = true;
            memset(comp, 0xff, sizeof comp);
        }
        else if (demo_version == DV_BOOM)
        {
            memset(comp, 0, sizeof comp);
            BoomComp();
        }
    }
    else if (mbf21)
    {
        // These are not configurable
        variable_friction = 1;
        allow_pushers = 1;
        classic_bfg = 0;
    }

    G_UpdateCompatibility();
}

// These functions are used to read and write game-specific options in demos
// and savegames so that demo sync is preserved and savegame restoration is
// complete. Not all options (for example "compatibility"), however, should
// be loaded and saved here. It is extremely important to use the same
// positions as before for the variables, so if one becomes obsolete, the
// byte(s) should still be skipped over or padded with 0's.
// Lee Killough 3/1/98

int G_GameOptionSize(void)
{
    return mbf21 ? MBF21_GAME_OPTION_SIZE : GAME_OPTION_SIZE;
}

static byte *G_WriteOptionsMBF21(byte *demo_p)
{
    byte *target = demo_p + MBF21_GAME_OPTION_SIZE;

    *demo_p++ = monsters_remember;
    *demo_p++ = weapon_recoil;
    *demo_p++ = player_bobbing;

    *demo_p++ = respawnparm;
    *demo_p++ = fastparm;
    *demo_p++ = nomonsters;

    *demo_p++ = (byte)((rngseed >> 24) & 0xff);
    *demo_p++ = (byte)((rngseed >> 16) & 0xff);
    *demo_p++ = (byte)((rngseed >> 8) & 0xff);
    *demo_p++ = (byte)(rngseed & 0xff);

    *demo_p++ = monster_infighting;
    *demo_p++ = dogs;

    *demo_p++ = (distfriend >> 8) & 0xff;
    *demo_p++ = distfriend & 0xff;

    *demo_p++ = monster_backing;
    *demo_p++ = monster_avoid_hazards;
    *demo_p++ = monster_friction;
    *demo_p++ = help_friends;
    *demo_p++ = dog_jumping;
    *demo_p++ = monkeys;

    *demo_p++ = MBF21_COMP_TOTAL;

    for (int i = 0; i < MBF21_COMP_TOTAL; i++)
    {
        *demo_p++ = comp[i] != 0;
    }

    if (demo_p != target)
    {
        I_Error("MBF21_GAME_OPTION_SIZE is too small");
    }

    return demo_p;
}

byte *G_WriteOptions(byte *demo_p)
{
    byte *target = demo_p + GAME_OPTION_SIZE;

    if (mbf21)
    {
        return G_WriteOptionsMBF21(demo_p);
    }

    *demo_p++ = monsters_remember; // part of monster AI

    *demo_p++ = variable_friction; // ice & mud

    *demo_p++ = weapon_recoil; // weapon recoil

    *demo_p++ = allow_pushers; // MT_PUSH Things

    *demo_p++ = 0;

    *demo_p++ = player_bobbing; // whether player bobs or not

    // killough 3/6/98: add parameters to savegame, move around some in demos
    *demo_p++ = respawnparm;
    *demo_p++ = fastparm;
    *demo_p++ = nomonsters;

    *demo_p++ = demo_insurance; // killough 3/31/98

    // killough 3/26/98: Added rngseed. 3/31/98: moved here
    *demo_p++ = (byte)((rngseed >> 24) & 0xff);
    *demo_p++ = (byte)((rngseed >> 16) & 0xff);
    *demo_p++ = (byte)((rngseed >> 8) & 0xff);
    *demo_p++ = (byte)(rngseed & 0xff);

    // Options new to v2.03 begin here

    *demo_p++ = monster_infighting; // killough 7/19/98

    *demo_p++ = dogs; // killough 7/19/98

    *demo_p++ = classic_bfg;    // killough 7/19/98
    *demo_p++ = beta_emulation; // killough 7/24/98

    *demo_p++ = (distfriend >> 8) & 0xff; // killough 8/8/98
    *demo_p++ = distfriend & 0xff;        // killough 8/8/98

    *demo_p++ = monster_backing; // killough 9/8/98

    *demo_p++ = monster_avoid_hazards; // killough 9/9/98

    *demo_p++ = monster_friction; // killough 10/98

    *demo_p++ = help_friends; // killough 9/9/98

    *demo_p++ = dog_jumping;

    *demo_p++ = monkeys;

    // killough 10/98: a compatibility vector now
    for (int i = 0; i < MBF_COMP_TOTAL; i++)
    {
        *demo_p++ = (comp[i] != 0);
    }

    //----------------
    // Padding at end
    //----------------
    while (demo_p < target)
    {
        *demo_p++ = 0;
    }

    if (demo_p != target)
    {
        I_Error("GAME_OPTION_SIZE is too small");
    }

    return target;
}

json_mut_t *G_WriteOptionsJSON(json_mut_doc_t *doc)
{
    json_mut_t *obj = JS_NewObject(doc);

    JS_SetInt(doc, obj, "monsters_remember",
              monsters_remember); // part of monster AI
    JS_SetInt(doc, obj, "variable_friction", variable_friction); // ice & mud
    JS_SetInt(doc, obj, "weapon_recoil", weapon_recoil); // weapon recoil
    JS_SetInt(doc, obj, "allow_pushers", allow_pushers); // MT_PUSH Things

    JS_SetInt(doc, obj, "player_bobbing",
              player_bobbing); // whether player bobs or not

    // killough 3/6/98: add parameters to savegame, move around some in demos
    JS_SetInt(doc, obj, "respawnparm", respawnparm);
    JS_SetInt(doc, obj, "fastparm", fastparm);
    JS_SetInt(doc, obj, "nomonsters", nomonsters);

    JS_SetInt(doc, obj, "demo_insurance", demo_insurance); // killough 3/31/98

    // killough 3/26/98: Added rngseed. 3/31/98: moved here
    JS_SetUInt(doc, obj, "rngseed", rngseed);

    // Options new to v2.03 begin here

    JS_SetInt(doc, obj, "monster_infighting",
              monster_infighting);                           // killough 7/19/98
    JS_SetInt(doc, obj, "dogs", dogs);                       // killough 7/19/98
    JS_SetInt(doc, obj, "classic_bfg", classic_bfg);         // killough 7/19/98
    JS_SetInt(doc, obj, "beta_emulation", beta_emulation);   // killough 7/24/98
    JS_SetInt(doc, obj, "distfriend", distfriend);           // killough 8/8/98
    JS_SetInt(doc, obj, "monster_backing", monster_backing); // killough 9/8/98
    JS_SetInt(doc, obj, "monster_avoid_hazards",
              monster_avoid_hazards); // killough 9/9/98
    JS_SetInt(doc, obj, "monster_friction", monster_friction); // killough 10/98
    JS_SetInt(doc, obj, "help_friends", help_friends); // killough 9/9/98
    JS_SetInt(doc, obj, "dog_jumping", dog_jumping);
    JS_SetInt(doc, obj, "monkeys", monkeys);

    JS_SetInt(doc, obj, "comp_telefrag", comp[comp_telefrag]);
    JS_SetInt(doc, obj, "comp_dropoff", comp[comp_dropoff]);
    JS_SetInt(doc, obj, "comp_vile", comp[comp_vile]);
    JS_SetInt(doc, obj, "comp_pain", comp[comp_pain]);
    JS_SetInt(doc, obj, "comp_skull", comp[comp_skull]);
    JS_SetInt(doc, obj, "comp_blazing", comp[comp_blazing]);
    JS_SetInt(doc, obj, "comp_doorlight", comp[comp_doorlight]);
    JS_SetInt(doc, obj, "comp_model", comp[comp_model]);
    JS_SetInt(doc, obj, "comp_god", comp[comp_god]);
    JS_SetInt(doc, obj, "comp_falloff", comp[comp_falloff]);
    JS_SetInt(doc, obj, "comp_floors", comp[comp_floors]);
    JS_SetInt(doc, obj, "comp_skymap", comp[comp_skymap]);
    JS_SetInt(doc, obj, "comp_pursuit", comp[comp_pursuit]);
    JS_SetInt(doc, obj, "comp_doorstuck", comp[comp_doorstuck]);
    JS_SetInt(doc, obj, "comp_staylift", comp[comp_staylift]);
    JS_SetInt(doc, obj, "comp_zombie", comp[comp_zombie]);
    JS_SetInt(doc, obj, "comp_stairs", comp[comp_stairs]);
    JS_SetInt(doc, obj, "comp_infcheat", comp[comp_infcheat]);
    JS_SetInt(doc, obj, "comp_zerotags", comp[comp_zerotags]);
    // from PrBoom+/Eternity Engine (part of mbf21 spec)
    JS_SetInt(doc, obj, "comp_respawn", comp[comp_respawn]);
    JS_SetInt(doc, obj, "comp_soul", comp[comp_soul]);
    // mbf21
    JS_SetInt(doc, obj, "comp_ledgeblock", comp[comp_ledgeblock]);
    JS_SetInt(doc, obj, "comp_friendlyspawn", comp[comp_friendlyspawn]);
    JS_SetInt(doc, obj, "comp_voodooscroller", comp[comp_voodooscroller]);
    JS_SetInt(doc, obj, "comp_reservedlineflag", comp[comp_reservedlineflag]);

    return obj;
}

// Same, but read instead of write

byte *G_ReadOptionsMBF21(byte *demo_p)
{
    M_RestoreStrictConfig();

    // not configurable in mbf21
    variable_friction = 1;
    allow_pushers = 1;
    demo_insurance = 0;
    classic_bfg = 0;
    beta_emulation = 0;

    monsters_remember = *demo_p++;
    weapon_recoil = *demo_p++;
    player_bobbing = *demo_p++;

    respawnparm = *demo_p++;
    fastparm = *demo_p++;
    nomonsters = *demo_p++;

    rngseed = *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;

    monster_infighting = *demo_p++;
    dogs = *demo_p++;

    distfriend = *demo_p++ << 8;
    distfriend += *demo_p++;

    monster_backing = *demo_p++;
    monster_avoid_hazards = *demo_p++;
    monster_friction = *demo_p++;
    help_friends = *demo_p++;
    dog_jumping = *demo_p++;
    monkeys = *demo_p++;

    int count = *demo_p++;

    if (count > MBF21_COMP_TOTAL)
    {
        I_Error("Encountered unknown mbf21 compatibility options!");
    }

    for (int i = 0; i < count; i++)
    {
        comp[i] = *demo_p++;
    }

    if (count <= comp_voodooscroller)
    {
        comp[comp_voodooscroller] = 1;
    }

    if (count <= comp_reservedlineflag)
    {
        comp[comp_reservedlineflag] = 0;
    }

    if (count <= comp_thingsectorlight)
    {
        comp[comp_thingsectorlight] = 0;
    }

    return demo_p;
}

byte *G_ReadOptions(byte *demo_p)
{
    byte *target = demo_p + GAME_OPTION_SIZE;

    M_RestoreStrictConfig();

    monsters_remember = *demo_p++;

    variable_friction = *demo_p; // ice & mud
    demo_p++;

    weapon_recoil = *demo_p; // weapon recoil
    demo_p++;

    allow_pushers = *demo_p; // MT_PUSH Things
    demo_p++;

    demo_p++;

    player_bobbing = *demo_p; // whether player bobs or not
    demo_p++;

    // killough 3/6/98: add parameters to savegame, move from demo
    respawnparm = *demo_p++;
    fastparm = *demo_p++;
    nomonsters = *demo_p++;

    demo_insurance = *demo_p++; // killough 3/31/98

    // killough 3/26/98: Added rngseed to demos; 3/31/98: moved here

    rngseed = *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;
    rngseed <<= 8;
    rngseed += *demo_p++ & 0xff;

    // Options new to v2.03
    if (demo_version >= DV_MBF)
    {
        monster_infighting = *demo_p++; // killough 7/19/98

        dogs = *demo_p++; // killough 7/19/98

        classic_bfg = *demo_p++;    // killough 7/19/98
        beta_emulation = *demo_p++; // killough 7/24/98

        if (beta_emulation && !M_CheckParm("-beta"))
        {
            I_Error("The -beta option is required to play "
                    "back beta emulation demos");
        }

        distfriend = *demo_p++ << 8; // killough 8/8/98
        distfriend += *demo_p++;

        monster_backing = *demo_p++; // killough 9/8/98

        monster_avoid_hazards = *demo_p++; // killough 9/9/98

        monster_friction = *demo_p++; // killough 10/98

        help_friends = *demo_p++; // killough 9/9/98

        dog_jumping = *demo_p++; // killough 10/98

        monkeys = *demo_p++;

        // killough 10/98: a compatibility vector now
        for (int i = 0; i < MBF_COMP_TOTAL; i++)
        {
            comp[i] = *demo_p++;
        }

        G_MBFComp();
    }
    else // defaults for versions < 2.02
    {
        // killough 10/98: a compatibility vector now
        for (int i = 0; i < MBF_COMP_TOTAL; i++)
        {
            comp[i] = compatibility;
        }

        if (demo_version == DV_BOOM || demo_version == DV_BOOM201)
        {
            BoomComp();
        }

        monster_infighting = 1; // killough 7/19/98

        monster_backing = 0; // killough 9/8/98

        monster_avoid_hazards = 0; // killough 9/9/98

        monster_friction = 0; // killough 10/98

        help_friends = 0; // killough 9/9/98

        classic_bfg = 0;    // killough 7/19/98
        beta_emulation = 0; // killough 7/24/98

        dogs = 0;        // killough 7/19/98
        dog_jumping = 0; // killough 10/98
        monkeys = 0;
    }

    return target;
}

void G_ReadOptionsJSON(json_t *root)
{
    M_RestoreStrictConfig();

    monsters_remember = JS_GetIntegerValue(root, "monsters_remember");
    variable_friction = JS_GetIntegerValue(root, "variable_friction");
    weapon_recoil = JS_GetIntegerValue(root, "weapon_recoil");
    allow_pushers = JS_GetIntegerValue(root, "allow_pushers");
    player_bobbing = JS_GetIntegerValue(root, "player_bobbing");
    respawnparm = JS_GetIntegerValue(root, "respawnparm");
    fastparm = JS_GetIntegerValue(root, "fastparm");
    nomonsters = JS_GetIntegerValue(root, "nomonsters");
    demo_insurance = JS_GetIntegerValue(root, "demo_insurance");
    rngseed = JS_GetUIntegerValue(root, "rngseed");
    monster_infighting = JS_GetIntegerValue(root, "monster_infighting");
    dogs = JS_GetIntegerValue(root, "dogs");
    classic_bfg = JS_GetIntegerValue(root, "classic_bfg");
    beta_emulation = JS_GetIntegerValue(root, "beta_emulation");
    distfriend = JS_GetIntegerValue(root, "distfriend");
    monster_backing = JS_GetIntegerValue(root, "monster_backing");
    monster_avoid_hazards = JS_GetIntegerValue(root, "monster_avoid_hazards");
    monster_friction = JS_GetIntegerValue(root, "monster_friction");
    help_friends = JS_GetIntegerValue(root, "help_friends");
    dog_jumping = JS_GetIntegerValue(root, "dog_jumping");
    monkeys = JS_GetIntegerValue(root, "monkeys");

    comp[comp_telefrag] = JS_GetIntegerValue(root, "comp_telefrag");
    comp[comp_dropoff] = JS_GetIntegerValue(root, "comp_dropoff");
    comp[comp_vile] = JS_GetIntegerValue(root, "comp_vile");
    comp[comp_pain] = JS_GetIntegerValue(root, "comp_pain");
    comp[comp_skull] = JS_GetIntegerValue(root, "comp_skull");
    comp[comp_blazing] = JS_GetIntegerValue(root, "comp_blazing");
    comp[comp_doorlight] = JS_GetIntegerValue(root, "comp_doorlight");
    comp[comp_model] = JS_GetIntegerValue(root, "comp_model");
    comp[comp_god] = JS_GetIntegerValue(root, "comp_god");
    comp[comp_falloff] = JS_GetIntegerValue(root, "comp_falloff");
    comp[comp_floors] = JS_GetIntegerValue(root, "comp_floors");
    comp[comp_skymap] = JS_GetIntegerValue(root, "comp_skymap");
    comp[comp_pursuit] = JS_GetIntegerValue(root, "comp_pursuit");
    comp[comp_doorstuck] = JS_GetIntegerValue(root, "comp_doorstuck");
    comp[comp_staylift] = JS_GetIntegerValue(root, "comp_staylift");
    comp[comp_zombie] = JS_GetIntegerValue(root, "comp_zombie");
    comp[comp_stairs] = JS_GetIntegerValue(root, "comp_stairs");
    comp[comp_infcheat] = JS_GetIntegerValue(root, "comp_infcheat");
    comp[comp_zerotags] = JS_GetIntegerValue(root, "comp_zerotags");
    comp[comp_respawn] = JS_GetIntegerValue(root, "comp_respawn");
    comp[comp_soul] = JS_GetIntegerValue(root, "comp_soul");
    comp[comp_ledgeblock] = JS_GetIntegerValue(root, "comp_ledgeblock");
    comp[comp_friendlyspawn] = JS_GetIntegerValue(root, "comp_friendlyspawn");
    comp[comp_voodooscroller] = JS_GetIntegerValue(root, "comp_voodooscroller");
    comp[comp_reservedlineflag] =
        JS_GetIntegerValue(root, "comp_reservedlineflag");
}

void G_BindCompVariables(void)
{
    BIND_NUM(default_complevel, CL_MBF21, CL_VANILLA, CL_MBF21,
             "Default compatibility level (0 = Vanilla; 1 = Boom; 2 = MBF; 3 = "
             "MBF21)");
    BIND_BOOL_STRICT(autostrafe50, false, false, "Automatic strafe50 (SR50)");
    BIND_BOOL_CRITICAL(hangsolid, false, false,
                       "Enable walking under solid hanging bodies");
    BIND_NUM_CRITICAL(overunder, OVERUNDER_OFF, OVERUNDER_OFF, OVERUNDER_ALL,
                      OVERUNDER_OFF,
                      "Move over/under monsters (0 = Off; 1 = Player only; 2 = "
                      "Player and Monsters)");
    BIND_BOOL_CRITICAL(blockmapfix, false, false,
                       "Fix blockmap bug (improves hit detection)");
    BIND_BOOL_CRITICAL(checksight12, false, false,
                       "Fast blockmap-based line-of-sight calculation");

#define BIND_COMP(id, v, help) \
    M_BindNum(#id, &default_comp[(id)], &comp[(id)], (v), 0, 1, wad_yes, help)

    // Boom & MBF
    BIND_COMP(comp_zombie, 1, "Dead players can trigger linedef actions");
    BIND_COMP(comp_infcheat, 0, "Powerup cheats don't last forever");
    BIND_COMP(comp_stairs, 0,
              "Build stairs exactly the same way that Doom does");
    BIND_COMP(comp_telefrag, 0, "Monsters can only telefrag on MAP30");
    BIND_COMP(comp_dropoff, 0, "Some objects never move over tall ledges");
    BIND_COMP(comp_falloff, 0,
              "Objects don't fall off ledges under their own weight");
    BIND_COMP(comp_staylift, 0, "Monsters randomly walk off of moving lifts");
    BIND_COMP(comp_doorstuck, 0, "Monsters get stuck in door tracks");
    BIND_COMP(comp_pursuit, 1, "Monsters can infight immediately when alerted");
    BIND_COMP(comp_vile, 0, "Arch-viles can create ghost monsters");
    BIND_COMP(comp_pain, 0, "Pain elementals are limited to 20 lost souls");
    BIND_COMP(comp_skull, 0, "Lost souls can spawn past impassable lines");
    BIND_COMP(comp_blazing, 0, "Incorrect sound behavior for blazing doors");
    BIND_COMP(comp_doorlight, 0, "Door lighting changes are immediate");
    BIND_COMP(comp_god, 0, "God mode isn't absolute");
    BIND_COMP(comp_skymap, 0, "Don't apply invulnerability palette to skies");
    BIND_COMP(comp_floors, 0, "Use exactly Doom's floor motion behavior");
    BIND_COMP(comp_model, 0, "Use exactly Doom's linedef trigger model");
    BIND_COMP(comp_zerotags, 0, "Linedef actions work on sectors with tag 0");

    // MBF21
    BIND_COMP(comp_soul, 0, "Lost souls bounce on floors and ceilings");
    BIND_COMP(comp_respawn, 0,
              "Monsters not spawned at level start respawn at map origin");
    BIND_COMP(comp_ledgeblock, 1, "Ledges block monsters");
    BIND_COMP(comp_friendlyspawn, 1,
              "Things spawned by A_Spawn inherit friendliness of spawner");
    BIND_COMP(comp_voodooscroller, 0,
              "Voodoo dolls on slow scrollers move too slowly");
    BIND_COMP(comp_reservedlineflag, 1, "ML_RESERVED clears extended flags");
    BIND_COMP(
        comp_thingsectorlight, 0,
        "Sprites are lit according to the average of transferred light levels");
#undef BIND_COMP

#define BIND_EMU(id, v, help) \
    M_BindBool(#id, &overflow[(id)].enabled, NULL, (v), wad_no, help)

    BIND_EMU(emu_spechits, true, "Emulate SPECHITS overflow");
    BIND_EMU(emu_reject, true, "Emulate REJECT overflow");
    BIND_EMU(emu_intercepts, true, "Emulate INTERCEPTS overflow");
    BIND_EMU(
        emu_missedbackside, false,
        "Emulate overflow caused by two-sided lines with missing backsides");
    BIND_EMU(emu_donut, true, "Emulate donut overflow");
#undef BIND_EMU
}
