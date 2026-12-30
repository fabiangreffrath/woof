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
//      The actual span/column drawing functions.
//      Here find the main potential for optimization,
//       e.g. inline assembly, different algorithms.
//
//-----------------------------------------------------------------------------

#include <string.h>

#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "g_compatibility.h"
#include "i_system.h"
#include "i_video.h"
#include "m_fixed.h"
#include "r_defs.h"
#include "r_draw.h"
#include "r_main.h"
#include "r_state.h"
#include "r_tranmap.h"
#include "v_palette.h"
#include "v_patch.h"
#include "v_video.h"
#include "z_zone.h"

//
// All drawing to the view buffer is accomplished in this file.
// The other refresh files only know about ccordinates,
//  not the architecture of the frame buffer.
// Conveniently, the frame buffer is a linear one,
//  and we need only the base address,
//  and the total size == width*height*depth/8.,
//

int scaledviewwidth;
int scaledviewheight; // killough 11/98
int scaledviewx;
int scaledviewy;
int viewwidth;
int viewheight;
int viewwindowx;
int viewwindowy;
// [MT] shared between r_draw.c and r_plane.c (flat rasteriser destination
// addressing). Rebuilt by R_InitBuffer() on the main thread, read-only
// during rendering.
pixel_t **xlookup = NULL;
int *rowofs = NULL;
static int linesize; // killough 11/98

// Backing buffer containing the bezel drawn around the screen and surrounding
// background.

static pixel_t *background_buffer = NULL;

//
// R_DrawColumn
// Source is the top of the column to scale.
//

// [MT] thread-local drawer state, see r_draw.h.
THREADLOCAL const lighttable_t *dc_colormap;
THREADLOCAL int dc_x;
THREADLOCAL int dc_x1;
THREADLOCAL int dc_yl;
THREADLOCAL int dc_yh;
THREADLOCAL fixed_t dc_iscale;
THREADLOCAL fixed_t dc_texturemid;
THREADLOCAL int dc_texheight; // killough
THREADLOCAL byte *dc_source;  // first pixel in a column (possibly virtual)
THREADLOCAL byte dc_skycolor;

//
// A column is a vertical slice/span from a wall texture that,
//  given the DOOM style restrictions on the view orientation,
//  will always have constant z depth.
// Thus a special case loop for very fast rendering can
//  be used. It has also been used with Wolfenstein 3D.
//

// Inner loop that does the actual texture mapping,
//  e.g. a DDA-lile scaling.
// This is as fast as it gets.       (Yeah, right!!! -- killough)
//
// killough 2/1/98: more performance tuning

// heightmask is the Tutti-Frutti fix -- killough

void R_DrawColumn(void)
{
    int count = dc_yh - dc_yl + 1;
    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *restrict dest = xlookup[dc_x] + rowofs[dc_yl];
    const fixed_t fracstep = dc_iscale;
    fixed_t frac = dc_texturemid + (dc_yl - centery) * fracstep;

    const byte *const restrict source = dc_source;
    const lighttable_t *const restrict colormap = dc_colormap;
    int heightmask = dc_texheight - 1;

    if (dc_texheight & heightmask)
    {
        heightmask++;
        heightmask <<= 16;
        if (frac < 0)
        {
            while ((frac += heightmask) < 0)
                ;
        }
        else
        {
            while (frac >= heightmask)
            {
                frac -= heightmask;
            }
        }

        while (count >= 2)
        {
            dest[0] = colormap[source[frac >> FRACBITS]];
            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }
            if (frac < 0)
            {
                frac += heightmask;
            }

            dest[1] = colormap[source[frac >> FRACBITS]];
            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }
            if (frac < 0)
            {
                frac += heightmask;
            }

            dest += 2;
            count -= 2;
        }

        if (count)
        {
            *dest = colormap[source[frac >> FRACBITS]];
        }
    }
    else
    {
        // Power of two, or a patch (heightmask == -1): four rows per
        // iteration, so the loop branches once per four pixels instead of
        // once per pixel.
        while (count >= 4)
        {
            dest[0] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest[1] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest[2] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest[3] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest += 4;
            count -= 4;
        }

        while (count-- > 0)
        {
            *dest++ = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
        }
    }
}

