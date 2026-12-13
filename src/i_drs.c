//
//  Copyright(C) 2026 Roman Fomin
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

#include <string.h>

#include <SDL3/SDL.h>

#include "doomtype.h"
#include "i_drs.h"
#include "i_printf.h"
#include "i_video.h"
#include "v_video.h"

#define DRS_FRAME_HISTORY 60
#define DRS_MAX_RUNGS     16

// A frame is late when the achieved interval is over the budget, the gap to the
// upscale threshold is the hysteresis that keeps a rung from being undone by
// measurement noise.
#define DRS_LATE_T1     1.10 // 10% over the budget: one rung down
#define DRS_LATE_T2     1.60 // 60% over the budget: two rungs down
#define DRS_IDLE_T      0.60 // work well under the budget: one rung up
#define DRS_SPIKE_CLAMP 3.00 // slower samples are treated as this slow

typedef struct
{
    int height;
    SDL_Texture *tex;
} drs_rung_t;

typedef struct
{
    drs_rung_t rungs[DRS_MAX_RUNGS]; // ascending, the last one is the ceiling
    int count;
    int current;
    int target_fps;

    // Ratios to the budget of one frame, so the thresholds stay in one unit.
    double late[DRS_FRAME_HISTORY]; // frame interval against the budget
    double idle[DRS_FRAME_HISTORY]; // render work against the budget
    int history_index;
    int history_count;
    int history_frames;
    int cooldown;
} drs_t;

static drs_t drs;

int DRS_MinScale(int unit, int max_render_height)
{
    // A 4K-class output (9 or more unscaled heights) implies a machine that
    // should hold at least 3x, so never degrade it any further.
    return (unit > 0 && max_render_height / unit >= 9) ? 3 : 2;
}

boolean DRS_IsAvailable(int ceiling_height, int unit, int max_render_height,
                        boolean native)
{
    if (native || unit <= 0)
    {
        return false;
    }

    return ceiling_height / unit > DRS_MinScale(unit, max_render_height);
}

void DRS_Reset(void)
{
    drs.history_index = 0;
    drs.history_count = 0;
    drs.cooldown = drs.history_frames;
}

static void DestroyTextures(void)
{
    for (int i = 0; i < drs.count; ++i)
    {
        SDL_DestroyTexture(drs.rungs[i].tex);
        drs.rungs[i].tex = NULL;
    }
}

static void SyncRungTexture(int rung)
{
    const video_size_t size = I_CalcVideoSize(drs.rungs[rung].height);

    if (!drs.rungs[rung].tex || size.height != video.height
        || size.width != video.width)
    {
        SDL_DestroyTexture(drs.rungs[rung].tex);
        drs.rungs[rung].height = video.height;
        drs.rungs[rung].tex = I_CreateVideoTexture(video.height, video.width);
    }
}

struct SDL_Texture *DRS_Rebuild(int ceiling_height, int unit,
                                int max_render_height, boolean native)
{
    DestroyTextures();

    drs.count = 0;

    if (!native && unit > 0)
    {
        const int min_scale = DRS_MinScale(unit, max_render_height);
        const int max_scale = ceiling_height / unit;

        // Keep the ladder short: the rungs nearest the ceiling are the useful
        // ones. One slot is reserved for the ceiling below.
        const int first_scale =
            MAX(min_scale, max_scale - (DRS_MAX_RUNGS - 2));

        for (int scale = first_scale; scale <= max_scale; ++scale)
        {
            const int height = scale * unit;

            if (height != ceiling_height)
            {
                drs.rungs[drs.count].height = height;
                drs.rungs[drs.count].tex = NULL;
                ++drs.count;
            }
        }
    }

    // The configured resolution is always the top rung, even when it is not a
    // whole multiple of the unscaled height.
    if (drs.count < DRS_MAX_RUNGS
        && (drs.count == 0 || drs.rungs[drs.count - 1].height != ceiling_height))
    {
        drs.rungs[drs.count].height = ceiling_height;
        drs.rungs[drs.count].tex = NULL;
        ++drs.count;
    }

    // One texture per rung, created up front: a step then only swaps a pointer.
    for (int i = 0; i < drs.count; ++i)
    {
        const video_size_t size = I_CalcVideoSize(drs.rungs[i].height);
        drs.rungs[i].tex = I_CreateVideoTexture(size.height, size.width);
    }

    drs.current = drs.count - 1;
    SyncRungTexture(drs.current);

    return drs.rungs[drs.current].tex;
}

