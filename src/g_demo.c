//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
//  Copyright(C) 2020-2026 Fabian Greffrath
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
//
// DESCRIPTION:
//      Demo recording and playback.

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_map.h"
#include "config.h"
#include "d_event.h"
#include "d_iwad.h"
#include "d_main.h"
#include "d_player.h"
#include "d_ticcmd.h"
#include "deh_main.h"
#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "g_compatibility.h"
#include "g_demo.h"
#include "g_game.h"
#include "g_rewind.h"
#include "hu_message.h"
#include "i_exit.h"
#include "i_printf.h"
#include "i_system.h"
#include "i_timer.h"
#include "m_argv.h"
#include "m_array.h"
#include "m_input.h"
#include "m_misc.h"
#include "m_swap.h"
#include "memio.h"
#include "rb_present.h"
#include "rb_rollback.h"
#include "s_sound.h"
#include "st_stuff.h"
#include "v_palette.h"
#include "w_wad.h"
#include "z_zone.h"

#define MIN_MAXPLAYERS 32

#define DEMOMARKER     0x80

int D_GetPlayersInNetGame(void);
extern int starttime;

boolean netdemo;
boolean demorecording;
boolean longtics;      // cph's doom 1.91 longtics hack
boolean fake_longtics; // Fake longtics when using shorttics.
boolean shorttics;     // Config key for low resolution turning.
boolean lowres_turn;   // low resolution turning for longtics
boolean demoplayback;
boolean singledemo; // quit after playing a demo from cmdline
boolean timingdemo; // if true, exit with report on completion
boolean fastdemo;   // if true, run at full speed -- killough

static char *demoname = NULL;
// the original name of the demo, without "-00000" and file extension
static char *demoname_orig = NULL;
static byte *demobuffer; // made some static -- killough
static size_t maxdemosize;
static byte *demo_p;

static const char *defdemoname;

// [crispy] store last cmd to track joins
static ticcmd_t *last_cmd = NULL;

int playback_tic = 0, playback_totaltics = 0;
static int playback_levelstarttic;
int playback_skiptics = 0;

// [FG] toggle demo warp mode
void G_EnableWarp(boolean warp)
{
    static boolean nodrawers_old;
    static boolean nomusicparm_old, nosfxparm_old;

    if (warp)
    {
        nodrawers_old = nodrawers;
        nomusicparm_old = nomusicparm;
        nosfxparm_old = nosfxparm;

        I_SetFastdemoTimer(true);
        nodrawers = true;
        nomusicparm = true;
        nosfxparm = true;
    }
    else
    {
        I_SetFastdemoTimer(false);
        nodrawers = nodrawers_old;
        nomusicparm = nomusicparm_old;
        nosfxparm = nosfxparm_old;
    }
}

void G_DemoSkipTics(void)
{
    static boolean warp = false;

    if (!playback_skiptics || !playback_totaltics)
    {
        return;
    }

    if (playback_warp >= 0)
    {
        warp = true;
    }

    if (playback_warp == -1)
    {
        int curtic;

        if (playback_skiptics < 0)
        {
            playback_skiptics = playback_totaltics + playback_skiptics;
            warp = false; // ignore -warp
        }

        curtic = (warp ? playback_tic - playback_levelstarttic : playback_tic);

        if (playback_skiptics < curtic)
        {
            playback_skiptics = 0;
            G_EnableWarp(false);
            S_RestartMusic();
        }
    }
}

void G_DemoLevelStart(void)
{
    playback_levelstarttic = playback_tic;
}

void G_DemoResetPlaybackTic(void)
{
    playback_tic = 0;
}

void G_DemoAdvancePlaybackTic(void)
{
    ++playback_tic;
}

static void CheckPlayersInNetGame(void)
{
    int i;
    int playerscount = 0;
    for (i = 0; i < MAXPLAYERS; ++i)
    {
        if (playeringame[i])
        {
            ++playerscount;
        }
    }

    if (playerscount != D_GetPlayersInNetGame())
    {
        I_Error("Not enough players to continue the demo.");
    }
}

