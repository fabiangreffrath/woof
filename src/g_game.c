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
// DESCRIPTION:  none
//
//-----------------------------------------------------------------------------

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_map.h"
#include "config.h"
#include "d_event.h"
#include "d_main.h"
#include "d_player.h"
#include "d_ticcmd.h"
#include "deh_bex_partimes.h"
#include "deh_misc.h"
#include "deh_strings.h"
#include "doomdata.h"
#include "doomdef.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "doomtype.h"
#include "f_finale.h"
#include "f_wipe.h"
#include "g_compatibility.h"
#include "g_demo.h"
#include "g_game.h"
#include "g_input.h"
#include "g_nextweapon.h"
#include "g_rewind.h"
#include "g_skillinfo.h"
#include "g_umapinfo.h"
#include "hu_chat.h"
#include "hu_command.h"
#include "hu_message.h"
#include "hu_obituary.h"
#include "i_gamepad.h"
#include "i_gyro.h"
#include "i_input.h"
#include "i_printf.h"
#include "i_richpresence.h"
#include "i_rumble.h"
#include "i_system.h"
#include "i_timer.h"
#include "i_video.h"
#include "info.h"
#include "m_argv.h"
#include "m_array.h"
#include "m_config.h"
#include "m_input.h"
#include "m_io.h"
#include "m_json.h"
#include "m_misc.h"
#include "m_random.h"
#include "m_swap.h" // [FG] LONG
#include "mn_csmenu.h"
#include "mn_menu.h"
#include "mn_options.h"
#include "mn_snapshot.h"
#include "nw_defs.h"
#include "p_dirty.h"
#include "p_enemy.h"
#include "p_inter.h"
#include "p_keyframe.h"
#include "p_map.h"
#include "p_maputl.h"
#include "p_mobj.h"
#include "p_overunder.h"
#include "p_pspr.h"
#include "p_saveg.h"
#include "p_setup.h"
#include "p_tick.h"
#include "p_user.h"
#include "r_data.h"
#include "r_defs.h"
#include "r_draw.h"
#include "r_main.h"
#include "r_sky.h"
#include "r_state.h"
#include "rb_present.h"
#include "rb_rollback.h"
#include "s_musinfo.h"
#include "s_sound.h"
#include "sounds.h"
#include "st_stuff.h"
#include "st_widgets.h"
#include "statdump.h" // [FG] StatCopy()
#include "tables.h"
#include "v_palette.h"
#include "w_wad.h"
#include "wi_stuff.h"
#include "ws_stuff.h"
#include "z_zone.h"

#include "miniz.h"

#define SAVEGAMESIZE   0x20000
#define SAVESTRINGSIZE 24
#define MIN_MAXPLAYERS 32

size_t savegamesize = SAVEGAMESIZE; // killough

static byte     consistancy[MAXPLAYERS][BACKUPTICS];

gameaction_t    gameaction;
gamestate_t     gamestate;
skill_t         gameskill;
int             gameepisode;
int             gamemap;
mapentry_t*     gamemapinfo;

boolean         secretexit;

// If non-zero, exit the level after this number of minutes.
int             timelimit;

int             paused;
static boolean  sendpause;     // send a pause event next tic
static boolean  sendsave;      // send a save event next tic
static boolean  sendreload;    // send a reload level event next tic
static boolean  sendjoin;      // send a join demo event next tic
boolean         usergame;      // ok to save / end game
boolean         nodrawers;     // for comparative timing purposes
boolean         noblit;        // for comparative timing purposes
int             starttime;     // for comparative timing purposes
boolean         viewactive;
int             deathmatch;    // only if started as net death
boolean         netgame;       // only true if packets are broadcast
boolean         solonet;
boolean         playeringame[MAXPLAYERS];
player_t        players[MAXPLAYERS];
int             consoleplayer; // player taking events and displaying
int             displayplayer; // view being displayed
int             gametic;
int             levelstarttic; // gametic at level start
int             boom_basetic;  // killough 9/29/98: for demo sync
int             true_basetic;
int             totalkills, totalitems, totalsecret;    // for intermission
int             max_kill_requirement; // DSDA UV Max category requirements
int             totalleveltimes; // [FG] total time for all completed levels
boolean         precache = true;      // if true, load all graphics at start
wbstartstruct_t wminfo;               // parms for world map / intermission
boolean         haswolflevels = false;// jff 4/18/98 wolf levels present
byte            *savebuffer;
boolean         autorun = false;      // always running?          // phares
boolean         autostrafe50;
boolean         novert = false;
boolean         freelook = false;
// killough 4/13/98: Make clock rate adjustable by scale factor
int             realtic_clock_rate = 100;
static boolean  doom_weapon_toggles;

// ID24 exit line specials
boolean reset_inventory = false;

//
// controls (have defaults)
//
int key_escape = KEY_ESCAPE; // phares 4/13/98
int key_help = KEY_F1;       // phares 4/13/98

// [FG] double click acts as "use"
static boolean dclick_use;

#define MAXPLMOVE      (forwardmove[1])
#define TURBOTHRESHOLD 0x32
#define SLOWTURNTICS   6
#define QUICKREVERSE   32768 // 180 degree reverse                    // phares

fixed_t forwardmove[2] = {0x19, 0x32};
fixed_t default_sidemove[2] = {0x18, 0x28};
fixed_t *sidemove = default_sidemove;
static const fixed_t angleturn[3] = {640, 1280, 320}; // + slow turn

boolean gamekeydown[NUMKEYS];
static int turnheld; // for accelerative turning

boolean mousebuttons[NUM_MOUSE_BUTTONS];

// mouse values are used once
static float mousex;
static float mousey;
static boolean dclick;

static ticcmd_t basecmd;

boolean joybuttons[NUM_GAMEPAD_BUTTONS];

static int savegameslot = -1;
static int savegamepage;
static char savedescription[SAVESTRINGSIZE];

static boolean save_autosave;
static boolean autosave;

// jff 3/24/98 declare startskill external, define defaultskill here
int default_skill; // note 1-based

// killough 2/8/98: make corpse queue variable in size
int bodyqueslot, bodyquesize, default_bodyquesize; // killough 2/8/98, 10/98

// Player corpse queue, indexed modulo bodyquesize. This is part of the
// simulation state that rollback must be able to restore.
mobj_t **bodyque;
int bodyque_capacity;

void G_ResizeBodyQueue(int size)
{
    if (size <= 0 || size <= bodyque_capacity)
    {
        return;
    }

    bodyque = Z_Realloc(bodyque, size * sizeof(*bodyque), PU_STATIC, 0);
    memset(bodyque + bodyque_capacity, 0,
           (size - bodyque_capacity) * sizeof(*bodyque));
    bodyque_capacity = size;
}

static weapontype_t LastWeapon(void)
{
    const weapontype_t weapon = players[consoleplayer].lastweapon;

    if (weapon < wp_fist || weapon >= NUMWEAPONS || !G_WeaponSelectable(weapon))
    {
        return wp_nochange;
    }

    if (demo_compatibility && weapon == wp_supershotgun)
    {
        return wp_shotgun;
    }

    return weapon;
}

static weapontype_t WeaponSSG(void)
{
    const player_t *player = &players[consoleplayer];

    if (!ALLOW_SSG || !player->weaponowned[wp_supershotgun])
    {
        return wp_nochange;
    }

    if (!demo_compatibility)
    {
        return wp_supershotgun;
    }

    if (player->pendingweapon != wp_supershotgun
        && player->readyweapon != wp_supershotgun)
    {
        return wp_shotgun;
    }

    return wp_nochange;
}

void G_SetTimeScale(void)
{
    if (compat.strict || D_CheckNetConnect())
    {
        I_SetTimeScale(100);
        return;
    }

    int time_scale = realtic_clock_rate;

    int p = M_CheckParmWithArgs("-speed", 1);

    if (p)
    {
        time_scale = M_ParmArgToInt(p);
        if (time_scale < 10 || time_scale > 1000)
        {
            I_Error(
                "Invalid parameter '%d' for -speed, valid values are 10-1000.",
                time_scale);
        }
    }

    I_SetTimeScale(time_scale);

    I_ResetDRS();
    setrefreshneeded = true;
}

static void ClearLocalView(void)
{
    memset(&localview, 0, sizeof(localview));
}

static void UpdateLocalView_FakeLongTics(void)
{
    localview.angle -= localview.angleoffset << FRACBITS;
    localview.rawangle -= localview.angleoffset;
    localview.angleoffset = 0;
    localview.pitch = 0;
    localview.rawpitch = 0.0;
    localview.oldlerpangle = localview.lerpangle;
    localview.lerpangle = localview.angle;
}

static void (*UpdateLocalView)(void);

void G_UpdateLocalViewFunction(void)
{
    if (lowres_turn && fake_longtics)
    {
        UpdateLocalView = UpdateLocalView_FakeLongTics;
    }
    else
    {
        UpdateLocalView = ClearLocalView;
    }
}

//
// ApplyQuickstartCache
// When recording a demo and the map is reloaded, cached input from a circular
// buffer can be applied prior to the screen wipe. Adapted from DSDA-Doom.
//

static int quickstart_cache_tics;
static boolean quickstart_queued;
static float axis_turn_tic;
static float gyro_turn_tic;
static float mousex_tic;

static void ClearQuickstartTic(void)
{
    axis_turn_tic = 0.0f;
    gyro_turn_tic = 0.0f;
    mousex_tic = 0.0f;
}

static void ApplyQuickstartCache(ticcmd_t *cmd, boolean strafe)
{
    static float axis_turn_cache[TICRATE];
    static float gyro_turn_cache[TICRATE];
    static float mousex_cache[TICRATE];
    static short angleturn_cache[TICRATE];
    static int index;

    if (quickstart_cache_tics < 1)
    {
        return;
    }

    if (quickstart_queued)
    {
        axes[AXIS_TURN] = 0.0f;
        gyro_axes[GYRO_TURN] = 0.0f;
        mousex = 0.0f;

        if (strafe)
        {
            for (int i = 0; i < quickstart_cache_tics; i++)
            {
                axes[AXIS_TURN] += axis_turn_cache[i];
                gyro_axes[GYRO_TURN] += gyro_turn_cache[i];
                mousex += mousex_cache[i];
            }

            cmd->angleturn = 0;
            localview.rawangle = 0.0;
        }
        else
        {
            short result = 0;

            for (int i = 0; i < quickstart_cache_tics; i++)
            {
                result += angleturn_cache[i];
            }

            cmd->angleturn = G_CarryAngleTic(result);
            localview.rawangle = cmd->angleturn;
        }

        memset(axis_turn_cache, 0, sizeof(axis_turn_cache));
        memset(gyro_turn_cache, 0, sizeof(gyro_turn_cache));
        memset(mousex_cache, 0, sizeof(mousex_cache));
        memset(angleturn_cache, 0, sizeof(angleturn_cache));
        index = 0;

        quickstart_queued = false;
    }
    else
    {
        axis_turn_cache[index] = axis_turn_tic;
        gyro_turn_cache[index] = gyro_turn_tic;
        mousex_cache[index] = mousex_tic;
        angleturn_cache[index] = cmd->angleturn;
        index = (index + 1) % quickstart_cache_tics;
    }
}

void G_PrepMouseTiccmd(void)
{
    if (mousex && !M_InputGameActive(input_strafe))
    {
        localview.rawangle -= G_CalcMouseAngle(mousex);
        basecmd.angleturn = G_CarryAngle(localview.rawangle);
        mousex = 0.0f;
    }

    if (mousey && freelook)
    {
        localview.rawpitch += G_CalcMousePitch(mousey);
        basecmd.pitch = G_CarryPitch(localview.rawpitch);
        mousey = 0.0f;
    }
}

void G_PrepGamepadTiccmd(void)
{
    if (I_UseGamepad())
    {
        const boolean strafe = M_InputGameActive(input_strafe);

        I_CalcGamepadAxes(strafe);
        axis_turn_tic = axes[AXIS_TURN];

        if (axes[AXIS_TURN] && !strafe)
        {
            localview.rawangle -= G_CalcGamepadAngle();
            basecmd.angleturn = G_CarryAngle(localview.rawangle);
            axes[AXIS_TURN] = 0.0f;
        }

        if (axes[AXIS_LOOK] && freelook)
        {
            localview.rawpitch -= G_CalcGamepadPitch();
            basecmd.pitch = G_CarryPitch(localview.rawpitch);
            axes[AXIS_LOOK] = 0.0f;
        }
    }
}

void G_PrepGyroTiccmd(void)
{
    if (I_UseGamepad())
    {
        I_CalcGyroAxes(M_InputGameActive(input_strafe));
        gyro_turn_tic = gyro_axes[GYRO_TURN];

        if (gyro_axes[GYRO_TURN])
        {
            localview.rawangle += gyro_axes[GYRO_TURN];
            basecmd.angleturn = G_CarryAngle(localview.rawangle);
            gyro_axes[GYRO_TURN] = 0.0f;
        }

        if (gyro_axes[GYRO_LOOK])
        {
            localview.rawpitch += gyro_axes[GYRO_LOOK];
            basecmd.pitch = G_CarryPitch(localview.rawpitch);
            gyro_axes[GYRO_LOOK] = 0.0f;
        }
    }
}