// Here is the version of R_DrawColumn that deals with translucent  // phares
// textures and sprites. It's identical to R_DrawColumn except      //    |
// for the spot where the color index is stuffed into *dest. At     //    V
// that point, the existing color index and the new color index
// are mapped through the TRANMAP lump filters to get a new color
// index whose RGB values are the average of the existing and new
// colors.
//
// Since we're concerned about performance, the 'translucent or
// opaque' decision is made outside this routine, not down where the
// actual code differences are.

void R_DrawTLColumn(void)
{
    int count = dc_yh - dc_yl + 1;
    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *restrict dest = xlookup[dc_x] + rowofs[dc_yl];
    const fixed_t fracstep = dc_iscale;
    fixed_t frac = dc_texturemid + (dc_yl - centery) * fracstep;

    const byte *const restrict source = dc_source;
    const byte *const restrict tranmap = dc_tranmap;
    const lighttable_t *const restrict colormap = dc_colormap;
    int heightmask = dc_texheight - 1;

    byte src;

    if (dc_texheight & heightmask)
    {
        heightmask++;
        heightmask <<= 16;
        if (frac < 0)
        {
            while ((frac += heightmask) < 0)
                ;
        }
        else
        {
            while (frac >= heightmask)
            {
                frac -= heightmask;
            }
        }

        do
        {
            src = source[frac >> 16];
            *dest = tranmap[(*dest << 8) + colormap[src]];
            dest++;

            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }

            if (frac < 0)
            {
                frac += heightmask;
            }
        } while (--count);
    }
    else
    {
        while (count >= 2)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            dest[0] = tranmap[(dest[0] << 8) + colormap[src]];
            frac += fracstep;

            src = source[(frac >> FRACBITS) & heightmask];
            dest[1] = tranmap[(dest[1] << 8) + colormap[src]];
            frac += fracstep;

            dest += 2;
            count -= 2;
        }

        if (count)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            *dest = tranmap[(*dest << 8) + colormap[src]];
        }
    }
}

//
// Sky drawing: for showing just a color above the texture
// Taken from Eternity Engine eternity-engine/source/r_draw.c:L170-234

void R_DrawSkyColumn(void)
{
    int count = dc_yh - dc_yl + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *restrict dest = xlookup[dc_x] + rowofs[dc_yl];

    const fixed_t fracstep = dc_iscale;
    fixed_t frac = dc_texturemid + (dc_yl - centery) * fracstep;

    const byte *const restrict source = dc_source;
    const lighttable_t *const restrict colormap = dc_colormap;
    const byte skycolor = dc_skycolor;

    // Fill in the median color here
    // Have two intermediary fade lines, using the main_tranmap structure

    int i, n;

    if (frac < -2 * FRACUNIT)
    {
        n = (-frac - 2 * FRACUNIT + fracstep - 1) / fracstep;
        if (n > count)
        {
            n = count;
        }

        for (i = 0; i < n; ++i)
        {
            *dest++ = colormap[skycolor];
            frac += fracstep;
        }

        if (!(count -= n))
        {
            return;
        }
    }

    if (frac < -FRACUNIT)
    {
        n = (-frac - FRACUNIT + fracstep - 1) / fracstep;
        if (n > count)
        {
            n = count;
        }

        for (i = 0; i < n; ++i)
        {
            *dest++ = main_tranmap
                [(main_tranmap[(colormap[source[0]] << 8) + colormap[skycolor]]
                  << 8)
                 + colormap[skycolor]];

            frac += fracstep;
        }

        if (!(count -= n))
        {
            return;
        }
    }

    // Now it's on the edge
    if (frac < 0)
    {
        n = (-frac + fracstep - 1) / fracstep;
        if (n > count)
        {
            n = count;
        }

        for (i = 0; i < n; ++i)
        {
            *dest++ =
                main_tranmap[(colormap[source[0]] << 8) + colormap[skycolor]];

            frac += fracstep;
        }

        if (!(count -= n))
        {
            return;
        }
    }

    int heightmask = dc_texheight - 1;

    if (dc_texheight & heightmask) // not a power of 2 -- killough
    {
        heightmask++;
        heightmask <<= FRACBITS;

        while (frac >= heightmask)
        {
            frac -= heightmask;
        }

        do
        {
            *dest++ = colormap[source[frac >> FRACBITS]];

            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }
        } while (--count);
    }
    else
    {
        while (count >= 2)
        {
            dest[0] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest[1] = colormap[source[(frac >> FRACBITS) & heightmask]];
            frac += fracstep;
            dest += 2;
            count -= 2;
        }

        if (count)
        {
            *dest = colormap[source[(frac >> FRACBITS) & heightmask]];
        }
    }
}