// Stay in the game, hand over controls to the player and continue recording the
// demo under a different name
void G_JoinDemo(void)
{
    if (netgame)
    {
        CheckPlayersInNetGame();
    }

    if (!demoname_orig)
    {
        byte *actualbuffer = demobuffer;
        size_t actualsize = maxdemosize;

        // [crispy] find a new name for the continued demo
        G_RecordDemo(defdemoname);

        // [crispy] discard the newly allocated demo buffer
        Z_Free(demobuffer);
        demobuffer = actualbuffer;
        maxdemosize = actualsize;
    }

    // [crispy] continue recording
    demoplayback = false;
    usergame = true;

    // clear progress demo bar
    ST_Start();

    displaymsg("Demo recording: %s", demoname);
}

void G_ReadDemoTiccmd(ticcmd_t *cmd)
{
    if (*demo_p == DEMOMARKER)
    {
        last_cmd = cmd;      // [crispy] remember last cmd to track joins
        G_CheckDemoStatus(); // end of demo data stream
    }
    else
    {
        cmd->forwardmove = ((int8_t)*demo_p++);
        cmd->sidemove = ((int8_t)*demo_p++);
        if (!longtics)
        {
            cmd->angleturn = (*demo_p++) << 8;
        }
        else
        {
            cmd->angleturn = *demo_p++;
            cmd->angleturn |= (*demo_p++) << 8;
        }
        cmd->buttons = *demo_p++;

        // killough 3/26/98, 10/98: Ignore savegames in demos
        if (demoplayback && cmd->buttons & BT_SPECIAL
            && cmd->buttons & BT_SPECIALMASK && cmd->buttons & BTS_SAVEGAME)
        {
            cmd->buttons &= ~BT_SPECIALMASK;
            displaymsg("Game Saved (Suppressed)");
        }
    }
}

static void CheckDemoBuffer(size_t size)
{
    ptrdiff_t position = demo_p - demobuffer;
    if (position + size > maxdemosize)
    {
        maxdemosize += size + 128 * 1024; // add another 128K
        demobuffer = Z_Realloc(demobuffer, maxdemosize, PU_STATIC, 0);
        demo_p = position + demobuffer;
    }
}

// Demo limits removed -- killough

int G_DemoPointerOffset(void)
{
    if (demobuffer == NULL || demo_p < demobuffer)
    {
        return -1;
    }

    return (int)(demo_p - demobuffer);
}

void G_SetDemoPointerOffset(int offset)
{
    if (demobuffer != NULL && offset >= 0)
    {
        demo_p = demobuffer + offset;
    }
}

void G_WriteDemoTiccmd(ticcmd_t *cmd)
{
    // Ending the recording is a one-time side effect: a resimulation only
    // rewrites the bytes of the tics it replays.

    if (!rollback_resim
        && M_InputGameActive(input_demo_quit)) // press to end demo recording
    {
        // With rollback the recording cannot end until the tic carrying the
        // request is confirmed; the tics written past it would be predicted.
        if (!rollback_enabled || !RB_RecordEndDemo())
        {
            G_CheckDemoStatus();

            if (!demorecording)
            {
                return;
            }
        }
    }

    demo_p[0] = cmd->forwardmove;
    demo_p[1] = cmd->sidemove;
    if (!longtics)
    {
        demo_p[2] = (cmd->angleturn + 128) >> 8;
        demo_p[3] = cmd->buttons;
    }
    else
    {
        demo_p[2] = (cmd->angleturn & 0xff);
        demo_p[3] = (cmd->angleturn >> 8) & 0xff;
        demo_p[4] = cmd->buttons;
    }

    CheckDemoBuffer(16); // killough 8/23/98

    G_ReadDemoTiccmd(cmd); // make SURE it is exactly the same
}

void G_DemoRestartRecording(void)
{
    ddt_cheating = 0;
    G_CheckDemoStatus();
    G_RecordDemo(demoname_orig);
}

static void InvalidDemo(void)
{
    gameaction = ga_nothing;
    demoplayback = true;
    G_CheckDemoStatus();
}