static void AdjustWeaponSelection(int *newweapon)
{
    // killough 3/22/98: For network and demo consistency with the
    // new weapons preferences, we must do the weapons switches here
    // instead of in p_user.c. But for old demos we must do it in
    // p_user.c according to the old rules. Therefore demo_compatibility
    // determines where the weapons switch is made.

    // killough 2/8/98:
    // Allow user to switch to fist even if they have chainsaw.
    // Switch to fist or chainsaw based on preferences.
    // Switch to shotgun or SSG based on preferences.
    //
    // killough 10/98: make SG/SSG and Fist/Chainsaw
    // weapon toggles optional

    const player_t *player = &players[consoleplayer];

    // only select chainsaw from '1' if it's owned, it's
    // not already in use, and the player prefers it or
    // the fist is already in use, or the player does not
    // have the berserker strength.

    if (*newweapon == wp_fist && player->weaponowned[wp_chainsaw]
        && player->readyweapon != wp_chainsaw
        && (player->readyweapon == wp_fist || !player->powers[pw_strength]
            || P_WeaponPreferred(wp_chainsaw, wp_fist)))
    {
        *newweapon = wp_chainsaw;
    }

    // Select SSG from '3' only if it's owned and the player
    // does not have a shotgun, or if the shotgun is already
    // in use, or if the SSG is not already in use and the
    // player prefers it.

    if (*newweapon == wp_shotgun && ALLOW_SSG
        && player->weaponowned[wp_supershotgun]
        && (!player->weaponowned[wp_shotgun]
            || player->readyweapon == wp_shotgun
            || (player->readyweapon != wp_supershotgun
                && P_WeaponPreferred(wp_supershotgun, wp_shotgun))))
    {
        *newweapon = wp_supershotgun;
    }

    // killough 2/8/98, 3/22/98 -- end of weapon selection changes
}

static boolean FilterDeathUseAction(void)
{
    // The local death is simulated ahead of its confirmation; the death
    // actions must not consume input before the death is final.
    const boolean dead = players[consoleplayer].playerstate == PST_DEAD
                         && (!rollback_enabled || RB_LocalDeathConfirmed());

    if (dead && gamestate == GS_LEVEL)
    {
        switch (death_use_action)
        {
            case DEATH_USE_ACTION_NOTHING:
                return true;

            case DEATH_USE_ACTION_LAST_SAVE:
                if (!demoplayback && !demorecording && !netgame
                    && death_use_state == DEATH_USE_STATE_INACTIVE)
                {
                    death_use_state = DEATH_USE_STATE_PENDING;
                }
                return true;

            default:
                break;
        }
    }

    return false;
}

//
// G_BuildTiccmd
// Builds a ticcmd from all of the available inputs
// or reads it from the demo buffer.
// If recording a demo, write it out
//

void G_BuildTiccmd(ticcmd_t *cmd)
{
    const boolean strafe = M_InputGameActive(input_strafe);
    const boolean turnleft = M_InputGameActive(input_turnleft);
    const boolean turnright = M_InputGameActive(input_turnright);
    // [FG] speed key inverts autorun
    const int speed = autorun ^ M_InputGameActive(input_speed); // phares
    int angle = 0;
    int forward = 0;
    int side = 0;
    int newweapon; // phares

    static boolean done_autoswitch = false;

    G_DemoSkipTics();

    if (!G_RawInputActive())
    {
        G_PrepMouseTiccmd();
        G_PrepGamepadTiccmd();
        G_PrepGyroTiccmd();
    }

    memcpy(cmd, &basecmd, sizeof(*cmd));
    memset(&basecmd, 0, sizeof(basecmd));

    ApplyQuickstartCache(cmd, strafe);

    cmd->consistancy = consistancy[consoleplayer][maketic % BACKUPTICS];

    // Composite input

    // turn 180 degrees in one keystroke?                           // phares
    if (compat.allow_reverse && M_InputGameActive(input_reverse))
    {
        angle += QUICKREVERSE;
        M_InputGameDeactivate(input_reverse);
    }

    // let movement keys cancel each other out
    if (turnleft || turnright)
    {
        turnheld += ticdup;

        if (strafe)
        {
            if (!cmd->angleturn)
            {
                if (turnright)
                {
                    side += sidemove[speed];
                }
                if (turnleft)
                {
                    side -= sidemove[speed];
                }
            }
        }
        else
        {
            // use two stage accelerative turning on the keyboard and joystick
            const int tspeed = ((turnheld < SLOWTURNTICS) ? 2 : speed);

            if (turnright)
            {
                angle -= angleturn[tspeed];
            }
            if (turnleft)
            {
                angle += angleturn[tspeed];
            }
        }
    }
    else
    {
        turnheld = 0;
    }

    if (M_InputGameActive(input_forward))
    {
        forward += forwardmove[speed];
    }
    if (M_InputGameActive(input_backward))
    {
        forward -= forwardmove[speed];
    }
    if (M_InputGameActive(input_straferight))
    {
        side += sidemove[speed];
    }
    if (M_InputGameActive(input_strafeleft))
    {
        side -= sidemove[speed];
    }

    // Gamepad

    if (I_UseGamepad())
    {
        if (axes[AXIS_TURN] && strafe && !cmd->angleturn)
        {
            side += G_CalcGamepadSideTurn(speed);
        }

        if (axes[AXIS_STRAFE])
        {
            side += G_CalcGamepadSideStrafe(speed);
        }

        if (axes[AXIS_FORWARD])
        {
            forward -= G_CalcGamepadForward(speed);
        }
    }

    // Mouse

    if (mousex && strafe && !cmd->angleturn)
    {
        const double mouseside = G_CalcMouseSide(mousex);
        side += G_CarrySide(mouseside);
    }

    if (mousey && !freelook && !novert)
    {
        const double mousevert = G_CalcMouseVert(mousey);
        forward += G_CarryVert(mousevert);
    }

    // Update/reset

    if (angle)
    {
        const short old_angleturn = cmd->angleturn;
        cmd->angleturn = G_CarryAngleTic(localview.rawangle + angle);
        cmd->ticangleturn = cmd->angleturn - old_angleturn;
    }

    if (forward > MAXPLMOVE)
    {
        forward = MAXPLMOVE;
    }
    else if (forward < -MAXPLMOVE)
    {
        forward = -MAXPLMOVE;
    }
    if (side > MAXPLMOVE)
    {
        side = MAXPLMOVE;
    }
    else if (side < -MAXPLMOVE)
    {
        side = -MAXPLMOVE;
    }

    cmd->forwardmove = forward;
    cmd->sidemove = side;

    ClearQuickstartTic();
    I_ResetGamepadAxes();
    I_ResetGyroAxes();
    mousex = mousey = 0.0f;
    UpdateLocalView();
    G_UpdateCarry();

    // Buttons

    cmd->chatchar = HU_DequeueChatChar();

    if (M_InputGameActive(input_fire))
    {
        cmd->buttons |= BT_ATTACK;
    }

    if (M_InputGameActive(input_use)) // [FG] mouse button for "use"
    {
        if (!FilterDeathUseAction())
        {
            cmd->buttons |= BT_USE;
        }
        // clear double clicks if hit use button
        dclick = false;
    }

    // Jumping is not part of the demo format, so it must never be active in
    // demos or netgames.
    if (compat.allow_jump && M_InputGameActive(input_jump))
    {
        cmd->jump = 1;
    }

    // Toggle between the top 2 favorite weapons.                   // phares
    // If not currently aiming one of these, switch to              // phares
    // the favorite. Only switch if you possess the weapon.         // phares

    // killough 3/22/98:
    //
    // Perform automatic weapons switch here rather than in p_pspr.c,
    // except in demo_compatibility mode.
    //
    // killough 3/26/98, 4/2/98: fix autoswitch when no weapons are left

    if (!players[consoleplayer].attackdown)
    {
        done_autoswitch = false;
    }

    G_NextWeaponResendCmd();
    boolean nextweapon_cmd = false;

    if ((!demo_compatibility && players[consoleplayer].attackdown
         && !P_CheckAmmo(&players[consoleplayer])
         && ((boom_weapon_state_injection && !done_autoswitch)
             || (cmd->buttons & BT_ATTACK
                 && players[consoleplayer].pendingweapon == wp_nochange)))
        || M_InputGameActive(input_weapontoggle))
    {
        done_autoswitch = true;
        boom_weapon_state_injection = false;
        newweapon = P_SwitchWeapon(&players[consoleplayer]); // phares
    }
    else if (WS_GroupSelected())
    {
        newweapon = WS_GetSlotWeapon();
    }
    else if (M_InputGameActive(input_lastweapon))
    {
        newweapon = LastWeapon();
    }
    else if (G_NextWeaponDeactivate())
    {
        newweapon =
            demo_compatibility
                ? nextweapon_translate[players[consoleplayer].nextweapon]
                : players[consoleplayer].nextweapon;
        nextweapon_cmd = true;
    }
    else
    { // phares 02/26/98: Added gamemode checks
      // killough 5/2/98: reformatted
        newweapon =
            M_InputGameActive(input_weapon1)   ? wp_fist
            : M_InputGameActive(input_weapon2) ? wp_pistol
            : M_InputGameActive(input_weapon3) ? wp_shotgun
            : M_InputGameActive(input_weapon4) ? wp_chaingun
            : M_InputGameActive(input_weapon5) ? wp_missile
            : (M_InputGameActive(input_weapon6) && gamemode != shareware) ? wp_plasma
            : (M_InputGameActive(input_weapon7) && gamemode != shareware) ? wp_bfg
            : M_InputGameActive(input_weapon8) ? wp_chainsaw
            : M_InputGameActive(input_weapon9) ? WeaponSSG()
                                               : wp_nochange;

        if (!demo_compatibility && doom_weapon_toggles)
        {
            AdjustWeaponSelection(&newweapon);
        }
    }

    if (newweapon != wp_nochange)
    {
        cmd->buttons |= BT_CHANGE;
        cmd->buttons |= (newweapon << BT_WEAPONSHIFT);
        if (!nextweapon_cmd)
        {
            G_NextWeaponReset(newweapon);
        }
    }

    WS_ClearSelectedGroup();

    // [FG] double click acts as "use"
    if (dclick)
    {
        dclick = false;
        if (!FilterDeathUseAction())
        {
            cmd->buttons |= BT_USE;
        }
    }

    // special buttons
    if (sendpause && gameaction != ga_newgame)
    {
        sendpause = false;
        cmd->buttons = BT_SPECIAL | (BTS_PAUSE & BT_SPECIALMASK);
    }

    // killough 10/6/98: suppress savegames in demos
    if (sendsave && !demoplayback)
    {
        sendsave = false;
        cmd->buttons = BT_SPECIAL | (BTS_SAVEGAME & BT_SPECIALMASK)
                       | (savegameslot << BTS_SAVESHIFT);
    }

    if (sendreload)
    {
        sendreload = false;
        cmd->buttons = BT_SPECIAL | (BTS_RELOAD & BT_SPECIALMASK);
    }

    if (sendjoin)
    {
        sendjoin = false;
        cmd->buttons |= BT_JOIN;
    }
}

void G_ClearInput(void)
{
    ClearQuickstartTic();
    I_ResetGamepadState();
    I_FlushGamepadSensorEvents();
    mousex = mousey = 0.0f;
    ClearLocalView();
    G_ClearCarry();
    memset(&basecmd, 0, sizeof(basecmd));
    I_ResetRelativeMouseState();
    I_ResetAllRumbleChannels();
    WS_Reset();
}

//
// G_DoLoadLevel
//

static void G_DoLoadLevel(boolean from_savegame)
{
    S_StopAmbientSounds();
    ST_ResetMessages();

    // Set the sky map.
    // First thing, we have a dummy sky texture name,
    //  a flat. The data is in the WAD only because
    //  we look for an actual index, instead of simply
    //  setting one.

    R_ClearLevelskies();

    int skytexture;
    if (gamemapinfo && gamemapinfo->skytexture[0])
    {
        skytexture = R_TextureNumForName(gamemapinfo->skytexture);
    }
    // DOOM determines the sky texture to be used
    // depending on the current episode, and the game version.
    else if (gamemode == commercial)
        // || gamemode == pack_tnt   //jff 3/27/98 sorry guys pack_tnt,pack_plut
        // || gamemode == pack_plut) //aren't gamemodes, this was matching
        // retail
    {
        skytexture = R_TextureNumForName("SKY3");
        if (gamemap < 12)
        {
            skytexture = R_TextureNumForName("SKY1");
        }
        else if (gamemap < 21)
        {
            skytexture = R_TextureNumForName("SKY2");
        }
    }
    else // jff 3/27/98 and lets not forget about DOOM and Ultimate DOOM
         // huh?
    {
        switch (gameepisode)
        {
            default:
            case 1:
                skytexture = R_TextureNumForName("SKY1");
                break;
            case 2:
                // killough 10/98: beta version had different sky orderings
                skytexture =
                    R_TextureNumForName(beta_emulation ? "SKY1" : "SKY2");
                break;
            case 3:
                skytexture = R_TextureNumForName("SKY3");
                break;
            case 4: // Special Edition sky
                skytexture = R_TextureNumForName("SKY4");
                break;
        } // jff 3/27/98 end sky setting fix
    }

    R_AddLevelsky(skytexture);

    levelstarttic = gametic; // for time calculation

    G_DemoLevelStart();

    if (!demo_compatibility && demo_version < DV_MBF) // killough 9/29/98
    {
        boom_basetic = gametic;
    }

    if (wipegamestate == GS_LEVEL)
    {
        F_SetWipe(); // force a wipe
    }

    gamestate = GS_LEVEL;

    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i] && players[i].playerstate == PST_DEAD)
        {
            players[i].playerstate = PST_REBORN;
        }
        memset(players[i].frags, 0, sizeof(players[i].frags));
    }

    // initialize the msecnode_t freelist.                     phares 3/25/98
    // any nodes in the freelist are gone by now, cleared
    // by Z_FreeTags() when the previous level ended or player
    // died.

    headsecnode = NULL;

    G_LockLevelCompatibility();

    P_UpdateCheckSight();

    // ID24 exit line specials
    // [crispy] pistol start
    if (reset_inventory
        || (compat.allow_pistol_start && (skill_info.flags & SI_PISTOL_START)))
    {
        for (int player = 0; player < MAXPLAYERS; player++)
        {
            if (playeringame[player])
            {
                G_PlayerReborn(player);
            }
        }
        reset_inventory = false;
    }

    P_ClearDirtyArrays();

    P_SetupLevel(gameepisode, gamemap, gameskill, from_savegame);

    MN_OptionsUpdateFreeLook();
    HU_UpdateTurnFormat();

    I_UpdateDiscordPresence(G_GetGameLevelTitle(), gamedescription);

    // [Woof!] Do not reset chosen player view across levels in multiplayer
    // demo playback. However, it must be reset when starting a new game.
    if (usergame)
    {
        displayplayer = consoleplayer; // view the guy you are playing
    }
    gameaction = ga_nothing;

    // Keyframes never span level loads: their data belongs to the
    // previous level state and cannot be restored into this one.

    RB_OnLevelLoad();

    // Set the initial listener parameters using the player's initial state.
    S_InitListener(players[displayplayer].mo);

    death_use_state = DEATH_USE_STATE_INACTIVE;

    // clear cmd building stuff
    memset(gamekeydown, 0, sizeof(gamekeydown));
    G_ClearInput();
    sendpause = sendsave = paused = false;
    // [FG] array size!
    memset(mousebuttons, 0, sizeof(mousebuttons));
    memset(joybuttons, 0, sizeof(joybuttons));

    // jff 4/26/98 wake up the status bar in case were coming out of a DM demo
    //  killough 5/13/98: in case netdemo has consoleplayer other than green
    ST_Start();

    wi_overlay = false;

    // killough: make -timedemo work on multilevel demos
    // Move to end of function to minimize noise -- killough 2/22/98:

    if (timingdemo)
    {
        static int first = 1;
        if (first)
        {
            starttime = I_GetTime_RealTime();
            first = 0;
        }
    }
}