//
// Spectre/Invisibility.
//

#define FUZZTABLE 50
#define FUZZOFF   1

// killough 11/98: convert fuzzoffset to be screenwidth-independent
static const int fuzzoffset[FUZZTABLE] =
{
    FUZZOFF,-FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,
    FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,
    FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,
    FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF
};

// [MT] fuzzpos is thread-local scratch. Each render context starts from the
// shared fuzzpos_tit, then accumulates locally for the columns it draws. This
// is intentionally not vanilla-exact across slabs: a scalar per-slab seed
// cannot reproduce vanilla's global sprite-major phase.
static THREADLOCAL int fuzzpos = 0;

// [crispy] draw fuzz effect independent of rendering frame rate
static int fuzzpos_tic;

void R_SetFuzzPosTic(void)
{
    if (R_IsMultiThreaded())
    {
        // [MT] Advance the shared seed exactly once per tic, independent of
        // how much any render context consumed. Every context restarts from
        // fuzzpos_tic, so all slabs animate in lockstep. This does not aim
        // for vanilla-exact cross-slab phase.
        fuzzpos_tic = (fuzzpos_tic + 1) % FUZZTABLE;
    }
    else
    {
        if (fuzzpos == fuzzpos_tic)
        {
            fuzzpos = (fuzzpos + 1) % FUZZTABLE;
        }
        fuzzpos_tic = fuzzpos;
    }
}

// Restart the current draw pass from the tic position. In single-threaded
// mode this is the vanilla per-frame reset.
void R_SetFuzzPosDraw(void)
{
    fuzzpos = fuzzpos_tic;
}

//
// Framebuffer postprocessing.
// Creates a fuzzy image by copying pixels
//  from adjacent ones to left and right.
// Used with an all black colormap, this
//  could create the SHADOW effect,
//  i.e. spectres and invisible players.
//

