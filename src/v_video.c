//
//  Copyright (C) 1999 by
//  id Software, Chi Hoang, Lee Killough, Jim Flynn, Rand Phares, Ty Halderman
//  Copyright (C) 2013 James Haley et al.
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//
// DESCRIPTION:
//  Color range translation support
//  Functions to draw patches (by post) directly to screen.
//  Functions to blit a block to the screen.
//
//-----------------------------------------------------------------------------

#include <stdlib.h>
#include <string.h>

#include "d_main.h"
#include "doomdef.h"
#include "doomstat.h"
#include "doomtype.h"
#include "hu_message.h"
#include "i_system.h"
#include "i_video.h"
#include "m_io.h"
#include "m_misc.h"
#include "m_swap.h"
#include "r_data.h"
#include "r_defs.h"
#include "r_state.h"
#include "r_tranmap.h"
#include "s_sound.h"
#include "sounds.h"
#include "v_palette.h"
#include "v_patch.h"
#include "v_video.h"
#include "z_zone.h"

pixel_t *I_VideoBuffer = NULL;

// The screen buffer that the v_video.c code draws to.

static pixel_t *dest_screen = NULL;

video_t video;

#define WIDE_SCREENWIDTH 864 // Up to 32:9 aspect ratio (3.6).

static int x1lookup[WIDE_SCREENWIDTH + 1];
static int y1lookup[SCREENHEIGHT + 1];
static int x2lookup[WIDE_SCREENWIDTH + 1];
static int y2lookup[SCREENHEIGHT + 1];
static int linesize;

#define V_ADDRESS(buffer, x, y) ((buffer) + ((x) * linesize) + (y))

typedef struct
{
    int x;
    int y1, y2;
    int height;
    int top_crop;

    fixed_t frac;
    fixed_t step;
    fixed_t phase;

    const byte *source;
} patch_column_t;

crop_t no_crop = {0};

static int clip_top;
static int clip_bottom = SCREENHEIGHT;

void V_SetClipY(int top, int bottom)
{
    clip_top = CLAMP(top, 0, SCREENHEIGHT);
    clip_bottom = CLAMP(bottom, clip_top, SCREENHEIGHT);
}

void V_ResetClipY(void)
{
    clip_top = 0;
    clip_bottom = SCREENHEIGHT;
}

static const byte *translation, *translation2;

static void (*drawcolfunc)(const patch_column_t *patchcol);

static void DrawPatchColumn(const patch_column_t *patchcol)
{
    int count = patchcol->y2 - patchcol->y1 + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned int)patchcol->x >= (unsigned int)video.width
        || (unsigned int)patchcol->y1 >= (unsigned int)video.height)
    {
        I_Error("%i to %i at %i", patchcol->y1, patchcol->y2, patchcol->x);
    }
#endif

    pixel_t *dest = V_ADDRESS(dest_screen, patchcol->x, patchcol->y1);
    const fixed_t fracstep = patchcol->step;
    fixed_t frac = patchcol->frac + patchcol->phase;
    const byte *source = patchcol->source;

    while (count >= 2)
    {
        dest[0] = source[frac >> FRACBITS];
        frac += fracstep;
        dest[1] = source[frac >> FRACBITS];
        frac += fracstep;
        dest += 2;
        count -= 2;
    }

    if (count)
    {
        *dest = source[frac >> FRACBITS];
    }
}

static void DrawPatchColumnTR(const patch_column_t *patchcol)
{
    int count = patchcol->y2 - patchcol->y1 + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned int)patchcol->x >= (unsigned int)video.width
        || (unsigned int)patchcol->y1 >= (unsigned int)video.height)
    {
        I_Error("%i to %i at %i", patchcol->y1, patchcol->y2, patchcol->x);
    }
#endif

    pixel_t *dest = V_ADDRESS(dest_screen, patchcol->x, patchcol->y1);
    const fixed_t fracstep = patchcol->step;
    fixed_t frac = patchcol->frac + patchcol->phase;
    const byte *source = patchcol->source;

    while (count >= 2)
    {
        dest[0] = translation[source[frac >> FRACBITS]];
        frac += fracstep;
        dest[1] = translation[source[frac >> FRACBITS]];
        frac += fracstep;
        dest += 2;
        count -= 2;
    }

    if (count)
    {
        *dest = translation[source[frac >> FRACBITS]];
    }
}