static void G_ReloadLevel(void)
{
    if (demorecording || netgame)
    {
        gamemap = startmap;
        gameepisode = startepisode;
    }

    boom_basetic = gametic;
    true_basetic = gametic;
    rngseed += gametic;

    if (demorecording)
    {
        G_DemoRestartRecording();
    }

    G_InitNew(gameskill, gameepisode, gamemap, false);
    gameaction = ga_nothing;

    if (demorecording)
    {
        G_BeginRecording();
    }
}

static boolean G_StrictModeSkipEvent(event_t *ev)
{
    static boolean enable_mouse = false;
    static boolean enable_gamepad = false;
    static boolean first_event = true;

    if (!compat.strict || !demorecording)
    {
        return false;
    }

    switch (ev->type)
    {
        case ev_mouseb_down:
        case ev_mouseb_up:
        case ev_mouse:
            if (first_event)
            {
                first_event = false;
                enable_mouse = true;
            }
            return !enable_mouse;

        case ev_joyb_down:
        case ev_joyb_up:
            if (first_event)
            {
                first_event = false;
                enable_gamepad = true;
            }
            return !enable_gamepad;

        case ev_joystick:
            if (first_event)
            {
                I_UpdateAxesData(ev);
                I_CalcGamepadAxes(M_InputGameActive(input_strafe));
                if (axes[AXIS_STRAFE] || axes[AXIS_FORWARD] || axes[AXIS_TURN]
                    || axes[AXIS_LOOK])
                {
                    first_event = false;
                    enable_gamepad = true;
                }
                I_ResetGamepadState();
            }
            return !enable_gamepad;

        case ev_gyro:
            if (first_event)
            {
                I_UpdateGyroData(ev);
                I_CalcGyroAxes(M_InputGameActive(input_strafe));
                if (gyro_axes[GYRO_TURN] || gyro_axes[GYRO_LOOK])
                {
                    first_event = false;
                    enable_gamepad = true;
                }
                I_ResetGamepadState();
            }
            return !enable_gamepad;

        default:
            break;
    }

    return false;
}

boolean G_MovementResponder(event_t *ev)
{
    if (G_StrictModeSkipEvent(ev))
    {
        return true;
    }

    switch (ev->type)
    {
        case ev_mouse:
            mousex_tic += ev->data1.f;
            mousex += ev->data1.f;
            mousey -= ev->data2.f;
            return true;

        case ev_joystick:
            I_UpdateAxesData(ev);
            return true;

        case ev_gyro:
            I_UpdateGyroData(ev);
            return true;

        default:
            break;
    }

    return false;
}

//
// G_Responder
// Get info needed to make ticcmd_ts for the players.
//

boolean G_Responder(event_t *ev)
{
    // killough 9/29/98: reformatted
    if (gamestate == GS_LEVEL
        && (ST_Responder(ev) || // status window ate it
            AM_Responder(ev) || // automap ate it
            WS_Responder(ev)))  // weapon groups ate it
    {
        return true;
    }

    if (M_ShortcutResponder(ev))
    {
        return true;
    }

    // allow spy mode changes even during the demo
    // killough 2/22/98: even during DM demo
    //
    // killough 11/98: don't autorepeat spy mode switch

    if (M_InputActivated(input_spy) && netgame && (demoplayback || !deathmatch)
        && gamestate == GS_LEVEL)
    {
        do // spy mode
        {
            if (++displayplayer >= MAXPLAYERS)
            {
                displayplayer = 0;
            }
        } while (!playeringame[displayplayer]
                 && displayplayer != consoleplayer);

        ST_Start(); // killough 3/7/98: switch status bar views too
        S_UpdateSounds(players[displayplayer].mo);
        // [crispy] re-init automap variables for correct player arrow angle
        if (automapactive)
        {
            AM_initVariables();
        }
        return true;
    }

    if (M_InputActivated(input_menu_reloadlevel)
        && (gamestate == GS_LEVEL || gamestate == GS_INTERMISSION)
        && !menuactive)
    {
        sendreload = true;
        return true;
    }

    // any other key pops up menu if in demos
    //
    // killough 8/2/98: enable automap in -timedemo demos
    //
    // killough 9/29/98: make any key pop up menu regardless of
    // which kind of demo, and allow other events during playback

    if (gameaction == ga_nothing
        && (demoplayback || gamestate == GS_DEMOSCREEN))
    {
        // killough 9/29/98: allow user to pause demos during playback
        if (M_InputActivated(input_pause))
        {
            if (paused ^= 2)
            {
                S_PauseSound();
                S_PauseMusic();
            }
            else
            {
                S_ResumeSound();
                S_ResumeMusic();
            }
            return true;
        }

        if (M_InputActivated(input_demo_join) && !PLAYBACK_SKIP && !fastdemo)
        {
            sendjoin = true;
            return true;
        }

        // killough 10/98:
        // Don't pop up menu, if paused in middle
        // of demo playback, or if automap active.
        // Don't suck up keys, which may be cheats

        return gamestate == GS_DEMOSCREEN && !(paused & 2) && !automapactive
                   && ((ev->type == ev_keydown) || (ev->type == ev_mouseb_down)
                       || (ev->type == ev_joyb_down))
               ? MN_StartControlPanel(),
               true : false;
    }

    if (gamestate == GS_FINALE && F_Responder(ev))
    {
        return true; // finale ate the event
    }

    if (dclick_use && ev->type == ev_mouseb_down
        && (M_InputActivated(input_strafe) || M_InputActivated(input_forward))
        && ev->data2.i >= 2 && (ev->data2.i % 2) == 0)
    {
        dclick = true;
    }

    if (M_InputActivated(input_pause))
    {
        sendpause = true;
        return true;
    }

    if (G_MovementResponder(ev))
    {
        return true; // eat events
    }

    G_NextWeaponUpdate();

    switch (ev->type)
    {
        case ev_keydown:
            if (ev->data1.i < NUMKEYS)
            {
                gamekeydown[ev->data1.i] = true;
            }
            return true; // eat key down events

        case ev_keyup:
            if (ev->data1.i < NUMKEYS)
            {
                gamekeydown[ev->data1.i] = false;
            }
            return false; // always let key up events filter down

        case ev_mouseb_down:
            if (ev->data1.i < NUM_MOUSE_BUTTONS)
            {
                mousebuttons[ev->data1.i] = true;
            }
            return true;

        case ev_mouseb_up:
            if (ev->data1.i < NUM_MOUSE_BUTTONS)
            {
                mousebuttons[ev->data1.i] = false;
            }
            return true;

        case ev_joyb_down:
            if (ev->data1.i < NUM_GAMEPAD_BUTTONS)
            {
                joybuttons[ev->data1.i] = true;
            }
            return true;

        case ev_joyb_up:
            if (ev->data1.i < NUM_GAMEPAD_BUTTONS)
            {
                joybuttons[ev->data1.i] = false;
            }
            return true;

        default:
            break;
    }
    return false;
}

void G_ExitLevel(void)
{
    if (RB_RecordLevelExit(false))
    {
        return;
    }

    secretexit = false;
    gameaction = ga_completed;
}

// Here's for the german edition.
// IF NO WOLF3D LEVELS, NO SECRET EXIT!

void G_SecretExitLevel(void)
{
    const boolean secret = (gamemode != commercial || haswolflevels);

    if (RB_RecordLevelExit(secret))
    {
        return;
    }

    secretexit = secret;
    gameaction = ga_completed;
}

//
// G_PlayerFinishLevel
// Can when a player completes a level.
//

static void G_PlayerFinishLevel(int player)
{
    player_t *p = &players[player];
    memset(p->powers, 0, sizeof p->powers);
    memset(p->cards, 0, sizeof p->cards);
    p->mo->flags &= ~MF_SHADOW; // cancel invisibility
    p->extralight = 0;          // cancel gun flashes
    p->fixedcolormap = 0;       // cancel ir gogles
    p->damagecount = 0;         // no palette changes
    p->bonuscount = 0;
    // [crispy] reset additional player properties
    p->btuse_tics = 0;
    p->pitch =  p->oldpitch = 0;
    p->centering = false;
    p->slope = 0;
    p->recoilpitch = p->oldrecoilpitch = 0;
    p->ticangle = p->oldticangle = 0;
    p->jumptics = 0;
}

// [crispy] format time for level statistics
#define TIMESTRSIZE 16

static void FormatLevelStatTime(char *str, int tics, boolean total)
{
    int exitHours, exitMinutes;
    float exitTime, exitSeconds;

    exitTime = (float)tics / TICRATE;
    exitHours = exitTime / 3600;
    exitTime -= exitHours * 3600;
    exitMinutes = exitTime / 60;
    exitTime -= exitMinutes * 60;
    exitSeconds = exitTime;

    if (total)
    {
        M_snprintf(str, TIMESTRSIZE, "%d:%02d", tics / TICRATE / 60,
                   (tics % (60 * TICRATE)) / TICRATE);
    }
    else if (exitHours)
    {
        M_snprintf(str, TIMESTRSIZE, "%d:%02d:%05.2f", exitHours, exitMinutes,
                   exitSeconds);
    }
    else
    {
        M_snprintf(str, TIMESTRSIZE, "%01d:%05.2f", exitMinutes, exitSeconds);
    }
}

// [crispy] Write level statistics upon exit
static void G_WriteLevelStat(void)
{
    int playerKills = 0, playerItems = 0, playerSecrets = 0;

    char levelString[9] = {0};
    char levelTimeString[TIMESTRSIZE] = {0};
    char totalTimeString[TIMESTRSIZE] = {0};

    static boolean firsttime = true;

    FILE *fstream = NULL;

    if (firsttime)
    {
        firsttime = false;
        fstream = M_fopen("levelstat.txt", "w");
    }
    else
    {
        fstream = M_fopen("levelstat.txt", "a");
    }

    if (fstream == NULL)
    {
        I_Printf(VB_ERROR,
                 "G_WriteLevelStat: Unable to open levelstat.txt for writing!");
        return;
    }

    M_CopyLumpName(levelString, G_MapName(gameepisode, gamemap));

    FormatLevelStatTime(levelTimeString, leveltime, false);
    FormatLevelStatTime(totalTimeString, totalleveltimes + leveltime, true);

    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i])
        {
            playerKills += players[i].killcount - players[i].maxkilldiscount;
            playerItems += players[i].itemcount;
            playerSecrets += players[i].secretcount;
        }
    }

    fprintf(fstream, "%s%s - %s (%s)  K: %d/%d  I: %d/%d  S: %d/%d\n",
            levelString, (secretexit ? "s" : ""), levelTimeString,
            totalTimeString, playerKills, totalkills, playerItems, totalitems,
            playerSecrets, totalsecret);

    fclose(fstream);
}

//
// G_DoCompleted
//

boolean umapinfo_partimes = false;