static char *SanitizeSignature(const char *orig, size_t len)
{
    char *san = malloc(4 * len + 1);

    for (int i = 0, j = 0; i < len; i++)
    {
        j += M_snprintf(&san[j], 5, isprint(orig[i]) ? "%c" : "%#x", orig[i]);
    }

    return san;
}

void G_DoPlayDemo(void)
{
    skill_t skill;
    int i, episode, map;
    demo_version_t demover;
    byte *option_p = NULL; // killough 11/98
    int demolength;

    if (gameaction != ga_loadgame) // killough 12/98: support -loadgame
    {
        boom_basetic = gametic; // killough 9/29/98
        true_basetic = gametic;
    }

    // [crispy] in demo continue mode free the obsolete demo buffer
    // of size 'maxdemosize' previously allocated in G_RecordDemo()
    if (demorecording)
    {
        Z_Free(demobuffer);
    }

    char *filename = NULL;
    if (singledemo)
    {
        filename = D_FindLMPByName(defdemoname);
    }

    if (singledemo && filename)
    {
        M_ReadFile(filename, &demobuffer);
        demolength = M_FileLength(filename);
        demo_p = demobuffer;
        I_Printf(VB_DEMO, "G_DoPlayDemo: %s", filename);
    }
    else
    {
        char lumpname[9] = {0};
        W_ExtractFileBase(defdemoname, lumpname); // killough
        int lumpnum = W_GetNumForName(lumpname);
        demolength = W_LumpLength(lumpnum);
        demobuffer = demo_p = W_CacheLumpNum(lumpnum, PU_STATIC); // killough
        I_Printf(VB_DEMO, "G_DoPlayDemo: %s (%s)", lumpname,
                 W_WadNameForLump(lumpnum));
    }

    // [FG] ignore too short demo lumps
    if (demolength < 0xd)
    {
        I_Printf(VB_WARNING, "G_DoPlayDemo: Short demo lump %s.", defdemoname);
        InvalidDemo();
        return;
    }

    demover = *demo_p++;

    // skip UMAPINFO demo header
    if (demover == DV_UM)
    {
        // we check for the PR+UM signature.
        // Eternity Engine also uses 255 demover, with other signatures.
        if (memcmp(demo_p, "PR+UM", 5))
        {
            char *san = SanitizeSignature((const char *)demo_p, 6);
            I_Printf(VB_WARNING,
                     "Extended demo format %d found with unknown signature: %s",
                     demover, san);
            free(san);
            InvalidDemo();
            return;
        }

        demo_p += 6;

        if (*demo_p++ != 1)
        {
            I_Error("Unknown demo format.");
        }

        // the defunct format had only one extension (in two bytes)
        if (*demo_p++ != 1 || *demo_p++ != 0)
        {
            I_Error("Unknown demo format.");
        }

        if (*demo_p++ != 8)
        {
            I_Error("Unknown demo format.");
        }

        if (memcmp(demo_p, "UMAPINFO", 8))
        {
            I_Error("Unknown demo format.");
        }

        demo_p += 8;

        // skip map name
        demo_p += 8;

        // "real" demover
        demover = *demo_p++;
    }

    // killough 2/22/98, 2/28/98: autodetect old demos and act accordingly.
    // Old demos turn on demo_compatibility => compatibility; new demos load
    // compatibility flag, and other flags as well, as a part of the demo.

    demo_version =
        demover; // killough 7/19/98: use the version id stored in demo

    // [FG] PrBoom's own demo format starts with demo version 210
    if (demover >= 210 && !mbf21)
    {
        I_Printf(VB_WARNING, "Unknown demo format %d.", demover);
        InvalidDemo();
        return;
    }

    longtics = false;

    if (demover < DV_BOOM200) // Autodetect old demos
    {
        if (demover == DV_LONGTIC)
        {
            longtics = true;
        }
        compatibility = true;
        memset(comp, 0xff, sizeof comp); // killough 10/98: a vector now

        // killough 3/2/98: force these variables to be 0 in demo_compatibility

        variable_friction = 0;

        weapon_recoil = 0;

        allow_pushers = 0;

        monster_infighting = 1; // killough 7/19/98

        classic_bfg = 0;    // killough 7/19/98
        beta_emulation = 0; // killough 7/24/98

        dogs = 0;        // killough 7/19/98
        dog_jumping = 0; // killough 10/98

        monster_backing = 0; // killough 9/8/98

        monster_avoid_hazards = 0; // killough 9/9/98

        monster_friction = 0; // killough 10/98
        help_friends = 0;     // killough 9/9/98
        monkeys = 0;

        // killough 3/6/98: rearrange to fix savegame bugs (moved fastparm,
        // respawnparm, nomonsters flags to G_LoadOptions()/G_SaveOptions())

        if (demover >= 100) // For demos from versions >= 1.4
        {
            skill = *demo_p++;
            episode = *demo_p++;
            map = *demo_p++;
            deathmatch = *demo_p++;
            respawnparm = *demo_p++;
            fastparm = *demo_p++;
            nomonsters = *demo_p++;
            consoleplayer = *demo_p++;
        }
        else
        {
            skill = (int)demover;
            episode = *demo_p++;
            map = *demo_p++;
            deathmatch = respawnparm = fastparm = nomonsters = consoleplayer =
                0;
        }
    }
    else // new versions of demos
    {
        demo_p += 6; // skip signature;

        if (mbf21)
        {
            longtics = true;
            compatibility = 0;
        }
        else
        {
            compatibility = *demo_p++; // load old compatibility flag
        }
        skill = *demo_p++;
        episode = *demo_p++;
        map = *demo_p++;
        deathmatch = *demo_p++;
        consoleplayer = *demo_p++;

        // killough 11/98: save option pointer for below
        if (demover >= DV_MBF)
        {
            option_p = demo_p;
        }

        // killough 3/1/98: Read game options
        if (mbf21)
        {
            demo_p = G_ReadOptionsMBF21(demo_p);
        }
        else
        {
            demo_p = G_ReadOptions(demo_p);
        }

        if (demover == DV_BOOM200) // killough 6/3/98: partially fix v2.00 demos
        {
            demo_p += 256 - G_GameOptionSize();
        }
    }

    if ((unsigned)skill > 5 || (unsigned)episode > 9 || (unsigned)map > 99)
    {
        I_Printf(VB_WARNING, "G_DoPlayDemo: Invalid demo %s.", defdemoname);
        InvalidDemo();
        return;
    }

    if (demo_compatibility) // only 4 players can exist in old demos
    {
        for (i = 0; i < 4; i++) // intentionally hard-coded 4 -- killough
        {
            playeringame[i] = *demo_p++;
        }
        for (; i < MAXPLAYERS; i++)
        {
            playeringame[i] = 0;
        }
    }
    else
    {
        for (i = 0; i < MAXPLAYERS; i++)
        {
            playeringame[i] = *demo_p++;
        }
        demo_p += MIN_MAXPLAYERS - MAXPLAYERS;
    }

    if (playeringame[1])
    {
        netgame = netdemo = true;
    }

    // don't spend a lot of time in loadlevel

    const boolean loadgame_demo = (gameaction == ga_loadgame); // killough 12/98

    if (!loadgame_demo)
    {
        // killough 2/22/98:
        // Do it anyway for timing demos, to reduce timing noise
        precache = timingdemo;

        G_InitNew(skill, episode, map, false);

        // killough 11/98: If OPTIONS were loaded from the wad in G_InitNew(),
        // reload any demo sync-critical ones from the demo itself, to be
        // exactly the same as during recording.

        if (option_p)
        {
            if (mbf21)
            {
                G_ReadOptionsMBF21(option_p);
            }
            else
            {
                G_ReadOptions(option_p);
            }
        }
    }

    if (loadgame_demo || option_p)
    {
        G_UpdateCompatibility();
    }

    precache = true;
    usergame = false;
    demoplayback = true;

    for (i = 0; i < MAXPLAYERS; i++) // killough 4/24/98
    {
        players[i].cheats = 0;
    }

    gameaction = ga_nothing;

    maxdemosize = demolength;

    // [crispy] demo progress bar
    {
        int i;
        int playerscount = 0;
        byte *demo_ptr = demo_p;

        playback_totaltics = playback_tic = 0;

        for (i = 0; i < MAXPLAYERS; ++i)
        {
            if (playeringame[i])
            {
                ++playerscount;
            }
        }

        while (*demo_ptr != DEMOMARKER && (demo_ptr - demobuffer) < demolength)
        {
            demo_ptr += playerscount * (longtics ? 5 : 4);
            ++playback_totaltics;
        }
    }
}