static void DrawPatchColumnTRTR(const patch_column_t *patchcol)
{
    int count = patchcol->y2 - patchcol->y1 + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned int)patchcol->x >= (unsigned int)video.width
        || (unsigned int)patchcol->y1 >= (unsigned int)video.height)
    {
        I_Error("%i to %i at %i", patchcol->y1, patchcol->y2, patchcol->x);
    }
#endif

    pixel_t *dest = V_ADDRESS(dest_screen, patchcol->x, patchcol->y1);
    const fixed_t fracstep = patchcol->step;
    fixed_t frac = patchcol->frac + patchcol->phase;
    const byte *source = patchcol->source;

    while (count >= 2)
    {
        dest[0] = translation2[translation[source[frac >> FRACBITS]]];
        frac += fracstep;
        dest[1] = translation2[translation[source[frac >> FRACBITS]]];
        frac += fracstep;
        dest += 2;
        count -= 2;
    }

    if (count)
    {
        *dest = translation2[translation[source[frac >> FRACBITS]]];
    }
}

static void DrawPatchColumnTL(const patch_column_t *patchcol)
{
    int count = patchcol->y2 - patchcol->y1 + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned int)patchcol->x >= (unsigned int)video.width
        || (unsigned int)patchcol->y1 >= (unsigned int)video.height)
    {
        I_Error("%i to %i at %i", patchcol->y1, patchcol->y2, patchcol->x);
    }
#endif

    pixel_t *dest = V_ADDRESS(dest_screen, patchcol->x, patchcol->y1);
    const fixed_t fracstep = patchcol->step;
    fixed_t frac = patchcol->frac + patchcol->phase;
    const byte *source = patchcol->source;

    while (count >= 2)
    {
        dest[0] = dc_tranmap[(dest[0] << 8) + source[frac >> FRACBITS]];
        frac += fracstep;
        dest[1] = dc_tranmap[(dest[1] << 8) + source[frac >> FRACBITS]];
        frac += fracstep;
        dest += 2;
        count -= 2;
    }

    if (count)
    {
        *dest = dc_tranmap[(*dest << 8) + source[frac >> FRACBITS]];
    }
}

static void DrawPatchColumnTRTL(const patch_column_t *patchcol)
{
    int count = patchcol->y2 - patchcol->y1 + 1;

    if (count <= 0)
    {
        return;
    }

#ifdef RANGECHECK
    if ((unsigned int)patchcol->x >= (unsigned int)video.width
        || (unsigned int)patchcol->y1 >= (unsigned int)video.height)
    {
        I_Error("%i to %i at %i", patchcol->y1, patchcol->y2, patchcol->x);
    }
#endif

    pixel_t *dest = V_ADDRESS(dest_screen, patchcol->x, patchcol->y1);
    const fixed_t fracstep = patchcol->step;
    fixed_t frac = patchcol->frac + patchcol->phase;
    const byte *source = patchcol->source;

    while (count >= 2)
    {
        dest[0] = dc_tranmap[(dest[0] << 8) + translation[source[frac >> FRACBITS]]];
        frac += fracstep;
        dest[1] = dc_tranmap[(dest[1] << 8) + translation[source[frac >> FRACBITS]]];
        frac += fracstep;
        dest += 2;
        count -= 2;
    }

    if (count)
    {
        *dest = dc_tranmap[(*dest << 8) + translation[source[frac >> FRACBITS]]];
    }
}

