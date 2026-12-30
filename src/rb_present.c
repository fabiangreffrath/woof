//
// Copyright(C) 2026 Roman Fomin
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
//     Confirmed presentation of simulated tics for rollback netcode.
//

#include "rb_present.h"

#include <string.h>

#include "am_map.h"
#include "d_player.h"
#include "rb_rollback.h"
#include "doomdef.h"
#include "doomstat.h"
#include "g_game.h"
#include "hu_chat.h"
#include "hu_message.h"
#include "m_misc.h"
#include "p_mobj.h"
#include "s_sound.h"
#include "st_stuff.h"

#define RB_EVENT_TICS   16
#define RB_EVENT_SOUNDS 8

typedef struct
{
    const mobj_t *origin;
    int sfx_id;
    int pitch_range;
    int rumble_type;
} rb_sound_t;

typedef struct
{
    int tic;

    char chat[MAXPLAYERS];

    boolean message;
    char text[HU_MAXLINELENGTH];

    boolean announce;
    char secret[HU_MAXLINELENGTH];

    int num_sounds;
    rb_sound_t sounds[RB_EVENT_SOUNDS];

    boolean palette;
    int palette_layer;

    boolean exit_level;
    boolean exit_secret;

    boolean automap_stop;
    boolean reload_level;
    boolean savegame;
    int savegame_slot;
    boolean end_demo;
    int demo_end_offset;
} rb_event_t;

static rb_event_t events[RB_EVENT_TICS];

// The next tic whose events have not been presented yet, or -1 before the
// first dispatch.

static int present_tic = -1;

// Set between RB_BeginTic() and RB_EndTic(); presentation of a level tic is
// collected into its slot, everything outside a tic is shown at once.

static boolean in_tic;

// The last tic that was started; dispatching between tics must not advance
// past it into a tic that has not been simulated yet.

static int last_tic = -1;

// Presentation state of the local player, captured after every simulated
// tic.

typedef struct
{
    int tic;
    boolean valid;
    boolean dead;
    player_t player;
    mobj_t mo;
} rb_view_t;

static rb_view_t views[RB_EVENT_TICS];
static int view_tic = -1;
static rb_view_t presented_view;

static boolean view_overridden;
static player_t saved_view_player;
static mobj_t saved_view_mo;

static int CurrentTic(void)
{
    return gametic / ticdup;
}

static rb_event_t *EventFor(int tic)
{
    rb_event_t *event = &events[tic % RB_EVENT_TICS];

    return event->tic == tic ? event : NULL;
}

// Presentation of a tic that is already confirmed cannot change anymore, so
// it can be shown right away. Everything else is held back: a resimulation
// may still replace it, or produce nothing at all.

static boolean CanPresent(int tic)
{
    if (rollback_resim)
    {
        return false;
    }

    return RB_TicConfirmed(tic);
}

static boolean InLevelTic(void)
{
    return in_tic && gamestate == GS_LEVEL;
}

void RB_RecordMessage(const char *text)
{
    if (!InLevelTic())
    {
        HU_QueueMessage(text);
        return;
    }

    // A tic that was already presented cannot change anymore: a rollback
    // resimulates tics that were shown before, and its findings must not
    // repeat.

    const int tic = CurrentTic();

    if (present_tic >= 0 && tic < present_tic)
    {
        return;
    }

    rb_event_t *event = EventFor(tic);

    if (event)
    {
        event->message = true;
        M_StringCopy(event->text, text, sizeof(event->text));
    }
}

boolean RB_RecordAnnouncement(const char *text)
{
    if (!InLevelTic())
    {
        HU_QueueAnnouncement(text);
        return true;
    }

    const int tic = CurrentTic();

    if (present_tic >= 0 && tic < present_tic)
    {
        return false;
    }

    rb_event_t *event = EventFor(tic);

    if (!event)
    {
        return false;
    }

    event->announce = true;
    M_StringCopy(event->secret, text, sizeof(event->secret));
    return true;
}

