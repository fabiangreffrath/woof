//
// Copyright (C) 1999 by
// id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
// Copyright(C) 2021 by Ryan Krafnick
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

#ifndef G_COMPATIBILITY_H
#define G_COMPATIBILITY_H

#include "doomdata.h"
#include "doomstat.h"
#include "doomtype.h"
#include "m_json.h"

typedef enum
{
    CL_NONE = -1,
    CL_VANILLA,
    CL_BOOM,
    CL_MBF,
    CL_MBF21,
    CL_ID24,
} complevel_t;

extern complevel_t force_complevel, default_complevel;

// Runtime-only compatibility gates and values that cannot be expressed as
// config variables. Bound options are disabled directly in m_config.
typedef struct
{
    boolean strict;
    boolean critical;

    // non-config gates
    boolean allow_reverse;
    boolean allow_jump;
    boolean allow_air_thrust;
    boolean allow_pistol_start;
    boolean allow_direct_vertical_aiming;

    // STRICTMODE_COMP() effective values
    int comp_blazing;
    int comp_doorlight;
    int comp_skymap;
} compat_state_t;

extern compat_state_t compat;

void G_ParseCompDatabase(void);

void G_ApplyLevelCompatibility(map_t* map);

void G_UpdateCompatibility(void);
void G_ApplyStrictCompatibilityConfig(void);
void G_RefreshSkymapCompatibility(void);
void G_LockLevelCompatibility(void);

void G_ReloadDefaults(boolean keep_demover);

demo_version_t G_GetNamedComplevel(const char *arg);
const char *G_GetCurrentComplevelName(void);

void G_MBFComp(void);

int G_GameOptionSize(void);

byte *G_WriteOptions(byte *demo_p);
byte *G_ReadOptions(byte *demo_p);
byte *G_ReadOptionsMBF21(byte *demo_p);

json_mut_t *G_WriteOptionsJSON(json_mut_doc_t *doc);
void G_ReadOptionsJSON(json_t *root);

void G_BindCompVariables(void);

#endif