static void DrawMaskedColumn(patch_column_t *patchcol, const int ytop,
                             const column_t *column)
{
    if (clip_bottom <= clip_top)
    {
        return;
    }

    const int screentop = CLAMP(ytop, clip_top, clip_bottom - 1);
    const int screenbottom = CLAMP(ytop + patchcol->height, clip_top,
                                   clip_bottom);

    for (; column->topdelta != 0xff;
         column = (column_t *)((byte *)column + column->length + 4))
    {
        // calculate unclipped screen coordinates for post
        const int columntop = ytop + column->topdelta - patchcol->top_crop;

        if (columntop >= screentop)
        {
            // SoM: Make sure the lut is never referenced out of range
            if (columntop >= screenbottom)
            {
                return;
            }

            patchcol->y1 = y1lookup[columntop];
            patchcol->frac = 0;
        }
        else
        {
            patchcol->y1 = y1lookup[screentop];
            patchcol->frac = IntToFixed(screentop - columntop);
        }

        const int columnbottom = columntop + column->length - 1;

        if (columnbottom < screenbottom)
        {
            if (columnbottom < screentop)
            {
                continue;
            }

            patchcol->y2 = y2lookup[columnbottom];
        }
        else
        {
            patchcol->y2 = y2lookup[screenbottom - 1];
        }

        // SoM: The failsafes should be completely redundant now...
        // haleyjd 05/13/08: fix clipping; y2lookup not clamped properly
        if (column->length > 0 && patchcol->y2 < patchcol->y1)
        {
            continue;
        }
        if (patchcol->y2 >= video.height)
        {
            patchcol->y2 = video.height - 1;
        }

        // killough 3/2/98, 3/27/98: Failsafe against overflow/crash:
        if (patchcol->y1 <= patchcol->y2 && patchcol->y2 < video.height)
        {
            patchcol->source = (byte *)column + 3;
            patchcol->phase = (patchcol->y1 * patchcol->step) & FRACMASK;
            drawcolfunc(patchcol);
        }
    }
}

static inline void DrawPatchInternal(int x, int y, int xoffset, int yoffset,
                                     const byte *trans, const byte *xlat1,
                                     const byte *xlat2, const crop_t crop,
                                     const patch_t *patch, boolean flipped)
{
    int x1, x2;
    fixed_t iscale, xiscale, startfrac = 0;
    const int patch_width = SHORT(patch->width);
    const int patch_height = SHORT(patch->height);
    patch_column_t patchcol = {0};

    dc_tranmap = trans;
    translation = xlat1;
    translation2 = xlat2;

    drawcolfunc = (xlat1 && xlat2) ? DrawPatchColumnTRTR
                : (xlat1 && trans) ? DrawPatchColumnTRTL
                : (xlat1)          ? DrawPatchColumnTR
                : (trans)          ? DrawPatchColumnTL
                                   : DrawPatchColumn;

    const int left_crop = crop.center ? patch_width / 2 + crop.left : crop.left;
    const int final_width = crop.width ? MIN(patch_width, crop.width) : patch_width;

    patchcol.top_crop = crop.center ? patch_height / 2 + crop.top : crop.top;
    patchcol.height = crop.height ? MIN(patch_height, crop.height) : patch_height;

    // Adjust for arbitrary resolution
    x += video.deltaw;

    // calculate edges of the shape
    if (flipped)
    {
        // If flipped, then offsets are flipped as well which means they
        // technically offset from the right side of the patch (x2)
        x2 = x + xoffset;
        x1 = x2 - (final_width - 1);
    }
    else
    {
        x1 = x - xoffset;
        x2 = x1 + final_width - 1;
    }

    iscale = video.xstep;
    patchcol.step = video.ystep;

    // off the left or right side?
    if (x2 < 0 || x1 >= video.unscaledw)
    {
        return;
    }

    xiscale = flipped ? -iscale : iscale;

    // haleyjd 10/10/08: must handle coordinates outside the screen buffer
    // very carefully here.
    if (x1 >= 0)
    {
        x1 = x1lookup[x1];
    }
    else if (-x1 - 1 < video.unscaledw)
    {
        x1 = -x2lookup[-x1 - 1];
    }
    else // too far off-screen
    {
        x1 = -(DIV_ROUND_FLOOR(video.width * (-x1 - 1), video.unscaledw));
    }

    if (x2 < video.unscaledw)
    {
        x2 = x2lookup[x2];
    }
    else
    {
        x2 = x2lookup[video.unscaledw - 1];
    }

    patchcol.x = (x1 < 0) ? 0 : x1;

    // SoM: Any time clipping occurs on screen coords, the resulting clipped
    // coords should be checked to make sure we are still on screen.
    if (x2 < x1)
    {
        return;
    }

    // SoM: Ok, so the startfrac should ALWAYS be the last post of the patch
    // when the patch is flipped minus the fractional "bump" from the screen
    // scaling, then the patchcol.x to x1 clipping will place the frac in the
    // correct column no matter what. This also ensures that scaling will be
    // uniform. If the resolution is 320x2X0 the iscale will be 65537 which
    // will create some fractional bump down, so it is safe to assume this puts
    // us just below patch->width << 16
    if (flipped)
    {
        startfrac = (final_width << 16) - ((x1 * iscale) & FRACMASK) - 1;
    }
    else
    {
        startfrac = (x1 * iscale) & FRACMASK;
    }

    if (patchcol.x > x1)
    {
        startfrac += xiscale * (patchcol.x - x1);
    }

    const int ytop = y - yoffset;
    for (; patchcol.x <= x2; patchcol.x++, startfrac += xiscale)
    {
        const int texturecolumn = (startfrac >> FRACBITS) + left_crop;

        if (texturecolumn < 0)
        {
            continue;
        }
        else if (texturecolumn >= patch_width)
        {
            break;
        }

        const column_t *const column =
            (column_t *) ((byte *) patch + LONG(patch->columnofs[texturecolumn]));

        DrawMaskedColumn(&patchcol, ytop, column);
    }

    // Reset
    dc_tranmap = main_tranmap;
    translation = NULL;
    translation2 = NULL;
}

