//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
//  Copyright (C) 2006-2025 by
//  The Odamex Team.
//  Copyright (C) 2020 by Ethan Watson
//  Copyright (C) 2025 by
//  Fabian Greffrath, Roman Fomin, Guilherme Miranda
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
//
// DESCRIPTION:
//      Here is a core component: drawing the floors and ceilings,
//       while maintaining a per column clipping list only.
//      Moreover, the sky areas have to be determined.
//
// MAXVISPLANES is no longer a limit on the number of visplanes,
// but a limit on the number of hash slots; larger numbers mean
// better performance usually but after a point they are wasted,
// and memory and time overheads creep in.
//
// For more information on visplanes, see:
//
// http://classicgaming.com/doom/editing/
//
// Lee Killough
//
//-----------------------------------------------------------------------------

#include <limits.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "i_system.h"
#include "i_thread.h"
#include "i_video.h"
#include "m_fixed.h"
#include "r_data.h"
#include "r_defs.h"
#include "r_draw.h"
#include "r_jobs.h"
#include "r_main.h"
#include "r_plane.h"
#include "r_sky.h"
#include "r_skydefs.h"
#include "r_state.h"
#include "r_tranmap.h"
#include "r_swirl.h" // [crispy] R_DistortedFlat()
#include "tables.h"
#include "v_patch.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

#define MAXVISPLANES 128    /* must be a power of 2 */

THREADLOCAL rasterregion_t *floorregion, *ceilingregion;

// killough -- hash function for visplanes
// Empirically verified to be fairly uniform:

// added sector tinting, adapted from Doom Retro
#define visplane_hash(picnum, lightlevel, height, tint) \
  (((unsigned)(picnum) * 3 + (unsigned)(lightlevel) + (unsigned)(height) * 7 + (unsigned)(tint) * 11) & (MAXVISPLANES - 1))

// killough 8/1/98: set static number of openings to be large enough
// (a static limit is okay in this case and avoids difficulties in r_segs.c)
// [MT] per-thread, malloc-backed (workers must not touch the zone allocator).
THREADLOCAL int maxopenings;
THREADLOCAL int *openings, *lastopening; // [FG] 32-bit integer math

// Clip values are the solid pixel bounding the range.
//  floorclip starts out SCREENHEIGHT
//  ceilingclip starts out -1

THREADLOCAL int *floorclip = NULL, *ceilingclip = NULL; // [FG] 32-bit integer math

//
// texture mapping
//

static THREADLOCAL fixed_t planeheight;

static THREADLOCAL fixed_t xoffs,yoffs;    // killough 2/28/98: flat offsets
static THREADLOCAL angle_t rotation;

static THREADLOCAL fixed_t viewx_trans, viewy_trans;

fixed_t *yslope = NULL;

skyprojection_t sky_projection;
static angle_t *xtoskyangle;

// Hexen-style foreground sky rendering
// uses the 0-index for transparency
static byte *skytran;

// [MT] per-thread plane buffers, (re)allocated when the video size changes.
static THREADLOCAL int plane_buffers_width = 0;
static THREADLOCAL int plane_buffers_height = 0;

//
// Per-row raster cache. Replaces both the span machinery (spanstart/cached*)
// and R_MapPlane's per-span recomputation: distance and light colormap are
// computed once per output row for a plane, then the per-column rasteriser
// resamples perspective-correctly from them.
//
typedef struct planerow_s
{
  fixed_t distance;
  const lighttable_t *colormap;
} planerow_t;

static THREADLOCAL planerow_t *planeraster = NULL;

static THREADLOCAL fixed_t *planecolcos = NULL;
static THREADLOCAL fixed_t *planecolsin = NULL;

// Perspective-correct resampling stride: the exact texture position is
// recomputed every planeleap rows and stepped linearly in between
// (RNR's Span_PolyRaster_Log2_* selection).
static THREADLOCAL int planeleap;
static THREADLOCAL int planeleaplog2;

