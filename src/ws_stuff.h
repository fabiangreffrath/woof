//
// Copyright(C) 2024-2026 ceski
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
//      Weapon groups/slots.
//

#ifndef __WS_STUFF__
#define __WS_STUFF__

#include "doomdef.h"
#include "doomtype.h"

struct event_s;

void WS_Reset(void);
void WS_Init(void);
boolean WS_Responder(const struct event_s *ev);
boolean WS_GroupSelected(void);
weapontype_t WS_GetSlotWeapon(void);
void WS_ClearSelectedGroup(void);

void WS_BindVariables(void);

#endif
