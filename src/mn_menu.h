//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
//  Copyright(C) 2020-2021 Fabian Greffrath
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
//   Menu widget stuff, episode selection and such.
//

#ifndef __M_MENU__
#define __M_MENU__

#include "doomtype.h"

struct event_s;

//
// MENUS
//
// Called by main loop,
// saves config file and calls I_Quit when user exits.
// Even when the menu is not displayed,
// this can resize the view and change game parameters.
// Does all the real work of the menu interaction.

boolean M_Responder(struct event_s *ev);

boolean M_ShortcutResponder(const struct event_s *ev);

// Called by main loop,
// only used for menu (skull cursor) animation.

void M_Ticker(void);

// Called by main loop,
// draws the menus directly into the screen buffer.

void M_Drawer(void);

// Called by D_DoomMain,
// loads the config file.

void M_Init(void);

// Called by intro code to force menu up upon a keypress,
// does nothing if menu is already up.

void MN_StartControlPanel(void);

void MN_AddEpisode(const char *map, const char *gfx, const char *txt, char key);
void MN_ClearEpisodes(void);

void MN_ForcedLoadGame(const char *msg); // killough 5/15/98: forced loadgames

void MN_NewGame(void);

typedef enum
{
    MENU_BG_OFF,
    MENU_BG_DARK,
    MENU_BG_TEXTURE,
} backdrop_t;

extern backdrop_t menu_backdrop;

void MN_CloseMenu(void);

// What happens to the menu that was up when a message is shown.

typedef enum
{
    // Dismissing the message ends the menu, as in vanilla.
    MSG_CLOSE_MENU,
    // The menu stays up and comes back when the message is dismissed.
    MSG_KEEP_MENU
} message_menu_t;

// Shows a centered message. When input is true, the given routine is called
// with the key that dismissed the message. Dismissing it ends the menu.

void M_StartMessage(const char *string, void (*routine)(int), boolean input);

// Same, but chooses what happens to the menu behind the message.

void M_StartMessageEx(const char *string, void (*routine)(int), boolean input,
                      message_menu_t menu);

void M_SaveAutoSave(void);

void M_StartSound(int sound_id);

typedef struct
{
    short x;
    short y;
    short w;
    short h;
} mrect_t;

typedef enum
{
    MENU_NULL = 0,
    MENU_UP = (1u << 0),
    MENU_DOWN = (1u << 1),
    MENU_LEFT = (1u << 2),
    MENU_RIGHT = (1u << 3),
    MENU_TAB_LEFT = (1u << 4),
    MENU_TAB_RIGHT = (1u << 5),
    MENU_BACKSPACE = (1u << 6),
    MENU_ENTER = (1u << 7),
    MENU_ESCAPE = (1u << 8),
    MENU_CLEAR = (1u << 9),
    MENU_DEFAULT = (1u << 10),
    MENU_APPLY = (1u << 11),
    MENU_ESCAPE_KEY_BACK = (1u << 12),
} menu_action_t;

#define M_X_CENTER (-1)
void MN_DrawTitle(int x, int y, boolean offsets, const char *patch,
                  const char *alttext);

void MN_DrawSkull(int x, int y);

void MN_DrawProgress(const char *text, int progress);
void MN_DrawNotification(const char *text, int color, boolean blink);

void MN_DisableItemInternal(boolean condition, const char *names[], int size);
#define MN_DisableItem(condition, ...)                                 \
    MN_DisableItemInternal((condition), (const char *[]){__VA_ARGS__}, \
                           sizeof((const char *[]){__VA_ARGS__})       \
                               / sizeof(const char *))

#endif

//----------------------------------------------------------------------------
//
// $Log: m_menu.h,v $
// Revision 1.4  1998/05/16  09:17:18  killough
// Make loadgame checksum friendlier
//
// Revision 1.3  1998/05/03  21:56:53  killough
// Add traditional_menu declaration
//
// Revision 1.2  1998/01/26  19:27:11  phares
// First rev with no ^Ms
//
// Revision 1.1.1.1  1998/01/19  14:02:58  rand
// Lee's Jan 19 sources
//
//
//----------------------------------------------------------------------------
