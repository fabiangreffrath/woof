//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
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

#ifndef G_DEMO_H
#define G_DEMO_H

#include "d_ticcmd.h"
#include "doomtype.h"

extern int playback_tic, playback_totaltics;

void G_EnableWarp(boolean warp);
void G_DemoSkipTics(void);
void G_DemoLevelStart(void);
void G_DemoResetPlaybackTic(void);
void G_DemoAdvancePlaybackTic(void);
void G_DemoRestartRecording(void);

void G_JoinDemo(void);
void G_ReadDemoTiccmd(ticcmd_t *cmd);
void G_WriteDemoTiccmd(ticcmd_t *cmd);
void G_DoPlayDemo(void);

void G_DeferedPlayDemo(const char *demo);
void G_RecordDemo(const char *name);
void G_BeginRecording(void);
boolean G_CheckDemoStatus(void);
void G_CheckDemoRecordingStatus(void);

int G_DemoPointerOffset(void);
void G_SetDemoPointerOffset(int offset);

#endif