// Stretches the patch to fill the rect, sampling it with nearest-neighbour.
static void DrawPatchScaledInternal(int x, int y, int width, int height,
                                    const byte *trans, const byte *xlat1,
                                    const patch_t *patch)
{
    const int patch_width = SHORT(patch->width);
    const int patch_height = SHORT(patch->height);

    if (patch_width <= 0 || patch_height <= 0 || width <= 0 || height <= 0)
    {
        return;
    }

    dc_tranmap = trans;
    translation = xlat1;
    translation2 = NULL;

    drawcolfunc = (xlat1 && trans) ? DrawPatchColumnTRTL
                : (xlat1)          ? DrawPatchColumnTR
                : (trans)          ? DrawPatchColumnTL
                                   : DrawPatchColumn;

    const int clip_y1 = y1lookup[clip_top];
    const int clip_y2 = y1lookup[clip_bottom];

    const int x_start = MAX(x, 0);
    const int x_end = MIN(x + width, video.width);
    const int y_start = MAX(MAX(y, 0), clip_y1);
    const int y_end = MIN(MIN(y + height, video.height), clip_y2);

    if (x_start < x_end && y_start < y_end)
    {
        const fixed_t xstep = IntToFixed(patch_width) / width + 1;
        const fixed_t ystep = IntToFixed(patch_height) / height + 1;

        patch_column_t patchcol = {0};
        patchcol.step = ystep;
        patchcol.phase = 0;

        const int tex_first = ((x_start - x) * xstep) >> FRACBITS;
        const int tex_last = ((x_end - 1 - x) * xstep) >> FRACBITS;

        for (int tex = MAX(tex_first, 0);
             tex <= MIN(tex_last, patch_width - 1); ++tex)
        {
            // Dest columns whose sampled source column is tex.
            const int dx1 =
                MAX(x + (tex * FRACUNIT + xstep - 1) / xstep, x_start);
            const int dx2 =
                MIN(x + ((tex + 1) * FRACUNIT + xstep - 1) / xstep - 1, x_end - 1);

            if (dx1 > dx2)
            {
                continue;
            }

            const column_t *column =
                (column_t *)((byte *)patch + LONG(patch->columnofs[tex]));

            for (; column->topdelta != 0xff;
                 column = (column_t *)((byte *)column + column->length + 4))
            {
                const int t = column->topdelta;
                const int len = column->length;

                // Dest rows whose sampled source row belongs to this post.
                const int d1 = (t * FRACUNIT + ystep - 1) / ystep;
                const int d2 = ((t + len) * FRACUNIT + ystep - 1) / ystep - 1;

                patchcol.y1 = MAX(y + d1, y_start);
                patchcol.y2 = MIN(y + d2, y_end - 1);

                if (patchcol.y1 > patchcol.y2)
                {
                    continue;
                }

                patchcol.frac = (patchcol.y1 - y) * ystep - (t << FRACBITS);
                patchcol.source = (byte *)column + 3;

                for (int dx = dx1; dx <= dx2; dx++)
                {
                    patchcol.x = dx;
                    drawcolfunc(&patchcol);
                }
            }
        }
    }

    dc_tranmap = main_tranmap;
    translation = NULL;
    translation2 = NULL;
}

