//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 2005-2014 Simon Howard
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
//
// DESCRIPTION:
//     Main loop code.
//

#include <string.h>

#include "d_event.h"
#include "d_loop.h"
#include "d_net.h"
#include "rb_rollback.h"
#include "rb_present.h"
#include "d_ticcmd.h"
#include "doomdef.h"
#include "doomstat.h"
#include "i_exit.h"
#include "i_printf.h"
#include "i_system.h"
#include "i_timer.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_fixed.h"
#include "m_misc.h"
#include "mp_start.h"
#include "nw_client.h"
#include "nw_common.h"
#include "nw_io.h"
#include "nw_loop.h"
#include "nw_query.h"
#include "nw_sdl.h"
#include "nw_server.h"
#include "p_mobj.h"
#include "s_sound.h"

// The complete set of data for a particular tic.

typedef struct
{
    ticcmd_t cmds[NW_MAXPLAYERS];
    boolean ingame[NW_MAXPLAYERS];
} ticcmd_set_t;

// Maximum time that we wait in TryRunTics() for netgame data to be
// received before we bail out and render a frame anyway.
// Vanilla Doom used 20 for this value, but we use a smaller value
// instead for better responsiveness of the menu when we're stuck.
#define MAX_NETGAME_STALL_TICS 5

// How long to wait for the first tic of a game started from the menu.
#define FIRST_TIC_TIMEOUT_MS 2000

//
// gametic is the tic about to (or currently being) run
// maketic is the tic that hasn't had control made for it yet
// recvtic is the latest tic received from the server.
//
// a gametic cannot be run until ticcmds are received for it
// from all players.
//

static ticcmd_set_t ticdata[BACKUPTICS];

// The index of the next tic to be made (with a call to BuildTiccmd).

int maketic;

// The number of complete tics received from the server so far.

static int recvtic;

// Index of the local player.

static int localplayer;

// Used for original sync code.

static int skiptics = 0;

// Reduce the bandwidth needed by sampling game input less and transmitting
// less.  If ticdup is 2, sample half normal, 3 = one third normal, etc.
// The clock runs on the title screen while a network game waits for the
// launch message, before the server settings arrive, so it is never zero.

int ticdup = 1;

// Amount to offset the timer for game sync.

fixed_t offsetms;

// Use new client syncronisation code

static boolean new_sync = true;

// Current players in the multiplayer game.
// This is distinct from playeringame[] used by the game code, which may
// modify playeringame[] when playing back multiplayer demos.

static boolean local_playeringame[NW_MAXPLAYERS];

// Requested player class "sent" to the server on connect.
// If we are only doing a single player game then this needs to be remembered
// and saved in the game settings.

static int player_class;

//
// Pacing
//
// The simulation always runs as far ahead of the confirmed stream as the
// prediction budget allows, so after a stall the rollback depth and the
// queue of built ticcmds both sit at their limits. Nothing brings them
// down again on its own: the tics and the confirmations then advance at
// the same rate, so the offset would last for the rest of the session.
// While the depth is above PACE_TARGET the tic clock is retarded slightly,
// which lets the confirmed stream catch up and drains the built inputs
// along with it.
//
// The retardation is applied through I_SetTimeOffsetMS(), which moves the
// clock that both I_GetTime() and I_GetFracTime() are derived from. That
// keeps the tic boundaries and the interpolation phase in step: the
// renderer treats a phase that passes a tic without the simulation
// following it as a stall and drops interpolation.

#define PACE_TARGET 2  // tics the simulation runs ahead of the confirmations
#define PACE_RATE 5    // percent of the tic clock, about 1.75 tics per second

static int pace_last_ms;
static int pace_slow_ms;
static int pace_frac;  // hundredths of a millisecond not yet applied
static boolean pace_active;

// Called once per frame, before any clock is read.