static void G_DoCompleted(void)
{
    S_StopAmbientSounds();

    if (M_CheckParm("-levelstat"))
    {
        G_WriteLevelStat();
    }

    gameaction = ga_nothing;

    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i])
        {
            G_PlayerFinishLevel(i); // take away cards and stuff
        }
    }

    if (automapactive)
    {
        AM_Stop();
    }

    wminfo.nextep = wminfo.epsd = gameepisode - 1;
    wminfo.last = gamemap - 1;

    wminfo.lastmapinfo = gamemapinfo;
    wminfo.nextmapinfo = NULL;
    umapinfo_partimes = false;
    if (gamemapinfo)
    {
        const char *next = NULL;
        boolean intermission = false;

        if (gamemapinfo->flags & MapInfo_EndGame)
        {
            if (gamemapinfo->flags & MapInfo_NoIntermission)
            {
                gameaction = ga_victory;
                return;
            }
            else
            {
                intermission = true;
            }
        }

        if (secretexit && gamemapinfo->nextsecret[0])
        {
            next = gamemapinfo->nextsecret;
        }
        else if (gamemapinfo->nextmap[0])
        {
            next = gamemapinfo->nextmap;
        }

        if (next)
        {
            G_ValidateMapName(next, &wminfo.nextep, &wminfo.next);
            wminfo.nextep--;
            wminfo.next--;
            // episode change
            if (wminfo.nextep != wminfo.epsd)
            {
                for (int i = 0; i < MAXPLAYERS; i++)
                {
                    players[i].didsecret = false;
                }
            }
        }

        if (next || intermission)
        {
            wminfo.didsecret = players[consoleplayer].didsecret;
            wminfo.partime = gamemapinfo->partime * TICRATE;
            if (wminfo.partime > 0)
            {
                umapinfo_partimes = true;
            }
            goto frommapinfo; // skip past the default setup.
        }
    }

    if (gamemode != commercial) // kilough 2/7/98
    {
        switch (gamemap)
        {
            case 8:
                gameaction = ga_victory;
                return;
            case 9:
                for (int i = 0; i < MAXPLAYERS; i++)
                {
                    players[i].didsecret = true;
                }
                break;
        }
    }

    wminfo.didsecret = players[consoleplayer].didsecret;

    // wminfo.next is 0 biased, unlike gamemap
    if (gamemode == commercial)
    {
        if (secretexit)
        {
            switch (gamemap)
            {
                case 15:
                    wminfo.next = 30;
                    break;
                case 31:
                    wminfo.next = 31;
                    break;
            }
        }
        else
        {
            switch (gamemap)
            {
                case 31:
                case 32:
                    wminfo.next = 15;
                    break;
                default:
                    wminfo.next = gamemap;
            }
        }
    }
    else
    {
        if (secretexit)
        {
            wminfo.next = 8; // go to secret level
        }
        else if (gamemap == 9)
        {
            // returning from secret level
            switch (gameepisode)
            {
                case 1:
                    wminfo.next = 3;
                    break;
                case 2:
                    wminfo.next = 5;
                    break;
                case 3:
                    wminfo.next = 6;
                    break;
                case 4:
                    wminfo.next = 2;
                    break;
            }
        }
        else
        {
            wminfo.next = gamemap; // go to next level
        }
    }

    if (gamemode == commercial)
    {
        // MAP33 reads its par time from beyond the cpars[] array.
        if (demo_compatibility && gamemap == 33)
        {
            int cpars32;
            memcpy(&cpars32, DEH_String(GAMMALVL0), sizeof(int));
            wminfo.partime = TICRATE * LONG(cpars32);
        }
        else if (gamemap >= 1 && gamemap <= 34)
        {
            wminfo.partime = TICRATE * bex_cpars[gamemap - 1];
        }
    }
    else
    {
        // Doom Episode 4 doesn't have a par time, so this overflows into the
        // cpars[] array.
        if (demo_compatibility && gameepisode == 4 && gamemap >= 1
            && gamemap <= 9)
        {
            wminfo.partime = TICRATE * bex_cpars[gamemap - 1];
        }
        else if (gameepisode >= 1 && gameepisode <= 6 && gamemap >= 1
                 && gamemap <= 9)
        {
            wminfo.partime = TICRATE * bex_pars[gameepisode - 1][gamemap - 1];
        }
    }

frommapinfo:

    wminfo.nextmapinfo = G_LookupMapinfo(wminfo.nextep + 1, wminfo.next + 1);

    wminfo.maxkills = totalkills;
    wminfo.maxitems = totalitems;
    wminfo.maxsecret = totalsecret;
    wminfo.maxfrags = 0;

    wminfo.pnum = consoleplayer;

    for (int i = 0; i < MAXPLAYERS; i++)
    {
        wminfo.plyr[i].in = playeringame[i];
        wminfo.plyr[i].skills = players[i].killcount;
        wminfo.plyr[i].sitems = players[i].itemcount;
        wminfo.plyr[i].ssecret = players[i].secretcount;
        wminfo.plyr[i].stime = leveltime;
        memcpy(wminfo.plyr[i].frags, players[i].frags,
               sizeof(wminfo.plyr[i].frags));
    }

    // [FG] total time for all completed levels
    wminfo.totaltimes = (totalleveltimes += (leveltime - leveltime % TICRATE));

    gamestate = GS_INTERMISSION;
    viewactive = false;
    automapactive = false;

    // [FG] -statdump implementation from Chocolate Doom
    if (gamemode == commercial || gamemap != 8)
    {
        StatCopy(&wminfo);
    }

    for (int i = 0; i < MAXPLAYERS; ++i)
    {
        if (playeringame[i])
        {
            level_t *level;
            array_foreach(level, players[i].visitedlevels)
            {
                if (level->episode == gameepisode && level->map == gamemap)
                {
                    break;
                }
            }
            if (level == array_end(players[i].visitedlevels))
            {
                level_t newlevel = {gameepisode, gamemap};
                array_push(players[i].visitedlevels, newlevel);
            }
            players[i].num_visitedlevels = array_size(players[i].visitedlevels);
        }
    }
    wminfo.visitedlevels = players[consoleplayer].visitedlevels;

    WI_Start(&wminfo);
}

static void G_DoWorldDone(void)
{
    P_ArchiveDirtyArraysCurrentLevel();

    idmusnum = -1; // jff 3/17/98 allow new level's music to be loaded
    gamestate = GS_LEVEL;
    gameepisode = wminfo.nextep + 1;
    gamemap = wminfo.next + 1;
    gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);
    G_ResetRewind(false);
    G_DoLoadLevel(false);
    gameaction = ga_nothing;
    viewactive = true;
    AM_clearMarks(); // jff 4/12/98 clear any marks on the automap

    if (autosave && !demorecording && !demoplayback && !netgame)
    {
        M_SaveAutoSave();
    }
}

// killough 2/28/98: A ridiculously large number
// of players, the most you'll ever need in a demo
// or savegame. This is used to prevent problems, in
// case more players in a game are supported later.

#define VERSIONSIZE 16

static const char *saveg_versions[] = {
    [saveg_mbf] = "MBF 203",
    [saveg_woof510] = "Woof 5.1.0",
    [saveg_woof600] = "Woof 6.0.0",
    [saveg_woof1300] = "Woof 13.0.0",
    [saveg_woof1500] = "Woof 15.0.0",
};

static char *savename = NULL;

//
// killough 5/15/98: add forced loadgames, which allow user to override checks
//

static boolean forced_loadgame = false;
static boolean command_loadgame = false;

void G_ForcedLoadGame(void)
{
    gameaction = ga_loadgame;
    forced_loadgame = true;
}

// killough 3/16/98: add slot info
// killough 5/15/98: add command-line

void G_LoadAutoSave(char *name, boolean command)
{
    free(savename);
    savename = M_StringDuplicate(name);
    gameaction = ga_loadautosave;
    forced_loadgame = false;
    command_loadgame = command;
}

void G_LoadGame(char *name, int slot, int page, boolean command)
{
    if (savename)
    {
        free(savename);
    }
    savename = M_StringDuplicate(name);
    savegameslot = slot;
    savegamepage = page;
    gameaction = ga_loadgame;
    forced_loadgame = false;
    command_loadgame = command;
}

// killough 5/15/98:
// Consistency Error when attempting to load savegame.

static void G_LoadGameErr(const char *msg)
{
    Z_Free(savebuffer);     // Free the savegame buffer
    MN_ForcedLoadGame(msg); // Print message asking for 'Y' to force
    if (command_loadgame)   // If this was a command-line -loadgame
    {
        G_CheckDemoStatus();       // If there was also a -record
        D_StartTitle();            // Start the title screen
        gamestate = GS_DEMOSCREEN; // And set the game state accordingly
    }
}

//
// G_SaveGame
// Called by the menu task.
// Description is a 24 byte text string
//

void G_SaveAutoSave(char *description)
{
    M_StringCopy(savedescription, description, sizeof(savedescription));
    save_autosave = true;
}

void G_SaveGame(int slot, int page, char *description)
{
    savegameslot = slot;
    savegamepage = page;
    M_StringCopy(savedescription, description, sizeof(savedescription));
    sendsave = true;
}

// Cancels a pending save if it was targeting this slot (e.g. the slot's
// file is about to be deleted from the menu).
void G_ClearPendingSaveSlot(int slot)
{
    if (slot == savegameslot)
    {
        savegameslot = -1;
    }
}

// killough 3/22/98: form savegame name in one location
// (previously code was scattered around in multiple places)

// [FG] support up to 8 pages of savegames

static char *SaveGameName(const char *buf)
{
    char *filepath = M_StringJoin(basesavegame, DIR_SEPARATOR_S, buf);
    char *existing = M_FileCaseExists(filepath);

    if (existing)
    {
        free(filepath);
        return existing;
    }
    else
    {
        char *filename = (char *)M_BaseName(filepath);
        M_StringToLower(filename);
        return filepath;
    }
}

char *G_AutoSaveName(void)
{
    return G_SaveGameName(AUTOSAVESLOT, QUICKSAVEPAGE);
}

char *G_SaveGameName(int slot, int page)
{
    // Ty 05/04/98 - use savegamename variable (see d_deh.c)
    // killough 12/98: add .7 to truncate savegamename
    char buf[16] = {0};

    if (page == QUICKSAVEPAGE)
    {
        if (slot == AUTOSAVESLOT)
        {
            sprintf(buf, "%s", "autosave.dsg");
        }
        else
        {
            sprintf(buf, "%.4sq%d.dsg", savegamename, slot);
        }
    }
    else
    {
        sprintf(buf, "%.7s%d.dsg", savegamename, 10 * page + slot);
    }

    return SaveGameName(buf);
}

char *G_MBFSaveGameName(int slot, int page)
{
    char buf[16] = {0};
    sprintf(buf, "MBFSAV%d.dsg", 10 * page + slot);

    char *filepath = M_StringJoin(basesavegame, DIR_SEPARATOR_S, buf);
    char *existing = M_FileCaseExists(filepath);

    if (existing)
    {
        free(filepath);
        return existing;
    }
    else
    {
        return filepath;
    }
}

void G_Rewind(void)
{
    if (!compat.strict)
    {
        gameaction = ga_rewind;
    }
    else
    {
        displaymsg("Rewind is disabled in strict mode");
    }
}

// killough 12/98:
// This function returns a signature for the current wad.
// It is used to distinguish between wads, for the purposes
// of savegame compatibility warnings, and options lookups.
//
// killough 12/98: use faster algorithm which has less IO

static uint64_t G_Signature(int sig_epi, int sig_map)
{
    char name[9] = {0};
    M_CopyLumpName(name, G_MapName(sig_epi, sig_map));

    int lump = W_CheckNumForName(name);
    uint64_t s = 0;
    int i;
    if (lump != -1 && (i = lump + 10) < numlumps)
    {
        do
        {
            s = s * 2 + W_LumpLength(i);
        } while (--i > lump);
    }

    return s;
}

static json_mut_t *WriteCustomSkillOptionsJSON(json_mut_doc_t *doc);

static void DoSaveGame(char *name)
{
    json_mut_doc_t *doc = JS_NewDoc();
    json_mut_t *root_mut = JS_NewObject(doc);
    JS_SetRoot(doc, root_mut);

    S_MarkSounds();

    JS_SetString(doc, root_mut, "savedescription", savedescription);
    // killough 2/22/98: "proprietary" version string :-)
    JS_SetString(doc, root_mut, "version_name", PROJECT_STRING);

    saveg_compat = saveg_current;

    JS_SetInt(doc, root_mut, "demo_version", demo_version);

    // killough 2/14/98: save old compatibility flag:
    JS_SetInt(doc, root_mut, "compatibility", compatibility);

    JS_SetInt(doc, root_mut, "gameskill", gameskill);
    JS_SetInt(doc, root_mut, "gameepisode", gameepisode);
    JS_SetInt(doc, root_mut, "gamemap", gamemap);

    // killough 3/16/98, 12/98: store lump name checksum
    JS_SetUInt(doc, root_mut, "signature", G_Signature(gameepisode, gamemap));

    // killough 3/16/98: store pwad filenames in savegame
    json_mut_t *wadfiles_arr = JS_NewArray(doc);
    for (int i = 0; i < array_size(wadfiles); i++)
    {
        const char *basename = M_BaseName(wadfiles[i]);
        JS_ArrayAddString(doc, wadfiles_arr, basename);
    }
    JS_SetArray(doc, root_mut, "wadfiles", wadfiles_arr);

    json_mut_t *playeringame_arr = JS_NewArray(doc);
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        JS_ArrayAddInt(doc, playeringame_arr, playeringame[i]);
    }
    JS_SetArray(doc, root_mut, "playeringame", playeringame_arr);

    JS_SetInt(doc, root_mut, "idmusnum",
              idmusnum); // jff 3/17/98 save idmus state

    JS_SetObject(doc, root_mut, "gameoptions",
                 G_WriteOptionsJSON(doc)); // killough 3/1/98: save game options

    JS_SetObject(doc, root_mut, "customskilloptions",
        WriteCustomSkillOptionsJSON(doc)); // killough 3/1/98: save game options

    JS_SetInt(doc, root_mut, "leveltime",
              leveltime); // killough 11/98: save entire word

    // killough 11/98: save revenant tracer state
    JS_SetInt(doc, root_mut, "boom_basetic", (gametic - boom_basetic) & 255);

    P_ArchiveKeyframe(doc, root_mut);

    // [FG] save total time for all completed levels
    JS_SetInt(doc, root_mut, "totalleveltimes", totalleveltimes);

    // fast-process pending MUSINFO music change
    if (musinfo.tics > 0)
    {
        musinfo.tics = 0;
        T_MusInfo();
    }
    // save lump name for current MUSINFO item
    char lumpname[9] = {0};
    if (musinfo.current_item > 0)
    {
        M_CopyLumpName(lumpname, lumpinfo[musinfo.current_item].name);
    }
    JS_SetString(doc, root_mut, "musinfo", lumpname);

    // save max_kill_requirement
    JS_SetInt(doc, root_mut, "max_kill_requirement", max_kill_requirement);

    // Serialise the document to a JSON string, then free it – the string
    // owns its own memory and is independent of the JSON document.
    size_t json_len;
    char *json_str = JS_DocWriteString(doc, &json_len);
    JS_FreeDoc(doc);

    // Compress the JSON string with miniz and write the result to the save
    // buffer as: [uint32 json_len][zlib stream].
    // If compression fails or is disabled, fall back to plain JSON with a
    // null terminator so older code can still read it.
    unsigned char *compressed = NULL;