//
// G_RecordDemo
//

void G_RecordDemo(const char *name)
{
    // the original name of the demo, without "-00000" and file extension
    if (!demoname_orig)
    {
        demoname_orig = M_StringDuplicate(name);
        if (M_StringCaseEndsWith(demoname_orig, ".lmp"))
        {
            demoname_orig[strlen(demoname_orig) - 4] = '\0';
        }
    }

    demo_insurance = 0;
    usergame = false;

    // + 11 for "-00000.lmp\0"
    size_t demoname_size = strlen(demoname_orig) + 11;
    demoname = I_Realloc(demoname, demoname_size);
    M_snprintf(demoname, demoname_size, "%s.lmp", demoname_orig);

    // demo file name suffix counter
    static int j;
    while (M_FileExistsNotDir(demoname))
    {
        M_snprintf(demoname, demoname_size, "%s-%05d.lmp", demoname_orig, j++);
    }

    int i = M_CheckParm("-maxdemo");
    if (i && i < myargc - 1)
    {
        maxdemosize = M_ParmArgToInt(i) * 1024;
    }
    if (maxdemosize < 0x20000) // killough
    {
        maxdemosize = 0x20000;
    }
    demobuffer = Z_Malloc(maxdemosize, PU_STATIC, 0); // killough
    demorecording = true;
}