void V_DrawPatchScaled(int x, int y, int width, int height,
                       const byte *tranmap, const byte *xlat,
                       const patch_t *patch)
{
    DrawPatchScaledInternal(x, y, width, height, tranmap, xlat, patch);
}

// Original drawer from vanilla doom
void V_DrawPatch(
    int x,
    int y,
    const patch_t *patch
)
{
    DrawPatchInternal(
        x, y, SHORT(patch->leftoffset), SHORT(patch->topoffset),
        NULL, NULL, NULL, no_crop, patch, false
    );
}

void V_DrawPatchIgnoreOffsets(int x, int y, const patch_t *patch)
{
    DrawPatchInternal(x, y, 0, 0, NULL, NULL, NULL, no_crop, patch, false);
}

// 160px X centers the sprite in the middle
// while 170px Y puts it just above the callee's name
void V_DrawPatchCastCall(
    const patch_t *patch,
    const byte *tranmap,
    const byte *xlat,
    boolean flip
)
{
    DrawPatchInternal(
        160, 170, SHORT(patch->leftoffset), SHORT(patch->topoffset),
        tranmap, xlat, NULL, no_crop, patch, flip
    );
}

// Ignore patch offsets
void V_DrawPatchCropped(
    int x,
    int y,
    const patch_t *patch,
    const crop_t crop
)
{
    DrawPatchInternal(
        x, y, 0, 0,
        NULL, NULL, NULL, crop, patch, false
    );
}

// Uses almost everything
void V_DrawPatchGeneral(
    int x,
    int y,
    int xoffset,
    int yoffset,
    const byte *tranmap,
    const byte *xlat,
    const patch_t *patch,
    const crop_t crop
)
{
    DrawPatchInternal(
        x, y, xoffset, yoffset,
        tranmap, xlat, NULL, crop, patch, false
    );
}

// Plain translations are pretty common
void V_DrawPatchTranslated(
    int x,
    int y,
    const patch_t *patch,
    const byte* xlat
)
{
    DrawPatchInternal(
        x, y, SHORT(patch->leftoffset), SHORT(patch->topoffset),
        NULL, xlat, NULL, no_crop, patch, false
    );
}

// Used to apply a mouse hover 'highlight' on translated menu entries
void V_DrawPatchTranslatedTwice(
    int x,
    int y,
    const patch_t *patch,
    const byte* xlat,
    const byte* xlat2
)
{
    DrawPatchInternal(
        x, y, SHORT(patch->leftoffset), SHORT(patch->topoffset),
        NULL, xlat, xlat2, no_crop, patch, false
    );
}

// Use negative deltaw to counter-act DrawPatchInternal's adjustment
void V_DrawPatchFullScreen(const patch_t *patch)
{
    const int x = DIV_ROUND_CLOSEST(video.unscaledw - SHORT(patch->width), 2);

    // [crispy] fill pillarboxes in widescreen mode always clear screen, fixes
    // eternall.wad's partly transparent CREDIT in non-widescreen
    V_FillRect(0, 0, video.unscaledw, SCREENHEIGHT, playpal_global->black);

    DrawPatchInternal(
        x - video.deltaw, 0, 0, 0,
        NULL, NULL, NULL, no_crop, patch, false
    );
}

void V_ScaleRect(vrect_t *rect)
{
    rect->sx = x1lookup[rect->x];
    rect->sy = y1lookup[rect->y];
    rect->sw = x2lookup[rect->x + rect->w - 1] - rect->sx + 1;
    rect->sh = y2lookup[rect->y + rect->h - 1] - rect->sy + 1;
}

int V_ScaleX(int x)
{
    return x1lookup[x];
}

int V_ScaleY(int y)
{
    return y1lookup[y];
}

static void ClipRect(vrect_t *rect)
{
    // clip to left and top edges
    rect->cx1 = rect->x >= 0 ? rect->x : 0;
    rect->cy1 = rect->y >= clip_top ? rect->y : clip_top;

    // determine right and bottom edges
    rect->cx2 = rect->x + rect->w - 1;
    rect->cy2 = rect->y + rect->h - 1;

    // clip right and bottom edges
    if (rect->cx2 >= video.unscaledw)
    {
        rect->cx2 = video.unscaledw - 1;
    }
    if (rect->cy2 >= clip_bottom)
    {
        rect->cy2 = clip_bottom - 1;
    }

    // determine clipped width and height
    rect->cw = rect->cx2 - rect->cx1 + 1;
    rect->ch = rect->cy2 - rect->cy1 + 1;
}