static void R_AllocPlaneBuffers(void)
{
    // RNR spantype selection: clamp(round(log2(height * 0.02)), 2..4),
    // written out with integer thresholds (2^2.5*50 ~= 283, 2^3.5*50 ~= 566).
    if (video.height < 283)
    {
        planeleap = 4;
        planeleaplog2 = 2;
    }
    else if (video.height < 566)
    {
        planeleap = 8;
        planeleaplog2 = 3;
    }
    else
    {
        planeleap = 16;
        planeleaplog2 = 4;
    }

    if (plane_buffers_width >= video.width
        && plane_buffers_height >= video.height)
    {
        return;
    }

    plane_buffers_width = video.width;
    plane_buffers_height = video.height;

    floorclip = I_Realloc(floorclip, video.width * sizeof(*floorclip));
    ceilingclip = I_Realloc(ceilingclip, video.width * sizeof(*ceilingclip));

    planeraster = I_Realloc(planeraster, video.height * sizeof(*planeraster));

    planecolcos = I_Realloc(planecolcos, video.width * sizeof(*planecolcos));
    planecolsin = I_Realloc(planecolsin, video.width * sizeof(*planecolsin));

    maxopenings = video.width * video.height;
    openings = I_Realloc(openings, maxopenings * sizeof(*openings));

    memset(openings, 0, maxopenings * sizeof(*openings));
}

//
// R_InitPlanes
// Only at game startup.
//
void R_InitPlanes (void)
{
  xtoskyangle = (sky_projection == SKYPROJ_LINEAR) ? linearskyangle : xtoviewangle;
  skytran = W_CacheLumpName("SKYTRAN", PU_STATIC);

  // [MT] build the swirl tables single-threaded at startup (4 MB).
  R_InitDistortedFlats();
}

void R_InitPlanesRes(void)
{
  // [MT] floorclip/ceilingclip/spanstart/cached*/openings moved to per-thread
  // buffers, lazily allocated in R_AllocPlaneBuffers(). Only yslope stays
  // shared: it is rebuilt by R_SetupFreelook() on the main thread before the
  // render contexts are dispatched, then only read.
  yslope = Z_Calloc(video.height, sizeof(*yslope), PU_RENDERER, NULL);

  R_InitPlanes();
}

//
// R_PreparePlaneRows
//
// Once per plane: cache the distance and light colormap for every output
// row. Replaces the cachedheight/cacheddistance/cachedxstep/cachedystep
// row caches of the old R_MapPlane(). Same light selection as R_MapPlane
// used (zlight table, fixed colormap override).
//

static void R_PreparePlaneRows(const lighttable_t *const thiscolormap,
                               int miny, int maxy)
{
    for (int y = miny; y <= maxy; y++)
    {
        planerow_t *row = &planeraster[y];
        fixed_t dist = FixedMul(planeheight, yslope[y]);

        row->distance = dist;

        if (fixedcolormapoffset)
        {
            row->colormap = thiscolormap + fixedcolormapoffset;
        }
        else
        {
            uint32_t index = row->distance >> LIGHTZSHIFT;
            index = MIN(index, MAXLIGHTZ - 1);
            row->colormap = thiscolormap + planezlightoffset[index];
        }
    }
}

//
// R_RasterPlaneColumn
//
// Perspective-correct flat rendering for one screen column. Port of Rum and
// Raisin Doom's R_RasteriseColumnImpl (r_raster.cpp) to 16.16 fixed point and
// Doom's row-major flats. The exact world position of a row is recovered from
// the cached row distance every `planeleap` rows, and stepped linearly between
// recomputations, so the interpolation error is bounded by the leap and
// self-corrects. This replaces the whole span pipeline (R_MakeSpans +
// R_MapPlane + R_DrawSpan): with the transposed framebuffer the visplane
// columns ARE the scanlines.
//

// flat spot: y*64 + x from 6 integer bits of each frac - the same trick
// R_DrawSpan used (SoM).
#define PLANESPOT(xf, yf) ((((yf) >> 10) & 0xFC0) | (((xf) >> 16) & 0x3F))

