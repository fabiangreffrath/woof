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

#ifndef RB_PRESENT_H
#define RB_PRESENT_H

#include "doomtype.h"

struct mobj_s;

// One-shot presentation produced by a simulated tic (chat, HUD messages,
// sounds, committed UI actions) is collected in the tic's slot. The slot
// holds the result of the last simulation of that tic: a rollback resimulates
// tics that already produced presentation, so the slot is replaced, never
// appended to. The events are released once the tic can no longer be rolled
// back.

void RB_BeginTic(int tic);
void RB_EndTic(void);
void RB_DispatchEvents(void);
void RB_ResetPresentation(void);

// HUD presentation of the current tic. Messages and announcements outside a
// level tic (menus, console feedback, rewind) are shown at once.

void RB_RecordMessage(const char *text);

// Returns false when the announcement belongs to a tic that was already
// presented and must not repeat.

boolean RB_RecordAnnouncement(const char *text);

// Record the character a remote player typed on the given tic.

void RB_ChatChar(int tic, int player, char ch);

// One-shot presentation of the current level tic. The sound, automap stop
// and demo end are recorded into the tic's slot and applied once the tic is
// confirmed.

boolean RB_RecordSound(const struct mobj_s *origin, int sfx_id,
                       int pitch_range, int rumble_type);
boolean RB_RecordPalette(int layer);
boolean RB_RecordAutomapStop(void);
boolean RB_RecordReloadLevel(void);
boolean RB_RecordSaveGame(int slot);
boolean RB_RecordEndDemo(void);

// End offset of the demo recording after the current tic, used to drop the
// predicted tics written past a confirmed demo end.

void RB_RecordDemoOffset(int offset);

// Level exit request: recorded for the tic and committed (G_ConfirmedLevelExit)
// once the tic is confirmed. Returns false when the caller must perform the
// exit at once (no level tic / no rollback).

boolean RB_RecordLevelExit(boolean secret);

// The oldest recorded but not yet presented level exit, or -1.

int RB_PendingLevelExitTic(void);
boolean RB_PendingLevelExit(void);

// Drop the presentation of tics that are about to be resimulated.

void RB_OnRollbackStart(int start_tic);

// Capture the local player's presentation state after the tic.

void RB_RecordView(int tic);

// Show the local player from the last confirmed snapshot for one frame.

void RB_BeginPresentedView(void);
void RB_EndPresentedView(void);

// True if the local player was dead in the last confirmed snapshot.

boolean RB_LocalDeathConfirmed(void);

#endif