void G_BeginRecording(void)
{
    demo_p = demobuffer;

    if (demo_version >= DV_MBF)
    {
        *demo_p++ = demo_version;

        // signature
        *demo_p++ = 0x1d;
        *demo_p++ = 'M';
        *demo_p++ = 'B';
        *demo_p++ = 'F';
        *demo_p++ = 0xe6;
        *demo_p++ = '\0';

        if (!mbf21)
        {
            // killough 2/22/98: save compatibility flag in new demos
            *demo_p++ = compatibility; // killough 2/22/98
        }

        *demo_p++ = gameskill;
        *demo_p++ = gameepisode;
        *demo_p++ = gamemap;
        *demo_p++ = deathmatch;
        *demo_p++ = consoleplayer;

        demo_p = G_WriteOptions(demo_p); // killough 3/1/98: Save game options

        int i = 0;
        for (; i < MAXPLAYERS; i++)
        {
            *demo_p++ = playeringame[i];
        }

        // killough 2/28/98:
        // We always store at least MIN_MAXPLAYERS bytes in demo, to
        // support enhancements later w/o losing demo compatibility

        for (; i < MIN_MAXPLAYERS; i++)
        {
            *demo_p++ = 0;
        }
    }
    else if (demo_version == DV_BOOM)
    {
        *demo_p++ = demo_version;

        // signature
        *demo_p++ = 0x1d;
        *demo_p++ = 'B';
        *demo_p++ = 'o';
        *demo_p++ = 'o';
        *demo_p++ = 'm';
        *demo_p++ = 0xe6;

        /* CPhipps - save compatibility level in demos */
        *demo_p++ = 0;

        *demo_p++ = gameskill;
        *demo_p++ = gameepisode;
        *demo_p++ = gamemap;
        *demo_p++ = deathmatch;
        *demo_p++ = consoleplayer;

        demo_p = G_WriteOptions(demo_p); // killough 3/1/98: Save game options

        int i = 0;
        for (; i < MAXPLAYERS; i++)
        {
            *demo_p++ = playeringame[i];
        }

        // killough 2/28/98:
        // We always store at least MIN_MAXPLAYERS bytes in demo, to
        // support enhancements later w/o losing demo compatibility

        for (; i < MIN_MAXPLAYERS; i++)
        {
            *demo_p++ = 0;
        }
    }
    else if (demo_version == DV_VANILLA)
    {
        if (longtics)
        {
            *demo_p++ = DV_LONGTIC;
        }
        else
        {
            *demo_p++ = demo_version;
        }
        *demo_p++ = gameskill;
        *demo_p++ = gameepisode;
        *demo_p++ = gamemap;
        *demo_p++ = deathmatch;
        *demo_p++ = respawnparm;
        *demo_p++ = fastparm;
        *demo_p++ = nomonsters;
        *demo_p++ = consoleplayer;
        for (int i = 0; i < 4; i++) // intentionally hard-coded 4 -- killough
        {
            *demo_p++ = playeringame[i];
        }
    }

    displaymsg("Demo Recording: %s", M_BaseName(demoname));
}