static void UpdatePacing(void)
{
    const int now = I_GetTimeMS();
    int delta = now - pace_last_ms;

    pace_last_ms = now;

    if (!rollback_enabled)
    {
        return;
    }

    // A wrapped clock or a suspended process is not a drain interval.

    if (delta < 0 || delta > 1000)
    {
        delta = 0;
    }

    if (pace_active)
    {
        // A single frame is well under a millisecond of retardation, so
        // the remainder is carried over instead of being truncated away.

        pace_frac += delta * PACE_RATE;
        pace_slow_ms += pace_frac / 100;
        pace_frac %= 100;
    }

    const int depth = gametic / ticdup - RB_ConfirmTic();

    // The first seconds of a level carry a transient backlog from the start
    // wipe: the clients leave the wipe at different moments, so one of them
    // begins with a batch of confirmations and a full prediction budget.

    const boolean settling =
        (gametic - levelstarttic) / ticdup < 2 * TICRATE;

    // Hysteresis: start above the target plus one tic but keep draining
    // down to the target, so jitter around it does not toggle the clock.

    const int limit = pace_active ? PACE_TARGET : PACE_TARGET + 1;
    const boolean pace = !settling && depth > limit;

    I_SetTimeOffsetMS(pace_slow_ms);

    if (pace != pace_active)
    {
        pace_active = pace;

        NW_Log("network: pacing %s, depth=%d, retarded by %dms",
               pace ? "on" : "off", depth, pace_slow_ms);
    }
}

// Used while the game runs in lockstep (intermission and other non-level
// states): no prediction is needed there, so do not carry the rollback
// pacing delay across.

static void ResetRollbackPacing(void)
{
    pace_last_ms = I_GetTimeMS();
    pace_slow_ms = 0;
    pace_frac = 0;
    pace_active = false;
    I_SetTimeOffsetMS(0);
}

// 35 fps clock adjusted by offsetms milliseconds

static int GetAdjustedTime(void)
{
    // Use the adjustments from nw_client.c only if we are
    // using the new sync mode. An active rollback paces the clock itself,
    // through I_SetTimeOffsetMS().

    if (!rollback_enabled && new_sync && nw_client_connected)
    {
        int time_ms;

        time_ms = I_GetTimeMS();

        time_ms += (offsetms / FRACUNIT);

        return (time_ms * TICRATE) / 1000;
    }
    else
    {
        return I_GetTime();
    }
}

void D_ProcessEvents(void);
void G_BuildTiccmd(ticcmd_t *cmd);
void M_Ticker(void);

static boolean BuildNewTic(void)
{
    int gameticdiv;
    ticcmd_t cmd;

    gameticdiv = gametic / ticdup;

    I_StartTic();
    D_ProcessEvents();

    // Always run the menu

    M_Ticker();

    if (drone)
    {
        // In drone mode, do not generate any ticcmds.

        return false;
    }

    if (new_sync)
    {
        // If playing single player, do not allow tics to buffer
        // up very far

        if (!nw_client_connected && maketic - gameticdiv > 2)
        {
            return false;
        }

        // Never go more than ~200ms ahead

        if (maketic - gameticdiv > 8)
        {
            return false;
        }
    }
    else
    {
        if (maketic - gameticdiv >= 5)
        {
            return false;
        }
    }

    // printf ("mk:%i ",maketic);
    memset(&cmd, 0, sizeof(ticcmd_t));
    G_BuildTiccmd(&cmd);

    // While waiting for the game to start, the connected client runs on
    // its own: its ticcmds must not reach the server yet.

    if (nw_client_connected && !MP_WaitScreenActive())
    {
        NW_CL_SendTiccmd(&cmd, maketic);
    }

    ticdata[maketic % BACKUPTICS].cmds[localplayer] = cmd;
    ticdata[maketic % BACKUPTICS].ingame[localplayer] = true;

    ++maketic;

    return true;
}

// The raw camera draws the local input that is already in ticcmds but has
// not been simulated yet. Only the newest tics are shown: at a high latency
// the rest would put the aim far ahead of the world that is rendered.

#define RB_CAMERA_LEAD_TICS 2

void D_GetUnrunLocalInput(angle_t *angle, fixed_t *pitch)
{
    angle_t turn = 0;
    fixed_t look = 0;
    int first = gametic / ticdup;

    if (localplayer >= 0 && localplayer < MAXPLAYERS)
    {
        if (maketic - first > RB_CAMERA_LEAD_TICS)
        {
            first = maketic - RB_CAMERA_LEAD_TICS;
        }

        for (int tic = first; tic < maketic; ++tic)
        {
            const ticcmd_t *cmd = &ticdata[tic % BACKUPTICS].cmds[localplayer];

            // angleturn holds the whole turn of the tic; ticangleturn is the
            // part that did not come through the raw input path.

            turn += (angle_t)((uint32_t)(cmd->angleturn - cmd->ticangleturn)
                              << FRACBITS);
            look += (fixed_t)((uint32_t)cmd->pitch << FRACBITS);
        }
    }

    *angle = turn;
    *pitch = CLAMP(look, -max_pitch_angle, max_pitch_angle);
}