void RB_ChatChar(int tic, int player, char ch)
{
    rb_event_t *event;

    if (!ch || player < 0 || player >= MAXPLAYERS)
    {
        return;
    }

    if (CanPresent(tic))
    {
        HU_ChatCharEvent(player, ch);
        return;
    }

    event = EventFor(tic);

    if (event)
    {
        event->chat[player] = ch;
    }
}

// The slot of the tic that is being simulated, or NULL outside a level tic.

static rb_event_t *CurrentEvent(void)
{
    if (!InLevelTic())
    {
        return NULL;
    }

    return EventFor(CurrentTic());
}

boolean RB_RecordSound(const struct mobj_s *origin, int sfx_id,
                       int pitch_range, int rumble_type)
{
    rb_event_t *event = CurrentEvent();

    if (!event || event->num_sounds >= RB_EVENT_SOUNDS)
    {
        return false;
    }

    rb_sound_t *sound = &event->sounds[event->num_sounds++];

    sound->origin = origin;
    sound->sfx_id = sfx_id;
    sound->pitch_range = pitch_range;
    sound->rumble_type = rumble_type;

    return true;
}

boolean RB_RecordPalette(int layer)
{
    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->palette = true;
    event->palette_layer = layer;
    return true;
}

boolean RB_RecordAutomapStop(void)
{
    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->automap_stop = true;
    return true;
}

boolean RB_RecordReloadLevel(void)
{
    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->reload_level = true;
    return true;
}

boolean RB_RecordSaveGame(int slot)
{
    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->savegame = true;
    event->savegame_slot = slot;
    return true;
}

boolean RB_RecordEndDemo(void)
{
    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->end_demo = true;
    return true;
}

void RB_RecordDemoOffset(int offset)
{
    rb_event_t *event = CurrentEvent();

    if (event)
    {
        event->demo_end_offset = offset;
    }
}

boolean RB_RecordLevelExit(boolean secret)
{
    if (!rollback_enabled)
    {
        return false;
    }

    rb_event_t *event = CurrentEvent();

    if (!event)
    {
        return false;
    }

    event->exit_level = true;
    event->exit_secret = secret;
    return true;
}

int RB_PendingLevelExitTic(void)
{
    int pending = -1;

    for (int i = 0; i < RB_EVENT_TICS; ++i)
    {
        const int tic = events[i].tic;

        if (tic >= 0 && events[i].exit_level && (pending < 0 || tic < pending))
        {
            pending = tic;
        }
    }

    return pending;
}

boolean RB_PendingLevelExit(void)
{
    return RB_PendingLevelExitTic() >= 0;
}

void RB_OnRollbackStart(int start_tic)
{
    for (int i = 0; i < RB_EVENT_TICS; ++i)
    {
        if (events[i].tic >= start_tic)
        {
            events[i].tic = -1;
            memset(events[i].chat, 0, sizeof(events[i].chat));
        }

        if (views[i].tic >= start_tic)
        {
            views[i].tic = -1;
            views[i].valid = false;
        }
    }
}

void RB_BeginTic(int tic)
{
    rb_event_t *event = &events[tic % RB_EVENT_TICS];

    memset(event, 0, sizeof(*event));
    event->tic = tic;
    event->savegame_slot = -1;
    event->demo_end_offset = -1;

    in_tic = true;
    last_tic = tic;
}

void RB_EndTic(void)
{
    in_tic = false;
}

static void PresentEvent(rb_event_t *event)
{
    for (int i = 0; i < event->num_sounds; ++i)
    {
        const rb_sound_t *sound = &event->sounds[i];

        S_PlayRecordedSound(sound->origin, sound->sfx_id, sound->pitch_range,
                            sound->rumble_type);
    }

    if (event->message)
    {
        HU_QueueMessage(event->text);
    }

    if (event->announce)
    {
        HU_QueueAnnouncement(event->secret);
    }

    if (event->palette)
    {
        ST_SetPaletteLayer(event->palette_layer);
    }

    if (event->exit_level)
    {
        G_ConfirmedLevelExit(event->exit_secret);
    }

    if (event->automap_stop)
    {
        AM_Stop();
    }

    if (event->reload_level)
    {
        G_ConfirmedReloadLevel();
    }

    if (event->savegame)
    {
        G_ConfirmedSaveGame(event->savegame_slot);
    }

    for (int p = 0; p < MAXPLAYERS; ++p)
    {
        if (event->chat[p])
        {
            HU_ChatCharEvent(p, event->chat[p]);
        }
    }

    // Ends the demo recording, which may exit the process: the last one.

    if (event->end_demo)
    {
        G_ConfirmedEndDemo(event->demo_end_offset);
    }
}