static void DrawFuzzColumnOriginal(void)
{
    boolean cutoff = false;

    // Adjust borders. Low...
    if (!dc_yl)
    {
        dc_yl = 1;
    }

    // .. and high.
    if (dc_yh == viewheight - 1)
    {
        dc_yh = viewheight - 2;
        cutoff = true;
    }

    int count = dc_yh - dc_yl;

    // Zero length.
    if (count < 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    // Keep till detailshift bug in blocky mode fixed,
    //  or blocky mode removed.

    // Does not work with blocky mode.
    pixel_t *dest = xlookup[dc_x] + rowofs[dc_yl];

    // Looks like an attempt at dithering,
    // using the colormap #6 (of 0-31, a bit brighter than average).

    count++; // killough 1/99: minor tuning

    do
    {
        // Lookup framebuffer, and retrieve
        // a pixel that is either one row
        // above or below the current one.
        // Add index from colormap to index.
        // killough 3/20/98: use fullcolormap instead of colormaps
        // killough 11/98: use linesize

        // fraggle 1/8/2000: fix with the bugfix from lees
        // why_i_left_doom.html

        *dest =
            fullcolormap[6 * 256 + dest[fuzzoffset[fuzzpos]]];
        dest++;

        ++fuzzpos;

        // Clamp table lookup index.
        fuzzpos &= (fuzzpos - FUZZTABLE) >> (8 * sizeof(fuzzpos) - 1); // killough 1/99
    } while (--count);

    // [crispy] if the line at the bottom had to be cut off,
    // draw one extra line using only pixels of that line and the one above
    if (cutoff)
    {
        *dest = fullcolormap
            [6 * 256 + dest[(fuzzoffset[fuzzpos] - FUZZOFF) / 2]];
    }
}

// [FG] "blocky" spectre drawing for hires mode

static int fuzzblocksize;

// [MT] blocky/refraction fuzz writes fuzzblocksize-wide blocks on a global
// column grid (dc_x % fuzzblocksize), so block placement does not depend on
// slab boundaries.
static void DrawFuzzColumnBlocky(void)
{
    boolean cutoff = false;

    const int blockstart = dc_x - dc_x % fuzzblocksize;

    // Draw if this column owns the block, or if it is the first column of
    // the sprite slice and the block began to its left.
    if (dc_x % fuzzblocksize && dc_x != dc_x1)
    {
        return;
    }

    if (!dc_yl)
    {
        dc_yl = 1;
    }

    if (dc_yh == viewheight - 1)
    {
        dc_yh = viewheight - 2;
        cutoff = true;
    }

    int count = dc_yh - dc_yl;

    if (count < 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    ++count;

    pixel_t *dest = xlookup[dc_x] + rowofs[dc_yl];

    int lines = fuzzblocksize - (dc_yl % fuzzblocksize);

    const int fuzzblockwidth =
        MIN(blockstart + fuzzblocksize, r_context->endcol) - dc_x;

    do
    {
        count -= lines;

        // if (count < 0)
        // {
        //    lines += count;
        //    count = 0;
        // }
        const int mask = count >> (8 * sizeof(mask) - 1);
        lines += count & mask;
        count &= ~mask;

        const byte fuzz =
            fullcolormap[6 * 256 + dest[fuzzoffset[fuzzpos]]];

        const int columns = MAX(1, lines);
        int width = fuzzblockwidth;
        pixel_t *dest2 = dest;

        while (width--)
        {
            memset(dest2, fuzz, columns);
            dest2 += linesize;
        }

        dest += columns;

        ++fuzzpos;

        // Clamp table lookup index.
        fuzzpos &= (fuzzpos - FUZZTABLE) >> (8 * sizeof(fuzzpos) - 1); // killough 1/99

        lines = fuzzblocksize;
    } while (count);

    if (cutoff)
    {
        const byte fuzz = fullcolormap
            [6 * 256 + dest[(fuzzoffset[fuzzpos] - FUZZOFF) / 2]];

        int width = fuzzblockwidth;
        pixel_t *dest2 = dest;

        while (width--)
        {
            *dest2 = fuzz;
            dest2 += linesize;
        }
    }
}

#define FUZZDARK (6 * 256)
#define FUZZPAL  256

static const int fuzzdark[FUZZTABLE] =
{
    4 * FUZZPAL, 0, 6 * FUZZPAL, 0, 6 * FUZZPAL, 6 * FUZZPAL, 0,
    6 * FUZZPAL, 6 * FUZZPAL, 0, 6 * FUZZPAL, 6 * FUZZPAL, 6 * FUZZPAL, 0,
    6 * FUZZPAL, 8 * FUZZPAL, 6 * FUZZPAL, 0, 0, 0, 0,
    4 * FUZZPAL, 0, 0, 6 * FUZZPAL, 6 * FUZZPAL, 6 * FUZZPAL, 6 * FUZZPAL, 0,
    4 * FUZZPAL, 0, 6 * FUZZPAL, 6 * FUZZPAL, 0, 0, 6 * FUZZPAL,
    6 * FUZZPAL, 0, 0, 0, 0, 6 * FUZZPAL, 6 * FUZZPAL,
    6 * FUZZPAL, 6 * FUZZPAL, 0, 6 * FUZZPAL, 6 * FUZZPAL, 0, 6 * FUZZPAL,
};

static void DrawFuzzColumnRefraction(void)
{
    boolean cutoff = false;

    const int blockstart = dc_x - dc_x % fuzzblocksize;

    // same ownership rule as DrawFuzzColumnBlocky above
    if (dc_x % fuzzblocksize && dc_x != dc_x1)
    {
        return;
    }

    if (!dc_yl)
    {
        dc_yl = 1;
    }

    if (dc_yh == viewheight - 1)
    {
        dc_yh = viewheight - 2;
        cutoff = true;
    }

    int count = dc_yh - dc_yl;

    if (count < 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    ++count;

    pixel_t *dest = xlookup[dc_x] + rowofs[dc_yl];

    int lines = fuzzblocksize - (dc_yl % fuzzblocksize);

    const int fuzzblockwidth = MIN(blockstart + fuzzblocksize, r_context->endcol) - dc_x;

    int dark = FUZZDARK;
    int offset = 0;

    do
    {
        count -= lines;

        // if (count < 0)
        // {
        //    lines += count;
        //    count = 0;
        // }
        const int mask = count >> (8 * sizeof(mask) - 1);
        lines += count & mask;
        count &= ~mask;

        const byte fuzz = fullcolormap[dark + dest[offset]];

        const int columns = MAX(1, lines);
        int width = fuzzblockwidth;
        pixel_t *dest2 = dest;

        while (width--)
        {
            memset(dest2, fuzz, columns);
            dest2 += linesize;
        }

        dest += columns;

        ++fuzzpos;

        // Clamp table lookup index.
        fuzzpos &= (fuzzpos - FUZZTABLE) >> (8 * sizeof(fuzzpos) - 1); // killough 1/99

        dark = fuzzdark[fuzzpos];
        offset = fuzzoffset[fuzzpos];

        lines = fuzzblocksize;
    } while (count);

    if (cutoff)
    {
        const byte fuzz =
            fullcolormap[dark + dest[(offset - FUZZOFF) / 2]];

        int width = fuzzblockwidth;
        pixel_t *dest2 = dest;

        while (width--)
        {
            *dest2 = fuzz;
            dest2 += linesize;
        }
    }
}

static void DrawFuzzColumnShadow(void)
{
    int count = dc_yh - dc_yl;

    // Zero length.
    if (count < 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *dest = xlookup[dc_x] + rowofs[dc_yl];

    count++; // killough 1/99: minor tuning

    do
    {
        *dest = fullcolormap[8 * 256 + *dest];
        dest++;
    } while (--count);
}

fuzzmode_t fuzzmode;
void (*R_DrawFuzzColumn)(void) = DrawFuzzColumnOriginal;

void R_SetFuzzColumnMode(void)
{
    fuzzmode_t mode =
        (compat.strict || (netgame && !solonet)) ? FUZZ_BLOCKY : fuzzmode;

    switch (mode)
    {
        case FUZZ_BLOCKY:
            if (video.height > video.unscaledh)
            {
                fuzzblocksize = FixedToInt(video.yscale);
                R_DrawFuzzColumn = DrawFuzzColumnBlocky;
            }
            else
            {
                R_DrawFuzzColumn = DrawFuzzColumnOriginal;
            }
            break;
        case FUZZ_REFRACTION:
            fuzzblocksize = FixedToInt(video.yscale);
            R_DrawFuzzColumn = DrawFuzzColumnRefraction;
            break;
        case FUZZ_SHADOW:
            R_DrawFuzzColumn = DrawFuzzColumnShadow;
            break;
        case FUZZ_ORIGINAL:
            R_DrawFuzzColumn = DrawFuzzColumnOriginal;
            break;
    }
}

//
// R_DrawTranslatedColumn
// Used to draw player sprites
//  with the green colorramp mapped to others.
// Could be used with different translation
//  tables, e.g. the lighter colored version
//  of the BaronOfHell, the HellKnight, uses
//  identical sprites, kinda brightened up.
//

THREADLOCAL byte *dc_translation;
byte *translationtables;

void R_DrawTranslatedColumn(void)
{
    int count = dc_yh - dc_yl + 1;
    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *restrict dest = xlookup[dc_x] + rowofs[dc_yl];
    const fixed_t fracstep = dc_iscale;
    fixed_t frac = dc_texturemid + (dc_yl - centery) * fracstep;

    const byte *const restrict source = dc_source;
    const byte *const restrict translation = dc_translation;
    const lighttable_t *const restrict colormap = dc_colormap;
    int heightmask = dc_texheight - 1;

    byte src;

    if (dc_texheight & heightmask)
    {
        heightmask++;
        heightmask <<= 16;
        if (frac < 0)
        {
            while ((frac += heightmask) < 0)
                ;
        }
        else
        {
            while (frac >= heightmask)
            {
                frac -= heightmask;
            }
        }

        do
        {
            src = source[frac >> 16];
            *dest++ = colormap[translation[src]];

            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }

            if (frac < 0)
            {
                frac += heightmask;
            }
        } while (--count);
    }
    else
    {
        while (count >= 2)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            dest[0] = colormap[translation[src]];
            frac += fracstep;

            src = source[(frac >> FRACBITS) & heightmask];
            dest[1] = colormap[translation[src]];
            frac += fracstep;

            dest += 2;
            count -= 2;
        }

        if (count)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            *dest = colormap[translation[src]];
        }
    }
}

//
// R_InitTranslationTables
// Creates the translation tables to map
//  the green color ramp to gray, brown, red.
// Assumes a given structure of the PLAYPAL.
// Could be read from a lump instead.
//

void R_InitTranslationTables(void)
{
    int i;

    // killough 5/2/98:
    // Remove dependency of colormaps aligned on 256-byte boundary

    translationtables = Z_Malloc(256 * 3, PU_STATIC, 0);

    // translate just the 16 green colors
    for (i = 0; i < PLAYPAL_SIZE; i++)
    {
        if (i >= 0x70 && i <= 0x7f)
        { // map green ramp to gray, brown, red
            translationtables[i] = 0x60 + (i & 0xf);
            translationtables[i + 256] = 0x40 + (i & 0xf);
            translationtables[i + 512] = 0x20 + (i & 0xf);
        }
        else // Keep all other colors as is.
        {
            translationtables[i] = translationtables[i + 256] =
                translationtables[i + 512] = i;
        }
    }
}

void R_DrawTRTLColumn(void)
{
    int count = dc_yh - dc_yl + 1;
    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned)dc_x >= video.width || dc_yl < 0 || dc_yh >= video.height)
    {
        I_Error("%i to %i at %i", dc_yl, dc_yh, dc_x);
    }