static void ScaleClippedRect(vrect_t *rect)
{
    rect->sx = x1lookup[rect->cx1];
    rect->sy = y1lookup[rect->cy1];
    rect->sw = x2lookup[rect->cx2] - rect->sx + 1;
    rect->sh = y2lookup[rect->cy2] - rect->sy + 1;
}

void V_FillRect(int x, int y, int width, int height, byte color)
{
    vrect_t dstrect;

    dstrect.x = x;
    dstrect.y = y;
    dstrect.w = width;
    dstrect.h = height;

    ClipRect(&dstrect);

    // clipped away completely?
    if (dstrect.cw <= 0 || dstrect.ch <= 0)
    {
        return;
    }

    ScaleClippedRect(&dstrect);

    pixel_t *dest = V_ADDRESS(dest_screen, dstrect.sx, dstrect.sy);

    while (dstrect.sw--)
    {
        memset(dest, color, dstrect.sh);
        dest += linesize;
    }
}

void V_ShadeRect(int x, int y, int width, int height, int opacity)
{
    vrect_t dstrect;

    dstrect.x = x;
    dstrect.y = y;
    dstrect.w = width;
    dstrect.h = height;

    ClipRect(&dstrect);

    // clipped away completely?
    if (dstrect.cw <= 0 || dstrect.ch <= 0)
    {
        return;
    }

    ScaleClippedRect(&dstrect);

    pixel_t *col = V_ADDRESS(dest_screen, dstrect.sx, dstrect.sy);

    int index = clampi(31 * opacity / 100, 1, 31);

    const byte *darkcolormap = &colormaps[0][PLAYPAL_SIZE * index];

    while (dstrect.sw--)
    {
        int height = dstrect.sh;
        pixel_t *row = col;

        while (height--)
        {
            *row = darkcolormap[*row];
            ++row;
        }

        col += linesize;
    }
}

void V_ShadeScreen(void)
{
    V_ShadeRect(0, 0, video.unscaledw, SCREENHEIGHT, 65);
}

//
// V_CopyRect
//
// Copies a source rectangle in a screen buffer to a destination
// rectangle in another screen buffer. Source origin in srcx,srcy,
// destination origin in destx,desty, common size in width and height.
//

void V_CopyRect(int srcx, int srcy, const pixel_t *source, int width, int height,
                int pitch, int destx, int desty)
{
    vrect_t srcrect, dstrect;
    const pixel_t *src;
    pixel_t *dest;
    int usew, useh;

#ifdef RANGECHECK
    if (srcx + width < 0 || srcy + height < 0 || srcx >= video.unscaledw
        || srcy >= SCREENHEIGHT || destx + width < 0 || desty + height < 0
        || destx >= video.unscaledw || desty >= SCREENHEIGHT)
    {
        I_Error("Bad coordinates");
    }
#endif

    srcrect.x = srcx;
    srcrect.y = srcy;
    srcrect.w = width;
    srcrect.h = height;

    ClipRect(&srcrect);

    // clipped away completely?
    if (srcrect.cw <= 0 || srcrect.ch <= 0)
    {
        return;
    }

    ScaleClippedRect(&srcrect);

    dstrect.x = destx;
    dstrect.y = desty;
    dstrect.w = width;
    dstrect.h = height;

    ClipRect(&dstrect);

    // clipped away completely?
    if (dstrect.cw <= 0 || dstrect.ch <= 0)
    {
        return;
    }

    ScaleClippedRect(&dstrect);

    // use the smaller of the two scaled rect widths / heights
    usew = (srcrect.sw < dstrect.sw ? srcrect.sw : dstrect.sw);
    useh = (srcrect.sh < dstrect.sh ? srcrect.sh : dstrect.sh);

    src = V_ADDRESS(source, srcrect.sx, srcrect.sy);
    dest = V_ADDRESS(dest_screen, dstrect.sx, dstrect.sy);

    while (usew--)
    {
        memcpy(dest, src, useh);
        src += pitch;
        dest += linesize;
    }
}