#ifndef SAVEGAME_NO_COMPRESS
    mz_ulong compressed_len = mz_compressBound((mz_ulong)json_len);
    compressed = malloc((size_t)compressed_len);
    int mz_ret = mz_compress2(compressed, &compressed_len,
                              (const byte *)json_str,
                              (mz_ulong)json_len, MZ_BEST_SPEED);

    if (mz_ret == MZ_OK && M_CheckStreamLength(json_len)
        && M_CheckStreamLength(compressed_len))
    {
        free(json_str);
        save_p = savebuffer =
            Z_Malloc(SAVESTRINGSIZE + sizeof(int32_t) + compressed_len
                     + MN_SnapshotDataSize(), PU_STATIC, 0);
        M_StringCopy((char *)save_p, savedescription, SAVESTRINGSIZE);
        save_p += SAVESTRINGSIZE;
        saveg_write32((int32_t)json_len);
        memcpy(save_p, compressed, compressed_len);
        save_p += compressed_len;
    }
    else
    {
        if (mz_ret != MZ_OK)
        {
            I_Printf(VB_ERROR, "P_ArchiveKeyframe: Compression error (%s)",
                     mz_error(mz_ret));
        }
        else
        {
            I_Printf(VB_ERROR, "P_ArchiveKeyframe: Stream too large");
        }

        free(compressed);
        compressed = NULL;
    }
#endif

    if (!compressed)
    {
        I_Printf(VB_WARNING, "P_ArchiveKeyframe: Saving uncompressed keyframe");

        json_len++; // include null-terminator
        save_p = savebuffer = Z_Malloc(json_len, PU_STATIC, 0);
        M_StringCopy((char *)save_p, json_str, json_len);
        save_p += json_len;
        free(json_str);
    }
    else
    {
        free(compressed);

        MN_WriteSnapshot(save_p);
        save_p += MN_SnapshotDataSize();
    }

    int length = save_p - savebuffer;

    M_MakeDirectory(basesavegame);

    if (!M_WriteFile(name, savebuffer, length))
    {
        displaymsg("Could not save game");
    }
    else
    {
        displaymsg("%s", DEH_String(GGSAVED));
    }

    Z_Free(savebuffer); // killough
    savebuffer = save_p = NULL;

    gameaction = ga_nothing;
    savedescription[0] = 0;

    I_ResetDRS();
}

static void G_DoSaveGame(void)
{
    char *name = G_SaveGameName(savegameslot, savegamepage);
    DoSaveGame(name);
    free(name);
}

static void G_DoSaveAutoSave(void)
{
    char *name = G_AutoSaveName();
    DoSaveGame(name);
    free(name);
}

static byte *LoadCustomSkillOptions(byte *opt_p)
{
    // Woof! < 16.0.0 (binary savegame format) had no custom skill options
    csmenu_skill = sk_medium;
    csmenu.fastparm = clfastparm;
    csmenu.respawnparm = clrespawnparm;
    csmenu.nomonsters = clnomonsters;
    csmenu.coopspawns = clcoopspawns;
    csmenu.pistolstart = clpistolstart;
    csmenu.halfplayerdamage = false;
    csmenu.doubleammo = false;
    csmenu.aggromonsters = false;
    csmenu.helperdogs = default_dogs;

    G_UpdateCustomSkill(num_cskill);

    return opt_p;
}

static json_mut_t *WriteCustomSkillOptionsJSON(json_mut_doc_t *doc)
{
    json_mut_t *obj = JS_NewObject(doc);

    JS_SetInt(doc, obj, "skill", csmenu_skill);
    JS_SetInt(doc, obj, "fastparm", csmenu.fastparm);
    JS_SetInt(doc, obj, "respawnparm", csmenu.respawnparm);
    JS_SetInt(doc, obj, "nomonsters", csmenu.nomonsters);
    JS_SetInt(doc, obj, "coopspawns", csmenu.coopspawns);
    JS_SetInt(doc, obj, "pistolstart", csmenu.pistolstart);
    JS_SetInt(doc, obj, "halfplayerdamage", csmenu.halfplayerdamage);
    JS_SetInt(doc, obj, "doubleammo", csmenu.doubleammo);
    JS_SetInt(doc, obj, "aggromonsters", csmenu.aggromonsters);
    JS_SetInt(doc, obj, "helperdogs", csmenu.helperdogs);

    return obj;
}

static void LoadCustomSkillOptionsJSON(json_t *root)
{
    csmenu_skill = JS_GetIntegerValueDefault(root, "skill", gameskill);
    csmenu.fastparm = JS_GetIntegerValue(root, "fastparm");
    csmenu.respawnparm = JS_GetIntegerValue(root, "respawnparm");
    csmenu.nomonsters = JS_GetIntegerValue(root, "nomonsters");
    csmenu.coopspawns = JS_GetIntegerValue(root, "coopspawns");
    csmenu.pistolstart = JS_GetIntegerValue(root, "pistolstart");
    csmenu.halfplayerdamage = JS_GetIntegerValue(root, "halfplayerdamage");
    csmenu.doubleammo = JS_GetIntegerValue(root, "doubleammo");
    csmenu.aggromonsters = JS_GetIntegerValue(root, "aggromonsters");
    csmenu.helperdogs = JS_GetIntegerValue(root, "helperdogs");

    G_UpdateCustomSkill(num_cskill);
}

static boolean DoLoadGameJSON(json_t *root)
{
    saveg_compat = saveg_current;

    int tmp_compatibility = JS_GetIntegerValue(root, "compatibility");

    int tmp_skill = JS_GetIntegerValue(root, "gameskill");
    int tmp_episode = JS_GetIntegerValue(root, "gameepisode");
    int tmp_map = JS_GetIntegerValue(root, "gamemap");

    uint64_t checksum = JS_GetUIntegerValue(root, "signature");

    if (!forced_loadgame)
    {
        if (checksum != G_Signature(tmp_episode, tmp_map))
        {
            json_t *wadfiles_arr = JS_GetObject(root, "wadfiles");
            int num_wadfiles = JS_GetArraySize(wadfiles_arr);
            const char **wadfile_names =
                malloc(num_wadfiles * sizeof(*wadfile_names));

            int str_len = 128;
            json_arr_iter_t *wadfiles_iter = JS_ArrayIterator(wadfiles_arr);
            for (int i = 0; i < num_wadfiles; i++)
            {
                wadfile_names[i] = JS_GetString(JS_ArrayNext(wadfiles_iter));
                str_len += strlen(wadfile_names[i]);
            }
            JS_ArrayIteratorFree(wadfiles_iter);

            char *msg = malloc(str_len);
            int offset =
                M_snprintf(msg, str_len, "%s",
                           "Incompatible Savegame!!!\nWads expected:\n\n");
            for (int i = 0; i < num_wadfiles; i++)
            {
                offset += M_snprintf(msg + offset, str_len - offset, "%s\n",
                                     wadfile_names[i]);
            }
            M_snprintf(msg + offset, str_len - offset, "%s", "\nAre you sure?");
            free(wadfile_names);

            G_LoadGameErr(msg);
            free(msg);

            return false;
        }
    }

    compatibility = tmp_compatibility;
    gameskill = tmp_skill;
    gameepisode = tmp_episode;
    gamemap = tmp_map;
    gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);

    json_t *playeringame_arr = JS_GetObject(root, "playeringame");
    json_arr_iter_t *playeringame_iter = JS_ArrayIterator(playeringame_arr);
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        playeringame[i] = JS_GetInteger(JS_ArrayNext(playeringame_iter));
    }
    JS_ArrayIteratorFree(playeringame_iter);

    idmusnum = JS_GetIntegerValue(root, "idmusnum");

    /* cph 2001/05/23 - Must read options before we set up the level */
    json_t *gameoptions_obj = JS_GetObject(root, "gameoptions");
    G_ReadOptionsJSON(gameoptions_obj);
    json_t *custonskilloptions_obj = JS_GetObject(root, "customskilloptions");
    LoadCustomSkillOptionsJSON(custonskilloptions_obj);

    // do not start level music yet
    G_InitNew(gameskill, gameepisode, gamemap, true);

    /* cph - MBF needs to reread the savegame options because G_InitNew
     * rereads the WAD options. The demo playback code does this too. */
    G_ReadOptionsJSON(gameoptions_obj);
    LoadCustomSkillOptionsJSON(custonskilloptions_obj);

    G_UpdateCompatibility();

    leveltime = JS_GetIntegerValue(root, "leveltime");

    boom_basetic = gametic - JS_GetIntegerValue(root, "boom_basetic");

    P_UnArchiveKeyframe(root);

    totalleveltimes = JS_GetIntegerValue(root, "totalleveltimes");

    const char *lumpname = JS_GetStringValue(root, "musinfo");
    int lumpnum = -1;
    if (lumpname && *lumpname)
    {
        lumpnum = W_CheckNumForName(lumpname);
    }
    if (lumpnum >= 0)
    {
        musinfo.mapthing = NULL;
        musinfo.lastmapthing = NULL;
        musinfo.tics = 0;
        musinfo.current_item = lumpnum;
        S_ChangeMusInfoMusic(lumpnum, true);
    }
    else
    {
        // start level music now
        S_Start();
    }

    max_kill_requirement = JS_GetIntegerValue(root, "max_kill_requirement");

    return true;
}

static boolean DoLoadGameBinary()
{
    save_p = savebuffer + SAVESTRINGSIZE;

    // skip the description field

    saveg_compat = saveg_indetermined;
    for (int i = saveg_mbf; i < arrlen(saveg_versions); ++i)
    {
        if (strncmp((char *)save_p, saveg_versions[i], VERSIONSIZE) == 0)
        {
            saveg_compat = i;
            break;
        }
    }

    // killough 2/22/98: Friendly savegame version difference message
    if (!forced_loadgame && saveg_compat == saveg_indetermined)
    {
        const char *msg = "Different Savegame Version!!!\n\nAre you sure?";
        G_LoadGameErr(msg);
        return false;
    }

    save_p += VERSIONSIZE;

    if (saveg_compat > saveg_woof510)
    {
        demo_version = saveg_read8();
    }
    else
    {
        demo_version = DV_MBF;
    }

    // killough 2/14/98: load compatibility mode
    int tmp_compatibility = saveg_read8();

    int tmp_skill = saveg_read8();
    int tmp_episode = saveg_read8();
    int tmp_map = saveg_read8();

    uint64_t checksum = saveg_read64();

    if (!forced_loadgame)
    { // killough 3/16/98, 12/98: check lump name checksum
        if (checksum != G_Signature(tmp_episode, tmp_map))
        {
            char *msg = malloc(strlen((char *)save_p) + 128);
            strcpy(msg, "Incompatible Savegame!!!\n");
            if (save_p[sizeof checksum])
            {
                strcat(strcat(msg, "Wads expected:\n\n"), (char *)save_p);
            }
            strcat(msg, "\nAre you sure?");
            G_LoadGameErr(msg);
            free(msg);
            return false;
        }
    }

    while (*save_p++)
        ;

    compatibility = tmp_compatibility;
    gameskill = tmp_skill;
    gameepisode = tmp_episode;
    gamemap = tmp_map;
    gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);

    for (int i = 0; i < MAXPLAYERS; i++)
    {
        playeringame[i] = saveg_read8();
    }
    save_p += MIN_MAXPLAYERS - MAXPLAYERS; // killough 2/28/98

    // jff 3/17/98 restore idmus music
    // jff 3/18/98 account for unsigned byte
    // killough 11/98: simplify
    idmusnum = *(signed char *)save_p++;

    /* cph 2001/05/23 - Must read options before we set up the level */
    byte *temp_p;
    if (mbf21)
    {
        temp_p = G_ReadOptionsMBF21(save_p);
    }
    else
    {
        temp_p = G_ReadOptions(save_p);
    }

    LoadCustomSkillOptions(temp_p);

    // load a base level
    G_InitNew(gameskill, gameepisode, gamemap,
              true); // do not start level music yet

    // killough 3/1/98: Read game options
    // killough 11/98: move down to here
    /* cph - MBF needs to reread the savegame options because G_InitNew
     * rereads the WAD options. The demo playback code does this too. */
    if (mbf21)
    {
        save_p = G_ReadOptionsMBF21(save_p);
    }
    else
    {
        save_p = G_ReadOptions(save_p);
    }

    G_UpdateCompatibility();

    save_p = LoadCustomSkillOptions(save_p);

    // get the times
    // killough 11/98: save entire word
    // [FG] fix copy size and pointer progression
    leveltime = saveg_read32();

    // killough 11/98: load revenant tracer state
    boom_basetic = gametic - (int)*save_p++;
    // dearchive all the modifications
    P_MapStart();
    P_UnArchivePlayers();
    P_UnArchiveWorld();
    P_UnArchiveThinkers();
    P_UnArchiveSpecials();
    P_UnArchiveRNG(); // killough 1/18/98: load RNG information
    P_UnArchiveMap(); // killough 1/22/98: load automap information
    P_MapEnd();

    if (saveg_read8() != 0xe6)
    {
        I_Error("Bad savegame");
    }

    // [FG] restore total time for all completed levels
    if (saveg_check_size(sizeof(totalleveltimes)))
    {
        totalleveltimes = saveg_read32();
    }

    // restore MUSINFO music
    boolean musinfo_music = false;
    if (saveg_check_size(8))
    {
        char lump[9] = {0};
        for (int i = 0; i < 8; ++i)
        {
            lump[i] = saveg_read8();
        }
        int lumpnum = W_CheckNumForName(lump);

        if (lump[0] && lumpnum >= 0)
        {
            musinfo.mapthing = NULL;
            musinfo.lastmapthing = NULL;
            musinfo.tics = 0;
            musinfo.current_item = lumpnum;
            S_ChangeMusInfoMusic(lumpnum, true);
            musinfo_music = true;
        }
    }
    if (!musinfo_music)
    {
        // start level music now
        S_Start();
    }

    // restore max_kill_requirement
    if (saveg_check_size(sizeof(max_kill_requirement)))
    {
        int tmp_max_kill_requirement = saveg_read32();
        if (saveg_compat > saveg_woof600)
        {
            max_kill_requirement = tmp_max_kill_requirement;
        }
        else
        {
            max_kill_requirement = totalkills;
        }
    }

    return true;
}