#endif

    pixel_t *restrict dest = xlookup[dc_x] + rowofs[dc_yl];
    const fixed_t fracstep = dc_iscale;
    fixed_t frac = dc_texturemid + (dc_yl - centery) * fracstep;

    const byte *const restrict source = dc_source;
    const byte *const restrict translation = dc_translation;
    const byte *const restrict tranmap = dc_tranmap;
    const lighttable_t *const restrict colormap = dc_colormap;
    int heightmask = dc_texheight - 1;

    byte src;

    if (dc_texheight & heightmask)
    {
        heightmask++;
        heightmask <<= 16;
        if (frac < 0)
        {
            while ((frac += heightmask) < 0)
                ;
        }
        else
        {
            while (frac >= heightmask)
            {
                frac -= heightmask;
            }
        }

        do
        {
            src = source[frac >> 16];
            *dest = tranmap[(*dest << 8) + colormap[translation[src]]];
            dest++;

            if ((frac += fracstep) >= heightmask)
            {
                frac -= heightmask;
            }

            if (frac < 0)
            {
                frac += heightmask;
            }
        } while (--count);
    }
    else
    {
        while (count >= 2)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            dest[0] = tranmap[(dest[0] << 8) + colormap[translation[src]]];
            frac += fracstep;

            src = source[(frac >> FRACBITS) & heightmask];
            dest[1] = tranmap[(dest[1] << 8) + colormap[translation[src]]];
            frac += fracstep;

            dest += 2;
            count -= 2;
        }

        if (count)
        {
            src = source[(frac >> FRACBITS) & heightmask];
            *dest = tranmap[(*dest << 8) + colormap[translation[src]]];
        }
    }
}