//
// NetUpdate
// Builds ticcmds for console player,
// sends out a packet
//
int lasttime;

void NetUpdate(void)
{
    int nowtime;
    int newtics;
    int i;

    // If we are running with singletics (timing a demo), this
    // is all done separately.

    if (singletics)
    {
        return;
    }

    // Run network subsystems

    NW_CL_Run();
    NW_SV_Run();

    // check time
    nowtime = GetAdjustedTime() / ticdup;
    newtics = nowtime - lasttime;

    lasttime = nowtime;

    if (skiptics <= newtics)
    {
        newtics -= skiptics;
        skiptics = 0;
    }
    else
    {
        skiptics -= newtics;
        newtics = 0;
    }

    // build new ticcmds for console player

    for (i = 0; i < newtics; i++)
    {
        if (!BuildNewTic())
        {
            break;
        }
    }
}

static void D_Disconnected(void)
{
    // In drone mode, the game cannot continue once disconnected.

    if (drone)
    {
        I_Error("Disconnected from server in drone mode.");
    }

    // disconnected from server

    I_Printf(VB_WARNING, "Disconnected from server.");
}

//
// Invoked by the network engine when a complete set of ticcmds is
// available.
//

void D_ReceiveTic(ticcmd_t *ticcmds, boolean *players_mask)
{
    int i;

    // Disconnected from server?

    if (ticcmds == NULL || players_mask == NULL)
    {
        D_Disconnected();
        return;
    }

    if (rollback_enabled)
    {
        RB_ReceiveTic(recvtic, ticcmds, players_mask);
    }

    // ticdata is also filled during rollback: intermission and other
    // non-level states run in lockstep and take the commands from there.

    for (i = 0; i < NW_MAXPLAYERS; ++i)
    {
        if (!drone && i == localplayer)
        {
            // This is us.  Don't overwrite it.
        }
        else
        {
            ticdata[recvtic % BACKUPTICS].cmds[i] = ticcmds[i];
            ticdata[recvtic % BACKUPTICS].ingame[i] = players_mask[i];
        }
    }

    ++recvtic;
}

//
// Start game loop
//
// Called after the screen is set but before the game starts running.
//

void D_StartGameLoop(void)
{
    lasttime = GetAdjustedTime() / ticdup;
}

// Restart the tic clock. Needed when a network game begins in the middle of a
// session: the server's tic numbering starts at zero, so gametic and maketic
// have to as well.

void D_ResetTicState(void)
{
    gametic = 0;
    maketic = 0;
    lasttime = 0;

    pace_last_ms = I_GetTimeMS();
    pace_slow_ms = 0;
    pace_frac = 0;
    pace_active = false;

    I_SetTimeOffsetMS(0);
}

// The clock is put one tic behind instead of using the stale command line
// startup behaviour (where lasttime is zero and a whole backlog of tics is
// built at once): the level then starts at its first frame, and only one
// ticcmd is sent to the server to get the game going.

void D_RunFirstTic(void)
{
    const uint32_t start = I_GetTimeMS();

    lasttime = GetAdjustedTime() / ticdup - 1;

    while (gametic == 0
           && (int)(I_GetTimeMS() - start) < FIRST_TIC_TIMEOUT_MS)
    {
        TryRunTics();

        if (gametic == 0)
        {
            I_Sleep(1);
        }
    }
}

//
// Block until the game start message is received from the server.
//

static void BlockUntilStart(nw_gamesettings_t *settings,
                            netgame_startup_callback_t callback)
{
    while (!NW_CL_GetSettings(settings))
    {
        NW_CL_Run();
        NW_SV_Run();

        if (!nw_client_connected)
        {
            I_Error("Lost connection to server");
        }

        if (callback != NULL
            && !callback(nw_client_wait_data.ready_players,
                         nw_client_wait_data.num_players))
        {
            I_Error("Netgame startup aborted.");
        }

        I_Sleep(100);
    }
}