static boolean DoLoadGame()
{
    I_SetFastdemoTimer(false);

    // [crispy] loaded game must always be single player.
    // Needed for ability to use a further game loading, as well as
    // cheat codes and other single player only specifics.
    if (!command_loadgame)
    {
        netdemo = false;
        netgame = false;
        solonet = false;
        deathmatch = false;
    }

    gameaction = ga_nothing;

    savegamesize = M_ReadFile(savename, &savebuffer);
    save_p = savebuffer;

    if (savegamesize < SAVESTRINGSIZE)
    {
        Z_Free(savebuffer);
        savegamesize = SAVEGAMESIZE;
        return false;
    }

    // Check for zlib-compressed JSON stream
    //
    // Compressed: [char[24] description][uint32 decomp_len][zlib
    // stream]["WOOF_SNAPSHOT"][uint8[320*200] snapshot] Woof 16.0.0: [uint32
    // decomp_len][zlib stream] Plain JSON: [JSON text][NUL] Legacy: [char[24]
    // description][binary stream]

    byte *decomp_str = NULL;
    mz_ulong decomp_len = 0;

    save_p = savebuffer + SAVESTRINGSIZE;
    decomp_len = (mz_ulong)saveg_read32();
    if (!M_CheckStreamLength(decomp_len) || !M_CheckZlibHeader(save_p))
    {
        save_p = savebuffer;
        decomp_len = (mz_ulong)saveg_read32();
    }

    if (M_CheckStreamLength(decomp_len) && M_CheckZlibHeader(save_p))
    {
        decomp_str = malloc(decomp_len);

        mz_ulong actual_len = decomp_len;
        int mz_ret =
            mz_uncompress(decomp_str, &actual_len, (const byte *)save_p,
                          (mz_ulong)savegamesize - sizeof(int32_t));

        if (mz_ret != MZ_OK || actual_len != decomp_len)
        {
            free(decomp_str);
            decomp_str = NULL;
        }
    }

    // Uncompressed stream

    unsigned char *json_str = decomp_str;
    size_t json_len = (size_t)decomp_len;

    if (json_str == NULL)
    {
        json_str = savebuffer;
        json_len = savegamesize - 1;
    }

    // Check for JSON stream

    json_t *root = NULL;
    if (M_CheckJSONStream(json_str, json_len))
    {
        root = JS_OpenString((char *)json_str, json_len);
    }

    // Parse JSON stream or legacy binary savegame

    boolean ret = false;
    if (root)
    {
        ret = DoLoadGameJSON(root);
        JS_CloseOptions(NO_INDEX);
    }
    else
    {
        ret = DoLoadGameBinary();
    }

    if (decomp_str)
    {
        free(decomp_str);
    }

    if (!ret)
    {
        return false;
    }

    // done
    Z_Free(savebuffer);
    savegamesize = SAVEGAMESIZE;

    if (setsizeneeded)
    {
        R_ExecuteSetViewSize();
    }

    // draw the pattern into the back screen
    R_FillBackScreen();

    // killough 12/98: support -recordfrom and -loadgame -playdemo
    if (!command_loadgame)
    {
        singledemo = false; // Clear singledemo flag if loading from menu
    }
    else if (singledemo)
    {
        gameaction = ga_loadgame; // Mark that we're loading a game before demo
        G_DoPlayDemo();           // This will detect it and won't reinit level
    }
    else // Loading games from menu isn't allowed during demo recordings,
        if (demorecording) // So this can only possibly be a -recordfrom
                           // command.
        {
            G_BeginRecording(); // Start the -recordfrom, since the game was
                                // loaded.
        }

    ST_Start();

    return true;
}

static void PrintLevelTimes(void)
{
    if (totalleveltimes)
    {
        I_Printf(VB_DEBUG, "(%d:%02d) ",
                 ((totalleveltimes + leveltime) / TICRATE) / 60,
                 ((totalleveltimes + leveltime) / TICRATE) % 60);
    }

    I_Printf(VB_DEBUG, "%d:%05.2f", leveltime / TICRATE / 60,
             (float)(leveltime % (60 * TICRATE)) / TICRATE);
}

static void G_DoLoadGame(void)
{
    if (DoLoadGame())
    {
        if (savegamepage == QUICKSAVEPAGE)
        {
            if (savegameslot == AUTOSAVESLOT)
            {
                I_Printf(VB_DEBUG, "G_DoLoadGame: Auto Save, Time ");
            }
            else
            {
                I_Printf(VB_DEBUG, "G_DoLoadGame: Quick Save %02d, Time ",
                         savegameslot);
            }
        }
        else
        {
            const int slot_num = 10 * savegamepage + savegameslot;
            I_Printf(VB_DEBUG, "G_DoLoadGame: Slot %02d, Time ", slot_num);
        }

        PrintLevelTimes();
    }
}

boolean G_AutoSaveEnabled(void)
{
    return autosave;
}

//
// G_LoadAutoSaveDeathUse
// Loads the auto save if it's more recent than the current save slot.
// Returns true if the auto save is loaded.
//
boolean G_LoadAutoSaveDeathUse(void)
{
    char *auto_path = G_AutoSaveName();
    int64_t auto_time = M_FileMTime(auto_path);
    boolean result = (auto_time > 0);

    if (result)
    {
        if (savegameslot >= 0)
        {
            char *save_path = G_SaveGameName(savegameslot, savegamepage);
            int64_t save_time = M_FileMTime(save_path);
            free(save_path);
            result = (auto_time > save_time);
        }

        if (result)
        {
            G_LoadAutoSave(auto_path, false);
        }
    }

    free(auto_path);
    return result;
}

//
// G_LoadGameDeathUse
// Reloads the last manually saved/loaded slot, if any.
// Returns true if a slot was loaded.
//
boolean G_LoadGameDeathUse(void)
{
    if (savegameslot < 0)
    {
        return false;
    }

    char *name = G_SaveGameName(savegameslot, savegamepage);
    G_LoadGame(name, savegameslot, savegamepage, false);
    free(name);
    return true;
}

static void CheckSaveAutoSave(void)
{
    if (save_autosave)
    {
        save_autosave = false;
        gameaction = ga_saveautosave;
    }
}

//
// G_Ticker
// Make ticcmd_ts for the players.
//

void G_Ticker(void)
{
    // do player reborns if needed
    P_MapStart();
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        if (playeringame[i] && players[i].playerstate == PST_REBORN)
        {
            G_DoReborn(i);
        }
    }
    P_MapEnd();

    // do things to change the game state
    while (gameaction != ga_nothing)
    {
        switch (gameaction)
        {
            case ga_loadlevel:
                G_DoLoadLevel(false);
                break;
            case ga_newgame:
                G_DoNewGame();
                break;
            case ga_loadgame:
            case ga_loadautosave:
                G_DoLoadGame();
                break;
            case ga_savegame:
                G_DoSaveGame();
                break;
            case ga_playdemo:
                G_DoPlayDemo();
                break;
            case ga_completed:
                G_DoCompleted();
                break;
            case ga_victory:
                F_StartFinale();
                break;
            case ga_worlddone:
                G_DoWorldDone();
                break;
            case ga_reloadlevel:
                G_ReloadLevel();
                break;
            case ga_saveautosave:
                G_DoSaveAutoSave();
                break;
            case ga_rewind:
                G_LoadAutoKeyframe();
                break;
            default: // killough 9/29/98
                gameaction = ga_nothing;
                break;
        }
    }

    CheckSaveAutoSave();

    // killough 10/6/98: allow games to be saved during demo
    // playback, by the playback user (not by demo itself)

    if (demoplayback && sendsave)
    {
        sendsave = false;
        gameaction = ga_savegame;
    }

    // killough 9/29/98: Skip some commands while pausing during demo
    // playback, or while menu is active.
    //
    // We increment basetic and skip processing if a demo being played
    // back is paused or if the menu is active while a non-net game is
    // being played, to maintain sync while allowing pauses.
    //
    // P_Ticker() does not stop netgames if a menu is activated, so
    // we do not need to stop if a menu is pulled up during netgames.

    const boolean game_paused =
        (paused & 2
         || ((!demoplayback || menu_pause_demos) && menuactive && !netgame));

    if (game_paused)
    {
        boom_basetic++; // For revenant tracers and RNG -- we must maintain sync
        true_basetic++;
    }
    else
    {
        if (!timingdemo && !paused && !netgame && gamestate == GS_LEVEL
            && gameaction == ga_nothing)
        {
            G_SaveAutoKeyframe();
        }

        // get commands, check consistancy, and build new consistancy check
        int buf = (gametic / ticdup) % BACKUPTICS;

        for (int i = 0; i < MAXPLAYERS; i++)
        {
            if (!playeringame[i])
            {
                continue;
            }
            
            ticcmd_t *cmd = &players[i].cmd;

            memcpy(cmd, &netcmds[i], sizeof *cmd);

            // catch BT_JOIN before G_ReadDemoTiccmd overwrites it
            if (demoplayback && !(cmd->buttons & BT_CHANGE)
                && cmd->buttons & BT_JOIN)
            {
                G_JoinDemo();
            }

            // catch BTS_RELOAD for demo playback restart
            if (demoplayback && cmd->buttons & BT_SPECIAL
                && cmd->buttons & BT_SPECIALMASK
                && cmd->buttons & BTS_RELOAD)
            {
                G_DemoResetPlaybackTic();
                gameaction = ga_playdemo;
            }

            if (demoplayback)
            {
                G_ReadDemoTiccmd(cmd);
            }

            // [crispy] do not record tics while still playing back in demo
            // continue mode
            if (demorecording && !demoplayback)
            {
                G_WriteDemoTiccmd(cmd);
            }

            // Chat is a one-shot presentation event. The rollback code
            // compares ticcmds without it, so the character is handed over
            // to the presentation layer, which shows it once the tic
            // carrying it can no longer be rolled back.

            if (netgame && i != consoleplayer)
            {
                RB_ChatChar(gametic / ticdup, i, cmd->chatchar);
            }

            // check for turbo cheats
            // killough 2/14/98, 2/20/98 -- only warn in netgames and demos

            if (!rollback_resim && (netgame || demoplayback)
                && cmd->forwardmove > TURBOTHRESHOLD && !(gametic & 31)
                && ((gametic >> 5) & 3) == i)
            {
                displaymsg("%s is turbo!", DEH_StringColorized(strings_players[i])); // killough 9/29/98
            }

            if (netgame && !netdemo && !(gametic % ticdup))
            {
                // The comparison is a lockstep detector: with rollback the
                // samples come from predicted and resimulated states, so the
                // check is not reliable there. The ring is still filled (and
                // sent in ticcmds) for lockstep peers and Chocolate Doom
                // clients, which compare against our byte themselves.

                if (!rollback_enabled && gamestate == GS_LEVEL
                    && gametic / ticdup - levelstarttic / ticdup > BACKUPTICS
                    && consistancy[i][buf] != cmd->consistancy)
                {
                    I_Error(
                        "Desync: player %i at tic %i (got %i, expected %i)",
                        i, gametic / ticdup, cmd->consistancy,
                        consistancy[i][buf]);
                }

                // The record must always be written, including during a
                // rollback resim: that is what corrects the checksum we will
                // send BACKUPTICS tics from now, and what a lockstep peer
                // compares against.

                if (players[i].mo)
                {
                    consistancy[i][buf] = players[i].mo->x;
                }
                else
                {
                    consistancy[i][buf] = 0; // killough 2/14/98
                }
            }
        }

        // The demo bytes of the tic end here. A confirmed demo end truncates
        // the recording to this offset, dropping the predicted tics written
        // past the confirmed one.

        if (rollback_enabled && demorecording && !demoplayback)
        {
            RB_RecordDemoOffset(G_DemoPointerOffset());
        }

        if (demoplayback)
        {
            G_DemoAdvancePlaybackTic();
        }

        if (!rollback_resim)
        {
            HU_UpdateCommandHistory(&players[displayplayer].cmd);
        }

        // check for special buttons
        for (int i = 0; i < MAXPLAYERS; i++)
        {
            if (playeringame[i] && players[i].cmd.buttons & BT_SPECIAL)
            {
                switch (players[i].cmd.buttons & BT_SPECIALMASK)
                {
                    case BTS_RELOAD:
                        if (!demoplayback) // ignore in demos
                        {
                            if (!RB_RecordReloadLevel())
                            {
                                G_ConfirmedReloadLevel();
                            }
                        }
                        break;

                    case BTS_PAUSE:
                        if ((paused ^= 1))
                        {
                            S_PauseSound();
                            S_PauseMusic();
                        }
                        else
                        {
                            S_ResumeSound();
                            S_ResumeMusic();
                        }
                        break;

                    case BTS_SAVEGAME:
                        {
                            const int slot =
                                (players[i].cmd.buttons & BTS_SAVEMASK)
                                >> BTS_SAVESHIFT;

                            if (!RB_RecordSaveGame(slot))
                            {
                                G_ConfirmedSaveGame(slot);
                            }
                        }
                        break;

                    default:
                        break;
                }
            }
        }
    }

    oldleveltime = leveltime;

    // do main actions

    // killough 9/29/98: split up switch statement
    // into pauseable and unpauseable parts.

    if (gamestate == GS_LEVEL)
    {
        P_Ticker();
        ST_Ticker();
        AM_Ticker();
    }
    else if (game_paused)
    {
        // paused, nothing to do
    }
    else if (gamestate == GS_INTERMISSION)
    {
        WI_Ticker();
    }
    else if (gamestate == GS_FINALE)
    {
        F_Ticker();
    }
    else if (gamestate == GS_DEMOSCREEN)
    {
        D_PageTicker();
    }
}