void RB_DispatchEvents(void)
{
    const int curtic = last_tic;

    // A resimulation is not a new tic: its events are released afterwards,
    // when the tics it replayed are final.

    if (rollback_resim || curtic < 0)
    {
        return;
    }

    if (present_tic < 0)
    {
        present_tic = curtic;
    }

    // A rollback moves the simulation back; the tics below the cursor have
    // already been shown and are not shown again.

    while (present_tic <= curtic && CanPresent(present_tic))
    {
        rb_event_t *event = EventFor(present_tic);

        if (event)
        {
            PresentEvent(event);
            event->tic = -1;
        }

        ++present_tic;
    }
}

static void UpdatePresentedView(int curtic)
{
    if (rollback_resim)
    {
        return;
    }

    if (view_tic < 0)
    {
        view_tic = curtic;
    }

    while (view_tic <= curtic && CanPresent(view_tic))
    {
        rb_view_t *view = &views[view_tic % RB_EVENT_TICS];

        if (view->tic != view_tic)
        {
            // The slot was overwritten by a later tic, or the snapshot was
            // never recorded: drop it instead of stalling the cursor. A slot
            // that is only missing for the current tic waits for it.

            if (view_tic < curtic)
            {
                presented_view.valid = false;
                ++view_tic;
                continue;
            }

            break;
        }

        if (view->valid)
        {
            presented_view = *view;
        }
        else
        {
            presented_view.valid = false;
        }

        ++view_tic;
    }
}

void RB_RecordView(int tic)
{
    rb_view_t *view = &views[tic % RB_EVENT_TICS];
    const player_t *player = &players[consoleplayer];

    view->tic = tic;
    view->valid = gamestate == GS_LEVEL && consoleplayer >= 0
                  && consoleplayer < MAXPLAYERS
                  && playeringame[consoleplayer] && player->mo != NULL;
    view->dead = view->valid && player->playerstate == PST_DEAD;

    if (view->valid)
    {
        view->player = *player;
        view->mo = *player->mo;
    }

    UpdatePresentedView(tic);
}

boolean RB_LocalDeathConfirmed(void)
{
    UpdatePresentedView(CurrentTic());

    return presented_view.valid && presented_view.dead;
}

void RB_BeginPresentedView(void)
{
    if (view_overridden)
    {
        return;
    }

    UpdatePresentedView(CurrentTic());

    // Only a death that the simulation has predicted, but the server has not
    // confirmed, is hidden behind the last confirmed state. A confirmed
    // death, a respawn and other players' views are shown as simulated.

    if (!rollback_enabled || !presented_view.valid || presented_view.dead
        || gamestate != GS_LEVEL || displayplayer != consoleplayer)
    {
        return;
    }

    player_t *player = &players[displayplayer];
    mobj_t *mo = player->mo;

    if (!mo || player->playerstate != PST_DEAD)
    {
        return;
    }

    saved_view_player = *player;
    saved_view_mo = *mo;

    *player = presented_view.player;
    player->mo = mo;
    *mo = presented_view.mo;
    mo->player = player;

    view_overridden = true;
}

void RB_EndPresentedView(void)
{
    if (!view_overridden)
    {
        return;
    }

    players[displayplayer] = saved_view_player;

    mobj_t *mo = players[displayplayer].mo;

    if (mo)
    {
        *mo = saved_view_mo;
    }

    view_overridden = false;
}

void RB_ResetPresentation(void)
{
    for (int i = 0; i < RB_EVENT_TICS; ++i)
    {
        events[i].tic = -1;
        memset(events[i].chat, 0, sizeof(events[i].chat));
        views[i].tic = -1;
        views[i].valid = false;
    }

    present_tic = -1;
    view_tic = -1;
    presented_view.valid = false;
    in_tic = false;
    last_tic = -1;
}