static void R_RasterPlaneColumn(const byte *restrict source, int x, int top,
                                int bottom)
{
    int count = bottom - top;
    pixel_t *dest = xlookup[x] + rowofs[top]; // rows are contiguous (transposed)
    int row = top;

    const fixed_t scaledist = distscale[x];

    fixed_t anglecos, anglesin;
    if (!rotation)
    {
        // common case: read the per-frame cache filled by R_ClearPlanes()
        anglecos = planecolcos[x];
        anglesin = planecolsin[x];
    }
    else
    {
        const angle_t angle = viewangle + rotation + xtoviewangle[x];
        anglecos = finecosine[angle >> ANGLETOFINESHIFT];
        anglesin = finesine[angle >> ANGLETOFINESHIFT];
    }

    fixed_t distance = planeraster[row].distance;
    fixed_t length = FixedMul(distance, scaledist);
    uint32_t xfrac = viewx_trans + FixedMul(anglecos, length);
    uint32_t yfrac = viewy_trans - FixedMul(anglesin, length);

    while (count >= planeleap)
    {
        const int nextrow = row + planeleap;
        distance = planeraster[nextrow].distance;
        length = FixedMul(distance, scaledist);
        const uint32_t nextxfrac = viewx_trans + FixedMul(anglecos, length);
        const uint32_t nextyfrac = viewy_trans - FixedMul(anglesin, length);

        const uint32_t xstep = (nextxfrac - xfrac) >> planeleaplog2;
        const uint32_t ystep = (nextyfrac - yfrac) >> planeleaplog2;

        // Four rows per iteration: the row step is independent of the sampled
        // texel, so unrolling lets the compiler overlap the xfrac/yfrac
        // increments instead of serialising them one row at a time.
        int i = 0;

        for (; i + 4 <= planeleap; i += 4)
        {
            dest[0] = planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
            row++;
            xfrac += xstep;
            yfrac += ystep;

            dest[1] = planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
            row++;
            xfrac += xstep;
            yfrac += ystep;

            dest[2] = planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
            row++;
            xfrac += xstep;
            yfrac += ystep;

            dest[3] = planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
            row++;
            xfrac += xstep;
            yfrac += ystep;

            dest += 4;
        }

        for (; i < planeleap; i++)
        {
            *dest++ =
                planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
            row++;
            xfrac += xstep;
            yfrac += ystep;
        }

        // snap to the exact endpoint: interpolation error does not accumulate
        xfrac = nextxfrac;
        yfrac = nextyfrac;

        count -= planeleap;
    }

    // Remainder rows (fewer than planeleap): sample each row exactly from the
    // distance cache instead of dividing the delta - no integer division in
    // the hot path, and the result is a touch more accurate than a linear
    // tail.
    while (row <= bottom)
    {
        distance = planeraster[row].distance;
        length = FixedMul(distance, scaledist);
        xfrac = viewx_trans + FixedMul(anglecos, length);
        yfrac = viewy_trans - FixedMul(anglesin, length);

        *dest++ = planeraster[row].colormap[source[PLANESPOT(xfrac, yfrac)]];
        row++;
    }
}

#undef PLANESPOT

//
// R_ClearPlanes
// At begining of frame.
//

void R_ClearPlanes(void)
{
  int i;

  // [MT] per-thread buffers, sized to the current video mode.
  R_AllocPlaneBuffers();

  // opening / clipping determination
  // [MT] only this context's columns; outside of them no spans are drawn.
  for (i = r_context->startcol; i < r_context->endcol; i++)
  {
    floorclip[i] = viewheight, ceilingclip[i] = -1;

    // Per-frame trig cache for the flat rasteriser (non-rotated planes read
    // these instead of hitting finecosine/finesine per plane).
    const angle_t angle = viewangle + xtoviewangle[i];
    planecolcos[i] = finecosine[angle >> ANGLETOFINESHIFT];
    planecolsin[i] = finesine[angle >> ANGLETOFINESHIFT];
  }

  lastopening = openings;

  // texture calculation happens per row in R_PreparePlaneRows() now.
}

rasterregion_t *R_AddNewRasterRegion(fixed_t height, fixed_t xoffset,
                                     fixed_t yoffset, angle_t rotation,
                                     int32_t lightlevel, int32_t start,
                                     int32_t stop)
{
    rasterline_t defaultline = {.top = RASTER_INVALID, .bottom = 0};
    int16_t width = stop - start + 1;

    rasterregion_t *region =
        R_FrameScratchAlloc(sizeof(rasterregion_t), alignof(rasterregion_t));
    region->height = height;
    region->xoffset = xoffset;
    region->yoffset = yoffset;
    region->rotation = rotation;
    region->lightlevel = lightlevel;
    region->minx = start;
    region->maxx = stop;
    region->miny = video.height;
    region->maxy = -1;
    region->lines = NULL;

    if (width > 0)
    {
        region->lines = R_FrameScratchAlloc(width * sizeof(rasterline_t),
                                            alignof(rasterline_t));
        for (size_t i = 0; i < width; i++)
        {
            region->lines[i] = defaultline;
        }
    }

    return region;
}