void D_StartNetGame(nw_gamesettings_t *settings,
                    netgame_startup_callback_t callback)
{
    int i;

    offsetms = 0;
    recvtic = 0;

    settings->consoleplayer = 0;
    settings->num_players = 1;
    settings->player_classes[0] = player_class;

    settings->new_sync = !M_ParmExists("-oldsync");

    i = M_CheckParmWithArgs("-extratics", 1);

    if (i > 0)
    {
        settings->extratics = M_ParmArgToInt(i);
    }
    else
    {
        // Two previous tics per packet survive two consecutive lost
        // packets; one extra tic only survives a single loss.

        settings->extratics = 2;
    }

    i = M_CheckParmWithArgs("-dup", 1);

    if (i > 0)
    {
        settings->ticdup = M_ParmArgToInt(i);
    }
    else
    {
        settings->ticdup = 1;
    }

    if (nw_client_connected)
    {
        // Send our game settings and block until game start is received
        // from the server.

        NW_CL_StartGame(settings);
        BlockUntilStart(settings, callback);

        // Read the game settings that were received.

        NW_CL_GetSettings(settings);
    }

    if (drone)
    {
        settings->consoleplayer = 0;
    }

    // Set the local player and playeringame[] values.

    localplayer = settings->consoleplayer;

    for (i = 0; i < NW_MAXPLAYERS; ++i)
    {
        local_playeringame[i] = i < settings->num_players;
    }

    // Copy settings to global variables.

    ticdup = settings->ticdup;
    new_sync = settings->new_sync;

    if (ticdup < 1)
    {
        I_Error("invalid ticdup value (%d)", ticdup);
    }

    RB_Init(localplayer);
}

boolean D_InitNetGame(nw_connect_data_t *connect_data)
{
    boolean server = M_CheckParm("-server") > 0
                     || M_CheckParm("-privateserver") > 0;

    return D_InitNetGameParams(server, NULL, true, connect_data, NULL, 0);
}

// Record why a connection attempt failed. The multiplayer menu shows it, so
// the server's own reject text reaches the player.

static void SetConnectError(char *error, size_t error_size, const char *text)
{
    if (error != NULL && error_size > 0 && text != NULL)
    {
        M_StringCopy(error, text, error_size);
    }
}

// Connect to a server or start one. When fatal is false, connection
// failures are reported and false is returned instead of exiting.

boolean D_InitNetGameParams(boolean server, const char *connect_addr,
                            boolean fatal, nw_connect_data_t *connect_data,
                            char *error, size_t error_size)
{
    boolean result = false;
    nw_addr_t *addr = NULL;
    int i;

    if (error != NULL && error_size > 0)
    {
        error[0] = '\0';
    }

    // Call D_QuitNetGame on exit:

    static boolean exit_handler_registered;

    if (!exit_handler_registered)
    {
        I_AtExit(D_QuitNetGame, true);
        exit_handler_registered = true;
    }

    player_class = connect_data->player_class;

    if (server)
    {
        NW_SV_Init();
        NW_SV_AddModule(&nw_loop_server_module);
        NW_SV_AddModule(&nw_sdl_module);
        NW_SV_RegisterWithMaster();

        nw_loop_client_module.InitClient();
        addr = nw_loop_client_module.ResolveAddress(NULL);
        NW_ReferenceAddress(addr);
    }
    else if (connect_addr != NULL)
    {
        nw_sdl_module.InitClient();
        addr = nw_sdl_module.ResolveAddress(connect_addr);
        NW_ReferenceAddress(addr);

        if (addr == NULL)
        {
            if (fatal)
            {
                I_Error("Unable to resolve '%s'\n", connect_addr);
            }

            I_Printf(VB_WARNING, "Unable to resolve '%s'", connect_addr);

            if (error != NULL && error_size > 0)
            {
                M_snprintf(error, error_size, "Unable to resolve '%s'",
                           connect_addr);
            }

            return false;
        }
    }
    else
    {
        i = M_CheckParm("-autojoin");

        if (i > 0)
        {
            addr = NW_FindLANServer();

            if (addr == NULL)
            {
                if (fatal)
                {
                    I_Error("No server found on local LAN");
                }

                I_Printf(VB_WARNING, "No server found on local LAN");
                SetConnectError(error, error_size,
                                "No server found on local LAN");
                return false;
            }
        }

        i = M_CheckParmWithArgs("-connect", 1);

        if (i > 0)
        {
            nw_sdl_module.InitClient();
            addr = nw_sdl_module.ResolveAddress(myargv[i + 1]);
            NW_ReferenceAddress(addr);

            if (addr == NULL)
            {
                if (fatal)
                {
                    I_Error("Unable to resolve '%s'\n", myargv[i + 1]);
                }

                I_Printf(VB_WARNING, "Unable to resolve '%s'", myargv[i + 1]);

                if (error != NULL && error_size > 0)
                {
                    M_snprintf(error, error_size, "Unable to resolve '%s'",
                               myargv[i + 1]);
                }

                return false;
            }
        }
    }

    if (addr != NULL)
    {
        if (M_CheckParm("-drone") > 0)
        {
            connect_data->drone = true;
        }

        if (!NW_CL_Connect(addr, connect_data))
        {
            if (fatal)
            {
                I_Error("Failed to connect to %s:\n%s\n",
                        NW_AddrToString(addr), nw_client_reject_reason);
            }

            I_Printf(VB_WARNING, "Failed to connect to %s:\n%s",
                     NW_AddrToString(addr), nw_client_reject_reason);
            NW_ReleaseAddress(addr);

            // The server's own reject text, when it sent one.
            SetConnectError(error, error_size,
                            nw_client_reject_reason != NULL
                                ? nw_client_reject_reason
                                : "Could not connect to the server.");

            return false;
        }

        I_Printf(VB_INFO, "D_InitNetGame: Connected to %s",
                 NW_AddrToString(addr));
        NW_ReleaseAddress(addr);

        result = true;
    }

    // Nothing more specific was recorded: the local server could not be
    // started, or no address was given at all.

    if (!result && error != NULL && error_size > 0 && error[0] == '\0')
    {
        SetConnectError(error, error_size,
                        server ? "Could not start the server."
                               : "Could not connect to the server.");
    }

    return result;
}