//
// V_DrawBlock
//
// Draw a linear block of pixels into the view buffer.
//
// The bytes at src are copied in linear order to the screen rectangle
// at x,y in screenbuffer scrn, with size width by height.
//

void V_DrawBlock(int x, int y, int width, int height, const pixel_t *src)
{
    const pixel_t *source;
    pixel_t *dest;
    vrect_t dstrect;

    dstrect.x = x;
    dstrect.y = y;
    dstrect.w = width;
    dstrect.h = height;

    ClipRect(&dstrect);

    // clipped away completely?
    if (dstrect.cw <= 0 || dstrect.ch <= 0)
    {
        return;
    }

    // change in origin due to clipping
    int dx = dstrect.cx1 - x;
    int dy = dstrect.cy1 - y;

    ScaleClippedRect(&dstrect);

    source = src + (dx * height) + dy;
    dest = V_ADDRESS(dest_screen, dstrect.sx, dstrect.sy);

    {
        int h = dstrect.sh;
        fixed_t xfrac, yfrac;
        int xtex, ytex;
        pixel_t *col;

        xfrac = 0;

        while (h--)
        {
            col = dest;
            int w = dstrect.sw;
            yfrac = 0;
            xtex = (xfrac >> FRACBITS);

            while (w--)
            {
                ytex = (yfrac >> FRACBITS) * width;
                *col++ = source[ytex + xtex];
                yfrac += video.ystep;
            }

            dest += linesize;
            xfrac += video.xstep;
        }
    }
}

void V_TileBlock64(int line, int width, int height, const byte *src)
{
    pixel_t *dest, *col;
    fixed_t xfrac, yfrac;
    int xtex, ytex;
    vrect_t dstrect;

    dstrect.x = 0;
    dstrect.y = line;
    dstrect.w = width;
    dstrect.h = height;

    V_ScaleRect(&dstrect);

    int w = dstrect.sw;
    xfrac = 0;

    dest = dest_screen;

    while (w--)
    {
        int h = dstrect.sh;
        col = dest;
        yfrac = dstrect.sy * video.ystep;
        xtex = (xfrac >> FRACBITS) & 63;

        while (h--)
        {
            ytex = ((yfrac >> FRACBITS) & 63) << 6;
            *col++ = src[ytex + xtex];
            yfrac += video.ystep;
        }

        dest += linesize;
        xfrac += video.xstep;
    }
}

//
// V_GetBlock
//
// Gets a linear block of pixels from the view buffer.
//
// The pixels in the rectangle at x,y in screenbuffer scrn with size
// width by height are linearly packed into the buffer dest.
// No return value
//

void V_GetBlock(int x, int y, int width, int height, pixel_t *dest)
{
    const pixel_t *src;

#ifdef RANGECHECK
    if (x < 0 || x + width > video.width || y < 0 || y + height > video.height)
    {
        I_Error("Bad coordinates");
    }
#endif

    src = V_ADDRESS(dest_screen, x, y);

    while (width--)
    {
        memcpy(dest, src, height);
        dest += height;
        src += linesize;
    }
}

// [FG] non hires-scaling variant of V_DrawBlock, used in disk icon drawing

void V_PutBlock(int x, int y, int width, int height, const pixel_t *src)
{
    pixel_t *dest;

#ifdef RANGECHECK
    if (x < 0 || x + width > video.width || y < 0 || y + height > video.height)
    {
        I_Error("Bad coordinates");
    }
#endif

    dest = V_ADDRESS(dest_screen, x, y);

    while (width--)
    {
        memcpy(dest, src, height);
        dest += linesize;
        src += height;
    }
}

//
// V_DrawBackground
// Fills the back screen with a pattern
//  for variable screen sizes
//

void V_DrawBackground(const char *patchname)
{
    const byte *src =
        V_CacheFlatNum(firstflat + R_FlatNumForName(patchname), PU_CACHE);

    V_TileBlock64(0, video.unscaledw, SCREENHEIGHT, src);
}

//
// V_Init
//