//
// PLAYER STRUCTURE FUNCTIONS
// also see P_SpawnPlayer in P_Things
//

//
// G_PlayerReborn
// Called after a player dies
// almost everything is cleared and initialized
//

void G_PlayerReborn(int player)
{
    int frags[MAXPLAYERS];
    memcpy(frags, players[player].frags, sizeof(frags));
    int killcount = players[player].killcount;
    int itemcount = players[player].itemcount;
    int secretcount = players[player].secretcount;
    int maxkilldiscount = players[player].maxkilldiscount;
    int num_visitedlevels = players[player].num_visitedlevels;
    level_t *visitedlevels = players[player].visitedlevels;

    player_t *p = &players[player];

    // killough 3/10/98,3/21/98: preserve cheats across idclev
    {
        int cheats = p->cheats;
        memset(p, 0, sizeof(*p));
        p->cheats = cheats;
    }

    memcpy(p->frags, frags, sizeof(p->frags));
    p->killcount = killcount;
    p->itemcount = itemcount;
    p->secretcount = secretcount;
    p->maxkilldiscount = maxkilldiscount;
    p->num_visitedlevels = num_visitedlevels;
    p->visitedlevels = visitedlevels;

    p->usedown = p->attackdown = true; // don't do anything immediately
    p->playerstate = PST_LIVE;
    p->health = deh_initial_health; // Ty 03/12/98 - use dehacked values
    p->lastweapon = wp_fist;
    p->nextweapon = p->readyweapon = p->pendingweapon = wp_pistol;
    p->weaponowned[wp_fist] = true;
    p->weaponowned[wp_pistol] = true;
    p->ammo[am_clip] = deh_initial_bullets; // Ty 03/12/98 - use dehacked values

    for (int i = 0; i < NUMAMMO; i++)
    {
        p->maxammo[i] = maxammo[i];
    }
}

//
// G_CheckSpot
// Returns false if the player cannot be respawned
// at the given mapthing_t spot
// because something is occupying it
//

static boolean G_CheckSpot(int playernum, mapthing_t *mthing)
{
    if (!players[playernum].mo)
    {
        // first spawn of level, before corpses
        for (int i = 0; i < playernum; i++)
        {
            if (players[i].mo->x == mthing->x && players[i].mo->y == mthing->y)
            {
                return false;
            }
        }
        return true;
    }

    fixed_t x = mthing->x;
    fixed_t y = mthing->y;

    // killough 4/2/98: fix bug where P_CheckPosition() uses a non-solid
    // corpse to detect collisions with other players in DM starts
    //
    // Old code:
    // if (!P_CheckPosition (players[playernum].mo, x, y))
    //    return false;

    players[playernum].mo->flags |= MF_SOLID;
    int i = P_CheckPosition(players[playernum].mo, x, y);
    players[playernum].mo->flags &= ~MF_SOLID;
    if (!i)
    {
        return false;
    }

    // flush an old corpse if needed
    // killough 2/8/98: make corpse queue have an adjustable limit
    // killough 8/1/98: Fix bugs causing strange crashes

    if (bodyquesize > 0)
    {
        G_ResizeBodyQueue(bodyquesize);
        if (bodyqueslot >= bodyquesize)
        {
            P_RemoveMobj(bodyque[bodyqueslot % bodyquesize]);
        }
        bodyque[bodyqueslot++ % bodyquesize] = players[playernum].mo;
    }
    else if (!bodyquesize)
    {
        P_RemoveMobj(players[playernum].mo);
    }

    // spawn a teleport fog
    subsector_t *ss = R_PointInSubsector(x, y);

    // The code in the released source looks like this:
    //
    //    an = ( ANG45 * (((unsigned int) mthing->angle)/45) )
    //         >> ANGLETOFINESHIFT;
    //    mo = P_SpawnMobj (x+20*finecosine[an], y+20*finesine[an]
    //                     , ss->sector->floorheight
    //                     , MT_TFOG);
    //
    // But 'an' can be a signed value in the DOS version. This means that
    // we get a negative index and the lookups into finecosine/finesine
    // end up dereferencing values in finetangent[].
    // A player spawning on a deathmatch start facing directly west spawns
    // "silently" with no spawn fog. Emulate this.
    //
    // This code is imported from PrBoom+.

    fixed_t xa, ya;

    // This calculation overflows in Vanilla Doom, so use unsigned
    // arithmetic for a defined wraparound. 'an' is then always within [0,
    // 8191].
    const uint32_t k = (uint32_t)((signed int)mthing->angle / 45);
    const int an = (int)(((uint32_t)ANG45 * k) >> ANGLETOFINESHIFT);

    if (demo_compatibility)
    {
        switch (an)
        {
            case 4096:                  // -4096:
                xa = finetangent[2048]; // finecosine[-4096]
                ya = finetangent[0];    // finesine[-4096]
                break;
            case 5120:                  // -3072:
                xa = finetangent[3072]; // finecosine[-3072]
                ya = finetangent[1024]; // finesine[-3072]
                break;
            case 6144:                  // -2048:
                xa = finesine[0];       // finecosine[-2048]
                ya = finetangent[2048]; // finesine[-2048]
                break;
            case 7168:                  // -1024:
                xa = finesine[1024];    // finecosine[-1024]
                ya = finetangent[3072]; // finesine[-1024]
                break;
            case 0:
            case 1024:
            case 2048:
            case 3072:
                xa = finecosine[an];
                ya = finesine[an];
                break;
            default:
                I_Error("unexpected angle %d\n", an);
                xa = ya = 0;
                break;
        }
    }
    else
    {
        xa = finecosine[an];
        ya = finesine[an];
    }

    // Vanilla Doom wraps around here (20 * finetangent[0] overflows).
    mobj_t *mo = P_SpawnMobj((fixed_t)(x + 20 * (int64_t)xa),
                             (fixed_t)(y + 20 * (int64_t)ya),
                             ss->sector->floorheight, MT_TFOG);

    if (players[consoleplayer].viewz != 1) // don't start sound on first frame
    {
        S_StartSoundSource(players[consoleplayer].mo, mo, sfx_telept);
    }

    return true;
}

//
// G_DeathMatchSpawnPlayer
// Spawns a player at one of the random death match spots
// called at level load and each death
//

void G_DeathMatchSpawnPlayer(int playernum)
{
    int selections = deathmatch_p - deathmatchstarts;

    if (selections < MAXPLAYERS)
    {
        I_Error("Only %i deathmatch spots, %d required", selections,
                MAXPLAYERS);
    }

    for (int j = 0; j < 20; j++)
    {
        int i = P_Random(pr_dmspawn) % selections;
        if (G_CheckSpot(playernum, &deathmatchstarts[i]))
        {
            deathmatchstarts[i].type = playernum + 1;
            P_SpawnPlayer(&deathmatchstarts[i]);
            return;
        }
    }

    // no good spot, so the player will probably get stuck
    P_SpawnPlayer(&playerstarts[playernum]);
}

//
// G_DoReborn
//

void G_DoReborn(int playernum)
{
    if (!netgame)
    {
        if (gameaction != ga_reloadlevel)
        {
            gameaction = ga_loadlevel; // reload the level from scratch
        }
    }
    else
    { // respawn at the start

        // first dissasociate the corpse
        players[playernum].mo->player = NULL;

        // spawn at random spot if in death match
        if (deathmatch)
        {
            G_DeathMatchSpawnPlayer(playernum);
            return;
        }

        if (G_CheckSpot(playernum, &playerstarts[playernum]))
        {
            P_SpawnPlayer(&playerstarts[playernum]);
            return;
        }

        // try to spawn at one of the other players spots
        for (int i = 0; i < MAXPLAYERS; i++)
        {
            if (G_CheckSpot(playernum, &playerstarts[i]))
            {
                playerstarts[i].type = playernum + 1; // fake as other player
                P_SpawnPlayer(&playerstarts[i]);
                playerstarts[i].type = i + 1; // restore
                return;
            }
            // he's going to be inside something.  Too bad.
        }
        P_SpawnPlayer(&playerstarts[playernum]);
    }
}

// Commit actions requested from simulation are performed by the presentation
// layer once the requesting tic is confirmed: a predicted tic must not
// exit or reload the level, save a game or end the demo recording.

void G_ConfirmedLevelExit(boolean secret)
{
    secretexit = secret;
    gameaction = ga_completed;
}

void G_ConfirmedReloadLevel(void)
{
    gameaction = ga_reloadlevel;

    if (demorecording)
    {
        quickstart_queued = true;
    }
}

void G_ConfirmedSaveGame(int slot)
{
    if (!savedescription[0])
    {
        strcpy(savedescription, "NET GAME");
    }

    savegameslot = slot;
    gameaction = ga_savegame;
}

void G_ConfirmedEndDemo(int demo_offset)
{
    if (!demorecording)
    {
        return;
    }

    // Drop the tics recorded after the confirmed one: their inputs may still
    // have been predicted.

    if (demo_offset >= 0)
    {
        G_SetDemoPointerOffset(demo_offset);
    }

    G_CheckDemoStatus();
}

//
// G_WorldDone
//

void G_WorldDone(void)
{
    gameaction = ga_worlddone;

    if (secretexit)
    {
        players[consoleplayer].didsecret = true;
    }

    if (gamemapinfo)
    {
        if (gamemapinfo->flags & MapInfo_InterTextClear
            && gamemapinfo->flags & MapInfo_EndGame)
        {
            I_Printf(VB_DEBUG,
                "UMAPINFO: 'intertext = clear' with one of the end game keys.");
        }

        if (secretexit)
        {
            if (gamemapinfo->flags & MapInfo_InterTextSecretClear)
            {
                return;
            }
            if (gamemapinfo->intertextsecret)
            {
                F_StartFinale();
                return;
            }
        }
        else
        {
            if (gamemapinfo->flags & MapInfo_EndGame)
            {
                // game ends without a status screen.
                gameaction = ga_victory;
                return;
            }
            else if (gamemapinfo->flags & MapInfo_InterTextClear)
            {
                return;
            }
            else if (gamemapinfo->intertext)
            {
                F_StartFinale();
                return;
            }
        }
        // if nothing applied, use the defaults.
    }

    if (gamemode == commercial)
    {
        switch (gamemap)
        {
            case 15:
            case 31:
                if (!secretexit)
                {
                    break;
                }
            case 6:
            case 11:
            case 20:
            case 30:
                F_StartFinale();
                break;
        }
    }
}

static skill_t d_skill;
static int d_episode;
static int d_map;

void G_DeferedInitNew(skill_t skill, int episode, int map)
{
    d_skill = skill;
    d_episode = episode;
    d_map = map;
    gameaction = ga_newgame;

    if (demorecording)
    {
        G_DemoRestartRecording();
    }
}

void G_DoNewGame(void)
{
    I_SetFastdemoTimer(false);
    G_ReloadDefaults(false); // killough 3/1/98
    netgame = false;         // killough 3/29/98
    solonet = false;
    deathmatch = false;
    boom_basetic = gametic; // killough 9/29/98
    true_basetic = gametic;

    G_InitNew(d_skill, d_episode, d_map, false);
    gameaction = ga_nothing;

    if (demorecording)
    {
        G_BeginRecording();
    }
}

// killough 4/10/98: New function to fix bug which caused Doom
// lockups when idclev was used in conjunction with -fast.

void G_RefreshFastMonsters(void)
{
    static int fast = 0; // remembers fast state
    int fast_pending;

    fast_pending = skill_info.flags & SI_FAST_MONSTERS;

    if (fast != fast_pending) // only change if necessary
    {
        for (int i = 0; i < num_mobj_types; ++i)
        {
            if (mobjinfo[i].altspeed != NO_ALTSPEED)
            {
                int swap = mobjinfo[i].speed;
                mobjinfo[i].speed = mobjinfo[i].altspeed;
                mobjinfo[i].altspeed = swap;
            }
        }

        if ((fast = fast_pending))
        {
            for (int i = 0; i < num_states; i++)
            {
                if (states[i].flags & STATEF_SKILL5FAST
                    && (states[i].tics != 1 || demo_compatibility))
                {
                    states[i].tics >>=
                        1; // don't change 1->0 since it causes cycles
                }
            }
        }
        else
        {
            for (int i = 0; i < num_states; i++)
            {
                if (states[i].flags & STATEF_SKILL5FAST)
                {
                    states[i].tics <<= 1;
                }
            }
        }
    }
}

//
// G_InitNew
// Can be called by the startup code or the menu task,
// consoleplayer, displayplayer, playeringame[] should be set.