boolean D_CheckNetConnect(void)
{
    return nw_client_connected;
}

void D_CheckNetPlaybackSkip(void)
{
    if (!nw_client_connected)
    {
        return;
    }

    if (singletics || fastdemo || PLAYBACK_SKIP)
    {
        I_Printf(VB_INFO,
                 "Demo playback skipping is suppressed in network game.");
        singletics = false;
        fastdemo = false;
        timingdemo = false;
        playback_warp = -1;
        playback_skiptics = 0;
    }
}

//
// D_QuitNetGame
// Called before quitting to leave a net game
// without hanging the other players
//
void D_QuitNetGame(void)
{
    RB_Shutdown();
    NW_SV_Shutdown();
    NW_CL_Disconnect();
    nw_sdl_module.Shutdown();
}

static int GetLowTic(void)
{
    int lowtic;

    lowtic = maketic;

    // Until the launch message arrives, the client is not part of the game
    // yet and keeps running on its own tic clock.

    if (nw_client_connected && !MP_WaitScreenActive())
    {
        if (drone || recvtic < lowtic)
        {
            lowtic = recvtic;
        }
    }

    return lowtic;
}

static int frameon;
static int frameskip[4];
static int oldnettics;

static void OldNetSync(void)
{
    unsigned int i;
    int keyplayer = -1;

    frameon++;

    // ideally maketic should be 1 - 3 tics above lowtic
    // if we are consistantly slower, speed up time

    for (i = 0; i < NW_MAXPLAYERS; i++)
    {
        if (local_playeringame[i])
        {
            keyplayer = i;
            break;
        }
    }

    if (keyplayer < 0)
    {
        // If there are no players, we can never advance anyway

        return;
    }

    if (localplayer == keyplayer)
    {
        // the key player does not adapt
    }
    else
    {
        if (maketic <= recvtic)
        {
            lasttime--;
            // printf ("-");
        }

        frameskip[frameon & 3] = oldnettics > recvtic;
        oldnettics = maketic;

        if (frameskip[0] && frameskip[1] && frameskip[2] && frameskip[3])
        {
            skiptics = 1;
            // printf ("+");
        }
    }
}

// Returns true if there are players in the game:

static boolean PlayersInGame(void)
{
    boolean result = false;
    unsigned int i;

    // If we are connected to a server, check if there are any players
    // in the game.

    if (nw_client_connected)
    {
        for (i = 0; i < NW_MAXPLAYERS; ++i)
        {
            result = result || local_playeringame[i];
        }
    }

    // Whether single or multi-player, unless we are running as a drone,
    // we are in the game.

    if (!drone)
    {
        result = true;
    }

    return result;
}