void V_Init(void)
{
    linesize = video.height;

    video.xscale = IntToFixed(video.width) / video.unscaledw;
    video.yscale = IntToFixed(video.height) / SCREENHEIGHT;
    video.xstep = IntToFixed(video.unscaledw) / video.width + 1;
    video.ystep = IntToFixed(SCREENHEIGHT) / video.height + 1;

    const int width = video.width;
    const int height = video.height;
    fixed_t frac, lastfrac, step;
    int i1, i2;

    x1lookup[0] = 0;
    lastfrac = frac = 0;
    step = video.xstep;
    for (int i = 0; i < width; i++)
    {
        i1 = FixedToInt(frac);
        i2 = FixedToInt(lastfrac);
        if (i1 > i2)
        {
            x1lookup[i1] = i;
            x2lookup[i2] = i - 1;
            lastfrac = frac;
        }
        frac += step;
    }
    x2lookup[video.unscaledw - 1] = video.width - 1;
    x1lookup[video.unscaledw] = x2lookup[video.unscaledw] = video.width;

    y1lookup[0] = 0;
    lastfrac = frac = 0;
    step = video.ystep;
    for (int i = 0; i < height; i++)
    {
        i1 = FixedToInt(frac);
        i2 = FixedToInt(lastfrac);
        if (i1 > i2)
        {
            y1lookup[i1] = i;
            y2lookup[i2] = i - 1;
            lastfrac = frac;
        }
        frac += step;
    }
    y2lookup[SCREENHEIGHT - 1] = video.height - 1;
    y1lookup[SCREENHEIGHT] = y2lookup[SCREENHEIGHT] = video.height;
}

// Set the buffer that the code draws to.

void V_UseBuffer(pixel_t *buffer, int pitch)
{
    dest_screen = buffer;
    linesize = pitch;
}

// Restore screen buffer to the i_video screen buffer.

void V_RestoreBuffer(void)
{
    dest_screen = I_VideoBuffer;
    linesize = video.height;
}

//
// V_ScreenShot
//
// Modified by Lee Killough so that any number of shots can be taken,
// the code is faster, and no annoying "screenshot" message appears.
//
// killough 10/98: improved error-handling

void V_ScreenShot(void)
{
    boolean success = false;

    if (M_DirExists(screenshotdir))
    {
        static int shot;
        char lbmname[16] = {0};
        int tries = 10000;
        char *screenshotname = NULL;

        do
        {
            M_snprintf(lbmname, sizeof(lbmname), "%.4s%04d.png",
                       D_DoomExeName(), shot++); // [FG] PNG
            if (screenshotname)
              free(screenshotname);
            screenshotname = M_StringJoin(screenshotdir, DIR_SEPARATOR_S,
                                          lbmname);
        }
        while (M_FileExistsNotDir(screenshotname) && --tries);

        if (tries)
        {
            // killough 10/98: detect failure and remove file if error
            // killough 11/98: add hires support
            if (!(success = I_WritePNGfile(screenshotname))) // [FG] PNG
            {
                M_remove(screenshotname);
            }
        }
        if (screenshotname)
        {
            free(screenshotname);
        }
    }

    // 1/18/98 killough: replace "SCREEN SHOT" acknowledgement with sfx

    // killough 10/98: print error message and change sound effect if error
    S_StartSoundPitch(NULL,
                 !success
                 ? displaymsg("Could not take screenshot"), sfx_oof
                 : gamemode == commercial ? sfx_radio
                                          : sfx_tink, PITCH_NONE);
}

//----------------------------------------------------------------------------
//
// $Log: v_video.c,v $
// Revision 1.10  1998/05/06  11:12:48  jim
// Formattted v_video.*
//
// Revision 1.9  1998/05/03  22:53:16  killough
// beautification, simplify translation lookup
//
// Revision 1.8  1998/04/24  08:09:39  jim
// Make text translate tables lumps
//
// Revision 1.7  1998/03/02  11:41:58  killough
// Add cr_blue_status for blue statusbar numbers
//
// Revision 1.6  1998/02/24  01:40:12  jim
// Tuned HUD font
//
// Revision 1.5  1998/02/23  04:58:17  killough
// Fix performance problems
//
// Revision 1.4  1998/02/19  16:55:00  jim
// Optimized HUD and made more configurable
//
// Revision 1.3  1998/02/17  23:00:36  jim
// Added color translation machinery and data
//
// Revision 1.2  1998/01/26  19:25:08  phares
// First rev with no ^Ms
//
// Revision 1.1.1.1  1998/01/19  14:03:05  rand
// Lee's Jan 19 sources
//
//----------------------------------------------------------------------------
