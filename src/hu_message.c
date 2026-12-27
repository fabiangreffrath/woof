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

#include "hu_message.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "d_player.h"
#include "deh_strings.h"
#include "doomstat.h"
#include "hu_obituary.h"
#include "m_misc.h"
#include "rb_present.h"
#include "st_widgets.h"

static char pending_message[HU_MAXLINELENGTH];
static boolean message_pending;

// Feedback of the local player (chat echo, message settings) has its own
// slot, so that a pickup happening in the same frame cannot replace it.

static char posted_message[HU_MAXLINELENGTH];
static boolean posted_pending;

static char pending_announce[HU_MAXLINELENGTH];
static boolean announce_pending;

// Messages outside a level tic (menus, console feedback, rewind) are queued
// right away; the messages of a level tic belong to that tic and are
// presented by the rollback presentation layer.

void HU_QueueMessage(const char *text)
{
    M_StringCopy(pending_message, text, sizeof(pending_message));
    message_pending = true;
}

void HU_QueueAnnouncement(const char *text)
{
    M_StringCopy(pending_announce, text, sizeof(pending_announce));
    announce_pending = true;
}

void HU_PostMessage(const char *text)
{
    M_StringCopy(posted_message, text, sizeof(posted_message));
    posted_pending = true;
}

void HU_Message(struct player_s *target, msg_category_t category,
                const char *fmt, ...)
{
    char text[HU_MAXLINELENGTH];
    va_list args;

    if (target && target != &players[displayplayer])
    {
        return;
    }

    switch (category)
    {
        case MESSAGES_PICKUP:
            if (!show_pickup_messages)
            {
                return;
            }
            break;

        case MESSAGES_TOGGLE:
            if (!show_toggle_messages)
            {
                return;
            }
            break;

        case MESSAGES_OBITUARY:
            if (!show_obituary_messages)
            {
                return;
            }
            break;

        default:
            break;
    }

    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    RB_RecordMessage(text);
}

boolean HU_AnnounceSecret(struct player_s *target, int count, int total)
{
    char text[HU_MAXLINELENGTH];

    if (!hud_secret_message || target != &players[displayplayer])
    {
        return false;
    }

    if (hud_secret_message == SECRETMESSAGE_COUNT)
    {
        M_snprintf(text, sizeof(text), "Secret %d of %d revealed!", count,
                   total);
    }
    else
    {
        M_StringCopy(text, DEH_String(HUSTR_SECRETFOUND), sizeof(text));
    }

    return RB_RecordAnnouncement(text);
}

void HU_ResetMessages(void)
{
    message_pending = false;
    posted_pending = false;
    announce_pending = false;
    pending_message[0] = '\0';
    posted_message[0] = '\0';
    pending_announce[0] = '\0';
}

boolean HU_PopMessage(char *buffer, size_t size)
{
    if (!message_pending)
    {
        return false;
    }

    M_StringCopy(buffer, pending_message, size);
    message_pending = false;

    return true;
}

boolean HU_PopPostedMessage(char *buffer, size_t size)
{
    if (!posted_pending)
    {
        return false;
    }

    M_StringCopy(buffer, posted_message, size);
    posted_pending = false;

    return true;
}

boolean HU_PopAnnouncement(char *buffer, size_t size)
{
    if (!announce_pending)
    {
        return false;
    }

    M_StringCopy(buffer, pending_announce, size);
    announce_pending = false;

    return true;
}