int D_GetPlayersInNetGame(void)
{
    int i;
    int result = 0;

    if (nw_client_connected)
    {
        for (i = 0; i < NW_MAXPLAYERS; ++i)
        {
            if (local_playeringame[i])
            {
                ++result;
            }
        }
    }

    return result;
}

// When using ticdup, certain values must be cleared out when running
// the duplicate ticcmds.

static void TicdupSquash(ticcmd_set_t *set)
{
    ticcmd_t *cmd;
    unsigned int i;

    for (i = 0; i < NW_MAXPLAYERS; ++i)
    {
        cmd = &set->cmds[i];
        cmd->chatchar = 0;
        if (cmd->buttons & BT_SPECIAL)
        {
            cmd->buttons = 0;
        }
    }
}

// When running in single player mode, clear all the ingame[] array
// except the local player.

static void SinglePlayerClear(ticcmd_set_t *set)
{
    unsigned int i;

    for (i = 0; i < NW_MAXPLAYERS; ++i)
    {
        if (i != localplayer)
        {
            set->ingame[i] = false;
        }
    }
}

//
// TryRunTics
//

void D_RunTic(ticcmd_t *cmds, boolean *ingame);

//
// Rollback variant of TryRunTics(). The simulation runs ahead of the
// confirmed data using predicted inputs for remote players. When the
// confirmed data turns out to differ, the state is restored from the
// newest keyframe and the tics are resimulated.
//

static void TryRunTicsRollback(void)
{
    int counts;

    // Pace the tic clock and report the prediction state even on frames
    // that run no tic at all: a stalled client is exactly the case both
    // exist for.

    UpdatePacing();
    RB_LogStats();

    // Build local input and pump the network. Received tics may
    // schedule a rollback.

    NetUpdate();

    // Resolve mispredictions before running any new tics.

    if (RB_NeedsRollback())
    {
        int start_tic, end_tic;

        if (RB_BeginRollback(&start_tic, &end_tic))
        {
            rollback_resim = true;

            // Exits are committed only once confirmed, and intermission
            // runs in lockstep, so a rollback never crosses a transition:
            // every resimulated tic is a level tic with a keyframe.

            for (int i = start_tic; i < end_tic; ++i)
            {
                ticcmd_t cmds[NW_MAXPLAYERS];
                boolean ingame[NW_MAXPLAYERS];

                RB_PrepareTic(i, &ticdata[i % BACKUPTICS].cmds[localplayer],
                              cmds, ingame);
                RB_MaybeSaveKeyframe(i);

                memcpy(local_playeringame, ingame, sizeof(local_playeringame));

                D_RunTic(cmds, ingame);
                gametic += ticdup;
            }

            rollback_resim = false;
        }
    }

    // Release confirmed presentation here as well: a pending exit must be
    // committed even on frames that run no tic.

    RB_DispatchEvents();

    // Decide how many tics to run.

    counts = RB_RunLimit() - gametic / ticdup;

    if (counts < 1)
    {
        int entertic;

        // [AM] If we've uncapped the framerate and there are no tics
        //      to run, return early instead of waiting around.

        if (uncapped && screenvisible)
        {
            return;
        }

        // Wait for new tics, but don't stay in here forever - give
        // the menu a chance to work.

        entertic = I_GetTime() / ticdup;

        while (counts < 1)
        {
            NetUpdate();

            // A rollback scheduled while waiting must be resolved
            // before any further tic runs on top of the diverged
            // state.

            if (RB_NeedsRollback())
            {
                return;
            }

            RB_DispatchEvents();

            counts = RB_RunLimit() - gametic / ticdup;

            if (counts > 0)
            {
                break;
            }

            if (I_GetTime() / ticdup - entertic >= MAX_NETGAME_STALL_TICS)
            {
                return;
            }

            I_Sleep(1);
        }
    }

    while (counts-- > 0)
    {
        const int tic = gametic / ticdup;
        ticcmd_t cmds[NW_MAXPLAYERS];
        boolean ingame[NW_MAXPLAYERS];

        // The limit may have shrunk below the initial count, for
        // example after the game left the predictable state. Never
        // run a predicted tic once prediction is no longer allowed:
        // a transition must only be applied to confirmed tics.

        if (tic >= RB_RunLimit())
        {
            break;
        }

        RB_PrepareTic(tic, &ticdata[tic % BACKUPTICS].cmds[localplayer],
                      cmds, ingame);
        RB_MaybeSaveKeyframe(tic);

        memcpy(local_playeringame, ingame, sizeof(local_playeringame));

        D_RunTic(cmds, ingame);
        gametic += ticdup;

        NetUpdate(); // check for new console commands

        RB_DispatchEvents();

        // Resolve a newly detected misprediction before running more
        // tics; the next call will roll back first.

        if (RB_NeedsRollback())
        {
            break;
        }

        // A committed exit is processed by G_Ticker of the transition tic;
        // once that tic has left the level, intermission runs in lockstep.

        if (gamestate != GS_LEVEL)
        {
            break;
        }
    }

    // killough 3/16/98: change consoleplayer to displayplayer
    S_UpdateSounds(players[displayplayer].mo); // move positional sounds
}