//
// G_PlayDemo
//

void D_CheckNetPlaybackSkip(void);

void G_DeferedPlayDemo(const char *name)
{
    defdemoname = name;
    gameaction = ga_playdemo;

    D_CheckNetPlaybackSkip();

    // [FG] fast-forward demo to the desired map
    if (playback_warp >= 0 || playback_skiptics)
    {
        G_EnableWarp(true);
    }
}

#define DEMO_FOOTER_SEPARATOR "\n"
#define NUM_DEMO_FOOTER_LUMPS 4

static size_t WriteCmdLineLump(MEMFILE *stream)
{
    boolean has_files = false;

    long pos = mem_ftell(stream);

    char *tmp = M_StringJoin("-iwad \"", M_BaseName(wadfiles[0]), "\"");
    mem_fputs(tmp, stream);
    free(tmp);

    for (int i = 1; i < array_size(wadfiles); i++)
    {
        const char *basename = M_BaseName(wadfiles[i]);

        if (!has_files)
        {
            mem_fputs(" -file", stream);
            has_files = true;
        }

        tmp = M_StringJoin(" \"", basename, "\"");
        mem_fputs(tmp, stream);
        free(tmp);
    }

    char **dehfiles = DEH_GetFileNames();
    if (dehfiles)
    {
        mem_fputs(" -deh", stream);
        for (int i = 0; i < array_size(dehfiles); ++i)
        {
            tmp = M_StringJoin(" \"", M_BaseName(dehfiles[i]), "\"");
            mem_fputs(tmp, stream);
            free(tmp);
        }
    }

    if (demo_compatibility)
    {
        if (gameversion == exe_doom_1_9)
        {
            mem_fputs(" -complevel 2", stream);
        }
        else if (gameversion == exe_ultimate)
        {
            mem_fputs(" -complevel 3", stream);
        }
        else if (gameversion == exe_final)
        {
            mem_fputs(" -complevel 4", stream);
        }
    }

    if (coopspawns)
    {
        mem_fputs(" -coop_spawns", stream);
    }

    if (M_CheckParm("-solo-net"))
    {
        mem_fputs(" -solo-net", stream);
    }

    if (M_CheckParm("-chain_episodes"))
    {
        mem_fputs(" -chain_episodes", stream);
    }

    for (int i = 0; i < EMU_TOTAL; ++i)
    {
        if (overflow[i].triggered)
        {
            mem_fputs(" -", stream);
            mem_fputs(overflow[i].str, stream);
        }
    }

    return mem_ftell(stream) - pos;
}

static long WriteFileInfo(const char *name, size_t size, long filepos,
                          MEMFILE *stream)
{
    filelump_t fileinfo = {0};

    fileinfo.filepos = LONG(filepos);
    fileinfo.size = LONG(size);

    if (name)
    {
        M_CopyLumpName(fileinfo.name, name);
    }

    mem_fwrite(&fileinfo, 1, sizeof(fileinfo), stream);

    filepos += size;
    return filepos;
}