void DRS_Shutdown(void)
{
    DestroyTextures();
    drs.count = 0;
    drs.current = 0;
}

static void SetTarget(int target_fps)
{
    if (target_fps == drs.target_fps)
    {
        return;
    }

    drs.target_fps = target_fps;
    drs.history_frames = CLAMP(target_fps / 2, 2, DRS_FRAME_HISTORY);
    DRS_Reset();
}

static void Apply(int rung)
{
    I_ApplyRenderHeight(drs.rungs[rung].height);
    SyncRungTexture(rung);
    I_SetRenderTexture(drs.rungs[rung].tex);
    drs.current = rung;
}

static void Disable(void)
{
    if (drs.count > 1 && drs.current != drs.count - 1)
    {
        Apply(drs.count - 1);
    }

    DRS_Reset();
}

static double MedianOf(const double *values, int count)
{
    double sorted[DRS_FRAME_HISTORY];

    memcpy(sorted, values, count * sizeof(*sorted));

    // Insertion sort: count is at most 60 and this runs once per decision.
    for (int i = 1; i < count; ++i)
    {
        const double value = sorted[i];
        int j = i - 1;

        while (j >= 0 && sorted[j] > value)
        {
            sorted[j + 1] = sorted[j];
            --j;
        }
        sorted[j + 1] = value;
    }

    return sorted[count / 2];
}

static double BudgetRatio(uint64_t usec, int target_fps)
{
    const double ratio = (double)usec * target_fps / 1000000.0;

    return MIN(ratio, DRS_SPIKE_CLAMP);
}

void DRS_Update(int target_fps, uint64_t work_us, uint64_t interval_us)
{
    if (target_fps <= 0)
    {
        Disable();
        return;
    }

    SetTarget(target_fps);

    if (drs.count < 2 || drs.history_frames < 2)
    {
        return;
    }

    if (work_us == 0 || interval_us == 0)
    {
        // No usable sample: the first frame after a reset has no interval.
        return;
    }

    drs.late[drs.history_index] = BudgetRatio(interval_us, target_fps);
    drs.idle[drs.history_index] = BudgetRatio(work_us, target_fps);
    drs.history_index = (drs.history_index + 1) % drs.history_frames;
    drs.history_count = MIN(drs.history_count + 1, drs.history_frames);

    if (drs.cooldown > 0)
    {
        --drs.cooldown;
        return;
    }

    if (drs.history_count < drs.history_frames)
    {
        return;
    }

    const double late = MedianOf(drs.late, drs.history_frames);
    const double idle = MedianOf(drs.idle, drs.history_frames);

    int rung = drs.current;

    if (late > DRS_LATE_T2)
    {
        rung = MAX(0, rung - 2);
    }
    else if (late > DRS_LATE_T1)
    {
        rung = MAX(0, rung - 1);
    }
    else if (idle < DRS_IDLE_T)
    {
        rung = MIN(drs.count - 1, rung + 1);
    }

    if (rung == drs.current)
    {
        return;
    }

    I_Printf(VB_DEBUG,
             "DRS: %d -> %d (interval %.1f%%, work %.1f%% of a %.1f ms budget)",
             drs.rungs[drs.current].height, drs.rungs[rung].height,
             late * 100.0, idle * 100.0, 1000.0 / target_fps);

    const boolean upscale = rung > drs.current;

    Apply(rung);

    // Give an upscaled rung a full extra window to prove itself: the work
    // estimate is optimistic, so a bad step up must not bounce right back.
    if (upscale)
    {
        drs.cooldown *= 2;
    }
}