void G_InitNew(skill_t skill, int episode, int map, boolean from_savegame)
{
    if (paused)
    {
        paused = false;
        S_ResumeMusic();
    }

    skill = MIN(skill, num_skills - 1);

    if (episode < 1)
    {
        episode = 1;
    }

    // Disable all sanity checks if there are custom episode definitions. They
    // do not make sense in this case.
    if (!EpiCustom && W_CheckNumForName(G_MapName(episode, map)) == -1)
    {

        if (gamemode == retail)
        {
            if (episode > 4)
            {
                episode = 4;
            }
        }
        else if (gamemode == shareware)
        {
            if (episode > 1)
            {
                episode = 1; // only start episode 1 on shareware
            }
        }
        else if (episode > 3)
        {
            episode = 3;
        }

        if (map < 1)
        {
            map = 1;
        }
        if (map > 9 && gamemode != commercial)
        {
            map = 9;
        }
    }

    M_ClearRandom();

    // force players to be initialized upon first level load
    for (int i = 0; i < MAXPLAYERS; i++)
    {
        players[i].playerstate = PST_REBORN;
    }

    usergame = true; // will be set false if a demo
    paused = false;
    demoplayback = false;
    automapactive = false;
    viewactive = true;
    gameepisode = episode;
    gamemap = map;
    G_UpdateGameSkill(skill);
    gamemapinfo = G_LookupMapinfo(gameepisode, gamemap);

    if (skill_info.helper_dogs != -1)
    {
        dogs = skill_info.helper_dogs;
    }

    // [FG] total time for all completed levels
    totalleveltimes = 0;
    G_DemoResetPlaybackTic();

    HU_ResetCommandHistory();

    // jff 4/16/98 force marks on automap cleared every new level start
    AM_clearMarks();

    M_LoadOptions(); // killough 11/98: read OPTIONS lump from wad
    AM_ApplyColors(false);

    if (demo_version == DV_MBF)
    {
        G_MBFComp();
    }

    G_ResetRewind(true);

    G_DoLoadLevel(from_savegame);
}

void G_SimplifiedInitNew(int episode, int map)
{
    gameepisode = episode;
    gamemap = map;
    gamemapinfo = G_LookupMapinfo(episode, gamemap);

    AM_clearMarks();

    G_ResetRewind(false);

    G_DoLoadLevel(false);
}

void G_BindGameInputVariables(void)
{
    BIND_BOOL(autorun, true, "Always run");
    BIND_BOOL(dclick_use, true, "Double-click acts as use-button");
    BIND_BOOL(novert, true, "Disable vertical mouse movement");
    BIND_BOOL_STRICT(freelook, false, false, "Free look");
    M_BindBool("direct_vertical_aiming", &default_direct_vertical_aiming,
               &direct_vertical_aiming, false, wad_no,
               "Direct vertical aiming");
}

void G_BindGameVariables(void)
{
    BIND_BOOL(raw_input, true,
        "Raw gamepad/mouse input for turning/looking (0 = Interpolate; 1 = Raw)");
    BIND_BOOL(fake_longtics, true,
        "Fake high-resolution turning when using low-resolution turning");
    BIND_BOOL(shorttics, false, "Always use low-resolution turning");
    BIND_NUM(quickstart_cache_tics, 0, 0, TICRATE, "Quickstart cache tics");
    BIND_NUM(default_skill, 3, 1, 5,
        "Default skill level (1 = ITYTD; 2 = HNTR; 3 = HMP; 4 = UV; 5 = NM)");
    BIND_NUM(realtic_clock_rate, 100, 10, 1000, "Game speed percent");
    M_BindNum("max_player_corpse", &default_bodyquesize, NULL, 32, UL, UL,
              wad_no, "Maximum number of player corpses (< 0 = No limit)");
    BIND_NUM(death_use_action, 0, 0, 2,
        "Use-button action upon death (0 = Default; 1 = Last Save; 2 = Nothing)");
    BIND_BOOL(autosave, true,
        "Auto save at the beginning of a map, after completing the previous one");
}

void G_BindEnemVariables(void)
{
    M_BindNum("player_helpers", &default_dogs, &dogs, 0, 0, 3, wad_yes,
              "Number of helper dogs to spawn at map start");
    BIND_BOOL_STRICT(ghost_monsters, true, false,
        "Make ghost monsters (resurrected pools of gore) translucent");

    M_BindBool("monsters_remember", &default_monsters_remember,
               &monsters_remember, true, wad_yes,
               "Monsters return to their previous target after losing their "
               "current one");
    M_BindBool("monster_infighting", &default_monster_infighting,
               &monster_infighting, true, wad_yes,
               "Monsters fight each other when provoked");
    M_BindBool("monster_backing", &default_monster_backing, &monster_backing,
               false, wad_yes, "Ranged monsters back away from melee targets");
    M_BindBool("monster_avoid_hazards", &default_monster_avoid_hazards,
               &monster_avoid_hazards, true, wad_yes,
               "Monsters avoid hazards such as crushing ceilings");
    M_BindBool("monkeys", &default_monkeys, &monkeys, false, wad_yes,
               "Monsters move up/down steep stairs");
    M_BindBool("monster_friction", &default_monster_friction, &monster_friction,
               true, wad_yes, "Monsters are affected by friction modifiers");
    M_BindBool("help_friends", &default_help_friends, &help_friends, false,
               wad_yes, "Monsters prefer targets of injured allies");
    M_BindNum("friend_distance", &default_distfriend, &distfriend, 128, 0, 999,
              wad_yes, "Minimum distance that friends keep between each other");
    M_BindBool("dog_jumping", &default_dog_jumping, &dog_jumping, true, wad_yes,
               "Dogs are able to jump down from high ledges");
}

void G_BindWeapVariables(void)
{
    BIND_NUM(view_bobbing_pct, 4, 0, 4,
             "Player view bobbing (0 = 0%; 1 = 25%; ... 4 = 100%)");
    BIND_NUM(weapon_bobbing_pct, 4, 0, 4,
             "Player weapon bobbing (0 = 0%; 1 = 25%; ... 4 = 100%)");
    BIND_BOOL_STRICT(hide_weapon, false, false,
                     "Disable rendering of weapon sprites");
    BIND_NUM_STRICT(center_weapon, 0, 0, 2, 0,
        "Weapon alignment while attacking (1 = Centered; 2 = Bobbing)");
    BIND_BOOL(weapon_recoilpitch, false, "Recoil pitch from weapon fire");

    M_BindBool("weapon_recoil", &default_weapon_recoil, &weapon_recoil, false,
               wad_yes,
               "Physical recoil from weapon fire (affects compatibility)");
    BIND_BOOL(doom_weapon_toggles, true,
              "Allow toggling between SG/SSG and Fist/Chainsaw");
    BIND_BOOL(doom_weapon_cycle, false,
              "Next weapon skips lower priority weapon slots (SG/SSG and "
              "Fist/Chainsaw)");
    M_BindBool("player_bobbing", &default_player_bobbing, &player_bobbing, true,
               wad_no, "Physical player bobbing (affects compatibility)");

#define BIND_WEAP(num, v, help)                                               \
    M_BindNum("weapon_choice_" #num, &weapon_preferences[0][(num) - 1], NULL, \
              (v), 1, 9, wad_yes, help)

    BIND_WEAP(1, 6, "First choice for weapon (best)");
    BIND_WEAP(2, 9, "Second choice for weapon");
    BIND_WEAP(3, 4, "Third choice for weapon");
    BIND_WEAP(4, 3, "Fourth choice for weapon");
    BIND_WEAP(5, 2, "Fifth choice for weapon");
    BIND_WEAP(6, 8, "Sixth choice for weapon");
    BIND_WEAP(7, 5, "Seventh choice for weapon");
    BIND_WEAP(8, 7, "Eighth choice for weapon");
    BIND_WEAP(9, 1, "Ninth choice for weapon (worst)");
#undef BIND_WEAP

    M_BindBoolStrict("classic_bfg", &default_classic_bfg, &classic_bfg, false,
                     wad_yes, CFG_STRICT, false, "Use pre-beta BFG2704");
}

//----------------------------------------------------------------------------
//
// $Log: g_game.c,v $
// Revision 1.59  1998/06/03  20:23:10  killough
// fix v2.00 demos
//
// Revision 1.58  1998/05/16  09:16:57  killough
// Make loadgame checksum friendlier
//
// Revision 1.57  1998/05/15  00:32:28  killough
// Remove unnecessary crash hack
//
// Revision 1.56  1998/05/13  22:59:23  killough
// Restore Doom bug compatibility for demos, fix multiplayer status bar
//
// Revision 1.55  1998/05/12  12:46:16  phares
// Removed OVER_UNDER code
//
// Revision 1.54  1998/05/07  00:48:51  killough
// Avoid displaying uncalled for precision
//
// Revision 1.53  1998/05/06  15:32:24  jim
// document g_game.c, change externals
//
// Revision 1.52  1998/05/05  16:29:06  phares
// Removed RECOIL and OPT_BOBBING defines
//
// Revision 1.51  1998/05/04  22:00:33  thldrmn
// savegamename globalization
//
// Revision 1.50  1998/05/03  22:15:19  killough
// beautification, decls & headers, net consistency fix
//
// Revision 1.49  1998/04/27  17:30:12  jim
// Fix DM demo/newgame status, remove IDK (again)
//
// Revision 1.48  1998/04/25  12:03:44  jim
// Fix secret level fix
//
// Revision 1.46  1998/04/24  12:09:01  killough
// Clear player cheats before demo starts
//
// Revision 1.45  1998/04/19  19:24:19  jim
// Improved IWAD search
//
// Revision 1.44  1998/04/16  16:17:09  jim
// Fixed disappearing marks after new level
//
// Revision 1.43  1998/04/14  10:55:13  phares
// Recoil, Bobbing, Monsters Remember changes in Setup now take effect immediately
//
// Revision 1.42  1998/04/13  21:36:12  phares
// Cemented ESC and F1 in place
//
// Revision 1.41  1998/04/13  10:40:58  stan
// Now synch up all items identified by Lee Killough as essential to
// game synch (including bobbing, recoil, rngseed).  Commented out
// code in g_game.c so rndseed is always set even in netgame.
//
// Revision 1.40  1998/04/13  00:39:29  jim
// Fix automap marks carrying over thru levels
//
// Revision 1.39  1998/04/10  06:33:00  killough
// Fix -fast parameter bugs
//
// Revision 1.38  1998/04/06  04:51:32  killough
// Allow demo_insurance=2
//
// Revision 1.37  1998/04/05  00:50:48  phares
// Joystick support, Main Menu re-ordering
//
// Revision 1.36  1998/04/02  16:15:24  killough
// Fix weapons switch
//
// Revision 1.35  1998/04/02  04:04:27  killough
// Fix DM respawn sticking problem
//
// Revision 1.34  1998/04/02  00:47:19  killough
// Fix net consistency errors
//
// Revision 1.33  1998/03/31  10:36:41  killough
// Fix crash caused by last change, add new RNG options
//
// Revision 1.32  1998/03/28  19:15:48  killough
// fix DM spawn bug (Stan's fix)
//
// Revision 1.31  1998/03/28  17:55:06  killough
// Fix weapons switch bug, improve RNG while maintaining sync
//
// Revision 1.30  1998/03/28  15:49:47  jim
// Fixed merge glitches in d_main.c and g_game.c
//
// Revision 1.29  1998/03/28  05:32:00  jim
// Text enabling changes for DEH
//
// Revision 1.28  1998/03/27  21:27:00  jim
// Fixed sky bug for Ultimate DOOM
//
// Revision 1.27  1998/03/27  16:11:43  stan
// (SG) Commented out lines in G_ReloadDefaults that reset netgame and
//      deathmatch to zero.
//
// Revision 1.26  1998/03/25  22:51:25  phares
// Fixed headsecnode bug trashing memory
//
// Revision 1.25  1998/03/24  15:59:17  jim
// Added default_skill parameter to config file
//
// Revision 1.24  1998/03/23  15:23:39  phares
// Changed pushers to linedef control
//
// Revision 1.23  1998/03/23  03:14:27  killough
// Fix savegame checksum, net/demo consistency w.r.t. weapon switch
//
// Revision 1.22  1998/03/20  00:29:39  phares
// Changed friction to linedef control
//
// Revision 1.21  1998/03/18  16:16:47  jim
// Fix to idmusnum handling
//
// Revision 1.20  1998/03/17  20:44:14  jim
// fixed idmus non-restore, space bug
//
// Revision 1.19  1998/03/16  12:29:14  killough
// Add savegame checksum test
//
// Revision 1.18  1998/03/14  17:17:24  jim
// Fixes to deh
//
// Revision 1.17  1998/03/11  17:48:01  phares
// New cheats, clean help code, friction fix
//
// Revision 1.16  1998/03/09  18:29:17  phares
// Created separately bound automap and menu keys
//
// Revision 1.15  1998/03/09  07:09:20  killough
// Avoid realloc() in dprintf(), fix savegame -nomonsters bug
//
// Revision 1.14  1998/03/02  11:27:45  killough
// Forward and backward demo sync compatibility
//
// Revision 1.13  1998/02/27  08:09:22  phares
// Added gamemode checks to weapon selection
//
// Revision 1.12  1998/02/24  08:45:35  phares
// Pushers, recoil, new friction, and over/under work
//
// Revision 1.11  1998/02/23  04:19:35  killough
// Fix Internal and v1.9 Demo sync problems
//
// Revision 1.10  1998/02/20  22:50:51  killough
// Fix dprintf for multiplayer games
//
// Revision 1.9  1998/02/20  06:15:08  killough
// Turn turbo messages on in demo playbacks
//
// Revision 1.8  1998/02/17  05:53:41  killough
// Suppress "green is turbo" in non-net games
// Remove dependence on RNG for net consistency (intereferes with RNG)
// Use new RNG calling method, with keys assigned to blocks
// Friendlier savegame version difference message (instead of nothing)
// Remove futile attempt to make Boom v1.9-savegame-compatibile
//
// Revision 1.7  1998/02/15  02:47:41  phares
// User-defined keys
//
// Revision 1.6  1998/02/09  02:57:08  killough
// Make player corpse limit user-configurable
// Fix ExM8 level endings
// Stop 'q' from ending demo recordings
//
// Revision 1.5  1998/02/02  13:44:45  killough
// Fix dprintf and CheckSaveGame realloc bugs
//
// Revision 1.4  1998/01/26  19:23:18  phares
// First rev with no ^Ms
//
// Revision 1.3  1998/01/24  21:03:07  jim
// Fixed disappearence of nomonsters, respawn, or fast mode after demo play or IDCLEV
//
// Revision 1.1.1.1  1998/01/19  14:02:54  rand
// Lee's Jan 19 sources
//
//----------------------------------------------------------------------------