static void DrawSkyTex(visplane_t *pl, sky_t *sky, skytex_t *skytex)
{
    const side_t * const side = sky->side;
    const int texture = texturetranslation[skytex->texture];
    dc_texheight = textureheight[texture] >> FRACBITS;
    dc_iscale = FixedMul(skyiscale, skytex->scaley);

    fixed_t deltax, deltay;
    if (uncapped && leveltime > oldleveltime)
    {
        deltay = LerpFixed(skytex->prevy, skytex->curry);
        deltax = LerpFixed(skytex->prevx, skytex->currx) << (ANGLETOSKYSHIFT - FRACBITS);
        dc_texturemid = skytex->mid + deltay;

        if (side)
        {
            deltax += LerpFixed(side->oldtextureoffset, side->textureoffset);
            dc_texturemid += side->rowoffset;
        }
    }
    else
    {
        deltay = skytex->curry;
        deltax = skytex->currx << (ANGLETOSKYSHIFT - FRACBITS);
        dc_texturemid = skytex->mid + deltay;

        if (side)
        {
            deltax += side->textureoffset;
            dc_texturemid += side->rowoffset;
        }
    }

    // sidedef-defined skies are stretched here
    if (side && !sky->vertically_scrolling)
    {
        // [MT] the sky_t fields written in this block are shared between
        // render contexts, but every context computes and stores the same
        // values (deterministic on the frame's inputs), so the concurrent
        // stores are benign - same approach as Rum and Raisin Doom.
        // If the sky is scrolled vertically for at least one tic,
        // we mark it as vertically-scrolling permanently
        if (sky->texturemid_tic != leveltime)
        {
            if (sky->old_texturemid != dc_texturemid)
            {
                sky->vertically_scrolling = true;
                sky->stretchable = false;
            }
            else
            {
                sky->texturemid_tic = leveltime;
                sky->old_texturemid = dc_texturemid;
            }
        }

        if (stretchsky && sky->stretchable)
        {
            dc_texturemid = dc_texturemid * dc_texheight / SKYSTRETCH_HEIGHT;
            dc_iscale = dc_iscale * dc_texheight / SKYSTRETCH_HEIGHT;
        }
    }

    if (colfunc != R_DrawTLColumn && !sky->vertically_scrolling && dc_texheight >= 128)
    {
        // Make sure the fade-to-color effect doesn't happen too early
        fixed_t diff = dc_texturemid - SCREENHEIGHT / 2 * FRACUNIT;
        if (diff < 0)
        {
            diff += textureheight[texture];
            diff %= textureheight[texture];
            dc_texturemid = SCREENHEIGHT / 2 * FRACUNIT + diff;
        }
        dc_skycolor = R_GetSkyColor(skytex->texture);
        colfunc = R_DrawSkyColumn;
    }

    const angle_t an = viewangle + deltax;

    const fixed_t base_iscale = dc_iscale;

    for (int x = pl->minx; x <= pl->maxx; x++)
    {
        dc_x = x;
        dc_yl = pl->top[x];
        dc_yh = pl->bottom[x];

        // [Alaux]
        if (sky_projection == SKYPROJ_CYLINDRICAL)
        {
            dc_iscale = FixedMul(base_iscale, finecosine[xtoviewangle[x] >> ANGLETOFINESHIFT]);
        }

        if (dc_yl != USHRT_MAX && dc_yl <= dc_yh)
        {
            int col = (an + xtoskyangle[x]) >> ANGLETOSKYSHIFT;
            col = FixedToInt(col * skytex->scalex);
            dc_source = R_GetColumn(texture, col);
            colfunc();
        }
    }

    colfunc = R_DrawColumn;
}