void TryRunTics(void)
{
    int i;
    int lowtic;
    int entertic;
    static int oldentertics;
    int realtics;
    int availabletics;
    int counts;

    if (rollback_enabled && nw_client_connected && !drone
        && !MP_WaitScreenActive() && gamestate == GS_LEVEL)
    {
        TryRunTicsRollback();
        return;
    }

    // Intermission and other non-level states run in lockstep: lag there
    // does not matter, so no prediction or rollback is used.

    if (rollback_enabled && gamestate != GS_LEVEL)
    {
        ResetRollbackPacing();
    }

// [AM] If we've uncapped the framerate and there are no tics
//      to run, return early instead of waiting around.
#define return_early (uncapped && counts == 0 && screenvisible)

    // get real tics
    entertic = I_GetTime() / ticdup;
    realtics = entertic - oldentertics;
    oldentertics = entertic;

    // in singletics mode, run a single tic every time this function
    // is called.

    if (singletics)
    {
        BuildNewTic();
    }
    else
    {
        NetUpdate();
    }

    if (rollback_enabled)
    {
        RB_DispatchEvents();
    }

    lowtic = GetLowTic();

    availabletics = lowtic - gametic / ticdup;

    // decide how many tics to run

    if (new_sync)
    {
        counts = availabletics;

        // [AM] If we've uncapped the framerate and there are no tics
        //      to run, return early instead of waiting around.
        if (return_early)
        {
            return;
        }
    }
    else
    {
        // decide how many tics to run
        if (realtics < availabletics - 1)
        {
            counts = realtics + 1;
        }
        else if (realtics < availabletics)
        {
            counts = realtics;
        }
        else
        {
            counts = availabletics;
        }

        // [AM] If we've uncapped the framerate and there are no tics
        //      to run, return early instead of waiting around.
        if (return_early)
        {
            return;
        }

        if (counts < 1)
        {
            counts = 1;
        }

        if (nw_client_connected)
        {
            OldNetSync();
        }
    }

    if (counts < 1)
    {
        counts = 1;
    }

    // wait for new tics if needed
    while (!PlayersInGame() || lowtic < gametic / ticdup + counts)
    {
        NetUpdate();

        lowtic = GetLowTic();

        if (lowtic < gametic / ticdup)
        {
            I_Error("lowtic < gametic");
        }

        // Still no tics to run? Sleep until some are available.
        if (lowtic < gametic / ticdup + counts)
        {
            // If we're in a netgame, we might spin forever waiting for
            // new network data to be received. So don't stay in here
            // forever - give the menu a chance to work.
            if (I_GetTime() / ticdup - entertic >= MAX_NETGAME_STALL_TICS)
            {
                return;
            }

            I_Sleep(1);
        }
    }

    // run the count * ticdup dics
    while (counts--)
    {
        ticcmd_set_t *set;

        if (!PlayersInGame())
        {
            return;
        }

        set = &ticdata[(gametic / ticdup) % BACKUPTICS];

        if (!nw_client_connected)
        {
            SinglePlayerClear(set);
        }

        for (i = 0; i < ticdup; i++)
        {
            if (gametic / ticdup > lowtic)
            {
                I_Error("gametic > lowtic");
            }

            memcpy(local_playeringame, set->ingame, sizeof(local_playeringame));

            D_RunTic(set->cmds, set->ingame);
            gametic++;

            // modify command for duplicated tics

            TicdupSquash(set);
        }

        NetUpdate(); // check for new console commands
    }

    // killough 3/16/98: change consoleplayer to displayplayer
    S_UpdateSounds(players[displayplayer].mo); // move positional sounds
}
