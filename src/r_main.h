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
//
// DESCRIPTION:
//      System specific interface stuff.
//
//-----------------------------------------------------------------------------

#ifndef __R_MAIN__
#define __R_MAIN__

#include "doomtype.h"
#include "m_fixed.h"
#include "tables.h"

struct node_s;
struct player_s;
struct seg_s;

//
// POV related.
//

extern fixed_t  viewcos;
extern fixed_t  viewsin;
extern int      viewwindowx;
extern int      viewwindowy;
extern int      centerx;
extern int      centery;
extern fixed_t  centerxfrac;
extern fixed_t  centeryfrac;
extern fixed_t  projection, yprojection;
extern fixed_t  skyiscale;
extern int      validcount;
extern int      linecount;
extern int      loopcount;
extern fixed_t  bottomydeltafrac;
extern int      max_project_slope;

//
// Lighting LUT.
// Used for z-depth cuing per column/row,
//  and other lighting effects (sector ambient, flash).
//

// Lighting constants.

#define LIGHTLEVELS 16
#define LIGHTSEGSHIFT 4
#define MAXLIGHTSCALE 48
#define LIGHTSCALESHIFT 12
#define MAXLIGHTZ 128
#define LIGHTZSHIFT 20

// killough 3/20/98: Allow colormaps to be dynamic (e.g. underwater)
extern int numcolormaps;    // killough 4/4/98: dynamic number of maps

extern int **scalelightoffset;
extern int **zlightoffset;

// [RNR] per-column perspective correction for the flat rasteriser:
// distscale[x] = 1/cos(xtoviewangle[x]). Built by R_ExecuteSetViewSize on
// the main thread, read-only during rendering.
extern fixed_t *distscale;
// [MT] set while drawing walls / planes inside a render context, so both are
// per-thread.
extern THREADLOCAL int const *planezlightoffset;
extern THREADLOCAL int const *walllightoffset;

// killough 3/20/98, 4/4/98: end dynamic colormaps

extern int extralight;
extern const lighttable_t *fixedcolormap;
extern int fixedcolormapoffset;

// Number of diminishing brightness levels.
// There a 0-31, i.e. 32 LUT in the COLORMAP lump.

#define NUMCOLORMAPS 32

//
// Function pointer to switch refresh/drawing functions.
//

// [MT] colfunc switches constantly while drawing (walls, skies, translucency,
// fuzz), so each render thread keeps its own copy.
extern THREADLOCAL void (*colfunc)(void);

//
// Multithreaded rendering.
//

// [MT] Maximum number of parallel render contexts (column slabs).
#define MAX_RENDER_CONTEXTS 128

// [MT] Maximum number of sectors one mobj's sprite bounding box is recorded
// as overlapping, for the wide-sprite sector association used by the
// multithreaded renderer (see R_SortMobj). Same limit as RNR.
#define MAX_SECTOR_OVERLAPS 32

typedef struct
{
    int index;        // context index, 0 is the main render thread
    int startcol;     // view-relative column range [startcol, endcol)
    int endcol;

    // per-frame stats, written by the owning thread, summed after the flush
    int rendered_visplanes;
    int rendered_segs;
    int rendered_vissprites;
    int rendered_voxels;

    // microseconds taken last frame, used by the load balancer
    uint64_t timetaken;

    // exponentially smoothed frame time for stable load balancing
    double smoothed_time;

    uint8_t *sector_stamp;
    int sector_stamp_size;
    uint8_t *mobj_stamp;
    int mobj_stamp_size;
} rendercontext_t;

// TLS context currently being rendered by this thread.
extern THREADLOCAL rendercontext_t *r_context;

void R_InitRenderThreads(void);
void R_ShutdownRenderThreads(void);
void R_RenderViewContext(rendercontext_t *context);
int R_ActiveContexts(void);
boolean R_IsMultiThreaded(void);

//
// Utility functions.
//

extern int (*R_PointOnSide)(fixed_t x, fixed_t y, struct node_s *node);
int R_PointOnSide_Classic(fixed_t x, fixed_t y, struct node_s *node);
int R_PointOnSide_Precise(fixed_t x, fixed_t y, struct node_s *node);
int R_PointOnSegSide(fixed_t x, fixed_t y, struct seg_s *line);
angle_t R_PointToAngle(fixed_t x, fixed_t y);
angle_t R_PointToAngle2(fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2);
angle_t R_PointToAngleCrispy(fixed_t x, fixed_t y);
struct subsector_s *R_PointInSubsector(fixed_t x, fixed_t y);

//
// REFRESH - the actual rendering functions.
//

void R_UpdateViewAngleFunction(void);
void R_RenderPlayerView(struct player_s *player);   // Called by G_Drawer.
void R_Init(void);                           // Called by startup code.
void R_SetViewSize(int blocks);              // Called by M_Responder.

void R_InitLightTables(void);                // killough 8/9/98
int R_GetLightIndex(fixed_t scale);

extern boolean setsizeneeded;
void R_ExecuteSetViewSize(void);

void R_InitAnyRes(void);

// [AM] Fractional part of the current tic, in the half-open
//      range of [0.0, 1.0).  Used for interpolation.
extern fixed_t fractionaltic;

inline static fixed_t LerpFixed(fixed_t oldvalue, fixed_t newvalue)
{
    return (oldvalue + FixedMul(newvalue - oldvalue, fractionaltic));
}

// [AM] Interpolate between two angles.
inline static angle_t LerpAngle(angle_t oangle, angle_t nangle)
{
    if (nangle == oangle)
    {
        return nangle;
    }
    else if (nangle > oangle)
    {
        if (nangle - oangle < ANG270)
        {
            return oangle + (angle_t)((nangle - oangle) * FixedToDouble(fractionaltic));
        }
        else // Wrapped around
        {
            return oangle - (angle_t)((oangle - nangle) * FixedToDouble(fractionaltic));
        }
    }
    else // nangle < oangle
    {
        if (oangle - nangle < ANG270)
        {
            return oangle - (angle_t)((oangle - nangle) * FixedToDouble(fractionaltic));
        }
        else // Wrapped around
        {
            return oangle + (angle_t)((nangle - oangle) * FixedToDouble(fractionaltic));
        }
    }
}

extern boolean raw_input;

extern int autodetect_hom;

//
// Rendering stats
//

extern int rendered_visplanes, rendered_segs, rendered_vissprites, rendered_voxels;

void R_BindRenderVariables(void);

#endif

//----------------------------------------------------------------------------
//
// $Log: r_main.h,v $
// Revision 1.7  1998/05/03  23:00:42  killough
// beautification
//
// Revision 1.6  1998/04/06  04:43:17  killough
// Make colormaps fully dynamic
//
// Revision 1.5  1998/03/23  03:37:44  killough
// Add support for arbitrary number of colormaps
//
// Revision 1.4  1998/03/09  07:27:23  killough
// Avoid using FP for point/line queries
//
// Revision 1.3  1998/02/02  13:29:10  killough
// performance tuning
//
// Revision 1.2  1998/01/26  19:27:41  phares
// First rev with no ^Ms
//
// Revision 1.1.1.1  1998/01/19  14:03:08  rand
// Lee's Jan 19 sources
//
//
//----------------------------------------------------------------------------