static void DrawSkyDef(visplane_t *pl, sky_t *sky)
{
    // Sky is always drawn full bright, i.e. colormaps[0] is used.
    // Because of this hack, sky is not affected by INVUL inverse mapping.
    //
    // killough 7/19/98: fix hack to be more realistic:

    if (STRICTMODE_COMP(comp_skymap)
        || !(dc_colormap = fixedcolormap))
    {
        dc_colormap = fullcolormap; // killough 3/20/98
    }

    DrawSkyTex(pl, sky, &sky->background);

    if (sky->type == SkyType_WithForeground)
    {
        // Special tranmap to avoid custom render path to render sky
        // transparently. See id24 SKYDEFS spec.
        dc_tranmap = skytran;
        colfunc = R_DrawTLColumn;
        DrawSkyTex(pl, sky, &sky->foreground);
        dc_tranmap = main_tranmap;
        colfunc = R_DrawColumn;
    }
}

// New function, by Lee Killough

void R_DoDrawPlane(rasterregion_t *r)
{
    r_context->rendered_visplanes++; // [MT] per-context stat
    const byte *source = NULL;

    if (r->minx > r->maxx)
    {
        return;
    }

    if (r->picnum != NO_TEXTURE)
    {
        // sky flat

        if (r->picnum == skyflatnum)
        {
            DrawSkyDef(r, levelskies);
            return;
        }

        if (r->picnum & PL_SKYFLAT)
        {
            sky_t *const sky = R_GetLevelsky(r->picnum & ~PL_SKYFLAT);
            DrawSkyDef(r, sky);
            return;
        }

        // regular flat

        // [crispy] add support for SMMU swirling flats
        if (flattranslation[r->picnum] == -1)
        {
            source = R_DistortedFlat(firstflat + r->picnum);
        }
        else
        {
            source = V_CacheFlatNum(firstflat + flattranslation[r->picnum],
                                    PU_STATIC);
        }
    }
    else
    {
        source = R_MissingFlat();
    }

    xoffs = r->xoffset; // killough 2/28/98: Add offsets
    yoffs = r->yoffset;
    rotation = r->rotation;

    // plane math updated for accounting flat rotation, thanks to Odamex
    if (r->rotation == 0)
    {
        viewx_trans = xoffs + viewx;
        viewy_trans = yoffs - viewy;
    }
    else
    {
        const fixed_t sin = finesine[r->rotation >> ANGLETOFINESHIFT];
        const fixed_t cos = finecosine[r->rotation >> ANGLETOFINESHIFT];

        viewx_trans = xoffs + FixedMul(viewx, cos) - FixedMul(viewy, sin);
        viewy_trans = yoffs - (FixedMul(viewx, sin) + FixedMul(viewy, cos));
    }

    planeheight = abs(r->height - viewz);

    // No rows were marked for this plane.
    if (r->maxy < 0)
    {
        return;
    }

    int light = (r->lightlevel >> LIGHTSEGSHIFT) + extralight;
    light = CLAMP(light, 0, LIGHTLEVELS - 1);

    planezlightoffset = zlightoffset[light];

    const lighttable_t * const thiscolormap = (r->tint >= 0)
                                            ? colormaps[r->tint]
                                            : fullcolormap;

    // [RNR] once per plane: per-row distance and light cache, limited to the
    // rows this plane actually covers (maintained in R_RenderSegLoop).
    R_PreparePlaneRows(thiscolormap, r->miny, r->maxy);

    // [RNR] per-column perspective-correct rasterisation - the span
    // generation pass (R_MakeSpans over pl->top/pl->bottom) is gone.
    for (int x = r->minx; x <= r->maxx; x++)
    {
        if (r->lines[x].top <= r->lines[x].bottom)
        {
            R_RasterPlaneColumn(source, x, r->lines[x].top, r->lines[x].bottom);
        }
    }
}

//----------------------------------------------------------------------------
//
// $Log: r_plane.c,v $
// Revision 1.8  1998/05/03  23:09:53  killough
// Fix #includes at the top
//
// Revision 1.7  1998/04/27  01:48:31  killough
// Program beautification
//
// Revision 1.6  1998/03/23  03:38:26  killough
// Use 'fullcolormap' for fully-bright F_SKY1
//
// Revision 1.5  1998/03/02  11:47:13  killough
// Add support for general flats xy offsets
//
// Revision 1.4  1998/02/09  03:16:03  killough
// Change arrays to use MAX height/width
//
// Revision 1.3  1998/02/02  13:28:40  killough
// performance tuning
//
// Revision 1.2  1998/01/26  19:24:45  phares
// First rev with no ^Ms
//
// Revision 1.1.1.1  1998/01/19  14:03:03  rand
// Lee's Jan 19 sources
//
//----------------------------------------------------------------------------