static void G_AddDemoFooter(void)
{
    byte *data;
    size_t size;

    MEMFILE *stream = mem_fopen_write();

    wadinfo_t header = {"PWAD"};
    header.numlumps = LONG(NUM_DEMO_FOOTER_LUMPS);
    mem_fwrite(&header, 1, sizeof(header), stream);

    mem_fputs(PROJECT_STRING, stream);
    mem_fputs(DEMO_FOOTER_SEPARATOR, stream);
    size = WriteCmdLineLump(stream);
    mem_fputs(DEMO_FOOTER_SEPARATOR, stream);

    header.infotableofs = LONG(mem_ftell(stream));
    mem_fseek(stream, 0, MEM_SEEK_SET);
    mem_fwrite(&header, 1, sizeof(header), stream);
    mem_fseek(stream, 0, MEM_SEEK_END);

    long filepos = sizeof(wadinfo_t);
    filepos =
        WriteFileInfo("PORTNAME", strlen(PROJECT_STRING), filepos, stream);
    filepos =
        WriteFileInfo(NULL, strlen(DEMO_FOOTER_SEPARATOR), filepos, stream);
    filepos = WriteFileInfo("CMDLINE", size, filepos, stream);
    WriteFileInfo(NULL, strlen(DEMO_FOOTER_SEPARATOR), filepos, stream);

    mem_get_buf(stream, (void **)&data, &size);

    CheckDemoBuffer(size);

    memcpy(demo_p, data, size);
    demo_p += size;

    mem_fclose(stream);
}


//
// G_CheckDemoStatus
//
// Called after a death or level completion to allow demos to be cleaned up
// Returns true if a new demo loop action will take place
//

boolean G_CheckDemoStatus(void)
{
    // [crispy] catch the last cmd to track joins
    ticcmd_t *cmd = last_cmd;
    last_cmd = NULL;

    if (timingdemo)
    {
        int endtime = I_GetTime_RealTime();
        // killough -- added fps information and made it work for longer demos:
        unsigned realtics = endtime - starttime;
        I_MessageBox(
            "Timed %u gametics in %u realtics = %-.1f frames per second",
            (unsigned)gametic, realtics,
            realtics ? (unsigned)gametic * (double)TICRATE / realtics : 0);
        I_SafeExit(0);
    }

    if (demoplayback)
    {
        if (demorecording)
        {
            if (netgame)
            {
                CheckPlayersInNetGame();
            }

            demoplayback = false;

            // clear progress demo bar
            ST_Start();

            // [crispy] record demo join
            if (cmd != NULL)
            {
                cmd->buttons |= BT_JOIN;
            }

            displaymsg("Demo Recording: %s", M_BaseName(demoname));

            return true;
        }

        if (singledemo)
        {
            I_SafeExit(0); // killough
        }

        // [FG] ignore empty demo lumps
        if (demobuffer)
        {
            Z_ChangeTag(demobuffer, PU_CACHE);
        }

        G_ReloadDefaults(false); // killough 3/1/98
        netgame = false;         // killough 3/29/98
        solonet = false;
        deathmatch = false;
        D_AdvanceDemo();
        G_ResetRewind(true);
        return true;
    }

    if (demorecording)
    {
        demorecording = false;

        if (!demo_p)
        {
            return false;
        }

        *demo_p++ = DEMOMARKER;

        G_AddDemoFooter();

        if (!M_WriteFile(demoname, demobuffer, demo_p - demobuffer))
        {
            I_Error("Error recording demo %s", demoname); // killough 11/98
        }

        Z_Free(demobuffer);
        demobuffer = NULL; // killough
        I_Printf(VB_ALWAYS, "Demo %s recorded", demoname);
        // [crispy] if a new game is started during demo recording, start a new
        // demo
        if (gameaction != ga_newgame && gameaction != ga_reloadlevel)
        {
            I_SafeExit(0);
        }
        return false; // killough
    }

    return false;
}

void G_CheckDemoRecordingStatus(void)
{
    if (demorecording)
    {
        G_CheckDemoStatus();
    }
}