void R_InitBufferRes(void)
{
    rowofs = Z_Malloc(video.height * sizeof(*rowofs), PU_RENDERER, NULL);
    xlookup = Z_Malloc(video.width * sizeof(*xlookup), PU_RENDERER, NULL);
    // [MT] solidcol moved to r_bsp.c as a per-thread buffer.
}

//
// R_InitBuffer
// Creats lookup tables that avoid
//  multiplies and other hazzles
//  for getting the framebuffer address
//  of a pixel to draw.
//

void R_InitBuffer(void)
{
    int i;

    linesize = video.height;

    // Handle resize,
    //  e.g. smaller view windows
    //  with border and/or status bar.

    for (i = 0; i < viewheight; i++)
    {
        rowofs[i] = viewwindowy + i;
    }

    for (i = 0; i < viewwidth; i++)
    {
        xlookup[i] = I_VideoBuffer + (i + viewwindowx) * linesize;
    }

    if (background_buffer != NULL)
    {
        Z_Free(background_buffer);
        background_buffer = NULL;
    }
}

void R_DrawBorder(int x, int y, int w, int h)
{
    int i, j;
    patch_t *patch;

    patch = V_CachePatchName("brdr_t", PU_CACHE);
    for (i = 0; i < w; i += 8)
    {
        V_DrawPatchIgnoreOffsets(x + i - video.deltaw, y - 3, patch);
    }

    patch = V_CachePatchName("brdr_b", PU_CACHE);
    for (i = 0; i < w; i += 8)
    {
        V_DrawPatchIgnoreOffsets(x + i - video.deltaw, y + h, patch);
    }

    patch = V_CachePatchName("brdr_l", PU_CACHE);
    for (j = 0; j < h; j += 8)
    {
        V_DrawPatchIgnoreOffsets(x - 3 - video.deltaw, y + j, patch);
    }

    patch = V_CachePatchName("brdr_r", PU_CACHE);
    for (j = 0; j < h; j += 8)
    {
        V_DrawPatchIgnoreOffsets(x + w - video.deltaw, y + j, patch);
    }

    // Draw beveled edge.
    V_DrawPatchIgnoreOffsets(x - 3 - video.deltaw, y - 3,
                V_CachePatchName("brdr_tl", PU_CACHE));

    V_DrawPatchIgnoreOffsets(x + w - video.deltaw, y - 3,
                V_CachePatchName("brdr_tr", PU_CACHE));

    V_DrawPatchIgnoreOffsets(x - 3 - video.deltaw, y + h,
                V_CachePatchName("brdr_bl", PU_CACHE));

    V_DrawPatchIgnoreOffsets(x + w - video.deltaw, y + h,
                V_CachePatchName("brdr_br", PU_CACHE));
}

