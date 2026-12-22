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

#ifndef MN_MIDIPLAYER_H
#define MN_MIDIPLAYER_H

#include "mn_container.h"

void MN_MidiPlayerInit(void);

void MN_MidiPlayerOpen(void);

void MN_MidiPlayerReset(mn_item_t *item);

#endif
