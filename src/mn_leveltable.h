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

#ifndef MN_LEVELTABLE_H
#define MN_LEVELTABLE_H

void MN_LevelTableInit(void);

void MN_LevelTableOpen(void);

const char *MN_LevelTableLevelTitle(int episode, int map);

typedef void (*mn_leveltable_callback_t)(int episode, int map);

void MN_LevelTableSetCallback(mn_leveltable_callback_t leveltable_callback);

#endif
