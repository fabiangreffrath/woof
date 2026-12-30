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

#ifndef HU_MESSAGE_H
#define HU_MESSAGE_H

#include <stddef.h>

#include "doomtype.h"

#define HU_MAXLINELENGTH 120

struct player_s;

typedef enum
{
    MESSAGES_NONE,
    MESSAGES_TOGGLE,
    MESSAGES_PICKUP,
    MESSAGES_OBITUARY
} msg_category_t;

void HU_Message(struct player_s *target, msg_category_t category,
                const char *fmt, ...) PRINTF_ATTR(3, 4);

// Immediate, unfiltered message: chat echo and feedback about the message
// settings themselves, which must be shown even while messages are off.

void HU_PostMessage(const char *text);

// Release a formatted message or announcement to the HUD queue. Called for
// messages that are not tied to a simulated tic (menus, console feedback,
// rewind) and by the presentation layer for confirmed tics.

void HU_QueueMessage(const char *text);
void HU_QueueAnnouncement(const char *text);

boolean HU_AnnounceSecret(struct player_s *target, int count, int total);

// Drop every pending HUD message. Called whenever a level is loaded.

void HU_ResetMessages(void);

boolean HU_PopMessage(char *buffer, size_t size);
boolean HU_PopPostedMessage(char *buffer, size_t size);
boolean HU_PopAnnouncement(char *buffer, size_t size);

#define displaymsg(...)        HU_Message(NULL, MESSAGES_NONE, __VA_ARGS__)
#define pickupmsg(player, ...) HU_Message(player, MESSAGES_PICKUP, "%s", __VA_ARGS__)
#define togglemsg(...)         HU_Message(NULL, MESSAGES_TOGGLE, __VA_ARGS__)

#endif