void R_FillBackScreen(void)
{
    if (scaledviewwidth == video.unscaledw)
    {
        return;
    }

    // Allocate the background buffer if necessary
    if (background_buffer == NULL)
    {
        int size = video.width * video.height;
        background_buffer =
            Z_Malloc(size * sizeof(*background_buffer), PU_STATIC, NULL);
    }

    V_UseBuffer(background_buffer, video.height);

    V_DrawBackground(gamemode == commercial ? "GRNROCK" : "FLOOR7_2");

    R_DrawBorder(scaledviewx, scaledviewy, scaledviewwidth, scaledviewheight);

    V_RestoreBuffer();
}

//
// Copy a screen buffer.
//

static void R_VideoErase(int x, int y, int w, int h)
{
    if (background_buffer == NULL)
    {
        return;
    }

    V_CopyRect(x, y, background_buffer, w, h, video.height, x, y);
}

//
// R_DrawViewBorder
// Draws the border around the view
//  for different size windows?
//
// killough 11/98:
// Rewritten to avoid relying on screen wraparound, so that it
// can scale to hires automatically in R_VideoErase().
//

void R_DrawViewBorder(void)
{
    if (scaledviewwidth == video.unscaledw || background_buffer == NULL)
    {
        return;
    }

    // copy top
    R_VideoErase(0, 0, video.unscaledw, scaledviewy);

    // copy sides
    R_VideoErase(0, scaledviewy, scaledviewx, scaledviewheight);
    int side = scaledviewx + scaledviewwidth;
    R_VideoErase(side, scaledviewy, video.unscaledw - side, scaledviewheight);

    // copy bottom
    R_VideoErase(0, scaledviewy + scaledviewheight, video.unscaledw,
                 scaledviewy);
}

//----------------------------------------------------------------------------
//
// $Log: r_draw.c,v $
// Revision 1.16  1998/05/03  22:41:46  killough
// beautification
//
// Revision 1.15  1998/04/19  01:16:48  killough
// Tidy up last fix's code
//
// Revision 1.14  1998/04/17  15:26:55  killough
// fix showstopper
//
// Revision 1.13  1998/04/12  01:57:51  killough
// Add main_tranmap
//
// Revision 1.12  1998/03/23  03:36:28  killough
// Use new 'fullcolormap' for fuzzy columns
//
// Revision 1.11  1998/02/23  04:54:59  killough
// #ifdef out translucency code since its in asm
//
// Revision 1.10  1998/02/20  21:57:04  phares
// Preliminarey sprite translucency
//
// Revision 1.9  1998/02/17  06:23:40  killough
// #ifdef out code duplicated in asm for djgpp targets
//
// Revision 1.8  1998/02/09  03:18:02  killough
// Change MAXWIDTH, MAXHEIGHT defintions
//
// Revision 1.7  1998/02/02  13:17:55  killough
// performance tuning
//
// Revision 1.6  1998/01/27  16:33:59  phares
// more testing
//
// Revision 1.5  1998/01/27  16:32:24  phares
// testing
//
// Revision 1.4  1998/01/27  15:56:58  phares
// Comment about invisibility
//
// Revision 1.3  1998/01/26  19:24:40  phares
// First rev with no ^Ms
//
// Revision 1.2  1998/01/26  05:05:55  killough
// Use unrolled version of R_DrawSpan
//
// Revision 1.1.1.1  1998/01/19  14:03:02  rand
// Lee's Jan 19 sources
//
//
//----------------------------------------------------------------------------
